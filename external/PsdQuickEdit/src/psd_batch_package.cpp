#include "psd_batch_package.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <msopc.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

using Microsoft::WRL::ComPtr;

namespace qiewer::psdbatch {
namespace {

constexpr uint64_t kMaxXmlPartBytes = 64ull * 1024ull * 1024ull; // 64 MiB safety cap per XML part
constexpr int kMaxXmlDepth = 128;

std::wstring ToLowerCopy(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

std::wstring TrimCopy(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::string WideToUtf8Strict(const std::wstring& w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
        out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWideStrict(const std::string& s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
        nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
        out.data(), needed);
    return out;
}

// Strip XML 1.0 illegal control characters except tab/LF/CR.
std::wstring SanitizeXmlText(const std::wstring& input) {
    std::wstring out;
    out.reserve(input.size());
    for (wchar_t ch : input) {
        if (ch == L'\r') continue; // Normalize CRLF/CR -> LF for OOXML text cells
        if (ch == 0x9 || ch == 0xA || ch >= 0x20) {
            out.push_back(ch);
        }
    }
    return out;
}

std::string XmlEscape(const std::wstring& input) {
    const std::string utf8 = WideToUtf8Strict(SanitizeXmlText(input));
    std::string out;
    out.reserve(utf8.size() + 16);
    for (unsigned char c : utf8) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(static_cast<char>(c)); break;
        }
    }
    return out;
}

std::string ColumnIndexToLetters(int colZeroBased) {
    std::string result;
    int n = colZeroBased + 1;
    while (n > 0) {
        const int rem = (n - 1) % 26;
        result.insert(result.begin(), static_cast<char>('A' + rem));
        n = (n - 1) / 26;
    }
    return result;
}

bool ParseCellRef(const std::wstring& ref, int& outRowOneBased, int& outColZeroBased) {
    outRowOneBased = 0;
    outColZeroBased = -1;
    if (ref.empty()) return false;
    int col = 0;
    size_t i = 0;
    while (i < ref.size() && ((ref[i] >= L'A' && ref[i] <= L'Z') || (ref[i] >= L'a' && ref[i] <= L'z'))) {
        const int digit = (ref[i] >= L'a' ? (ref[i] - L'a') : (ref[i] - L'A')) + 1;
        if (col > 10000) return false;
        col = col * 26 + digit;
        ++i;
    }
    if (i == 0 || i >= ref.size()) return false;
    int row = 0;
    while (i < ref.size() && ref[i] >= L'0' && ref[i] <= L'9') {
        if (row > 2000000) return false;
        row = row * 10 + (ref[i] - L'0');
        ++i;
    }
    if (i != ref.size() || row <= 0 || col <= 0) return false;
    outRowOneBased = row;
    outColZeroBased = col - 1;
    return true;
}

std::wstring FormatHResult(HRESULT hr) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"HRESULT 0x%08X", static_cast<unsigned>(hr));
    return buf;
}

std::wstring DescribeFileOpenError(const std::filesystem::path& path, HRESULT hr) {
    const DWORD winErr = (HRESULT_FACILITY(hr) == FACILITY_WIN32) ? HRESULT_CODE(hr) : 0;
    if (winErr == ERROR_SHARING_VIOLATION || winErr == ERROR_LOCK_VIOLATION) {
        return L"文件被其他程序（如 Excel）占用，请关闭后重试：" + path.filename().wstring();
    }
    if (winErr == ERROR_FILE_NOT_FOUND || winErr == ERROR_PATH_NOT_FOUND) {
        return L"找不到文件：" + path.wstring();
    }
    if (winErr == ERROR_ACCESS_DENIED) {
        return L"没有权限访问文件：" + path.wstring();
    }
    return L"无法读写工作簿（" + FormatHResult(hr) + L"）：" + path.filename().wstring();
}

struct ScopedComInit {
    HRESULT hr = E_FAIL;
    bool initialized = false;
    ScopedComInit() {
        hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            initialized = true;
        }
    }
    ~ScopedComInit() {
        if (initialized) CoUninitialize();
    }
};

HRESULT WriteBytesToStream(IStream* stream, const std::string& bytes) {
    if (!stream) return E_POINTER;
    size_t offset = 0;
    while (offset < bytes.size()) {
        const ULONG chunk = static_cast<ULONG>(std::min<size_t>(bytes.size() - offset, 1u << 20));
        ULONG written = 0;
        const HRESULT hr = stream->Write(bytes.data() + offset, chunk, &written);
        if (FAILED(hr)) return hr;
        if (written == 0) return E_FAIL;
        offset += written;
    }
    return S_OK;
}

HRESULT CreateOpcPartWithContent(
    IOpcFactory* factory,
    IOpcPackage* package,
    const wchar_t* uriPath,
    const wchar_t* contentType,
    const std::string& utf8Xml,
    IOpcPart** outPart = nullptr) {
    ComPtr<IOpcPartUri> partUri;
    HRESULT hr = factory->CreatePartUri(uriPath, &partUri);
    if (FAILED(hr)) return hr;
    ComPtr<IOpcPartSet> partSet;
    hr = package->GetPartSet(&partSet);
    if (FAILED(hr)) return hr;
    ComPtr<IOpcPart> part;
    hr = partSet->CreatePart(partUri.Get(), contentType, OPC_COMPRESSION_NORMAL, &part);
    if (FAILED(hr)) return hr;
    ComPtr<IStream> stream;
    hr = part->GetContentStream(&stream);
    if (FAILED(hr)) return hr;
    hr = WriteBytesToStream(stream.Get(), utf8Xml);
    if (FAILED(hr)) return hr;
    if (outPart) {
        *outPart = part.Detach();
    }
    return S_OK;
}

std::string BuildStylesXml() {
    // Style indices (cellXfs):
    // 0: default (text @, Calibri/YaHei 10pt)
    // 1: header (bold, fill #ECEFF4, border, center/left wrap, text @)
    // 2: readonly cell (fill #F7F8FA, border, wrap, text @)
    // 3: editable cell (fill #FFF8E6, border, wrap, text @)
    // 4: readonly nowrap (fill #F7F8FA, border, text @)
    // 5: editable nowrap (fill #FFF8E6, border, text @)
    return R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<styleSheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">
  <fonts count="2">
    <font><sz val="10"/><color rgb="FF1F2329"/><name val="Microsoft YaHei"/></font>
    <font><b/><sz val="10"/><color rgb="FF1F2329"/><name val="Microsoft YaHei"/></font>
  </fonts>
  <fills count="5">
    <fill><patternFill patternType="none"/></fill>
    <fill><patternFill patternType="gray125"/></fill>
    <fill><patternFill patternType="solid"><fgColor rgb="FFECEFF4"/><bgColor indexed="64"/></patternFill></fill>
    <fill><patternFill patternType="solid"><fgColor rgb="FFF7F8FA"/><bgColor indexed="64"/></patternFill></fill>
    <fill><patternFill patternType="solid"><fgColor rgb="FFFFF8E6"/><bgColor indexed="64"/></patternFill></fill>
  </fills>
  <borders count="2">
    <border><left/><right/><top/><bottom/><diagonal/></border>
    <border>
      <left style="thin"><color rgb="FFDADEE6"/></left>
      <right style="thin"><color rgb="FFDADEE6"/></right>
      <top style="thin"><color rgb="FFDADEE6"/></top>
      <bottom style="thin"><color rgb="FFDADEE6"/></bottom>
      <diagonal/>
    </border>
  </borders>
  <cellStyleXfs count="1">
    <xf numFmtId="49" fontId="0" fillId="0" borderId="0"/>
  </cellStyleXfs>
  <cellXfs count="6">
    <xf numFmtId="49" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/>
    <xf numFmtId="49" fontId="1" fillId="2" borderId="1" xfId="0" applyNumberFormat="1" applyFont="1" applyFill="1" applyBorder="1" applyAlignment="1"><alignment vertical="center" wrapText="1"/></xf>
    <xf numFmtId="49" fontId="0" fillId="3" borderId="1" xfId="0" applyNumberFormat="1" applyFont="1" applyFill="1" applyBorder="1" applyAlignment="1"><alignment vertical="top" wrapText="1"/></xf>
    <xf numFmtId="49" fontId="0" fillId="4" borderId="1" xfId="0" applyNumberFormat="1" applyFont="1" applyFill="1" applyBorder="1" applyAlignment="1"><alignment vertical="top" wrapText="1"/></xf>
    <xf numFmtId="49" fontId="0" fillId="3" borderId="1" xfId="0" applyNumberFormat="1" applyFont="1" applyFill="1" applyBorder="1" applyAlignment="1"><alignment vertical="center" wrapText="0"/></xf>
    <xf numFmtId="49" fontId="0" fillId="4" borderId="1" xfId="0" applyNumberFormat="1" applyFont="1" applyFill="1" applyBorder="1" applyAlignment="1"><alignment vertical="center" wrapText="0"/></xf>
  </cellXfs>
  <cellStyles count="1">
    <cellStyle name="Normal" xfId="0" builtinId="0"/>
  </cellStyles>
</styleSheet>)";
}

void AppendInlineStringCell(std::string& out, int rowOneBased, int colZeroBased, int styleIdx, const std::wstring& value) {
    out += "<c r=\"";
    out += ColumnIndexToLetters(colZeroBased);
    out += std::to_string(rowOneBased);
    out += "\" s=\"";
    out += std::to_string(styleIdx);
    out += "\" t=\"inlineStr\"><is><t xml:space=\"preserve\">";
    out += XmlEscape(value);
    out += "</t></is></c>";
}

std::string BuildTextSheetXml(const std::vector<BatchExportTextRow>& rows) {
    const int lastRow = std::max(1, static_cast<int>(rows.size()) + 1);
    std::string xml;
    xml.reserve(2048 + rows.size() * 512);
    xml += "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>";
    xml += "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">";
    xml += "<sheetViews><sheetView tabSelected=\"1\" workbookViewId=\"0\">";
    xml += "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>";
    xml += "</sheetView></sheetViews>";
    xml += "<sheetFormatPr defaultRowHeight=\"22\"/>";
    // Columns: 图层键(hidden), 分组路径(30), 图层名(24), 当前文字(38), 参考框(18), 当前字号(10), 新文字(38), 操作(12)
    xml += "<cols>";
    xml += "<col min=\"1\" max=\"1\" width=\"18\" hidden=\"1\" customWidth=\"1\" style=\"2\"/>";
    xml += "<col min=\"2\" max=\"2\" width=\"30\" customWidth=\"1\" style=\"2\"/>";
    xml += "<col min=\"3\" max=\"3\" width=\"24\" customWidth=\"1\" style=\"2\"/>";
    xml += "<col min=\"4\" max=\"4\" width=\"38\" customWidth=\"1\" style=\"2\"/>";
    xml += "<col min=\"5\" max=\"5\" width=\"20\" customWidth=\"1\" style=\"4\"/>";
    xml += "<col min=\"6\" max=\"6\" width=\"10\" customWidth=\"1\" style=\"4\"/>";
    xml += "<col min=\"7\" max=\"7\" width=\"38\" customWidth=\"1\" style=\"3\"/>";
    xml += "<col min=\"8\" max=\"8\" width=\"12\" customWidth=\"1\" style=\"5\"/>";
    xml += "</cols>";
    xml += "<sheetData>";

    const std::array<std::wstring, 8> headers = {
        L"图层键", L"分组路径", L"图层名", L"当前文字",
        L"参考框（宽×高）", L"当前字号", L"新文字", L"操作"
    };
    xml += "<row r=\"1\" ht=\"26\" customHeight=\"1\">";
    for (int c = 0; c < static_cast<int>(headers.size()); ++c) {
        AppendInlineStringCell(xml, 1, c, 1, headers[static_cast<size_t>(c)]);
    }
    xml += "</row>";

    for (size_t i = 0; i < rows.size(); ++i) {
        const int r = static_cast<int>(i) + 2;
        const auto& row = rows[i];
        xml += "<row r=\"" + std::to_string(r) + "\">";
        AppendInlineStringCell(xml, r, 0, 2, row.layerKey);
        AppendInlineStringCell(xml, r, 1, 2, row.groupPath);
        AppendInlineStringCell(xml, r, 2, 2, row.layerName);
        AppendInlineStringCell(xml, r, 3, 2, row.currentText);
        AppendInlineStringCell(xml, r, 4, 4, row.referenceBox);
        AppendInlineStringCell(xml, r, 5, 4, row.currentFontSize);
        AppendInlineStringCell(xml, r, 6, 3, row.newText);
        AppendInlineStringCell(xml, r, 7, 5, row.action);
        xml += "</row>";
    }
    xml += "</sheetData>";
    xml += "<autoFilter ref=\"A1:H" + std::to_string(lastRow) + "\"/>";
    xml += "<dataValidations count=\"2\">";
    xml += "<dataValidation type=\"none\" allowBlank=\"1\" showInputMessage=\"1\" promptTitle=\"填写规则\" prompt=\"新文字已预填旧文案：不改=保留，删空=清空，修改=替换。操作列留空会自动识别。\" sqref=\"G2:G" +
        std::to_string(std::max(2, lastRow + 500)) + "\"/>";
    xml += "<dataValidation type=\"list\" allowBlank=\"1\" showInputMessage=\"1\" showErrorMessage=\"1\" promptTitle=\"操作说明\" prompt=\"留空自动识别（同原值=保留、删空=清空、改字=替换），也可显式选择。\" sqref=\"H2:H" +
        std::to_string(std::max(2, lastRow + 500)) + "\"><formula1>\"保留,替换,清空\"</formula1></dataValidation>";
    xml += "</dataValidations>";
    xml += "</worksheet>";
    return xml;
}

std::string BuildImageSheetXml(const std::vector<BatchExportImageRow>& rows) {
    const int lastRow = std::max(1, static_cast<int>(rows.size()) + 1);
    std::string xml;
    xml.reserve(2048 + rows.size() * 512);
    xml += "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>";
    xml += "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">";
    xml += "<sheetViews><sheetView workbookViewId=\"0\">";
    xml += "<pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>";
    xml += "</sheetView></sheetViews>";
    xml += "<sheetFormatPr defaultRowHeight=\"22\"/>";
    // Columns: 图层键(hidden), 分组路径(30), 图层名(24), 目标区域(18), 匹配文件名(24), 图片文件(32), 适配(12)
    xml += "<cols>";
    xml += "<col min=\"1\" max=\"1\" width=\"18\" hidden=\"1\" customWidth=\"1\" style=\"4\"/>";
    xml += "<col min=\"2\" max=\"2\" width=\"30\" customWidth=\"1\" style=\"2\"/>";
    xml += "<col min=\"3\" max=\"3\" width=\"24\" customWidth=\"1\" style=\"2\"/>";
    xml += "<col min=\"4\" max=\"4\" width=\"18\" customWidth=\"1\" style=\"4\"/>";
    xml += "<col min=\"5\" max=\"5\" width=\"24\" customWidth=\"1\" style=\"4\"/>";
    xml += "<col min=\"6\" max=\"6\" width=\"32\" customWidth=\"1\" style=\"5\"/>";
    xml += "<col min=\"7\" max=\"7\" width=\"12\" customWidth=\"1\" style=\"5\"/>";
    xml += "</cols>";
    xml += "<sheetData>";

    const std::array<std::wstring, 7> headers = {
        L"图层键", L"分组路径", L"图层名", L"目标区域（宽×高）",
        L"匹配文件名", L"图片文件", L"适配"
    };
    xml += "<row r=\"1\" ht=\"26\" customHeight=\"1\">";
    for (int c = 0; c < static_cast<int>(headers.size()); ++c) {
        AppendInlineStringCell(xml, 1, c, 1, headers[static_cast<size_t>(c)]);
    }
    xml += "</row>";

    for (size_t i = 0; i < rows.size(); ++i) {
        const int r = static_cast<int>(i) + 2;
        const auto& row = rows[i];
        xml += "<row r=\"" + std::to_string(r) + "\">";
        AppendInlineStringCell(xml, r, 0, 4, row.layerKey);
        AppendInlineStringCell(xml, r, 1, 2, row.groupPath);
        AppendInlineStringCell(xml, r, 2, 2, row.layerName);
        AppendInlineStringCell(xml, r, 3, 4, row.targetArea);
        AppendInlineStringCell(xml, r, 4, 4, row.matchStem);
        AppendInlineStringCell(xml, r, 5, 5, row.imageFile);
        AppendInlineStringCell(xml, r, 6, 5, row.fit);
        xml += "</row>";
    }
    xml += "</sheetData>";
    xml += "<autoFilter ref=\"A1:G" + std::to_string(lastRow) + "\"/>";
    xml += "<dataValidations count=\"1\">";
    xml += "<dataValidation type=\"list\" allowBlank=\"1\" showInputMessage=\"1\" showErrorMessage=\"1\" sqref=\"G2:G" +
        std::to_string(std::max(2, lastRow + 500)) + "\"><formula1>\"沿用,填满,完整显示\"</formula1></dataValidation>";
    xml += "</dataValidations>";
    xml += "</worksheet>";
    return xml;
}

std::string BuildPackageInfoSheetXml(const BatchSourceIdentity& source,
    const std::vector<BatchExportTarget>& targets) {
    std::string xml;
    xml.reserve(2048 + targets.size() * 128);
    xml += "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>";
    xml += "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">";
    xml += "<sheetData>";
    int r = 1;
    const auto kv = [&](const wchar_t* k, const std::wstring& v) {
        xml += "<row r=\"" + std::to_string(r) + "\">";
        AppendInlineStringCell(xml, r, 0, 0, k);
        AppendInlineStringCell(xml, r, 1, 0, v);
        xml += "</row>";
        ++r;
    };
    kv(L"format_version", std::to_wstring(kPackageFormatVersion));
    kv(L"source_valid", source.valid ? L"1" : L"0");
    kv(L"has_stable_file_id", source.hasStableFileId ? L"1" : L"0");
    kv(L"has_change_time", source.hasChangeTime ? L"1" : L"0");
    kv(L"volume_serial", std::to_wstring(source.volumeSerial));
    kv(L"file_id", std::to_wstring(source.fileId));
    kv(L"file_bytes", std::to_wstring(source.bytes));
    kv(L"last_write_low", std::to_wstring(source.lastWriteLow));
    kv(L"last_write_high", std::to_wstring(source.lastWriteHigh));
    kv(L"change_time", std::to_wstring(source.changeTime));
    kv(L"source_path_hint", source.pathHint);
    kv(L"doc_width", std::to_wstring(source.docWidth));
    kv(L"doc_height", std::to_wstring(source.docHeight));
    kv(L"export_session_token", source.exportSessionToken);
    for (const auto& t : targets) {
        xml += "<row r=\"" + std::to_string(r) + "\">";
        AppendInlineStringCell(xml, r, 0, 0, L"target");
        AppendInlineStringCell(xml, r, 1, 0, t.layerKey);
        AppendInlineStringCell(xml, r, 2, 0, t.kind);
        AppendInlineStringCell(xml, r, 3, 0, t.fallbackKey ? L"fallback" : L"native");
        xml += "</row>";
        ++r;
    }
    xml += "</sheetData></worksheet>";
    return xml;
}

std::string BuildWorkbookXml() {
    return R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">
  <sheets>
    <sheet name="文字" sheetId="1" r:id="rId1"/>
    <sheet name="图片" sheetId="2" r:id="rId2"/>
    <sheet name="包信息" sheetId="3" state="hidden" r:id="rId3"/>
  </sheets>
</workbook>)";
}

// Helper to create an IXmlReader from an OPC part stream with strict safety settings.
HRESULT CreateSafeXmlReader(IOpcPart* part, ComPtr<IXmlReader>& outReader, ComPtr<IStream>& outStream) {
    HRESULT hr = part->GetContentStream(&outStream);
    if (FAILED(hr)) return hr;
    STATSTG stat{};
    if (SUCCEEDED(outStream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > static_cast<LONGLONG>(kMaxXmlPartBytes)) {
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    hr = CreateXmlReader(IID_PPV_ARGS(&outReader), nullptr);
    if (FAILED(hr)) return hr;
    outReader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
    outReader->SetProperty(XmlReaderProperty_MaxElementDepth, kMaxXmlDepth);
    hr = outReader->SetInput(outStream.Get());
    return hr;
}

std::wstring GetAttr(IXmlReader* reader, const wchar_t* name) {
    HRESULT hr = reader->MoveToAttributeByName(name, nullptr);
    if (hr != S_OK) return {};
    const wchar_t* val = nullptr;
    UINT len = 0;
    hr = reader->GetValue(&val, &len);
    std::wstring out;
    if (SUCCEEDED(hr) && val) {
        out.assign(val, len);
    }
    reader->MoveToElement();
    return out;
}

bool ParseSharedStrings(IOpcPart* part, std::vector<std::wstring>& outStrings, std::wstring& outError) {
    ComPtr<IXmlReader> reader;
    ComPtr<IStream> stream;
    HRESULT hr = CreateSafeXmlReader(part, reader, stream);
    if (FAILED(hr)) {
        outError = L"无法读取共享字符串表（" + FormatHResult(hr) + L"）";
        return false;
    }
    bool inSi = false;
    bool inT = false;
    bool inRPh = false;
    std::wstring current;
    XmlNodeType nodeType = XmlNodeType_None;
    while ((hr = reader->Read(&nodeType)) == S_OK) {
        const wchar_t* local = nullptr;
        if (nodeType == XmlNodeType_Element) {
            if (SUCCEEDED(reader->GetLocalName(&local, nullptr)) && local) {
                const bool empty = reader->IsEmptyElement() != FALSE;
                if (wcscmp(local, L"si") == 0) {
                    inSi = !empty;
                    current.clear();
                    if (empty) outStrings.push_back({});
                } else if (wcscmp(local, L"rPh") == 0) {
                    inRPh = !empty;
                } else if (wcscmp(local, L"t") == 0 && inSi && !inRPh) {
                    inT = !empty;
                }
            }
        } else if (nodeType == XmlNodeType_Text || nodeType == XmlNodeType_Whitespace) {
            if (inSi && inT && !inRPh) {
                const wchar_t* val = nullptr;
                UINT len = 0;
                if (SUCCEEDED(reader->GetValue(&val, &len)) && val) {
                    current.append(val, len);
                }
            }
        } else if (nodeType == XmlNodeType_EndElement) {
            if (SUCCEEDED(reader->GetLocalName(&local, nullptr)) && local) {
                if (wcscmp(local, L"t") == 0) inT = false;
                else if (wcscmp(local, L"rPh") == 0) inRPh = false;
                else if (wcscmp(local, L"si") == 0) {
                    inSi = false;
                    outStrings.push_back(std::move(current));
                    current.clear();
                }
            }
        }
    }
    if (FAILED(hr)) {
        outError = L"解析共享字符串表失败（" + FormatHResult(hr) + L"）";
        return false;
    }
    return true;
}

struct ParsedCell {
    int col = -1;
    std::wstring ref;
    std::wstring text;
    std::wstring type; // "s", "inlineStr", "str", "b", "e", or "n"/""
    bool isFormula = false;
    bool hasValue = false;
};

struct ParsedRow {
    int excelRow = 0;
    std::vector<ParsedCell> cells;
};

bool ParseWorksheetRows(
    IOpcPart* part,
    const std::vector<std::wstring>& sharedStrings,
    std::vector<ParsedRow>& outRows,
    std::wstring& outError) {
    ComPtr<IXmlReader> reader;
    ComPtr<IStream> stream;
    HRESULT hr = CreateSafeXmlReader(part, reader, stream);
    if (FAILED(hr)) {
        outError = L"无法读取工作表（" + FormatHResult(hr) + L"）";
        return false;
    }

    bool inRow = false;
    bool inCell = false;
    bool inV = false;
    bool inT = false;
    bool inIs = false;
    bool inF = false;
    ParsedRow curRow{};
    ParsedCell curCell{};
    int nextFallbackRow = 1;
    int nextFallbackCol = 0;
    std::wstring valueBuf;

    auto finishCell = [&]() {
        if (!inCell) return;
        inCell = false;
        inV = false;
        inT = false;
        inIs = false;
        inF = false;
        if (curCell.type == L"s") {
            const std::wstring trimmed = TrimCopy(valueBuf);
            if (!trimmed.empty()) {
                wchar_t* endPtr = nullptr;
                const unsigned long idx = wcstoul(trimmed.c_str(), &endPtr, 10);
                if (endPtr && *endPtr == L'\0' && idx < sharedStrings.size()) {
                    curCell.text = sharedStrings[idx];
                    curCell.hasValue = true;
                } else {
                    curCell.type = L"e";
                    curCell.text = L"共享字符串索引无效";
                    curCell.hasValue = true;
                }
            }
        } else if (curCell.type == L"inlineStr") {
            curCell.text = valueBuf;
            curCell.hasValue = !valueBuf.empty();
        } else if (!curCell.isFormula) {
            curCell.text = valueBuf;
            curCell.hasValue = !valueBuf.empty();
        }
        valueBuf.clear();
        curRow.cells.push_back(std::move(curCell));
        curCell = ParsedCell{};
    };

    XmlNodeType nodeType = XmlNodeType_None;
    while ((hr = reader->Read(&nodeType)) == S_OK) {
        const wchar_t* local = nullptr;
        if (nodeType == XmlNodeType_Element) {
            if (FAILED(reader->GetLocalName(&local, nullptr)) || !local) continue;
            const bool empty = reader->IsEmptyElement() != FALSE;
            if (wcscmp(local, L"row") == 0) {
                curRow = ParsedRow{};
                const std::wstring rAttr = GetAttr(reader.Get(), L"r");
                curRow.excelRow = rAttr.empty() ? nextFallbackRow : _wtoi(rAttr.c_str());
                nextFallbackRow = curRow.excelRow + 1;
                nextFallbackCol = 0;
                inRow = !empty;
            } else if (wcscmp(local, L"c") == 0 && inRow) {
                curCell = ParsedCell{};
                valueBuf.clear();
                curCell.ref = GetAttr(reader.Get(), L"r");
                curCell.type = GetAttr(reader.Get(), L"t");
                int rParsed = 0, cParsed = -1;
                if (ParseCellRef(curCell.ref, rParsed, cParsed)) {
                    curCell.col = cParsed;
                    nextFallbackCol = cParsed + 1;
                } else {
                    curCell.col = nextFallbackCol++;
                }
                if (!empty) {
                    inCell = true;
                }
            } else if (inCell && wcscmp(local, L"f") == 0) {
                curCell.isFormula = true;
                inF = !empty;
            } else if (inCell && wcscmp(local, L"v") == 0) {
                inV = !empty;
            } else if (inCell && wcscmp(local, L"is") == 0) {
                inIs = !empty;
            } else if (inCell && inIs && wcscmp(local, L"t") == 0) {
                inT = !empty;
            }
        } else if (nodeType == XmlNodeType_Text || nodeType == XmlNodeType_Whitespace) {
            if (inCell && !inF && (inV || (inIs && inT))) {
                const wchar_t* val = nullptr;
                UINT len = 0;
                if (SUCCEEDED(reader->GetValue(&val, &len)) && val) {
                    valueBuf.append(val, len);
                }
            }
        } else if (nodeType == XmlNodeType_EndElement) {
            if (FAILED(reader->GetLocalName(&local, nullptr)) || !local) continue;
            if (wcscmp(local, L"t") == 0) inT = false;
            else if (wcscmp(local, L"is") == 0) inIs = false;
            else if (wcscmp(local, L"v") == 0) inV = false;
            else if (wcscmp(local, L"f") == 0) inF = false;
            else if (wcscmp(local, L"c") == 0) finishCell();
            else if (wcscmp(local, L"row") == 0) {
                inRow = false;
                if (!curRow.cells.empty()) {
                    outRows.push_back(std::move(curRow));
                }
                curRow = ParsedRow{};
            }
        }
    }
    if (FAILED(hr)) {
        outError = L"解析工作表 XML 失败（" + FormatHResult(hr) + L"）";
        return false;
    }
    return true;
}

struct WorkbookSheetRef {
    std::wstring name;
    std::wstring relId;
};

bool ParseWorkbookSheetRefs(IOpcPart* wbPart, std::vector<WorkbookSheetRef>& outSheets, std::wstring& outError) {
    ComPtr<IXmlReader> reader;
    ComPtr<IStream> stream;
    HRESULT hr = CreateSafeXmlReader(wbPart, reader, stream);
    if (FAILED(hr)) {
        outError = L"无法读取 workbook.xml（" + FormatHResult(hr) + L"）";
        return false;
    }
    XmlNodeType nodeType = XmlNodeType_None;
    while ((hr = reader->Read(&nodeType)) == S_OK) {
        if (nodeType != XmlNodeType_Element) continue;
        const wchar_t* local = nullptr;
        if (FAILED(reader->GetLocalName(&local, nullptr)) || !local) continue;
        if (wcscmp(local, L"sheet") == 0) {
            WorkbookSheetRef ref;
            ref.name = GetAttr(reader.Get(), L"name");
            // r:id attribute
            if (reader->MoveToAttributeByName(L"id",
                    L"http://schemas.openxmlformats.org/officeDocument/2006/relationships") == S_OK) {
                const wchar_t* val = nullptr;
                UINT len = 0;
                if (SUCCEEDED(reader->GetValue(&val, &len)) && val) {
                    ref.relId.assign(val, len);
                }
                reader->MoveToElement();
            }
            if (!ref.name.empty() && !ref.relId.empty()) {
                outSheets.push_back(std::move(ref));
            }
        }
    }
    if (FAILED(hr)) {
        outError = L"解析 workbook.xml 失败（" + FormatHResult(hr) + L"）";
        return false;
    }
    return true;
}

std::wstring NormalizeTextNewlines(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') {
            if (i + 1 < s.size() && s[i + 1] == L'\n') continue;
            out.push_back(L'\n');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::wstring FormatCellErrorPrefix(int excelRow, int colZeroBased) {
    return L"第 " + std::to_wstring(excelRow) + L" 行 " +
        Utf8ToWideStrict(ColumnIndexToLetters(colZeroBased)) + L" 列：";
}

bool ValidateUserTextCell(const ParsedCell& cell, int excelRow, std::wstring& outError) {
    if (cell.isFormula) {
        outError = FormatCellErrorPrefix(excelRow, cell.col) + L"不能包含公式，请改为纯文本（单元格格式设为文本）。";
        return false;
    }
    if (cell.type == L"e") {
        outError = FormatCellErrorPrefix(excelRow, cell.col) + L"单元格错误值，请修正为文本。";
        return false;
    }
    if (cell.type == L"b") {
        outError = FormatCellErrorPrefix(excelRow, cell.col) + L"不能为布尔值，请改为文本。";
        return false;
    }
    if (cell.hasValue && (cell.type.empty() || cell.type == L"n")) {
        outError = FormatCellErrorPrefix(excelRow, cell.col) + L"检测到数值类型单元格，请将该列设为文本格式后重新保存。";
        return false;
    }
    return true;
}

const ParsedCell* FindCellInRow(const ParsedRow& row, int col) {
    for (const auto& c : row.cells) {
        if (c.col == col) return &c;
    }
    return nullptr;
}

int FindHeaderColumn(const std::unordered_map<std::wstring, int>& headerMap, const wchar_t* name) {
    const auto it = headerMap.find(TrimCopy(name));
    return it == headerMap.end() ? -1 : it->second;
}

bool CheckPackageSafety(IOpcPackage* package, std::wstring& outError) {
    ComPtr<IOpcPartSet> partSet;
    HRESULT hr = package->GetPartSet(&partSet);
    if (FAILED(hr)) {
        outError = L"无法读取工作簿部件列表。";
        return false;
    }
    ComPtr<IOpcPartEnumerator> enumerator;
    hr = partSet->GetEnumerator(&enumerator);
    if (FAILED(hr)) {
        outError = L"无法枚举工作簿部件。";
        return false;
    }
    BOOL hasNext = FALSE;
    while (SUCCEEDED(enumerator->MoveNext(&hasNext)) && hasNext) {
        ComPtr<IOpcPart> part;
        if (FAILED(enumerator->GetCurrent(&part)) || !part) continue;
        ComPtr<IOpcPartUri> uri;
        if (FAILED(part->GetName(&uri)) || !uri) continue;
        BSTR rawUri = nullptr;
        if (SUCCEEDED(uri->GetAbsoluteUri(&rawUri)) && rawUri) {
            const std::wstring lowerUri = ToLowerCopy(rawUri);
            SysFreeString(rawUri);
            if (lowerUri.find(L"vbaproject") != std::wstring::npos ||
                lowerUri.find(L"externallinks") != std::wstring::npos ||
                lowerUri.find(L"connections.xml") != std::wstring::npos ||
                lowerUri.find(L"querytables") != std::wstring::npos ||
                lowerUri.find(L"embeddings/") != std::wstring::npos ||
                lowerUri.find(L"activex/") != std::wstring::npos) {
                outError = L"拒绝导入包含宏、外部数据链接或嵌入对象的工作簿。";
                return false;
            }
        }
        LPWSTR contentType = nullptr;
        if (SUCCEEDED(part->GetContentType(&contentType)) && contentType) {
            const std::wstring lowerCt = ToLowerCopy(contentType);
            CoTaskMemFree(contentType);
            if (lowerCt.find(L"macroenabled") != std::wstring::npos ||
                lowerCt.find(L"vbaproject") != std::wstring::npos ||
                lowerCt.find(L"externallink") != std::wstring::npos ||
                lowerCt.find(L"connections+xml") != std::wstring::npos) {
                outError = L"拒绝导入含宏或外部数据引用的工作簿。";
                return false;
            }
        }
        ComPtr<IOpcRelationshipSet> relSet;
        if (SUCCEEDED(part->GetRelationshipSet(&relSet)) && relSet) {
            ComPtr<IOpcRelationshipEnumerator> relEnum;
            if (SUCCEEDED(relSet->GetEnumerator(&relEnum)) && relEnum) {
                BOOL relNext = FALSE;
                while (SUCCEEDED(relEnum->MoveNext(&relNext)) && relNext) {
                    ComPtr<IOpcRelationship> rel;
                    if (FAILED(relEnum->GetCurrent(&rel)) || !rel) continue;
                    OPC_URI_TARGET_MODE targetMode = OPC_URI_TARGET_MODE_INTERNAL;
                    if (SUCCEEDED(rel->GetTargetMode(&targetMode)) && targetMode == OPC_URI_TARGET_MODE_EXTERNAL) {
                        LPWSTR relType = nullptr;
                        std::wstring lowerRel;
                        if (SUCCEEDED(rel->GetRelationshipType(&relType)) && relType) {
                            lowerRel = ToLowerCopy(relType);
                            CoTaskMemFree(relType);
                        }
                        if (lowerRel.find(L"externallink") != std::wstring::npos ||
                            lowerRel.find(L"oleobject") != std::wstring::npos ||
                            lowerRel.find(L"hyperlink") == std::wstring::npos) {
                            outError = L"拒绝导入包含外部数据引用的工作簿。";
                            return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}

TextRowAction ParseTextAction(const std::wstring& actionRaw, bool hasCurrentTextCol,
    const std::wstring& currentText, const std::wstring& newText, std::wstring& outError) {
    const std::wstring act = TrimCopy(actionRaw);
    const bool hasNewText = !newText.empty();
    if (act.empty()) {
        if (hasCurrentTextCol) {
            // Prefilled workbook semantics:
            //   newText == currentText -> Keep
            //   newText empty          -> Clear
            //   otherwise              -> Replace
            if (!hasNewText) return TextRowAction::Clear;
            return newText == currentText ? TextRowAction::Keep : TextRowAction::Replace;
        }
        return hasNewText ? TextRowAction::Replace : TextRowAction::Keep;
    }
    if (act == L"保留") {
        if (hasNewText && (!hasCurrentTextCol || newText != currentText)) {
            outError = L"操作为「保留」，但「新文字」列有内容或与原文字不同，请修改操作或还原新文字。";
            return TextRowAction::Invalid;
        }
        return TextRowAction::Keep;
    }
    if (act == L"替换") {
        if (!hasNewText) {
            outError = L"操作为「替换」，但「新文字」列为空。如需清空文字请选择「清空」。";
            return TextRowAction::Invalid;
        }
        return TextRowAction::Replace;
    }
    if (act == L"清空") {
        if (hasNewText) {
            outError = L"操作为「清空」，但「新文字」列仍有内容，请留空新文字。";
            return TextRowAction::Invalid;
        }
        return TextRowAction::Clear;
    }
    outError = L"无法识别的操作「" + act + L"」，仅支持：保留 / 替换 / 清空。";
    return TextRowAction::Invalid;
}

ImageRowFit ParseImageFit(const std::wstring& fitRaw, std::wstring& outError) {
    const std::wstring fit = TrimCopy(fitRaw);
    if (fit.empty() || fit == L"沿用") return ImageRowFit::Inherit;
    if (fit == L"填满") return ImageRowFit::Cover;
    if (fit == L"完整显示") return ImageRowFit::Contain;
    outError = L"无法识别的适配方式「" + fit + L"」，仅支持：沿用 / 填满 / 完整显示。";
    return ImageRowFit::Invalid;
}

bool CheckPathIsWithinDir(const std::filesystem::path& baseDir, const std::filesystem::path& candidate) {
    std::error_code ec;
    const std::filesystem::path canonBase = std::filesystem::weakly_canonical(baseDir, ec);
    if (ec) return false;
    const std::filesystem::path canonCand = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) return false;
    const std::wstring baseStr = ToLowerCopy(canonBase.wstring());
    const std::wstring candStr = ToLowerCopy(canonCand.wstring());
    if (candStr.size() <= baseStr.size()) return false;
    if (candStr.compare(0, baseStr.size(), baseStr) != 0) return false;
    const wchar_t sep = candStr[baseStr.size()];
    return baseStr.back() == L'\\' || baseStr.back() == L'/' || sep == L'\\' || sep == L'/';
}

uint64_t ParseUint64(const std::wstring& s) {
    if (s.empty()) return 0;
    wchar_t* end = nullptr;
    return _wcstoui64(s.c_str(), &end, 10);
}

int64_t ParseInt64(const std::wstring& s) {
    if (s.empty()) return 0;
    wchar_t* end = nullptr;
    return _wcstoi64(s.c_str(), &end, 10);
}

}  // namespace

BatchLayerKeyInfo MakeBatchLayerKey(
    const std::optional<uint32_t>& photoshopId,
    bool photoshopIdUnique,
    uint64_t stableId,
    const std::wstring& exportSessionToken) {
    if (photoshopId.has_value() && photoshopIdUnique && *photoshopId != 0u) {
        return {L"ps:" + std::to_wstring(*photoshopId), false};
    }
    const std::wstring token = exportSessionToken.empty() ? L"local" : exportSessionToken;
    return {L"fb:" + token + L":" + std::to_wstring(stableId), true};
}

std::wstring MakeExportSessionToken(const BatchSourceIdentity& source) {
    // Stable FNV-1a mix of document identity + current monotonic tick for fallback key scoping.
    uint64_t h = 14695981039346656037ull;
    const auto mix = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (i * 8)) & 0xffu;
            h *= 1099511628211ull;
        }
    };
    mix(source.volumeSerial);
    mix(source.fileId);
    mix(source.bytes);
    mix(source.lastWriteLow);
    mix(source.lastWriteHigh);
    mix(static_cast<uint64_t>(source.changeTime));
    mix(GetTickCount64());
    wchar_t buf[32]{};
    swprintf_s(buf, L"%016llx", static_cast<unsigned long long>(h));
    return buf;
}

BatchSourceIdentity MakeBatchSourceIdentity(
    const fasticc::FileIdentityRecord& identity,
    const std::wstring& pathHint,
    uint32_t docWidth,
    uint32_t docHeight,
    const std::wstring& exportSessionToken) {
    BatchSourceIdentity out;
    out.valid = identity.valid;
    out.hasStableFileId = identity.hasStableFileId;
    out.hasChangeTime = identity.hasChangeTime;
    out.volumeSerial = identity.volumeSerialNumber;
    out.fileId = identity.fileIndex;
    out.bytes = identity.fileSize;
    out.lastWriteLow = identity.lastWrite.dwLowDateTime;
    out.lastWriteHigh = identity.lastWrite.dwHighDateTime;
    out.changeTime = identity.changeTime;
    out.pathHint = pathHint;
    out.docWidth = docWidth;
    out.docHeight = docHeight;
    out.exportSessionToken = exportSessionToken.empty() ? MakeExportSessionToken(out) : exportSessionToken;
    return out;
}

SourceMatchStatus CompareBatchSourceIdentity(
    const BatchSourceIdentity& exported,
    const BatchSourceIdentity& current,
    std::wstring* outMessage) {
    if (!exported.valid || !current.valid) {
        if (outMessage) *outMessage = L"无法验证源 PSD 文件身份，请重新导出替换包。";
        return SourceMatchStatus::Mismatch;
    }
    const bool samePhysicalFile =
        exported.hasStableFileId && current.hasStableFileId &&
        exported.volumeSerial == current.volumeSerial &&
        exported.fileId == current.fileId;
    if (!samePhysicalFile) {
        // Fallback when filesystem lacks stable file ID: require exact path + size + timestamp.
        const bool fallbackSame =
            !exported.hasStableFileId && !current.hasStableFileId &&
            !exported.pathHint.empty() &&
            _wcsicmp(exported.pathHint.c_str(), current.pathHint.c_str()) == 0;
        if (!fallbackSame) {
            if (outMessage) *outMessage = L"该替换包并非从当前 PSD 文件导出，已拒绝导入以防错位。";
            return SourceMatchStatus::Mismatch;
        }
    }
    const bool sameContent =
        exported.bytes == current.bytes &&
        exported.lastWriteLow == current.lastWriteLow &&
        exported.lastWriteHigh == current.lastWriteHigh &&
        (!exported.hasChangeTime || !current.hasChangeTime || exported.changeTime == current.changeTime) &&
        exported.docWidth == current.docWidth &&
        exported.docHeight == current.docHeight;
    if (!sameContent) {
        if (outMessage) *outMessage = L"版面有变化，请检查试排";
        return SourceMatchStatus::LayoutChanged;
    }
    if (outMessage) outMessage->clear();
    return SourceMatchStatus::ExactMatch;
}

std::wstring SanitizeBatchAssetStem(size_t sequenceOneBased, const std::wstring& layerName) {
    wchar_t prefix[16]{};
    swprintf_s(prefix, L"%03zu_", sequenceOneBased);
    std::wstring clean;
    clean.reserve(layerName.size());
    for (wchar_t ch : layerName) {
        if (ch < 32 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' ||
            ch == L'/' || ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*') {
            clean.push_back(L'_');
        } else {
            clean.push_back(ch);
        }
    }
    clean = TrimCopy(clean);
    while (!clean.empty() && (clean.back() == L'.' || clean.back() == L' ')) clean.pop_back();
    if (clean.empty()) clean = L"图片";
    if (clean.size() > 48) clean.resize(48);
    return std::wstring(prefix) + clean;
}

std::filesystem::path SuggestUniqueBatchPackageDir(
    const std::filesystem::path& parentDir,
    const std::wstring& psdStem) {
    std::wstring baseName = psdStem;
    if (baseName.empty()) baseName = L"PSD";
    baseName += L"_替换包";
    std::error_code ec;
    std::filesystem::path candidate = parentDir / baseName;
    if (!std::filesystem::exists(candidate, ec)) return candidate;
    for (int i = 2; i < 1000; ++i) {
        candidate = parentDir / (baseName + L"_" + std::to_wstring(i));
        if (!std::filesystem::exists(candidate, ec)) return candidate;
    }
    return parentDir / (baseName + L"_" + std::to_wstring(GetTickCount64()));
}

bool ExportBatchPackageXlsx(const BatchExportRequest& request, std::wstring& outError) {
    outError.clear();
    if (request.workbookPath.empty()) {
        outError = L"导出路径为空。";
        return false;
    }
    ScopedComInit com;
    ComPtr<IOpcFactory> factory;
    HRESULT hr = CoCreateInstance(__uuidof(OpcFactory), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        outError = L"无法初始化 OPC 组件（" + FormatHResult(hr) + L"）。";
        return false;
    }
    ComPtr<IOpcPackage> package;
    hr = factory->CreatePackage(&package);
    if (FAILED(hr)) {
        outError = L"无法创建 XLSX 包（" + FormatHResult(hr) + L"）。";
        return false;
    }

    ComPtr<IOpcPart> wbPart, s1Part, s2Part, s3Part, stylesPart;
    hr = CreateOpcPartWithContent(factory.Get(), package.Get(),
        L"/xl/workbook.xml",
        L"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml",
        BuildWorkbookXml(), &wbPart);
    if (FAILED(hr)) { outError = L"写入 workbook.xml 失败（" + FormatHResult(hr) + L"）。"; return false; }

    hr = CreateOpcPartWithContent(factory.Get(), package.Get(),
        L"/xl/worksheets/sheet1.xml",
        L"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml",
        BuildTextSheetXml(request.textRows), &s1Part);
    if (FAILED(hr)) { outError = L"写入文字表失败（" + FormatHResult(hr) + L"）。"; return false; }

    hr = CreateOpcPartWithContent(factory.Get(), package.Get(),
        L"/xl/worksheets/sheet2.xml",
        L"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml",
        BuildImageSheetXml(request.imageRows), &s2Part);
    if (FAILED(hr)) { outError = L"写入图片表失败（" + FormatHResult(hr) + L"）。"; return false; }

    hr = CreateOpcPartWithContent(factory.Get(), package.Get(),
        L"/xl/worksheets/sheet3.xml",
        L"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml",
        BuildPackageInfoSheetXml(request.source, request.targets), &s3Part);
    if (FAILED(hr)) { outError = L"写入包信息表失败（" + FormatHResult(hr) + L"）。"; return false; }

    hr = CreateOpcPartWithContent(factory.Get(), package.Get(),
        L"/xl/styles.xml",
        L"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml",
        BuildStylesXml(), &stylesPart);
    if (FAILED(hr)) { outError = L"写入样式表失败（" + FormatHResult(hr) + L"）。"; return false; }

    // Package root relationship -> /xl/workbook.xml
    ComPtr<IOpcRelationshipSet> pkgRels;
    hr = package->GetRelationshipSet(&pkgRels);
    if (FAILED(hr)) { outError = L"创建包关系失败。"; return false; }
    ComPtr<IUri> wbTargetUri;
    hr = CreateUri(L"xl/workbook.xml", Uri_CREATE_ALLOW_RELATIVE, 0, &wbTargetUri);
    if (FAILED(hr)) { outError = L"创建工作簿 URI 失败。"; return false; }
    ComPtr<IOpcRelationship> relOut;
    hr = pkgRels->CreateRelationship(
        L"rId1",
        L"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument",
        wbTargetUri.Get(),
        OPC_URI_TARGET_MODE_INTERNAL,
        &relOut);
    if (FAILED(hr)) { outError = L"写入工作簿关系失败。"; return false; }

    // Workbook relationships -> sheets & styles
    ComPtr<IOpcRelationshipSet> wbRels;
    hr = wbPart->GetRelationshipSet(&wbRels);
    if (FAILED(hr)) { outError = L"创建工作簿子关系失败。"; return false; }
    const auto addWbRel = [&](const wchar_t* id, const wchar_t* type, const wchar_t* target) -> HRESULT {
        ComPtr<IUri> u;
        HRESULT r = CreateUri(target, Uri_CREATE_ALLOW_RELATIVE, 0, &u);
        if (FAILED(r)) return r;
        ComPtr<IOpcRelationship> rel;
        return wbRels->CreateRelationship(id, type, u.Get(), OPC_URI_TARGET_MODE_INTERNAL, &rel);
    };
    const wchar_t* wsType = L"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet";
    const wchar_t* stType = L"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles";
    if (FAILED(hr = addWbRel(L"rId1", wsType, L"worksheets/sheet1.xml")) ||
        FAILED(hr = addWbRel(L"rId2", wsType, L"worksheets/sheet2.xml")) ||
        FAILED(hr = addWbRel(L"rId3", wsType, L"worksheets/sheet3.xml")) ||
        FAILED(hr = addWbRel(L"rId4", stType, L"styles.xml"))) {
        outError = L"写入工作表关系失败（" + FormatHResult(hr) + L"）。";
        return false;
    }

    ComPtr<IStream> outStream;
    hr = factory->CreateStreamOnFile(
        request.workbookPath.c_str(),
        OPC_STREAM_IO_WRITE,
        nullptr,
        CREATE_ALWAYS,
        &outStream);
    if (FAILED(hr)) {
        outError = DescribeFileOpenError(request.workbookPath, hr);
        return false;
    }
    hr = factory->WritePackageToStream(package.Get(), OPC_WRITE_FORCE_ZIP32, outStream.Get());
    if (FAILED(hr)) {
        outError = L"写入 XLSX 文件失败（" + FormatHResult(hr) + L"）。";
        return false;
    }
    return true;
}

BatchImportResult ImportBatchPackageXlsx(const std::filesystem::path& workbookPath) {
    BatchImportResult result;
    std::error_code ec;
    if (workbookPath.empty() || !std::filesystem::is_regular_file(workbookPath, ec)) {
        result.error = L"找不到替换清单文件：" + workbookPath.wstring();
        return result;
    }
    const std::wstring ext = ToLowerCopy(workbookPath.extension().wstring());
    if (ext == L".xlsm" || ext == L".xlsb" || ext == L".xls") {
        result.error = L"不支持含宏或旧版工作簿格式（仅支持 .xlsx）。";
        return result;
    }

    ScopedComInit com;
    ComPtr<IOpcFactory> factory;
    HRESULT hr = CoCreateInstance(__uuidof(OpcFactory), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        result.error = L"无法初始化 OPC 组件（" + FormatHResult(hr) + L"）。";
        return result;
    }
    ComPtr<IStream> fileStream;
    hr = factory->CreateStreamOnFile(
        workbookPath.c_str(), OPC_STREAM_IO_READ, nullptr, 0, &fileStream);
    if (FAILED(hr)) {
        result.error = DescribeFileOpenError(workbookPath, hr);
        return result;
    }
    ComPtr<IOpcPackage> package;
    hr = factory->ReadPackageFromStream(fileStream.Get(), OPC_CACHE_ON_ACCESS, &package);
    if (FAILED(hr)) {
        result.error = L"无法解析 XLSX 容器，文件可能已损坏（" + FormatHResult(hr) + L"）。";
        return result;
    }
    if (!CheckPackageSafety(package.Get(), result.error)) {
        return result;
    }

    // Locate workbook part via root relationship.
    ComPtr<IOpcRelationshipSet> pkgRels;
    hr = package->GetRelationshipSet(&pkgRels);
    if (FAILED(hr)) {
        result.error = L"工作簿缺少根关系。";
        return result;
    }
    ComPtr<IOpcRelationshipEnumerator> rootRelEnum;
    ComPtr<IOpcPart> wbPart;
    ComPtr<IOpcPartSet> partSet;
    hr = package->GetPartSet(&partSet);
    if (FAILED(hr)) {
        result.error = L"工作簿缺少部件集合。";
        return result;
    }
    if (SUCCEEDED(pkgRels->GetEnumerator(&rootRelEnum))) {
        BOOL hasNext = FALSE;
        while (SUCCEEDED(rootRelEnum->MoveNext(&hasNext)) && hasNext) {
            ComPtr<IOpcRelationship> rel;
            if (FAILED(rootRelEnum->GetCurrent(&rel)) || !rel) continue;
            LPWSTR relType = nullptr;
            bool isOfficeDoc = false;
            if (SUCCEEDED(rel->GetRelationshipType(&relType)) && relType) {
                const std::wstring lower = ToLowerCopy(relType);
                isOfficeDoc = lower.find(L"officedocument") != std::wstring::npos;
                CoTaskMemFree(relType);
            }
            if (!isOfficeDoc) continue;
            ComPtr<IOpcPartUri> targetPartUri;
            ComPtr<IOpcUri> sourceUri;
            ComPtr<IUri> targetUri;
            if (SUCCEEDED(rel->GetSourceUri(&sourceUri)) &&
                SUCCEEDED(rel->GetTargetUri(&targetUri)) &&
                SUCCEEDED(sourceUri->CombinePartUri(targetUri.Get(), &targetPartUri))) {
                BOOL exists = FALSE;
                if (SUCCEEDED(partSet->PartExists(targetPartUri.Get(), &exists)) && exists) {
                    partSet->GetPart(targetPartUri.Get(), &wbPart);
                    break;
                }
            }
        }
    }
    if (!wbPart) {
        result.error = L"工作簿缺少有效的 workbook.xml 部件。";
        return result;
    }

    std::vector<WorkbookSheetRef> sheetRefs;
    if (!ParseWorkbookSheetRefs(wbPart.Get(), sheetRefs, result.error)) {
        return result;
    }

    ComPtr<IOpcRelationshipSet> wbRels;
    hr = wbPart->GetRelationshipSet(&wbRels);
    if (FAILED(hr)) {
        result.error = L"工作簿缺少关系表。";
        return result;
    }

    const auto resolveWbRelPart = [&](const wchar_t* relId) -> ComPtr<IOpcPart> {
        ComPtr<IOpcRelationship> rel;
        if (FAILED(wbRels->GetRelationship(relId, &rel)) || !rel) return {};
        ComPtr<IOpcUri> srcUri;
        ComPtr<IUri> tgtUri;
        ComPtr<IOpcPartUri> partUri;
        if (FAILED(rel->GetSourceUri(&srcUri)) || FAILED(rel->GetTargetUri(&tgtUri)) ||
            FAILED(srcUri->CombinePartUri(tgtUri.Get(), &partUri))) return {};
        BOOL exists = FALSE;
        ComPtr<IOpcPart> part;
        if (SUCCEEDED(partSet->PartExists(partUri.Get(), &exists)) && exists) {
            partSet->GetPart(partUri.Get(), &part);
        }
        return part;
    };

    // Parse shared strings if present.
    std::vector<std::wstring> sharedStrings;
    ComPtr<IOpcRelationshipEnumerator> wbRelEnum;
    if (SUCCEEDED(wbRels->GetEnumerator(&wbRelEnum))) {
        BOOL hasNext = FALSE;
        while (SUCCEEDED(wbRelEnum->MoveNext(&hasNext)) && hasNext) {
            ComPtr<IOpcRelationship> rel;
            if (FAILED(wbRelEnum->GetCurrent(&rel)) || !rel) continue;
            LPWSTR relType = nullptr;
            bool isShared = false;
            if (SUCCEEDED(rel->GetRelationshipType(&relType)) && relType) {
                isShared = ToLowerCopy(relType).find(L"sharedstrings") != std::wstring::npos;
                CoTaskMemFree(relType);
            }
            if (!isShared) continue;
            LPWSTR id = nullptr;
            if (SUCCEEDED(rel->GetId(&id)) && id) {
                auto part = resolveWbRelPart(id);
                CoTaskMemFree(id);
                if (part && !ParseSharedStrings(part.Get(), sharedStrings, result.error)) {
                    return result;
                }
            }
            break;
        }
    }

    ComPtr<IOpcPart> textPart, imagePart, infoPart;
    for (const auto& s : sheetRefs) {
        const std::wstring name = TrimCopy(s.name);
        if (name == L"文字") textPart = resolveWbRelPart(s.relId.c_str());
        else if (name == L"图片") imagePart = resolveWbRelPart(s.relId.c_str());
        else if (name == L"包信息") infoPart = resolveWbRelPart(s.relId.c_str());
    }
    if (!infoPart) {
        result.error = L"工作簿缺少「包信息」页签，无法校验来源 PSD。";
        return result;
    }
    if (!textPart && !imagePart) {
        result.error = L"工作簿既没有「文字」页签也没有「图片」页签。";
        return result;
    }

    // Parse 包信息.
    std::vector<ParsedRow> infoRows;
    if (!ParseWorksheetRows(infoPart.Get(), sharedStrings, infoRows, result.error)) return result;
    std::unordered_map<std::wstring, std::wstring> infoMap;
    for (const auto& row : infoRows) {
        const auto* kCell = FindCellInRow(row, 0);
        if (!kCell) continue;
        const std::wstring key = TrimCopy(kCell->text);
        if (key == L"target") {
            BatchExportTarget t;
            if (const auto* c1 = FindCellInRow(row, 1)) t.layerKey = c1->text;
            if (const auto* c2 = FindCellInRow(row, 2)) t.kind = c2->text;
            if (const auto* c3 = FindCellInRow(row, 3)) t.fallbackKey = (c3->text == L"fallback");
            if (!t.layerKey.empty()) result.exportedTargets.push_back(std::move(t));
        } else if (!key.empty()) {
            const auto* vCell = FindCellInRow(row, 1);
            infoMap[key] = vCell ? vCell->text : L"";
        }
    }
    result.formatVersion = infoMap.count(L"format_version") ? _wtoi(infoMap[L"format_version"].c_str()) : 0;
    if (result.formatVersion != kPackageFormatVersion) {
        result.error = L"不支持的替换包格式版本：" + std::to_wstring(result.formatVersion);
        return result;
    }
    result.source.valid = infoMap[L"source_valid"] == L"1";
    result.source.hasStableFileId = infoMap[L"has_stable_file_id"] == L"1";
    result.source.hasChangeTime = infoMap[L"has_change_time"] == L"1";
    result.source.volumeSerial = static_cast<uint32_t>(ParseUint64(infoMap[L"volume_serial"]));
    result.source.fileId = ParseUint64(infoMap[L"file_id"]);
    result.source.bytes = ParseUint64(infoMap[L"file_bytes"]);
    result.source.lastWriteLow = static_cast<uint32_t>(ParseUint64(infoMap[L"last_write_low"]));
    result.source.lastWriteHigh = static_cast<uint32_t>(ParseUint64(infoMap[L"last_write_high"]));
    result.source.changeTime = ParseInt64(infoMap[L"change_time"]);
    result.source.pathHint = infoMap[L"source_path_hint"];
    result.source.docWidth = static_cast<uint32_t>(ParseUint64(infoMap[L"doc_width"]));
    result.source.docHeight = static_cast<uint32_t>(ParseUint64(infoMap[L"doc_height"]));
    result.source.exportSessionToken = infoMap[L"export_session_token"];

    // Parse 文字 sheet.
    if (textPart) {
        std::vector<ParsedRow> rows;
        if (!ParseWorksheetRows(textPart.Get(), sharedStrings, rows, result.error)) return result;
        if (!rows.empty()) {
            std::unordered_map<std::wstring, int> headers;
            for (const auto& c : rows[0].cells) {
                const std::wstring h = TrimCopy(c.text);
                if (!h.empty()) headers[h] = c.col;
            }
            const int colKey = FindHeaderColumn(headers, L"图层键");
            const int colName = FindHeaderColumn(headers, L"图层名");
            const int colCurr = FindHeaderColumn(headers, L"当前文字");
            const int colNew = FindHeaderColumn(headers, L"新文字");
            const int colAct = FindHeaderColumn(headers, L"操作");
            if (colKey < 0 || colNew < 0 || colAct < 0) {
                result.error = L"「文字」页签缺少必要列名（图层键 / 新文字 / 操作）。";
                return result;
            }
            std::unordered_map<std::wstring, int> seenKeys;
            for (size_t ri = 1; ri < rows.size(); ++ri) {
                const auto& r = rows[ri];
                const auto* kCell = FindCellInRow(r, colKey);
                const auto* nCell = colName >= 0 ? FindCellInRow(r, colName) : nullptr;
                const auto* cCell = colCurr >= 0 ? FindCellInRow(r, colCurr) : nullptr;
                const auto* vCell = FindCellInRow(r, colNew);
                const auto* aCell = FindCellInRow(r, colAct);
                const bool anyContent =
                    (kCell && (kCell->hasValue || kCell->isFormula)) ||
                    (vCell && (vCell->hasValue || vCell->isFormula)) ||
                    (aCell && (aCell->hasValue || aCell->isFormula));
                if (!anyContent) continue;

                BatchImportTextRow out;
                out.excelRow = r.excelRow;
                out.layerKey = kCell ? TrimCopy(kCell->text) : L"";
                out.layerName = nCell ? nCell->text : L"";
                if (out.layerKey.empty()) {
                    out.hasError = true;
                    out.error = L"第 " + std::to_wstring(r.excelRow) + L" 行缺少图层键。";
                    result.textRows.push_back(std::move(out));
                    continue;
                }
                if (const auto dupIt = seenKeys.find(out.layerKey); dupIt != seenKeys.end()) {
                    out.hasError = true;
                    out.error = L"图层键与第 " + std::to_wstring(dupIt->second) + L" 行重复。";
                } else {
                    seenKeys[out.layerKey] = r.excelRow;
                }
                std::wstring cellErr;
                if (vCell && !ValidateUserTextCell(*vCell, r.excelRow, cellErr)) {
                    out.hasError = true;
                    out.error = out.error.empty() ? cellErr : (out.error + L"；" + cellErr);
                }
                if (aCell && !ValidateUserTextCell(*aCell, r.excelRow, cellErr)) {
                    out.hasError = true;
                    out.error = out.error.empty() ? cellErr : (out.error + L"；" + cellErr);
                }
                const std::wstring currentText = cCell ? NormalizeTextNewlines(cCell->text) : std::wstring{};
                if (vCell) out.newText = NormalizeTextNewlines(vCell->text);
                if (aCell) out.actionText = aCell->text;
                if (!out.hasError) {
                    std::wstring actErr;
                    out.action = ParseTextAction(out.actionText, colCurr >= 0, currentText, out.newText, actErr);
                    if (out.action == TextRowAction::Invalid) {
                        out.hasError = true;
                        out.error = actErr;
                    }
                }
                result.textRows.push_back(std::move(out));
            }
        }
    }

    // Parse 图片 sheet.
    if (imagePart) {
        std::vector<ParsedRow> rows;
        if (!ParseWorksheetRows(imagePart.Get(), sharedStrings, rows, result.error)) return result;
        if (!rows.empty()) {
            std::unordered_map<std::wstring, int> headers;
            for (const auto& c : rows[0].cells) {
                const std::wstring h = TrimCopy(c.text);
                if (!h.empty()) headers[h] = c.col;
            }
            const int colKey = FindHeaderColumn(headers, L"图层键");
            const int colName = FindHeaderColumn(headers, L"图层名");
            const int colStem = FindHeaderColumn(headers, L"匹配文件名");
            const int colFile = FindHeaderColumn(headers, L"图片文件");
            const int colFit = FindHeaderColumn(headers, L"适配");
            if (colKey < 0 || colFile < 0 || colFit < 0) {
                result.error = L"「图片」页签缺少必要列名（图层键 / 图片文件 / 适配）。";
                return result;
            }
            std::unordered_map<std::wstring, int> seenKeys;
            for (size_t ri = 1; ri < rows.size(); ++ri) {
                const auto& r = rows[ri];
                const auto* kCell = FindCellInRow(r, colKey);
                const auto* nCell = colName >= 0 ? FindCellInRow(r, colName) : nullptr;
                const auto* sCell = colStem >= 0 ? FindCellInRow(r, colStem) : nullptr;
                const auto* fCell = FindCellInRow(r, colFile);
                const auto* fitCell = FindCellInRow(r, colFit);
                const bool anyContent =
                    (kCell && (kCell->hasValue || kCell->isFormula)) ||
                    (fCell && (fCell->hasValue || fCell->isFormula)) ||
                    (fitCell && (fitCell->hasValue || fitCell->isFormula));
                if (!anyContent) continue;

                BatchImportImageRow out;
                out.excelRow = r.excelRow;
                out.layerKey = kCell ? TrimCopy(kCell->text) : L"";
                out.layerName = nCell ? nCell->text : L"";
                out.matchStem = sCell ? TrimCopy(sCell->text) : L"";
                if (out.layerKey.empty()) {
                    out.hasError = true;
                    out.error = L"第 " + std::to_wstring(r.excelRow) + L" 行缺少图层键。";
                    result.imageRows.push_back(std::move(out));
                    continue;
                }
                if (const auto dupIt = seenKeys.find(out.layerKey); dupIt != seenKeys.end()) {
                    out.hasError = true;
                    out.error = L"图层键与第 " + std::to_wstring(dupIt->second) + L" 行重复。";
                } else {
                    seenKeys[out.layerKey] = r.excelRow;
                }
                std::wstring cellErr;
                if (fCell && !ValidateUserTextCell(*fCell, r.excelRow, cellErr)) {
                    out.hasError = true;
                    out.error = out.error.empty() ? cellErr : (out.error + L"；" + cellErr);
                }
                if (fitCell && !ValidateUserTextCell(*fitCell, r.excelRow, cellErr)) {
                    out.hasError = true;
                    out.error = out.error.empty() ? cellErr : (out.error + L"；" + cellErr);
                }
                if (fCell) out.imageFile = TrimCopy(fCell->text);
                if (fitCell) out.fitText = fitCell->text;
                if (!out.hasError) {
                    std::wstring fitErr;
                    out.fit = ParseImageFit(out.fitText, fitErr);
                    if (out.fit == ImageRowFit::Invalid) {
                        out.hasError = true;
                        out.error = fitErr;
                    }
                }
                result.imageRows.push_back(std::move(out));
            }
        }
    }

    result.ok = true;
    return result;
}

bool ResolveSafePackageAssetPath(
    const std::filesystem::path& imagesDir,
    const std::wstring& relativePath,
    std::filesystem::path& outResolved,
    std::wstring& outError) {
    outResolved.clear();
    outError.clear();
    const std::wstring trimmed = TrimCopy(relativePath);
    if (trimmed.empty()) {
        outError = L"图片文件路径为空。";
        return false;
    }
    if (trimmed.find(L':') != std::wstring::npos ||
        trimmed.front() == L'\\' || trimmed.front() == L'/') {
        outError = L"禁止使用绝对路径或盘符路径，请填写相对于「图片/」的路径。";
        return false;
    }
    std::filesystem::path rel(trimmed);
    if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) {
        outError = L"禁止使用绝对路径或外部路径。";
        return false;
    }
    for (const auto& part : rel) {
        if (part == L"..") {
            outError = L"禁止使用上级目录逃逸路径（..）。";
            return false;
        }
    }
    const std::filesystem::path candidate = imagesDir / rel;
    if (!CheckPathIsWithinDir(imagesDir, candidate)) {
        outError = L"图片路径超出替换包的「图片/」目录范围。";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(candidate, ec)) {
        outError = L"找不到图片文件：" + trimmed;
        return false;
    }
    outResolved = std::filesystem::weakly_canonical(candidate, ec);
    if (ec) outResolved = candidate;
    return true;
}

bool AutoMatchImageInDir(
    const std::filesystem::path& imagesDir,
    const std::wstring& matchStem,
    const std::vector<std::wstring>& supportedExts,
    std::filesystem::path& outResolved,
    std::wstring& outError) {
    outResolved.clear();
    outError.clear();
    const std::wstring targetStem = ToLowerCopy(TrimCopy(matchStem));
    if (targetStem.empty()) return true;
    std::error_code ec;
    if (!std::filesystem::is_directory(imagesDir, ec)) return true;
    std::vector<std::filesystem::path> matches;
    for (const auto& entry : std::filesystem::directory_iterator(imagesDir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const std::filesystem::path p = entry.path();
        if (ToLowerCopy(p.stem().wstring()) != targetStem) continue;
        const std::wstring ext = ToLowerCopy(p.extension().wstring());
        const bool supported = std::find(supportedExts.begin(), supportedExts.end(), ext) != supportedExts.end();
        if (supported) matches.push_back(p);
    }
    if (matches.size() > 1) {
        std::wstring names;
        for (size_t i = 0; i < matches.size(); ++i) {
            if (i > 0) names += L" / ";
            names += matches[i].filename().wstring();
        }
        outError = L"匹配到多张图片：" + names;
        return false;
    }
    if (matches.size() == 1) {
        outResolved = matches.front();
    }
    return true;
}

double EstimateImageCropFraction(
    double sourceWidth,
    double sourceHeight,
    double targetWidth,
    double targetHeight,
    double placedWidth,
    double placedHeight,
    double offsetX,
    double offsetY,
    double rotationDegrees) noexcept {
    if (!(sourceWidth > 0.0 && sourceHeight > 0.0 &&
          targetWidth > 0.0 && targetHeight > 0.0 &&
          placedWidth > 0.0 && placedHeight > 0.0)) {
        return 0.0;
    }
    const double placedArea = placedWidth * placedHeight;
    if (std::fabs(std::fmod(rotationDegrees, 360.0)) < 1e-3) {
        // Axis-aligned exact overlap area.
        const double pl = (targetWidth - placedWidth) * 0.5 + offsetX;
        const double pt = (targetHeight - placedHeight) * 0.5 + offsetY;
        const double pr = pl + placedWidth;
        const double pb = pt + placedHeight;
        const double ix = std::max(0.0, std::min(targetWidth, pr) - std::max(0.0, pl));
        const double iy = std::max(0.0, std::min(targetHeight, pb) - std::max(0.0, pt));
        const double visibleArea = ix * iy;
        return std::clamp(1.0 - visibleArea / placedArea, 0.0, 1.0);
    }
    // Rotated content: deterministic 16x16 stratified grid sampling in placed-image space.
    constexpr double kPi = 3.14159265358979323846;
    const double rad = rotationDegrees * kPi / 180.0;
    const double cosA = std::cos(rad);
    const double sinA = std::sin(rad);
    const double cx = targetWidth * 0.5 + offsetX;
    const double cy = targetHeight * 0.5 + offsetY;
    constexpr int kSamples = 16;
    int inside = 0;
    for (int sy = 0; sy < kSamples; ++sy) {
        const double ly = ((sy + 0.5) / kSamples - 0.5) * placedHeight;
        for (int sx = 0; sx < kSamples; ++sx) {
            const double lx = ((sx + 0.5) / kSamples - 0.5) * placedWidth;
            const double dx = cx + lx * cosA - ly * sinA;
            const double dy = cy + lx * sinA + ly * cosA;
            if (dx >= 0.0 && dx <= targetWidth && dy >= 0.0 && dy <= targetHeight) {
                ++inside;
            }
        }
    }
    const double visibleFraction = static_cast<double>(inside) / static_cast<double>(kSamples * kSamples);
    return std::clamp(1.0 - visibleFraction, 0.0, 1.0);
}

std::optional<double> ComputeAutoFitFontSize(
    double startFontSize,
    double minFontSize,
    double step,
    const std::function<bool(double)>& fitsPredicate) {
    if (!fitsPredicate) return std::nullopt;
    const double safeStep = step > 0.0 ? step : 1.0;
    const double lo = std::max(6.0, std::min(minFontSize, startFontSize));
    const double hi = std::max(lo, startFontSize);
    if (fitsPredicate(hi)) return hi;

    // Step-quantized descending binary search for largest fitting size in [lo, hi].
    const int stepsCount = static_cast<int>(std::floor((hi - lo) / safeStep));
    if (stepsCount <= 0) {
        return fitsPredicate(lo) ? std::optional<double>(lo) : std::nullopt;
    }
    int bestIdx = -1;
    int left = 0;
    int right = stepsCount;
    while (left <= right) {
        const int mid = left + (right - left) / 2;
        const double size = std::max(lo, hi - static_cast<double>(stepsCount - mid) * safeStep);
        if (fitsPredicate(size)) {
            bestIdx = mid;
            left = mid + 1;
        } else {
            right = mid - 1;
        }
    }
    if (bestIdx < 0) return std::nullopt;
    return std::max(lo, hi - static_cast<double>(stepsCount - bestIdx) * safeStep);
}

std::wstring FormatBatchDim(double w, double h) {
    const long long iw = std::max(0LL, static_cast<long long>(std::llround(w)));
    const long long ih = std::max(0LL, static_cast<long long>(std::llround(h)));
    return std::to_wstring(iw) + L"×" + std::to_wstring(ih);
}

std::wstring FormatBatchFontSize(double pt) {
    wchar_t buf[32]{};
    const double rounded = std::round(pt);
    if (std::fabs(pt - rounded) < 0.05) {
        swprintf_s(buf, L"%.0f", rounded);
    } else {
        swprintf_s(buf, L"%.1f", pt);
    }
    return buf;
}

std::wstring TextRowActionLabel(TextRowAction action) {
    switch (action) {
        case TextRowAction::Keep: return L"保留";
        case TextRowAction::Replace: return L"替换";
        case TextRowAction::Clear: return L"清空";
        case TextRowAction::Invalid: return L"无效";
    }
    return L"保留";
}

std::wstring ImageRowFitLabel(ImageRowFit fit) {
    switch (fit) {
        case ImageRowFit::Inherit: return L"沿用";
        case ImageRowFit::Cover: return L"填满";
        case ImageRowFit::Contain: return L"完整显示";
        case ImageRowFit::Invalid: return L"无效";
    }
    return L"沿用";
}

}  // namespace qiewer::psdbatch
