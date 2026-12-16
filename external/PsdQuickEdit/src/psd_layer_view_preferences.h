#pragma once
#include <cstddef>
#include <iomanip>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

namespace qiewer::psdedit {
// Presentation configuration only. Exact file-version identity is supplied by
// the workspace; this codec never reads or modifies PSD content.
struct LayerViewPreference {
    int target = -1; // -1 automatic, 0 exclude, 1 include
    std::string alias;
    bool operator==(const LayerViewPreference&) const = default;
};
using LayerViewPreferences = std::map<std::size_t, LayerViewPreference>;
inline constexpr std::size_t kLayerPreferenceMaxBytes = 1024u * 1024u;
inline constexpr std::size_t kLayerPreferenceMaxEntries = 4096u;
inline bool ValidLayerViewPreference(const LayerViewPreference& p) {
    return p.target >= -1 && p.target <= 1 && p.alias.size() <= 512u &&
        p.alias.find('\0') == std::string::npos &&
        p.alias.find_first_of("\r\n") == std::string::npos;
}
inline std::optional<std::string> EncodeLayerViewPreferences(
    const std::string& identity, std::size_t layers, const LayerViewPreferences& prefs) {
    if (identity.empty() || identity.size() > 256u || prefs.size() > kLayerPreferenceMaxEntries)
        return std::nullopt;
    std::ostringstream out;
    out << "QiewerPsdLayerView1 " << std::quoted(identity) << ' ' << layers << ' ' << prefs.size() << '\n';
    for (const auto& [index, pref] : prefs) {
        if (index >= layers || !ValidLayerViewPreference(pref)) return std::nullopt;
        out << index << ' ' << pref.target << ' ' << std::quoted(pref.alias) << '\n';
    }
    auto bytes = out.str();
    if (bytes.size() > kLayerPreferenceMaxBytes) return std::nullopt;
    return bytes;
}
inline std::optional<LayerViewPreferences> DecodeLayerViewPreferences(
    const std::string& bytes, const std::string& identity, std::size_t layers) {
    if (bytes.size() > kLayerPreferenceMaxBytes || identity.empty()) return std::nullopt;
    std::istringstream in(bytes);
    std::string magic, recorded;
    std::size_t recordedLayers = 0, count = 0;
    if (!(in >> magic >> std::quoted(recorded) >> recordedLayers >> count) ||
        magic != "QiewerPsdLayerView1" || recorded != identity || recordedLayers != layers ||
        count > kLayerPreferenceMaxEntries || count > layers) return std::nullopt;
    LayerViewPreferences prefs;
    for (std::size_t i = 0; i < count; ++i) {
        std::size_t index = 0;
        LayerViewPreference pref;
        if (!(in >> index >> pref.target >> std::quoted(pref.alias)) || index >= layers ||
            !ValidLayerViewPreference(pref) || !prefs.emplace(index, std::move(pref)).second)
            return std::nullopt;
    }
    in >> std::ws;
    if (!in.eof()) return std::nullopt;
    return prefs;
}
} // namespace qiewer::psdedit
