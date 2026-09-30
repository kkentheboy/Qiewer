#include <qiewer_preview/preview_probe.h>

#include <ImfInputFile.h>
#include <ImfChannelList.h>
#include <ImfEnvmapAttribute.h>
#include <ImfNamespace.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace qiewer::preview {
namespace {
namespace fs = std::filesystem;

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return value;
}

std::wstring Ext(const std::wstring& path) {
    return Lower(fs::path(path).extension().wstring());
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
#ifdef _WIN32
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(0, n)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    return std::string(w.begin(), w.end());
#endif
}

bool HostRasterExt(const std::wstring& e) {
    static const std::array kExts = {
        L".bmp",L".dib",L".rle",L".jpg",L".jpeg",L".jpe",L".jfif",L".png",L".gif",
        L".tif",L".tiff",L".webp",L".heic",L".heif",L".avif",L".jxr",L".wdp",L".hdp",
        L".ico",L".psd",L".psb",L".3fr",L".ari",L".arw",L".bay",L".cr2",L".cr3",L".crw",
        L".dcr",L".dng",L".erf",L".fff",L".gpr",L".iiq",L".k25",L".kdc",L".mef",L".mos",
        L".mrw",L".nef",L".nrw",L".orf",L".pef",L".raf",L".raw",L".rw2",L".rwl",L".sr2",
        L".srf",L".srw",L".x3f"
    };
    return std::find_if(kExts.begin(), kExts.end(), [&](const wchar_t* x){ return e == x; }) != kExts.end();
}

bool Preview2DExt(const std::wstring& e) {
    return e == L".exr" || e == L".hdr" || e == L".pic" || e == L".tga" || e == L".dds";
}

bool ModelExt(const std::wstring& e) {
    return e == L".fbx" || e == L".obj" || e == L".stl" || e == L".glb" || e == L".gltf";
}

bool PbrImageExt(const std::wstring& e) {
    return e == L".png" || e == L".jpg" || e == L".jpeg" || e == L".bmp" || e == L".tif" ||
           e == L".tiff" || e == L".webp" || e == L".tga" || e == L".dds";
}

enum class MapKind : std::uint8_t {
    Unknown, BaseColor, Normal, Roughness, Metallic, AO, Height, Opacity, ORM, MetallicRoughness
};

std::wstring Compact(std::wstring text) {
    text = Lower(std::move(text));
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t c : text) if (std::iswalnum(c)) out.push_back(c);
    return out;
}

std::wstring StripDecorators(std::wstring stem) {
    stem = Lower(std::move(stem));
    static const std::array<const wchar_t*, 18> tokens = {
        L"_1k",L"_2k",L"_4k",L"_8k",L"_16k",L"-1k",L"-2k",L"-4k",L"-8k",L"-16k",
        L"_8bit",L"_16bit",L"-8bit",L"-16bit",L"_2k_png",L"_4k_png",L"_2k_jpg",L"_4k_jpg"
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (const wchar_t* token : tokens) {
            const std::size_t n = std::wcslen(token);
            if (stem.size() >= n && stem.compare(stem.size() - n, n, token) == 0) {
                stem.resize(stem.size() - n);
                changed = true;
                break;
            }
        }
    }
    return stem;
}

bool MatchSuffix(const std::wstring& compact, std::initializer_list<const wchar_t*> suffixes,
                 std::wstring& prefix) {
    for (const wchar_t* suffix : suffixes) {
        const std::wstring s(suffix);
        if (compact.size() >= s.size() && compact.compare(compact.size() - s.size(), s.size(), s) == 0) {
            prefix = compact.substr(0, compact.size() - s.size());
            return true;
        }
    }
    return false;
}

MapKind ClassifyMap(const std::wstring& stem, std::wstring& prefix) {
    const std::wstring c = Compact(StripDecorators(stem));
    if (MatchSuffix(c,{L"occlusionroughnessmetallic",L"ambientroughnessmetallic",L"orm",L"arm"},prefix)) return MapKind::ORM;
    if (MatchSuffix(c,{L"metallicroughness",L"metalrough",L"mr"},prefix)) return MapKind::MetallicRoughness;
    if (MatchSuffix(c,{L"basecolor",L"basecolour",L"albedo",L"diffuse",L"diff",L"color",L"colour",L"col"},prefix)) return MapKind::BaseColor;
    if (MatchSuffix(c,{L"normalgl",L"normaldx",L"norgl",L"nordx",L"normal",L"norm",L"nrm",L"nor"},prefix)) return MapKind::Normal;
    if (MatchSuffix(c,{L"roughness",L"rough"},prefix)) return MapKind::Roughness;
    if (MatchSuffix(c,{L"metallic",L"metalness",L"metal"},prefix)) return MapKind::Metallic;
    if (MatchSuffix(c,{L"ambientocclusion",L"occlusion",L"ao"},prefix)) return MapKind::AO;
    if (MatchSuffix(c,{L"displacement",L"displace",L"height",L"disp"},prefix)) return MapKind::Height;
    if (MatchSuffix(c,{L"opacity",L"alpha",L"transparency"},prefix)) return MapKind::Opacity;
    prefix = c;
    return MapKind::Unknown;
}

constexpr std::uint32_t MapKindBit(MapKind kind) noexcept {
    const auto value = static_cast<unsigned>(kind);
    return value == 0u ? 0u : (1u << (value - 1u));
}

unsigned CountMapKinds(std::uint32_t mask) noexcept {
    unsigned count = 0u;
    while (mask) { count += mask & 1u; mask >>= 1u; }
    return count;
}

struct PbrDirectoryIndex {
    std::unordered_map<std::wstring, std::uint32_t> kindMaskByPrefix;
    fs::file_time_type directoryWriteTime{};
    bool hasDirectoryWriteTime = false;
    std::uint64_t useSerial = 0u;
};

std::mutex gPbrIndexMutex;
std::unordered_map<std::wstring, PbrDirectoryIndex> gPbrDirectoryIndexes;
std::uint64_t gPbrIndexSerial = 0u;
constexpr std::size_t kMaximumPbrDirectoryIndexes = 24u;

std::wstring DirectoryKey(const fs::path& directory) {
    std::error_code ec;
    const fs::path absolute = fs::absolute(directory, ec);
    return Lower((ec ? directory : absolute).lexically_normal().wstring());
}

void AddPbrPath(PbrDirectoryIndex& index, const fs::path& path) {
    if (!PbrImageExt(Lower(path.extension().wstring()))) return;
    std::wstring prefix;
    const MapKind kind = ClassifyMap(path.stem().wstring(), prefix);
    if (kind == MapKind::Unknown || prefix.empty()) return;
    index.kindMaskByPrefix[prefix] |= MapKindBit(kind);
}

PbrDirectoryIndex BuildPbrDirectoryIndex(const fs::path& directory) {
    PbrDirectoryIndex index;
    std::error_code stampError;
    index.directoryWriteTime = fs::last_write_time(directory, stampError);
    index.hasDirectoryWriteTime = !stampError;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(directory, ec)) {
        if (ec) break;
        std::error_code fileError;
        if (!entry.is_regular_file(fileError) || fileError) continue;
        AddPbrPath(index, entry.path());
    }
    return index;
}

void TrimPbrDirectoryIndexesLocked() {
    while (gPbrDirectoryIndexes.size() > kMaximumPbrDirectoryIndexes) {
        auto oldest = gPbrDirectoryIndexes.end();
        for (auto it = gPbrDirectoryIndexes.begin(); it != gPbrDirectoryIndexes.end(); ++it) {
            if (oldest == gPbrDirectoryIndexes.end() || it->second.useSerial < oldest->second.useSerial) oldest = it;
        }
        if (oldest == gPbrDirectoryIndexes.end()) break;
        gPbrDirectoryIndexes.erase(oldest);
    }
}

std::uint32_t LookupPbrKindMask(const fs::path& directory, const std::wstring& prefix) {
    const std::wstring key = DirectoryKey(directory);
    if (key.empty() || prefix.empty()) return 0u;
    std::error_code stampError;
    const fs::file_time_type currentStamp = fs::last_write_time(directory, stampError);

    {
        std::lock_guard<std::mutex> lock(gPbrIndexMutex);
        auto found = gPbrDirectoryIndexes.find(key);
        const bool cacheFresh = found != gPbrDirectoryIndexes.end() &&
            (stampError || !found->second.hasDirectoryWriteTime || found->second.directoryWriteTime == currentStamp);
        if (cacheFresh) {
            found->second.useSerial = ++gPbrIndexSerial;
            const auto mask = found->second.kindMaskByPrefix.find(prefix);
            return mask == found->second.kindMaskByPrefix.end() ? 0u : mask->second;
        }
    }

    // Directory traversal can touch slow/removable storage. Never hold the global
    // PBR index mutex while enumerating the filesystem; otherwise one stale probe
    // serializes every other PreviewCore probe and folder-prime operation.
    PbrDirectoryIndex rebuilt = BuildPbrDirectoryIndex(directory);

    std::lock_guard<std::mutex> lock(gPbrIndexMutex);
    rebuilt.useSerial = ++gPbrIndexSerial;
    auto found = gPbrDirectoryIndexes.insert_or_assign(key, std::move(rebuilt)).first;
    TrimPbrDirectoryIndexesLocked();
    found = gPbrDirectoryIndexes.find(key);
    if (found == gPbrDirectoryIndexes.end()) return 0u;
    const auto mask = found->second.kindMaskByPrefix.find(prefix);
    return mask == found->second.kindMaskByPrefix.end() ? 0u : mask->second;
}

bool ProbePbrNames(const std::wstring& selectedPath, std::wstring& setName) {
    setName.clear();
    const fs::path selected(selectedPath);
    if (!PbrImageExt(Lower(selected.extension().wstring()))) return false;
    std::wstring selectedPrefix;
    const MapKind selectedKind = ClassifyMap(selected.stem().wstring(), selectedPrefix);
    const std::wstring plainStem = Compact(StripDecorators(selected.stem().wstring()));
    const std::wstring targetPrefix = selectedKind == MapKind::Unknown ? plainStem : selectedPrefix;
    std::uint32_t kinds = LookupPbrKindMask(selected.parent_path(), targetPrefix);
    if (selectedKind == MapKind::Unknown && kinds != 0u) kinds |= MapKindBit(MapKind::BaseColor);
    // Avoid enabling the button for a lone file with a PBR-ish suffix. A material set
    // must contain at least two semantic maps, or a packed ORM/MR plus a base/normal map.
    if (CountMapKinds(kinds) < 2u) return false;
    setName = targetPrefix;
    return true;
}

bool ProbeExr(const std::wstring& path, PreviewProbeResult& out) {
    try {
        const std::string utf8 = WideToUtf8(path);
        OPENEXR_IMF_NAMESPACE::InputFile file(utf8.c_str());
        const auto dw = file.header().dataWindow();
        const long long w = static_cast<long long>(dw.max.x) - dw.min.x + 1ll;
        const long long h = static_cast<long long>(dw.max.y) - dw.min.y + 1ll;
        if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
        out.width = static_cast<int>(w);
        out.height = static_cast<int>(h);
        const auto* env = file.header().findTypedAttribute<OPENEXR_IMF_NAMESPACE::EnvmapAttribute>("envmap");
        if (env && env->value() == OPENEXR_IMF_NAMESPACE::ENVMAP_LATLONG) {
            out.explicitEnvironment = true;
            out.capabilities |= PreviewCapability::Hdr360;
        }
        const double ratio = static_cast<double>(w) / static_cast<double>(h);
        const auto& channels = file.header().channels();
        for (auto it = channels.begin(); it != channels.end(); ++it) {
            const std::string name = it.name();
            if (name.find('.') != std::string::npos) { out.multiLayerChannels = true; break; }
        }
        const auto* r = channels.findChannel("R");
        const auto* g = channels.findChannel("G");
        const auto* b = channels.findChannel("B");
        const auto hdrChannel = [](const OPENEXR_IMF_NAMESPACE::Channel* channel) {
            return channel && (channel->type == OPENEXR_IMF_NAMESPACE::HALF ||
                               channel->type == OPENEXR_IMF_NAMESPACE::FLOAT);
        };
        if (!out.explicitEnvironment && std::abs(ratio - 2.0) < 0.08 &&
            !out.multiLayerChannels && hdrChannel(r) && hdrChannel(g) && hdrChannel(b)) {
            // Candidate policy: standard single-layer 2:1 RGB HALF/FLOAT EXR is a
            // likely lat-long environment even when the optional envmap attribute
            // is absent. This hint controls presentation quality, not whether the
            // user is allowed to open the explicit Advanced HDR inspector.
            out.suggestedEnvironment = true;
        }
        // Every valid EXR is allowed to enter the explicit Advanced HDR inspector.
        // Non-panorama images stay ordinary 2D during normal browsing; only an
        // explicit Advanced action opts them into 360 inspection.
        out.capabilities |= PreviewCapability::Hdr360;
        return true;
    } catch (...) {
        return false;
    }
}

bool ProbeRadiance(const std::wstring& path, PreviewProbeResult& out) {
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) return false;
    std::string line;
    if (!std::getline(f,line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("#?RADIANCE",0) != 0 && line.rfind("#?RGBE",0) != 0) return false;
    while (std::getline(f,line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
    }
    do {
        if (!std::getline(f,line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
    } while (line.empty());
    std::istringstream iss(line);
    std::string a,b; int n1=0,n2=0;
    if (!(iss>>a>>n1>>b>>n2) || a.size()!=2 || b.size()!=2 || std::toupper(a[1])!='Y' || std::toupper(b[1])!='X') return false;
    if (n1<=0 || n2<=0 || n1>16384 || n2>16384) return false;
    out.width=n2; out.height=n1;
    if (std::abs(static_cast<double>(n2)/n1 - 2.0) < 0.08) {
        out.suggestedEnvironment = true;
    }
    // A valid Radiance HDR/PIC must expose the explicit Advanced HDR inspector
    // even when its aspect ratio is not the usual 2:1 lat-long shape.
    out.capabilities |= PreviewCapability::Hdr360;
    return true;
}

void ProbeSimpleTextureHeader(const std::wstring& path, PreviewProbeResult& out) {
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) return;
    const std::wstring e = Ext(path);
    if (e == L".tga") {
        unsigned char h[18]{};
        if (f.read(reinterpret_cast<char*>(h),18)) {
            out.width = static_cast<int>(h[12] | (h[13]<<8));
            out.height = static_cast<int>(h[14] | (h[15]<<8));
        }
    } else if (e == L".dds") {
        unsigned char h[20]{};
        if (f.read(reinterpret_cast<char*>(h),20) && h[0]=='D'&&h[1]=='D'&&h[2]=='S'&&h[3]==' ') {
            auto le32=[](const unsigned char* p)->std::uint32_t { return std::uint32_t(p[0]) | (std::uint32_t(p[1])<<8) | (std::uint32_t(p[2])<<16) | (std::uint32_t(p[3])<<24); };
            out.height = static_cast<int>(le32(h+12));
            out.width = static_cast<int>(le32(h+16));
        }
    }
}

} // namespace

bool IsModelExtension(const std::wstring& path) { return ModelExt(Ext(path)); }
bool IsPreviewOwned2DExtension(const std::wstring& path) { return Preview2DExt(Ext(path)); }
bool IsPbrCandidateExtension(const std::wstring& path) { return PbrImageExt(Ext(path)); }

ExtensionProbeResult ProbeExtensionOnly(const std::wstring& path) {
    ExtensionProbeResult r{};
    const std::wstring e = Ext(path);
    if (ModelExt(e)) {
        r.sourceKind = PreviewSourceKind::ModelAsset;
        r.browsePolicy = BrowseLoadPolicy::PlaceholderOnly;
        r.potentialCapabilities = PreviewCapability::Model3D;
        r.browseable = true;
        r.heavyOnBrowse = true;
        r.formatLabel = e.size()>1 ? e.substr(1) : L"3D";
        std::transform(r.formatLabel.begin(),r.formatLabel.end(),r.formatLabel.begin(),::towupper);
        return r;
    }
    if (e==L".exr" || e==L".hdr" || e==L".pic") {
        r.sourceKind = PreviewSourceKind::PreviewHdr2D;
        r.browsePolicy = BrowseLoadPolicy::DeferredPreview2D;
        r.potentialCapabilities = PreviewCapability::Hdr360;
        r.browseable = true;
        r.heavyOnBrowse = true;
        r.formatLabel = e==L".exr"?L"EXR":L"HDR";
        return r;
    }
    if (e==L".tga" || e==L".dds") {
        r.sourceKind = PreviewSourceKind::PreviewTexture2D;
        r.browsePolicy = BrowseLoadPolicy::DeferredPreview2D;
        r.browseable = true;
        r.heavyOnBrowse = true;
        r.formatLabel = e==L".tga"?L"TGA":L"DDS";
        return r;
    }
    if (HostRasterExt(e) || e==L".ai") {
        r.sourceKind = PreviewSourceKind::HostRaster;
        r.browsePolicy = BrowseLoadPolicy::HostRaster;
        r.browseable = true;
        r.hostRaster = true;
        r.formatLabel = e.size()>1 ? e.substr(1) : L"IMG";
        if (PbrImageExt(e)) r.potentialCapabilities |= PreviewCapability::PbrMaterial;
        return r;
    }
    r.browsePolicy = BrowseLoadPolicy::Unsupported;
    return r;
}

void PrimePbrDirectoryIndex(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return;
    std::unordered_map<std::wstring, PbrDirectoryIndex> built;
    std::unordered_map<std::wstring, fs::path> directories;
    for (const std::wstring& value : paths) {
        const fs::path path(value);
        if (!PbrImageExt(Lower(path.extension().wstring()))) continue;
        const fs::path directory = path.parent_path();
        const std::wstring key = DirectoryKey(directory);
        if (key.empty()) continue;
        directories.emplace(key, directory);
        AddPbrPath(built[key], path);
    }
    if (built.empty()) return;
    std::lock_guard<std::mutex> lock(gPbrIndexMutex);
    for (auto& item : built) {
        const auto dir = directories.find(item.first);
        if (dir != directories.end()) {
            std::error_code ec;
            item.second.directoryWriteTime = fs::last_write_time(dir->second, ec);
            item.second.hasDirectoryWriteTime = !ec;
        }
        item.second.useSerial = ++gPbrIndexSerial;
        gPbrDirectoryIndexes.insert_or_assign(item.first, std::move(item.second));
    }
    TrimPbrDirectoryIndexesLocked();
}

PreviewProbeResult ProbeFileLightweight(const std::wstring& path) {
    PreviewProbeResult out{};
    out.path = path;
    const ExtensionProbeResult ext = ProbeExtensionOnly(path);
    out.sourceKind = ext.sourceKind;
    out.browsePolicy = ext.browsePolicy;
    out.formatLabel = ext.formatLabel;
    if (!ext.browseable) return out;
    std::error_code ec;
    if (!fs::is_regular_file(fs::path(path), ec)) return out;
    out.valid = true;
    if (ext.sourceKind == PreviewSourceKind::ModelAsset) out.capabilities |= PreviewCapability::Model3D;
    if (Ext(path)==L".exr") {
        if (!ProbeExr(path,out)) out.valid=false;
    } else if (Ext(path)==L".hdr" || Ext(path)==L".pic") {
        if (!ProbeRadiance(path,out)) out.valid=false;
    } else if (ext.sourceKind == PreviewSourceKind::PreviewTexture2D) {
        ProbeSimpleTextureHeader(path,out);
    }
    if (PbrImageExt(Ext(path))) {
        std::wstring set;
        if (ProbePbrNames(path,set)) {
            out.capabilities |= PreviewCapability::PbrMaterial;
            out.pbrSetName = std::move(set);
        }
    }
    return out;
}

PreviewButtonState BuildPreviewButtonState(const PreviewProbeResult& probe, AdvancedPreviewMode activeMode) {
    PreviewButtonState s{};
    if (activeMode != AdvancedPreviewMode::None) {
        s.enabled = true;
        s.preferredMode = activeMode;
        s.tooltip = activeMode == AdvancedPreviewMode::Model3D
            ? L"3D 模型浏览"
            : L"退出高级预览";
        return s;
    }
    if (HasCapability(probe.capabilities, PreviewCapability::Model3D)) {
        s.enabled=true; s.preferredMode=AdvancedPreviewMode::Model3D; s.tooltip=L"3D 模型预览"; return s;
    }
    if (HasCapability(probe.capabilities, PreviewCapability::Hdr360)) {
        s.enabled=true; s.preferredMode=AdvancedPreviewMode::Hdr360; s.tooltip=L"360° HDR 预览"; return s;
    }
    if (HasCapability(probe.capabilities, PreviewCapability::PbrMaterial)) {
        s.enabled=true; s.preferredMode=AdvancedPreviewMode::PbrMaterial; s.tooltip=L"PBR 材质预览"; return s;
    }
    s.tooltip=L"当前文件没有可用的 3D / 360 / PBR 预览";
    return s;
}

PreviewToolbarProfile ToolbarProfileForMode(AdvancedPreviewMode mode) noexcept {
    switch (mode) {
        case AdvancedPreviewMode::Model3D: return PreviewToolbarProfile::Model;
        case AdvancedPreviewMode::Hdr360: return PreviewToolbarProfile::Hdr360;
        case AdvancedPreviewMode::PbrMaterial: return PreviewToolbarProfile::Pbr;
        default: return PreviewToolbarProfile::None;
    }
}

const std::vector<PreviewToolbarAction>& ToolbarActions(PreviewToolbarProfile profile) {
    static const std::vector<PreviewToolbarAction> none{};
    static const std::vector<PreviewToolbarAction> model{
        {PreviewCommand::Fit,L"Fit",L"适合窗口"},{PreviewCommand::Reset,L"复位",L"复位模型视角与主灯"},
        {PreviewCommand::ToggleEnvironment,L"环境",L"显示/隐藏 HDRI 环境"},
        {PreviewCommand::ToggleWireframe,L"线框",L"实体/线框显示"},
    };
    static const std::vector<PreviewToolbarAction> hdr{
        {PreviewCommand::Exit,L"退出",L"退出 360° HDR 预览"},{PreviewCommand::Open,L"打开",L"打开文件"},
        {PreviewCommand::ToggleHdr360,L"2D/360",L"二维与 360° 环视切换"},{PreviewCommand::Reset,L"复位",L"复位 360° 视角"},
    };
    static const std::vector<PreviewToolbarAction> pbr{
        {PreviewCommand::Exit,L"退出",L"退出 PBR 材质预览"},{PreviewCommand::Open,L"打开",L"打开文件"},
        {PreviewCommand::ShapeSphere,L"球",L"球体材质预览"},{PreviewCommand::ShapePlane,L"平",L"平面材质预览"},
        {PreviewCommand::ShapeCube,L"方",L"立方体材质预览"},{PreviewCommand::ShapeCylinder,L"柱",L"圆柱体材质预览"},
        {PreviewCommand::Fit,L"Fit",L"适合窗口"},
        {PreviewCommand::Reset,L"复位",L"复位材质预览视角与主灯"},
        {PreviewCommand::ToggleEnvironment,L"环境",L"显示/隐藏 HDRI 环境"},
    };
    switch (profile) { case PreviewToolbarProfile::Model:return model; case PreviewToolbarProfile::Hdr360:return hdr; case PreviewToolbarProfile::Pbr:return pbr; default:return none; }
}

} // namespace qiewer::preview
