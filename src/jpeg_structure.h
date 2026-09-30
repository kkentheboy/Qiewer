#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>

namespace fasticc {

enum class JpegPrimaryStreamStatus {
    Complete,
    TruncatedOrMalformed,
    NotJpeg,
    IoError,
};

struct JpegPrimaryStreamInfo {
    std::uint64_t eoiOffset = 0u;  // Offset immediately after the primary EOI marker.
    bool hasTrailingData = false;
};

// Validate the primary JPEG codestream without requiring EOI to be the final
// bytes in the file. Motion Photo, extended metadata, gain-map and vendor
// payloads may legally be appended after the primary JPEG EOI. The parser
// follows JPEG marker lengths and entropy-byte stuffing so an FF D9 inside an
// APP payload is never mistaken for the end of the primary image.
inline JpegPrimaryStreamStatus ReadPrimaryJpegStreamStructure(
    const std::filesystem::path& path,
    JpegPrimaryStreamInfo& info) {
    info = {};
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return JpegPrimaryStreamStatus::IoError;

    auto readByte = [&stream](unsigned char& value) -> bool {
        char byte = 0;
        stream.get(byte);
        if (!stream) return false;
        value = static_cast<unsigned char>(byte);
        return true;
    };
    auto readLength = [&readByte](std::uint16_t& length) -> bool {
        unsigned char high = 0u;
        unsigned char low = 0u;
        if (!readByte(high) || !readByte(low)) return false;
        length = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(high) << 8u) | low);
        return true;
    };
    auto skipBytes = [&stream](std::uint64_t count) -> bool {
        if (count == 0u) return true;
        stream.seekg(static_cast<std::streamoff>(count), std::ios::cur);
        return static_cast<bool>(stream);
    };
    auto markComplete = [&stream, &info]() -> JpegPrimaryStreamStatus {
        const std::streampos position = stream.tellg();
        if (position == std::streampos(-1)) return JpegPrimaryStreamStatus::IoError;
        info.eoiOffset = static_cast<std::uint64_t>(static_cast<std::streamoff>(position));
        const int trailing = stream.peek();
        if (trailing == std::char_traits<char>::eof()) {
            // EOF is expected here; clear it so the state does not turn a valid
            // EOI-at-EOF into an I/O failure.
            stream.clear();
            info.hasTrailingData = false;
        } else {
            info.hasTrailingData = true;
        }
        return JpegPrimaryStreamStatus::Complete;
    };

    unsigned char first = 0u;
    unsigned char second = 0u;
    if (!readByte(first) || !readByte(second)) return JpegPrimaryStreamStatus::NotJpeg;
    if (first != 0xFFu || second != 0xD8u) return JpegPrimaryStreamStatus::NotJpeg;

    bool inEntropy = false;
    for (;;) {
        unsigned char marker = 0u;
        if (inEntropy) {
            // Scan entropy-coded bytes until an unstuffed, non-restart marker.
            for (;;) {
                unsigned char value = 0u;
                if (!readByte(value)) return JpegPrimaryStreamStatus::TruncatedOrMalformed;
                if (value != 0xFFu) continue;

                do {
                    if (!readByte(marker)) return JpegPrimaryStreamStatus::TruncatedOrMalformed;
                } while (marker == 0xFFu); // legal fill bytes before a marker

                if (marker == 0x00u) continue; // stuffed FF data byte
                if (marker >= 0xD0u && marker <= 0xD7u) continue; // restart marker
                if (marker == 0x01u) continue; // TEM, standalone marker
                inEntropy = false;
                break;
            }
        } else {
            unsigned char prefix = 0u;
            if (!readByte(prefix)) return JpegPrimaryStreamStatus::TruncatedOrMalformed;
            if (prefix != 0xFFu) return JpegPrimaryStreamStatus::TruncatedOrMalformed;
            do {
                if (!readByte(marker)) return JpegPrimaryStreamStatus::TruncatedOrMalformed;
            } while (marker == 0xFFu); // marker fill bytes
            if (marker == 0x00u) return JpegPrimaryStreamStatus::TruncatedOrMalformed;
        }

        if (marker == 0xD9u) return markComplete(); // EOI
        if (marker == 0xD8u) {
            // A second SOI before the primary EOI is not part of one valid JPEG
            // codestream. Do not silently accept a concatenated/truncated image.
            return JpegPrimaryStreamStatus::TruncatedOrMalformed;
        }
        if (marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) {
            // Standalone markers have no length field.
            continue;
        }

        std::uint16_t length = 0u;
        if (!readLength(length) || length < 2u) {
            return JpegPrimaryStreamStatus::TruncatedOrMalformed;
        }
        const std::uint64_t payloadBytes = static_cast<std::uint64_t>(length - 2u);
        if (!skipBytes(payloadBytes)) return JpegPrimaryStreamStatus::TruncatedOrMalformed;

        if (marker == 0xDAu) { // SOS: following bytes are entropy-coded data.
            inEntropy = true;
        }
    }
}

} // namespace fasticc
