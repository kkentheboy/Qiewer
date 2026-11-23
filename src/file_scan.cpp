#include "file_scan.h"
#include "image_format_policy.h"
#include "path_utils.h"
#include "qiewer_preview_route.h"

#include <windows.h>
#include <shlobj_core.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <algorithm>
#include <cwctype>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <initializer_list>
#include <unordered_map>
#include <unordered_set>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "propsys.lib")

namespace fasticc {
namespace {

bool IsRaw(std::wstring_view path) {
    return IsRawExtension(path);
}

bool IsPreferredRaster(std::wstring_view path) {
    return HasExtension(path, {L".jpg", L".jpeg", L".png", L".webp"});
}

bool IsImage(std::wstring_view path) {
    return IsImageExtension(path);
}

bool IsBrowseDocument(std::wstring_view path) {
    return HasExtension(path, {L".pdf"});
}


bool EqualInsensitive(const std::wstring& left, const std::wstring& right) {
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool AllDigits(const std::wstring& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](wchar_t ch) {
        return iswdigit(ch) != 0;
    });
}

bool ParseNumber(const std::wstring& digits, std::uint64_t& value) {
    if (!AllDigits(digits)) {
        return false;
    }
    value = 0;
    for (wchar_t ch : digits) {
        const std::uint64_t digit = static_cast<std::uint64_t>(ch - L'0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10u) {
            return false;
        }
        value = value * 10u + digit;
    }
    return true;
}

struct DigitRun {
    std::size_t start = 0;
    std::size_t length = 0;
};

template <typename T>
void ReleaseCom(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

struct ComApartment {
    HRESULT result = E_FAIL;
    bool initialized = false;

    ComApartment() noexcept
        : result(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)),
          initialized(SUCCEEDED(result)) {}

    ~ComApartment() {
        if (initialized) CoUninitialize();
    }

    bool usable() const noexcept {
        // RPC_E_CHANGED_MODE means this worker already belongs to an initialized
        // apartment. COM calls are still usable; only this scope must not uninit.
        return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE;
    }
};

bool AcquireTopLevelShellView(
    IDispatch* dispatch,
    IServiceProvider** serviceProviderOut,
    IShellBrowser** shellBrowserOut,
    IShellView** shellViewOut) {
    if (serviceProviderOut) *serviceProviderOut = nullptr;
    if (shellBrowserOut) *shellBrowserOut = nullptr;
    if (shellViewOut) *shellViewOut = nullptr;
    if (!dispatch || !serviceProviderOut || !shellBrowserOut || !shellViewOut) return false;
    IServiceProvider* serviceProvider = nullptr;
    IShellBrowser* shellBrowser = nullptr;
    IShellView* shellView = nullptr;
    if (FAILED(dispatch->QueryInterface(IID_PPV_ARGS(&serviceProvider))) || !serviceProvider ||
        FAILED(serviceProvider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser))) || !shellBrowser ||
        FAILED(shellBrowser->QueryActiveShellView(&shellView)) || !shellView) {
        ReleaseCom(shellView);
        ReleaseCom(shellBrowser);
        ReleaseCom(serviceProvider);
        return false;
    }
    *serviceProviderOut = serviceProvider;
    *shellBrowserOut = shellBrowser;
    *shellViewOut = shellView;
    return true;
}

std::wstring NormalizeFolderPath(const std::wstring& input) {
    if (input.empty()) return {};
    DWORD required = GetFullPathNameW(input.c_str(), 0u, nullptr, nullptr);
    std::wstring path = input;
    if (required != 0u) {
        std::wstring buffer(required, L'\0');
        const DWORD written = GetFullPathNameW(input.c_str(), required, buffer.data(), nullptr);
        if (written != 0u && written < required) {
            buffer.resize(written);
            path = std::move(buffer);
        }
    }
    while (path.size() > 3u && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    return ToLower(std::move(path));
}

std::wstring NormalizeFilePath(const std::wstring& input) {
    if (input.empty()) return {};
    DWORD required = GetFullPathNameW(input.c_str(), 0u, nullptr, nullptr);
    std::wstring path = input;
    if (required != 0u) {
        std::wstring buffer(required, L'\0');
        const DWORD written = GetFullPathNameW(input.c_str(), required, buffer.data(), nullptr);
        if (written != 0u && written < required) {
            buffer.resize(written);
            path = std::move(buffer);
        }
    }
    return ToLower(std::move(path));
}

inline std::size_t FileNameOffset(const std::wstring& fullPath) noexcept {
    const std::size_t sep = fullPath.find_last_of(L"\\/");
    return sep == std::wstring::npos ? 0u : (sep + 1u);
}

int CompareNaturalFileNames(const std::wstring& left, const std::wstring& right, bool withoutExtension) {
    if (!withoutExtension) {
        const wchar_t* leftName = left.c_str() + FileNameOffset(left);
        const wchar_t* rightName = right.c_str() + FileNameOffset(right);
        const int logical = StrCmpLogicalW(leftName, rightName);
        if (logical != 0) return logical;
        return _wcsicmp(left.c_str(), right.c_str());
    }
    const auto extractStem = [](const std::wstring& fullPath) -> std::wstring {
        const std::size_t start = FileNameOffset(fullPath);
        const std::size_t dot = fullPath.find_last_of(L'.');
        const std::size_t end = (dot != std::wstring::npos && dot > start) ? dot : fullPath.size();
        return fullPath.substr(start, end - start);
    };
    const std::wstring leftName = extractStem(left);
    const std::wstring rightName = extractStem(right);
    const int logical = StrCmpLogicalW(leftName.c_str(), rightName.c_str());
    if (logical != 0) return logical;
    return _wcsicmp(left.c_str(), right.c_str());
}

void SortImagePathsNaturallyInternal(std::vector<std::wstring>& files, bool descending = false) {
    if (files.size() <= 1u) return;
    struct NaturalSortEntry {
        std::size_t index = 0u;
        const wchar_t* fileName = nullptr;
        const wchar_t* fullPath = nullptr;
    };
    std::vector<NaturalSortEntry> entries;
    entries.reserve(files.size());
    for (std::size_t i = 0u; i < files.size(); ++i) {
        entries.push_back(NaturalSortEntry{
            i,
            files[i].c_str() + FileNameOffset(files[i]),
            files[i].c_str()});
    }
    std::sort(entries.begin(), entries.end(), [descending](const NaturalSortEntry& a, const NaturalSortEntry& b) {
        int cmp = StrCmpLogicalW(a.fileName, b.fileName);
        if (cmp == 0) cmp = _wcsicmp(a.fullPath, b.fullPath);
        return descending ? (cmp > 0) : (cmp < 0);
    });
    std::vector<std::wstring> sorted;
    sorted.reserve(files.size());
    for (const auto& entry : entries) {
        sorted.push_back(std::move(files[entry.index]));
    }
    files = std::move(sorted);
}

// Reading the live Explorer item order is a cross-process COM walk over every
// visible shell item. Doing that for a large photo folder can marshal thousands
// of GetItem/GetDisplayName calls through Explorer and keep old Qiewer processes
// alive after their windows have already closed. Bound this path aggressively;
// large folders use Qiewer's local filesystem order instead of making Explorer
// service a bulk enumeration request.
// Legacy full-scan ordering remains capped because it has no startup source
// provenance.  Trusted large-folder ordering uses AcquireExplorerOrderWindow,
// which reads only the verified bounded range below.
constexpr std::size_t kMaximumExplorerLiveOrderItems = kExplorerOrderWindowTargetSize;

bool KnownFolderPath(REFKNOWNFOLDERID id, std::wstring& path) {
    path.clear();
    PWSTR value = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &value);
    if (SUCCEEDED(hr) && value) path.assign(value);
    if (value) CoTaskMemFree(value);
    return !path.empty();
}

bool IsDesktopDirectoryInternal(const std::wstring& directory) {
    const std::wstring target = NormalizeFolderPath(directory);
    if (target.empty()) return false;
    std::wstring userDesktop, publicDesktop;
    if (KnownFolderPath(FOLDERID_Desktop, userDesktop) && NormalizeFolderPath(userDesktop) == target) return true;
    if (KnownFolderPath(FOLDERID_PublicDesktop, publicDesktop) && NormalizeFolderPath(publicDesktop) == target) return true;
    return false;
}

struct DesktopVisualItem {
    std::wstring path;
    POINT position{};
    std::size_t shellIndex = 0u;
    bool positionValid = false;
};

bool ReadDesktopViewVisualOrder(
    const std::wstring& directory,
    std::vector<std::wstring>& orderedPaths,
    const std::function<bool()>& shouldCancel) {
    orderedPaths.clear();
    if (!IsDesktopDirectoryInternal(directory) || (shouldCancel && shouldCancel())) return false;
    ComApartment apartment;
    if (!apartment.usable()) return false;
    IShellWindows* shellWindows = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
            IID_PPV_ARGS(&shellWindows))) || !shellWindows) return false;

    VARIANT location{};
    VARIANT root{};
    VariantInit(&location);
    VariantInit(&root);
    long desktopHwnd = 0;
    IDispatch* dispatch = nullptr;
    const HRESULT found = shellWindows->FindWindowSW(
        &location, &root, SWC_DESKTOP, &desktopHwnd, SWFO_NEEDDISPATCH, &dispatch);
    VariantClear(&location);
    VariantClear(&root);
    if (FAILED(found) || !dispatch) {
        ReleaseCom(shellWindows);
        return false;
    }

    IServiceProvider* serviceProvider = nullptr;
    IShellBrowser* shellBrowser = nullptr;
    IShellView* shellView = nullptr;
    IFolderView* folderView = nullptr;
    IShellFolder* shellFolder = nullptr;
    bool ok = AcquireTopLevelShellView(dispatch, &serviceProvider, &shellBrowser, &shellView) &&
        SUCCEEDED(shellView->QueryInterface(IID_PPV_ARGS(&folderView))) && folderView &&
        SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(&shellFolder))) && shellFolder;
    std::vector<DesktopVisualItem> items;
    if (ok) {
        int count = 0;
        if (FAILED(folderView->ItemCount(SVGIO_ALLVIEW, &count)) || count <= 0 ||
            static_cast<std::size_t>(count) > kMaximumExplorerLiveOrderItems) {
            ok = false;
        } else {
            items.reserve(static_cast<std::size_t>(count));
            for (int i = 0; i < count; ++i) {
                if (shouldCancel && shouldCancel()) { ok = false; break; }
                PITEMID_CHILD child = nullptr;
                if (FAILED(folderView->Item(i, &child)) || !child) continue;
                DesktopVisualItem item{};
                item.shellIndex = static_cast<std::size_t>(i);
                item.positionValid = SUCCEEDED(folderView->GetItemPosition(child, &item.position));
                STRRET strRet{};
                if (SUCCEEDED(shellFolder->GetDisplayNameOf(child, SHGDN_FORPARSING, &strRet))) {
                    wchar_t pathBuf[32768]{};
                    if (SUCCEEDED(StrRetToBufW(&strRet, child, pathBuf, static_cast<UINT>(std::size(pathBuf))))) {
                        item.path = pathBuf;
                    }
                }
                CoTaskMemFree(child);
                if (!item.path.empty()) items.push_back(std::move(item));
            }
        }
    }
    if (ok && !items.empty()) {
        const bool allPositionsValid = std::all_of(items.begin(), items.end(),
            [](const DesktopVisualItem& item) { return item.positionValid; });
        if (!allPositionsValid) {
            // Never treat a failed GetItemPosition as the real (0,0) desktop
            // coordinate. Let the caller fall back to the normal shell order.
            ok = false;
        }
    }
    if (ok && !items.empty()) {
        // Desktop icons are arranged in vertical columns by Explorer. Position is
        // the visual authority; shell enumeration index is only a stable tie-breaker.
        constexpr LONG kPositionTolerance = 20;
        std::stable_sort(items.begin(), items.end(), [](const DesktopVisualItem& a, const DesktopVisualItem& b) {
            if (std::abs(a.position.x - b.position.x) > kPositionTolerance) return a.position.x < b.position.x;
            if (std::abs(a.position.y - b.position.y) > kPositionTolerance) return a.position.y < b.position.y;
            return a.shellIndex < b.shellIndex;
        });
        orderedPaths.reserve(items.size());
        for (auto& item : items) orderedPaths.push_back(std::move(item.path));
    }

    ReleaseCom(shellFolder);
    ReleaseCom(folderView);
    ReleaseCom(shellView);
    ReleaseCom(shellBrowser);
    ReleaseCom(serviceProvider);
    ReleaseCom(dispatch);
    ReleaseCom(shellWindows);
    return ok && !orderedPaths.empty();
}

bool ReadExplorerViewItemOrder(
    const std::wstring& directory,
    std::vector<std::wstring>& orderedPaths,
    const std::function<bool()>& shouldCancel) {
    orderedPaths.clear();
    if (shouldCancel && shouldCancel()) return false;
    ComApartment apartment;
    if (!apartment.usable()) return false;

    IShellWindows* shellWindows = nullptr;
    if (FAILED(CoCreateInstance(
            CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
            IID_PPV_ARGS(&shellWindows))) || !shellWindows) {
        return false;
    }

    long count = 0;
    if (FAILED(shellWindows->get_Count(&count))) {
        ReleaseCom(shellWindows);
        return false;
    }
    const std::wstring targetDirectory = NormalizeFolderPath(directory);
    bool stopLiveOrder = false;
    for (long index = 0; index < count; ++index) {
        if (shouldCancel && shouldCancel()) {
            stopLiveOrder = true;
            break;
        }
        VARIANT itemIndex{};
        itemIndex.vt = VT_I4;
        itemIndex.lVal = index;
        IDispatch* dispatch = nullptr;
        if (FAILED(shellWindows->Item(itemIndex, &dispatch)) || !dispatch) continue;

        IServiceProvider* serviceProvider = nullptr;
        IShellBrowser* shellBrowser = nullptr;
        IShellView* shellView = nullptr;
        IFolderView* folderView = nullptr;
        IShellFolder* shellFolder = nullptr;
        IPersistFolder2* persistedFolder = nullptr;
        PIDLIST_ABSOLUTE folderPidl = nullptr;
        bool matched = false;

        if (AcquireTopLevelShellView(dispatch, &serviceProvider, &shellBrowser, &shellView) &&
            SUCCEEDED(shellView->QueryInterface(IID_PPV_ARGS(&folderView))) && folderView &&
            SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(&shellFolder))) && shellFolder &&
            SUCCEEDED(shellFolder->QueryInterface(IID_PPV_ARGS(&persistedFolder))) && persistedFolder &&
            SUCCEEDED(persistedFolder->GetCurFolder(&folderPidl)) && folderPidl) {
            wchar_t folderPath[MAX_PATH]{};
            if (SHGetPathFromIDListW(folderPidl, folderPath)) {
                matched = (NormalizeFolderPath(folderPath) == targetDirectory);
            }
            if (!matched) {
                IShellItem* folderItem = nullptr;
                if (SUCCEEDED(SHCreateItemFromIDList(folderPidl, IID_PPV_ARGS(&folderItem))) && folderItem) {
                    PWSTR pszPath = nullptr;
                    if (SUCCEEDED(folderItem->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                        matched = (NormalizeFolderPath(pszPath) == targetDirectory);
                        CoTaskMemFree(pszPath);
                    }
                    folderItem->Release();
                }
            }
        }

        if (matched && folderView) {
            int itemCount = 0;
            if (SUCCEEDED(folderView->ItemCount(SVGIO_ALLVIEW, &itemCount)) && itemCount > 0) {
                if (static_cast<std::size_t>(itemCount) > kMaximumExplorerLiveOrderItems) {
                    // Never turn an ordinary open into thousands of cross-process
                    // shell calls. The caller will fall back to local ordering.
                    stopLiveOrder = true;
                } else {
                    orderedPaths.reserve(static_cast<std::size_t>(itemCount));
                    IFolderView2* folderView2 = nullptr;
                    if (SUCCEEDED(folderView->QueryInterface(IID_PPV_ARGS(&folderView2))) && folderView2) {
                        for (int i = 0; i < itemCount; ++i) {
                            if (shouldCancel && shouldCancel()) {
                                stopLiveOrder = true;
                                break;
                            }
                            IShellItem* item = nullptr;
                            if (SUCCEEDED(folderView2->GetItem(i, IID_PPV_ARGS(&item))) && item) {
                                PWSTR pszPath = nullptr;
                                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                                    orderedPaths.push_back(pszPath);
                                    CoTaskMemFree(pszPath);
                                }
                                item->Release();
                            }
                        }
                        folderView2->Release();
                    }
                    if (!stopLiveOrder && orderedPaths.empty() && shellFolder) {
                        for (int i = 0; i < itemCount; ++i) {
                            if (shouldCancel && shouldCancel()) {
                                stopLiveOrder = true;
                                break;
                            }
                            PITEMID_CHILD pidlChild = nullptr;
                            if (SUCCEEDED(folderView->Item(i, &pidlChild)) && pidlChild) {
                                STRRET strRet{};
                                if (SUCCEEDED(shellFolder->GetDisplayNameOf(pidlChild, SHGDN_FORPARSING, &strRet))) {
                                    wchar_t pathBuf[MAX_PATH * 2]{};
                                    if (SUCCEEDED(StrRetToBufW(&strRet, pidlChild, pathBuf, static_cast<UINT>(std::size(pathBuf))))) {
                                        orderedPaths.push_back(pathBuf);
                                    }
                                }
                                CoTaskMemFree(pidlChild);
                            }
                        }
                    }
                }
            }
        }

        if (folderPidl) CoTaskMemFree(folderPidl);
        ReleaseCom(persistedFolder);
        ReleaseCom(shellFolder);
        ReleaseCom(folderView);
        ReleaseCom(shellView);
        ReleaseCom(shellBrowser);
        ReleaseCom(serviceProvider);
        ReleaseCom(dispatch);
        if (stopLiveOrder) {
            orderedPaths.clear();
            break;
        }
        if (matched && !orderedPaths.empty()) break;
    }
    ReleaseCom(shellWindows);
    return !stopLiveOrder && !orderedPaths.empty();
}

bool SamePropertyKey(const PROPERTYKEY& left, const PROPERTYKEY& right) noexcept {
    return left.pid == right.pid && IsEqualGUID(left.fmtid, right.fmtid);
}

bool IsNameProperty(const PROPERTYKEY& key) noexcept {
    return SamePropertyKey(key, PKEY_ItemNameDisplay) ||
        SamePropertyKey(key, PKEY_ItemNameDisplayWithoutExtension);
}

bool IsNameWithoutExtensionProperty(const PROPERTYKEY& key) noexcept {
    return SamePropertyKey(key, PKEY_ItemNameDisplayWithoutExtension);
}

bool ReadExplorerSortColumns(
    const std::wstring& directory,
    std::vector<SORTCOLUMN>& columns,
    const std::function<bool()>& shouldCancel) {
    columns.clear();
    if (shouldCancel && shouldCancel()) return false;
    ComApartment apartment;
    if (!apartment.usable()) return false;

    IShellWindows* shellWindows = nullptr;
    if (FAILED(CoCreateInstance(
            CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
            IID_PPV_ARGS(&shellWindows))) || !shellWindows) {
        return false;
    }

    long count = 0;
    if (FAILED(shellWindows->get_Count(&count))) {
        ReleaseCom(shellWindows);
        return false;
    }
    const std::wstring targetDirectory = NormalizeFolderPath(directory);
    for (long index = 0; index < count; ++index) {
        if (shouldCancel && shouldCancel()) break;
        VARIANT itemIndex{};
        itemIndex.vt = VT_I4;
        itemIndex.lVal = index;
        IDispatch* dispatch = nullptr;
        if (FAILED(shellWindows->Item(itemIndex, &dispatch)) || !dispatch) continue;

        IServiceProvider* serviceProvider = nullptr;
        IShellBrowser* shellBrowser = nullptr;
        IShellView* shellView = nullptr;
        IFolderView2* folderView = nullptr;
        IShellFolder* shellFolder = nullptr;
        IPersistFolder2* persistedFolder = nullptr;
        PIDLIST_ABSOLUTE folderPidl = nullptr;
        bool matched = false;

        if (AcquireTopLevelShellView(dispatch, &serviceProvider, &shellBrowser, &shellView) &&
            SUCCEEDED(shellView->QueryInterface(IID_PPV_ARGS(&folderView))) && folderView &&
            SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(&shellFolder))) && shellFolder &&
            SUCCEEDED(shellFolder->QueryInterface(IID_PPV_ARGS(&persistedFolder))) && persistedFolder &&
            SUCCEEDED(persistedFolder->GetCurFolder(&folderPidl)) && folderPidl) {
            wchar_t folderPath[MAX_PATH]{};
            if (SHGetPathFromIDListW(folderPidl, folderPath)) {
                matched = NormalizeFolderPath(folderPath) == targetDirectory;
            }
        }

        if (matched) {
            int sortCount = 0;
            if (SUCCEEDED(folderView->GetSortColumnCount(&sortCount)) && sortCount > 0 && sortCount <= 16) {
                std::vector<SORTCOLUMN> detected(static_cast<std::size_t>(sortCount));
                if (SUCCEEDED(folderView->GetSortColumns(detected.data(), sortCount))) {
                    columns = std::move(detected);
                    matched = !columns.empty();
                }
            }
        }

        if (folderPidl) CoTaskMemFree(folderPidl);
        ReleaseCom(persistedFolder);
        ReleaseCom(shellFolder);
        ReleaseCom(folderView);
        ReleaseCom(shellView);
        ReleaseCom(shellBrowser);
        ReleaseCom(serviceProvider);
        ReleaseCom(dispatch);
        if (matched && !columns.empty()) break;
    }
    ReleaseCom(shellWindows);
    return !columns.empty();
}

struct SortPropertyValue {
    PROPVARIANT value{};

    SortPropertyValue() noexcept {
        PropVariantInit(&value);
    }
    ~SortPropertyValue() {
        PropVariantClear(&value);
    }
    SortPropertyValue(const SortPropertyValue&) = delete;
    SortPropertyValue& operator=(const SortPropertyValue&) = delete;
    SortPropertyValue(SortPropertyValue&& other) noexcept : value(other.value) {
        PropVariantInit(&other.value);
    }
    SortPropertyValue& operator=(SortPropertyValue&& other) noexcept {
        if (this != &other) {
            PropVariantClear(&value);
            value = other.value;
            PropVariantInit(&other.value);
        }
        return *this;
    }
};

struct SortFileEntry {
    std::wstring path;
    std::vector<SortPropertyValue> properties;
};

void SortImagePathsByExplorerColumns(
    std::vector<std::wstring>& files,
    const std::wstring& directory,
    const std::function<bool()>& shouldCancel) {
    constexpr std::size_t kMaximumExplorerPropertySortFiles = 512u;
    if (files.size() > kMaximumExplorerPropertySortFiles) {
        SortImagePathsNaturally(files);
        return;
    }

    std::vector<SORTCOLUMN> columns;
    if (!ReadExplorerSortColumns(directory, columns, shouldCancel)) {
        SortImagePathsNaturally(files);
        return;
    }

    const bool nameOnly = std::all_of(columns.begin(), columns.end(), [](const SORTCOLUMN& column) {
        return IsNameProperty(column.propkey);
    });
    if (nameOnly) {
        std::sort(files.begin(), files.end(), [&](const std::wstring& left, const std::wstring& right) {
            for (const SORTCOLUMN& column : columns) {
                const int comparison = CompareNaturalFileNames(
                    left, right, IsNameWithoutExtensionProperty(column.propkey));
                if (comparison != 0) {
                    return column.direction == SORT_DESCENDING ? comparison > 0 : comparison < 0;
                }
            }
            return CompareNaturalFileNames(left, right, false) < 0;
        });
        return;
    }

    std::vector<SortFileEntry> entries;
    entries.reserve(files.size());
    for (const std::wstring& path : files) {
        if (shouldCancel && shouldCancel()) return;
        SortFileEntry entry;
        entry.path = path;
        entry.properties.reserve(columns.size());
        IPropertyStore* propertyStore = nullptr;
        if (SUCCEEDED(SHGetPropertyStoreFromParsingName(
                path.c_str(), nullptr, GPS_FASTPROPERTIESONLY, IID_PPV_ARGS(&propertyStore))) && propertyStore) {
            for (const SORTCOLUMN& column : columns) {
                SortPropertyValue value;
                propertyStore->GetValue(column.propkey, &value.value);
                entry.properties.push_back(std::move(value));
            }
        } else {
            entry.properties.resize(columns.size());
        }
        ReleaseCom(propertyStore);
        entries.push_back(std::move(entry));
    }

    std::sort(entries.begin(), entries.end(), [&](const SortFileEntry& left, const SortFileEntry& right) {
        for (std::size_t index = 0; index < columns.size(); ++index) {
            const SORTCOLUMN& column = columns[index];
            int comparison = 0;
            if (IsNameProperty(column.propkey)) {
                comparison = CompareNaturalFileNames(
                    left.path, right.path,
                    IsNameWithoutExtensionProperty(column.propkey));
            } else {
                comparison = PropVariantCompare(
                    left.properties[index].value, right.properties[index].value);
            }
            if (comparison != 0) {
                return column.direction == SORT_DESCENDING ? comparison > 0 : comparison < 0;
            }
        }
        return CompareNaturalFileNames(left.path, right.path, false) < 0;
    });

    for (std::size_t index = 0; index < files.size(); ++index) {
        files[index] = std::move(entries[index].path);
    }
}

bool ApplyExplorerLiveOrder(
    std::vector<std::wstring>& files,
    const std::vector<std::wstring>& orderedPaths) {
    if (orderedPaths.empty()) return false;
    std::unordered_map<std::wstring, std::size_t> rank;
    rank.reserve(orderedPaths.size());
    for (std::size_t i = 0; i < orderedPaths.size(); ++i) rank.emplace(NormalizeFilePath(orderedPaths[i]), i);
    std::sort(files.begin(), files.end(), [&](const std::wstring& left, const std::wstring& right) {
        const auto itL = rank.find(NormalizeFilePath(left));
        const auto itR = rank.find(NormalizeFilePath(right));
        if (itL != rank.end() && itR != rank.end()) return itL->second < itR->second;
        if (itL != rank.end()) return true;
        if (itR != rank.end()) return false;
        return CompareNaturalFileNames(left, right, false) < 0;
    });
    return true;
}

bool SortImagePathsByExplorerView(
    std::vector<std::wstring>& files,
    const std::wstring& directory,
    std::uintptr_t sourceWindowHandle,
    const std::function<bool()>& shouldCancel) {
    if (files.empty()) return true;
    if (shouldCancel && shouldCancel()) return false;
    // Directory equality by itself is not Explorer provenance.  The ordinary
    // background folder scan has no startup source HWND, so it must use its
    // deterministic local fallback and leave verified order to the bounded
    // API above.
    if (sourceWindowHandle == 0u && !IsDesktopDirectoryInternal(directory)) return false;
    if (files.size() > kMaximumExplorerLiveOrderItems) {
        // Large folders must stay independent of Explorer's live item list. The
        // filesystem scan above already has everything Qiewer needs to browse.
        return false;
    }
    std::vector<std::wstring> orderedPaths;
    if (IsDesktopDirectoryInternal(directory) &&
        ReadDesktopViewVisualOrder(directory, orderedPaths, shouldCancel) && !orderedPaths.empty()) {
        if (shouldCancel && shouldCancel()) return false;
        return ApplyExplorerLiveOrder(files, orderedPaths);
    }
    orderedPaths.clear();
    if (ReadExplorerViewItemOrder(directory, orderedPaths, shouldCancel) && !orderedPaths.empty()) {
        if (shouldCancel && shouldCancel()) return false;
        return ApplyExplorerLiveOrder(files, orderedPaths);
    }

    if (shouldCancel && shouldCancel()) return false;
    std::vector<SORTCOLUMN> columns;
    if (ReadExplorerSortColumns(directory, columns, shouldCancel)) {
        const bool nameOnly = std::all_of(columns.begin(), columns.end(), [](const SORTCOLUMN& column) {
            return IsNameProperty(column.propkey);
        });
        if (nameOnly) {
            SortImagePathsByExplorerColumns(files, directory, shouldCancel);
            return true;
        }
        // Do not fall through to per-file IPropertyStore metadata queries here.
        // A third-party shell/property handler can block indefinitely and would
        // occupy Qiewer's sole folder-scan worker, delaying every later refresh.
        // When a matching Explorer view is open its concrete item order above is
        // still honored; otherwise unsupported metadata sorts degrade to natural
        // order rather than trading responsiveness for exact shell metadata order.
        return false;
    }

    return false;
}

void SortImagePathsByMode(
    std::vector<std::wstring>& files,
    const std::wstring& directory,
    BrowseSortMode sortMode,
    const std::vector<FolderFileFingerprint>& fingerprints,
    const std::function<bool()>& shouldCancel) {
    if (files.empty()) return;

    if (sortMode == BrowseSortMode::FollowExplorer) {
        // Follow Explorer means the concrete Explorer item order wins whenever a
        // matching view is available, including mixed RAW+raster folders. The
        // implementation still avoids the blocking per-file property-store path;
        // unsupported metadata sorts retain the deterministic natural fallback.
        if (SortImagePathsByExplorerView(files, directory, 0u, shouldCancel)) {
            return;
        }
        if (shouldCancel && shouldCancel()) return;
        SortImagePathsNaturally(files);
        return;
    }

    if (sortMode == BrowseSortMode::NameAscending) {
        SortImagePathsNaturally(files);
        return;
    }

    if (sortMode == BrowseSortMode::NameDescending) {
        SortImagePathsNaturallyInternal(files, true);
        return;
    }

    const auto casePolicy = fingerprints.empty() ? PathCasePolicy::Unknown : fingerprints.front().logicalPathKey.CasePolicy();
    std::unordered_map<LogicalPathKey, const FolderFileFingerprint*> fpMap;
    fpMap.reserve(fingerprints.size());
    for (const auto& fp : fingerprints) {
        fpMap.emplace(fp.logicalPathKey, &fp);
    }

    const bool byModified =
        sortMode == BrowseSortMode::ModifiedTimeDescending ||
        sortMode == BrowseSortMode::ModifiedTimeAscending;
    const bool bySize =
        sortMode == BrowseSortMode::SizeDescending ||
        sortMode == BrowseSortMode::SizeAscending;
    if (byModified || bySize) {
        const bool descending =
            sortMode == BrowseSortMode::ModifiedTimeDescending ||
            sortMode == BrowseSortMode::SizeDescending;
        struct ModeSortEntry {
            std::size_t index = 0u;
            std::uint64_t primary = 0u;
            const wchar_t* fileName = nullptr;
            const wchar_t* fullPath = nullptr;
        };
        std::vector<ModeSortEntry> entries;
        entries.reserve(files.size());
        for (std::size_t i = 0u; i < files.size(); ++i) {
            std::uint64_t primary = 0u;
            const auto key = MakeLogicalPathKey(files[i], directory, casePolicy);
            const auto it = fpMap.find(key);
            if (it != fpMap.end() && it->second) {
                primary = byModified ? it->second->modified : it->second->fileSize;
            }
            entries.push_back(ModeSortEntry{
                i,
                primary,
                files[i].c_str() + FileNameOffset(files[i]),
                files[i].c_str()});
        }
        std::sort(entries.begin(), entries.end(), [descending](const ModeSortEntry& a, const ModeSortEntry& b) {
            if (a.primary != b.primary) {
                return descending ? (a.primary > b.primary) : (a.primary < b.primary);
            }
            const int cmp = StrCmpLogicalW(a.fileName, b.fileName);
            if (cmp != 0) return cmp < 0;
            return _wcsicmp(a.fullPath, b.fullPath) < 0;
        });
        std::vector<std::wstring> sorted;
        sorted.reserve(files.size());
        for (const auto& entry : entries) {
            sorted.push_back(std::move(files[entry.index]));
        }
        files = std::move(sorted);
        return;
    }

    SortImagePathsNaturally(files);
}

std::vector<DigitRun> FindDigitRuns(const std::wstring& stem) {
    std::vector<DigitRun> runs;
    for (std::size_t index = 0; index < stem.size();) {
        if (!iswdigit(stem[index])) {
            ++index;
            continue;
        }
        const std::size_t start = index;
        while (index < stem.size() && iswdigit(stem[index])) {
            ++index;
        }
        runs.push_back(DigitRun{start, index - start});
    }
    return runs;
}

std::vector<std::uint8_t> IndexFolderSequenceCandidatesInternal(
    const std::vector<std::wstring>& files,
    const std::function<bool()>& shouldCancel) {
    std::vector<std::uint8_t> candidates(files.size(), 0u);
    struct SequenceGroup {
        std::unordered_map<std::uint64_t, std::vector<std::size_t>> indicesByNumber;
    };
    std::unordered_map<std::wstring, SequenceGroup> sequenceGroups;
    sequenceGroups.reserve(files.size());
    for (std::size_t index = 0; index < files.size(); ++index) {
        if (shouldCancel && shouldCancel()) return {};
        const std::filesystem::path candidate(files[index]);
        if (!qiewer::integration::ShouldRunSequenceDetection(candidate.wstring())) continue;
        const std::wstring extension = ToLower(candidate.extension().wstring());
        const std::wstring stem = candidate.stem().wstring();
        for (const DigitRun& run : FindDigitRuns(stem)) {
            std::uint64_t number = 0u;
            if (!ParseNumber(stem.substr(run.start, run.length), number)) continue;
            std::wstring key;
            key.reserve(extension.size() + stem.size() + 3u);
            key.append(extension);
            key.push_back(L'\x1f');
            key.append(ToLower(stem.substr(0, run.start)));
            key.push_back(L'\x1f');
            key.append(ToLower(stem.substr(run.start + run.length)));
            sequenceGroups[key].indicesByNumber[number].push_back(index);
        }
    }
    for (const auto& groupEntry : sequenceGroups) {
        const auto& numbers = groupEntry.second.indicesByNumber;
        for (const auto& numberEntry : numbers) {
            const std::uint64_t number = numberEntry.first;
            const bool hasPrevious = number > 0u && numbers.find(number - 1u) != numbers.end();
            const bool hasNext = number < std::numeric_limits<std::uint64_t>::max() &&
                numbers.find(number + 1u) != numbers.end();
            if (!hasPrevious && !hasNext) continue;
            for (std::size_t index : numberEntry.second) {
                if (index < candidates.size()) candidates[index] = 1u;
            }
        }
    }
    return candidates;
}

struct ExplorerViewHandles {
    std::uintptr_t windowHandle = 0u;
    IDispatch* dispatch = nullptr;
    IServiceProvider* serviceProvider = nullptr;
    IShellBrowser* shellBrowser = nullptr;
    IShellView* shellView = nullptr;
    IFolderView* folderView = nullptr;
    IFolderView2* folderView2 = nullptr;
    IShellFolder* shellFolder = nullptr;
    ~ExplorerViewHandles() {
        ReleaseCom(shellFolder); ReleaseCom(folderView2); ReleaseCom(folderView);
        ReleaseCom(shellView); ReleaseCom(shellBrowser); ReleaseCom(serviceProvider); ReleaseCom(dispatch);
    }
    ExplorerViewHandles() = default;
    ExplorerViewHandles(const ExplorerViewHandles&) = delete;
    ExplorerViewHandles& operator=(const ExplorerViewHandles&) = delete;
    void MoveFrom(ExplorerViewHandles& other) {
        std::swap(windowHandle, other.windowHandle);
        std::swap(dispatch, other.dispatch); std::swap(serviceProvider, other.serviceProvider);
        std::swap(shellBrowser, other.shellBrowser); std::swap(shellView, other.shellView);
        std::swap(folderView, other.folderView); std::swap(folderView2, other.folderView2);
        std::swap(shellFolder, other.shellFolder);
    }
};

void ReleaseExplorerViewHandles(ExplorerViewHandles& handles) noexcept {
    ReleaseCom(handles.shellFolder);
    ReleaseCom(handles.folderView2);
    ReleaseCom(handles.folderView);
    ReleaseCom(handles.shellView);
    ReleaseCom(handles.shellBrowser);
    ReleaseCom(handles.serviceProvider);
    ReleaseCom(handles.dispatch);
}

bool DispatchWindowHandle(IDispatch* dispatch, HWND& window) noexcept {
    window = nullptr;
    if (!dispatch) return false;
    IWebBrowserApp* browser = nullptr;
    if (SUCCEEDED(dispatch->QueryInterface(IID_PPV_ARGS(&browser))) && browser) {
        SHANDLE_PTR handle = 0;
        const HRESULT hr = browser->get_HWND(&handle);
        ReleaseCom(browser);
        if (SUCCEEDED(hr) && handle) {
            window = reinterpret_cast<HWND>(handle);
            return true;
        }
    }
    IOleWindow* oleWindow = nullptr;
    const HRESULT queried = dispatch->QueryInterface(IID_PPV_ARGS(&oleWindow));
    if (FAILED(queried) || !oleWindow) return false;
    const HRESULT result = oleWindow->GetWindow(&window);
    ReleaseCom(oleWindow);
    return SUCCEEDED(result) && window != nullptr;
}

bool SameExplorerWindow(HWND observed, HWND requested) noexcept {
    if (!observed || !requested) return false;
    if (observed == requested) return true;
    return GetAncestor(observed, GA_ROOT) == requested ||
        GetAncestor(requested, GA_ROOT) == observed;
}

bool SameLogicalExplorerPath(
    const std::wstring& left,
    const std::wstring& right,
    const std::wstring& capturedCwd,
    PathCasePolicy casePolicy) {
    if (left.empty() || right.empty()) return false;
    const auto leftKey = MakeLogicalPathKey(left, capturedCwd, casePolicy);
    const auto rightKey = MakeLogicalPathKey(right, capturedCwd, casePolicy);
    return !leftKey.empty() && !rightKey.empty() && leftKey == rightKey;
}

bool ShellFolderPath(IShellFolder* shellFolder, std::wstring& path) {
    path.clear();
    if (!shellFolder) return false;
    IPersistFolder2* persistedFolder = nullptr;
    PIDLIST_ABSOLUTE folderPidl = nullptr;
    bool ok = SUCCEEDED(shellFolder->QueryInterface(IID_PPV_ARGS(&persistedFolder))) &&
        persistedFolder && SUCCEEDED(persistedFolder->GetCurFolder(&folderPidl)) && folderPidl;
    if (ok) {
        wchar_t pathBuffer[32768]{};
        ok = SHGetPathFromIDListW(folderPidl, pathBuffer) != FALSE;
        if (ok) path.assign(pathBuffer);
        if (!ok) {
            IShellItem* folderItem = nullptr;
            if (SUCCEEDED(SHCreateItemFromIDList(folderPidl, IID_PPV_ARGS(&folderItem))) && folderItem) {
                PWSTR displayPath = nullptr;
                if (SUCCEEDED(folderItem->GetDisplayName(SIGDN_FILESYSPATH, &displayPath)) && displayPath) {
                    path.assign(displayPath);
                    CoTaskMemFree(displayPath);
                    ok = !path.empty();
                }
                ReleaseCom(folderItem);
            }
        }
    }
    if (folderPidl) CoTaskMemFree(folderPidl);
    ReleaseCom(persistedFolder);
    return ok && !path.empty();
}

bool ShellItemPath(IShellItem* shellItem, std::wstring& path) {
    path.clear();
    if (!shellItem) return false;
    PWSTR displayPath = nullptr;
    if (SUCCEEDED(shellItem->GetDisplayName(SIGDN_FILESYSPATH, &displayPath)) && displayPath) {
        path.assign(displayPath);
        CoTaskMemFree(displayPath);
        return !path.empty();
    }
    return false;
}

bool FolderViewItemPath(
    IFolderView* folderView,
    IFolderView2* folderView2,
    IShellFolder* shellFolder,
    int index,
    std::wstring& path,
    bool* regularFile = nullptr) {
    path.clear();
    if (regularFile) *regularFile = false;
    if (!folderView || index < 0) return false;
    if (folderView2) {
        IShellItem* shellItem = nullptr;
        if (SUCCEEDED(folderView2->GetItem(index, IID_PPV_ARGS(&shellItem))) && shellItem) {
            const bool ok = ShellItemPath(shellItem, path);
            SFGAOF attributes = 0;
            if (regularFile && SUCCEEDED(shellItem->GetAttributes(SFGAO_FOLDER | SFGAO_FILESYSTEM, &attributes)))
                *regularFile = (attributes & SFGAO_FILESYSTEM) != 0 && (attributes & SFGAO_FOLDER) == 0;
            ReleaseCom(shellItem);
            if (ok) return true;
        }
    }

    PITEMID_CHILD child = nullptr;
    if (FAILED(folderView->Item(index, &child)) || !child || !shellFolder) {
        if (child) CoTaskMemFree(child);
        return false;
    }
    STRRET displayName{};
    const bool gotName = SUCCEEDED(shellFolder->GetDisplayNameOf(child, SHGDN_FORPARSING, &displayName));
    if (gotName) {
        wchar_t pathBuffer[32768]{};
        if (SUCCEEDED(StrRetToBufW(&displayName, child, pathBuffer, static_cast<UINT>(std::size(pathBuffer))))) {
            path.assign(pathBuffer);
        }
    }
    SFGAOF attributes = SFGAO_FOLDER | SFGAO_FILESYSTEM;
    PCUITEMID_CHILD children[] = {child};
    if (regularFile && SUCCEEDED(shellFolder->GetAttributesOf(1, children, &attributes)))
        *regularFile = (attributes & SFGAO_FILESYSTEM) != 0 && (attributes & SFGAO_FOLDER) == 0;
    CoTaskMemFree(child);
    return !path.empty();
}

// Locate only the current PIDL in view order; never materialize all folder paths.
bool FindExplorerCurrentIndex(ExplorerViewHandles& view, const std::wstring& path,
    std::size_t count, std::size_t& index, const std::wstring& capturedCwd,
    PathCasePolicy casePolicy, const std::function<bool()>& cancelled) {
    index = kExplorerOrderWindowInvalidIndex;
    auto name = std::filesystem::path(path).filename().wstring();
    PIDLIST_RELATIVE target = nullptr;
    if (FAILED(view.shellFolder->ParseDisplayName(nullptr, nullptr, name.data(), nullptr, &target, nullptr)) || !target) {
        if (target) CoTaskMemFree(target);
        return false;
    }
    IEnumIDList* items = nullptr;
    const HRESULT hr = view.folderView->Items(SVGIO_ALLVIEW | SVGIO_FLAG_VIEWORDER, IID_PPV_ARGS(&items));
    if (SUCCEEDED(hr) && items) {
        std::size_t offset = 0;
        while (offset < count && !(cancelled && cancelled())) {
            PITEMID_CHILD batch[128]{};
            ULONG fetched = 0;
            const HRESULT next = items->Next(static_cast<ULONG>(std::size(batch)), batch, &fetched);
            for (ULONG i = 0; i < fetched; ++i) {
                if (index == kExplorerOrderWindowInvalidIndex && ILIsEqual(batch[i], target)) index = offset + i;
                CoTaskMemFree(batch[i]);
            }
            offset += fetched;
            if (index != kExplorerOrderWindowInvalidIndex || next != S_OK || fetched == 0) break;
        }
    }
    ReleaseCom(items);
    CoTaskMemFree(target);
    if (index >= count || (cancelled && cancelled())) return false;
    std::wstring observed;
    return FolderViewItemPath(view.folderView, view.folderView2, view.shellFolder,
        static_cast<int>(index), observed) && SameLogicalExplorerPath(observed, path, capturedCwd, casePolicy);
}

bool BuildExplorerSortSignature(IFolderView2* folderView2, std::wstring& signature) {
    signature.clear();
    if (!folderView2) return false;
    int count = 0;
    if (FAILED(folderView2->GetSortColumnCount(&count)) || count < 0 || count > 32) return false;
    signature = L"sort:";
    if (count == 0) {
        signature += L"none";
    }
    std::vector<SORTCOLUMN> columns(static_cast<std::size_t>(count));
    if (count > 0 && FAILED(folderView2->GetSortColumns(columns.data(), count))) return false;
    for (const SORTCOLUMN& column : columns) {
        wchar_t guidBuffer[64]{};
        if (StringFromGUID2(column.propkey.fmtid, guidBuffer, static_cast<int>(std::size(guidBuffer))) <= 0) {
            return false;
        }
        signature.append(guidBuffer);
        signature.push_back(L':');
        signature.append(std::to_wstring(column.propkey.pid));
        signature.push_back(L':');
        signature.append(std::to_wstring(static_cast<int>(column.direction)));
        signature.push_back(L';');
    }
    PROPERTYKEY groupKey{};
    BOOL ascending = FALSE;
    if (FAILED(folderView2->GetGroupBy(&groupKey, &ascending))) return false;
    wchar_t groupGuid[64]{};
    if (StringFromGUID2(groupKey.fmtid, groupGuid, static_cast<int>(std::size(groupGuid))) <= 0) return false;
    signature += L"group:" + std::wstring(groupGuid) + L":" + std::to_wstring(groupKey.pid) +
        L":" + std::to_wstring(ascending);
    return true;
}

bool AcquireExplorerViewForSource(
    const ExplorerOrderWindowRequest& request,
    const std::wstring& capturedCwd,
    PathCasePolicy casePolicy,
    ExplorerViewHandles& result,
    ExplorerOrderWindowReason& reason,
    const std::function<bool()>& shouldCancel) {
    reason = ExplorerOrderWindowReason::InvalidRequest;
    if ((request.sourceWindowHandle == 0u && !request.discoverDirectorySource) || request.directory.empty()) {
        reason = request.sourceWindowHandle == 0u
            ? ExplorerOrderWindowReason::NoSourceWindow
            : ExplorerOrderWindowReason::InvalidRequest;
        return false;
    }
    if (shouldCancel && shouldCancel()) {
        reason = ExplorerOrderWindowReason::Cancelled;
        return false;
    }

    ComApartment apartment;
    if (!apartment.usable()) {
        reason = ExplorerOrderWindowReason::ComUnavailable;
        return false;
    }
    IShellWindows* shellWindows = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
            IID_PPV_ARGS(&shellWindows))) || !shellWindows) {
        reason = ExplorerOrderWindowReason::ComUnavailable;
        return false;
    }

    struct ShellWindowsLease {
        IShellWindows*& value;
        ~ShellWindowsLease() { ReleaseCom(value); }
    } lease{shellWindows};
    long count = 0;
    if (FAILED(shellWindows->get_Count(&count)) || count < 0) {
        ReleaseCom(shellWindows);
        reason = ExplorerOrderWindowReason::ComUnavailable;
        return false;
    }

    const HWND requestedWindow = reinterpret_cast<HWND>(request.sourceWindowHandle);
    const std::wstring targetDirectory = request.directory;
    std::size_t matchingViews = 0u;
    bool sawSourceWindow = false;
    bool sawDirectoryMismatch = false;
    for (long index = 0; index < count; ++index) {
        if (shouldCancel && shouldCancel()) {
            reason = ExplorerOrderWindowReason::Cancelled;
            break;
        }
        VARIANT itemIndex{};
        VariantInit(&itemIndex);
        itemIndex.vt = VT_I4;
        itemIndex.lVal = index;
        IDispatch* dispatch = nullptr;
        if (FAILED(shellWindows->Item(itemIndex, &dispatch)) || !dispatch) continue;

        HWND observedWindow = nullptr;
        if (!DispatchWindowHandle(dispatch, observedWindow) ||
            (requestedWindow && !SameExplorerWindow(observedWindow, requestedWindow))) {
            ReleaseCom(dispatch);
            continue;
        }
        sawSourceWindow = true;

        ExplorerViewHandles candidate;
        candidate.windowHandle = reinterpret_cast<std::uintptr_t>(observedWindow);
        candidate.dispatch = dispatch;
        dispatch = nullptr;
        if (!AcquireTopLevelShellView(candidate.dispatch, &candidate.serviceProvider,
                &candidate.shellBrowser, &candidate.shellView) ||
            FAILED(candidate.shellView->QueryInterface(IID_PPV_ARGS(&candidate.folderView))) ||
            !candidate.folderView ||
            FAILED(candidate.folderView->QueryInterface(IID_PPV_ARGS(&candidate.folderView2))) ||
            !candidate.folderView2 ||
            FAILED(candidate.folderView->GetFolder(IID_PPV_ARGS(&candidate.shellFolder))) ||
            !candidate.shellFolder) {
            ReleaseExplorerViewHandles(candidate);
            continue;
        }

        std::wstring observedDirectory;
        if (!ShellFolderPath(candidate.shellFolder, observedDirectory) ||
            !SameLogicalExplorerPath(observedDirectory, targetDirectory, capturedCwd, casePolicy)) {
            sawDirectoryMismatch = true;
            ReleaseExplorerViewHandles(candidate);
            continue;
        }

        ++matchingViews;
        if (matchingViews > 1u) {
            ReleaseExplorerViewHandles(candidate);
            ReleaseExplorerViewHandles(result);
            ReleaseCom(shellWindows);
            reason = ExplorerOrderWindowReason::SourceWindowAmbiguous;
            return false;
        }
        result.MoveFrom(candidate);
    }
    ReleaseCom(shellWindows);

    if (reason == ExplorerOrderWindowReason::Cancelled) {
        ReleaseExplorerViewHandles(result);
        return false;
    }
    if (matchingViews == 0u) {
        ReleaseExplorerViewHandles(result);
        reason = sawSourceWindow && sawDirectoryMismatch
            ? ExplorerOrderWindowReason::SourceDirectoryMismatch
            : ExplorerOrderWindowReason::SourceWindowNotFound;
        return false;
    }
    return true;
}

bool ValidateFocusedAndSelectedCurrent(
    const ExplorerOrderWindowRequest& request,
    const ExplorerViewHandles& view,
    const std::wstring& capturedCwd,
    PathCasePolicy casePolicy,
    int itemCount,
    std::size_t& focusedIndex,
    ExplorerOrderWindowReason& reason,
    const std::function<bool()>& shouldCancel) {
    focusedIndex = kExplorerOrderWindowInvalidIndex;
    if (itemCount <= 0 || !view.folderView || request.currentPath.empty()) {
        reason = ExplorerOrderWindowReason::CurrentItemMismatch;
        return false;
    }
    int focused = -1;
    if (FAILED(view.folderView->GetFocusedItem(&focused)) || focused < 0 || focused >= itemCount) {
        reason = ExplorerOrderWindowReason::NoFocusedItem;
        return false;
    }
    if (shouldCancel && shouldCancel()) {
        reason = ExplorerOrderWindowReason::Cancelled;
        return false;
    }
    std::wstring focusedPath;
    if (!FolderViewItemPath(view.folderView, view.folderView2, view.shellFolder, focused, focusedPath) ||
        !SameLogicalExplorerPath(focusedPath, request.currentPath, capturedCwd, casePolicy)) {
        reason = ExplorerOrderWindowReason::CurrentItemMismatch;
        return false;
    }

    PITEMID_CHILD focusedChild = nullptr;
    if (FAILED(view.folderView->Item(focused, &focusedChild)) || !focusedChild) {
        reason = ExplorerOrderWindowReason::CurrentItemMismatch;
        return false;
    }
    DWORD selectionFlags = 0;
    const bool selectedFocused = view.folderView2 && SUCCEEDED(
        view.folderView2->GetSelectionState(focusedChild, &selectionFlags)) &&
        (selectionFlags & SVSI_SELECT) != 0;
    CoTaskMemFree(focusedChild);
    if (shouldCancel && shouldCancel()) {
        reason = ExplorerOrderWindowReason::Cancelled;
        return false;
    }
    if (!selectedFocused) {
        reason = ExplorerOrderWindowReason::CurrentItemNotSelected;
        return false;
    }
    focusedIndex = static_cast<std::size_t>(focused);
    return true;
}

bool ReadExplorerOrderRange(
    const ExplorerViewHandles& view,
    std::size_t beginIndex,
    std::size_t endIndex,
    std::vector<ExplorerOrderWindowItem>& items,
    ExplorerOrderWindowReason& reason,
    const std::function<bool()>& shouldCancel) {
    items.clear();
    if (beginIndex >= endIndex || endIndex > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
        reason = ExplorerOrderWindowReason::InvalidRequest;
        return false;
    }
    items.reserve(endIndex - beginIndex);
    for (std::size_t index = beginIndex; index < endIndex; ++index) {
        if (shouldCancel && shouldCancel()) {
            items.clear();
            reason = ExplorerOrderWindowReason::Cancelled;
            return false;
        }
        std::wstring path;
        bool regularFile = false;
        if (!FolderViewItemPath(view.folderView, view.folderView2, view.shellFolder,
                static_cast<int>(index), path, &regularFile)) {
            items.clear();
            reason = ExplorerOrderWindowReason::ItemPathUnavailable;
            return false;
        }
        items.push_back(ExplorerOrderWindowItem{std::move(path), index, {}, regularFile});
    }
    return !items.empty();
}

}  // namespace

void SortImagePathsNaturally(std::vector<std::wstring>& files) {
    SortImagePathsNaturallyInternal(files);
}

std::vector<std::uint8_t> IndexFolderSequenceCandidates(
    const std::vector<std::wstring>& files,
    const std::function<bool()>& shouldCancel) {
    return IndexFolderSequenceCandidatesInternal(files, shouldCancel);
}

bool IsDesktopPhysicalDirectory(const std::wstring& directory) {
    return IsDesktopDirectoryInternal(directory);
}

ExplorerOrderWindowRange ComputeExplorerOrderWindowRange(
    std::size_t totalItemCount,
    std::size_t currentIndex,
    std::size_t targetSize,
    std::size_t backwardLimit,
    std::size_t forwardLimit) noexcept {
    ExplorerOrderWindowRange result;
    if (totalItemCount == 0u || currentIndex >= totalItemCount) return result;

    const std::size_t target = std::min(
        totalItemCount,
        std::max<std::size_t>(1u, targetSize));
    std::size_t before = std::min(backwardLimit, currentIndex);
    std::size_t after = std::min(forwardLimit, totalItemCount - currentIndex - 1u);
    std::size_t count = 1u + before + after;

    // Keep the current item and trim the forward side first when the preferred
    // 256+current+256 shape is one item wider than the target.  This preserves
    // both per-side limits while making the normal result exactly 512 items.
    if (count > target) {
        std::size_t excess = count - target;
        const std::size_t trimAfter = std::min(excess, after);
        after -= trimAfter;
        excess -= trimAfter;
        before -= std::min(excess, before);
        count = 1u + before + after;
    }

    // At a directory edge, use the unused quota on the opposite side.  This
    // keeps a head/tail window full without ever crossing the item-count
    // boundary or exceeding the requested target.
    if (count < target) {
        std::size_t remaining = target - count;
        const std::size_t beforeCapacity = currentIndex - before;
        const std::size_t addBefore = std::min(remaining, beforeCapacity);
        before += addBefore;
        remaining -= addBefore;
        const std::size_t afterCapacity = totalItemCount - currentIndex - 1u - after;
        after += std::min(remaining, afterCapacity);
    }

    result.beginIndex = currentIndex - before;
    result.endIndex = currentIndex + after + 1u;
    result.currentIndex = currentIndex;
    return result;
}

ExplorerOrderWindow AcquireExplorerOrderWindow(
    const ExplorerOrderWindowRequest& request,
    const std::function<bool()>& shouldCancel) {
    ExplorerOrderWindow result;
    result.directory = request.directory;
    result.currentPath = request.currentPath;
    result.sourceWindowHandle = request.sourceWindowHandle;
    result.extension = request.extend;
    result.reason = ExplorerOrderWindowReason::InvalidRequest;
    ComApartment apartment;
    if (!apartment.usable()) { result.reason = ExplorerOrderWindowReason::ComUnavailable; return result; }

    if (request.directory.empty() || (request.sourceWindowHandle == 0u && !request.discoverDirectorySource) ||
        request.currentPath.empty()) {
        result.reason = request.sourceWindowHandle == 0u
            ? ExplorerOrderWindowReason::NoSourceWindow
            : ExplorerOrderWindowReason::InvalidRequest;
        return result;
    }
    if (shouldCancel && shouldCancel()) {
        result.reason = ExplorerOrderWindowReason::Cancelled;
        return result;
    }

    const std::wstring capturedCwd = FullPath(L".");
    const PathCasePolicy casePolicy = QueryFolderPathCasePolicy(request.directory);
    ExplorerViewHandles view;
    ExplorerOrderWindowReason reason = ExplorerOrderWindowReason::InvalidRequest;
    if (!AcquireExplorerViewForSource(request, capturedCwd, casePolicy, view, reason, shouldCancel)) {
        result.reason = reason;
        return result;
    }
    result.sourceWindowHandle = view.windowHandle;

    int itemCount = 0;
    if (FAILED(view.folderView->ItemCount(SVGIO_ALLVIEW, &itemCount)) || itemCount <= 0) {
        result.reason = ExplorerOrderWindowReason::ViewChanged;
        ReleaseExplorerViewHandles(view);
        return result;
    }
    result.totalItemCount = static_cast<std::size_t>(itemCount);
    if (!BuildExplorerSortSignature(view.folderView2, result.sortSignature)) {
        result.reason = ExplorerOrderWindowReason::SortUnavailable;
        ReleaseExplorerViewHandles(view);
        return result;
    }

    const auto validateRead = [&]() {
        int finalCount = 0;
        std::wstring finalSort;
        if (FAILED(view.folderView->ItemCount(SVGIO_ALLVIEW, &finalCount)) || finalCount != itemCount) {
            result.reason = ExplorerOrderWindowReason::ViewChanged; return false;
        }
        if (!BuildExplorerSortSignature(view.folderView2, finalSort) || finalSort != result.sortSignature) {
            result.reason = ExplorerOrderWindowReason::SortChanged; return false;
        }
        if (request.discoverDirectorySource) {
            std::wstring current;
            const auto index = request.extend ? request.previousCenterIndex : result.currentExplorerIndex;
            const auto& expected = request.extend ? request.previousCenterPath : request.currentPath;
            if (!FolderViewItemPath(view.folderView, view.folderView2, view.shellFolder, static_cast<int>(index), current) ||
                !SameLogicalExplorerPath(current, expected, capturedCwd, casePolicy)) {
                result.reason = ExplorerOrderWindowReason::ViewChanged; return false;
            }
            return true;
        }
        auto source = request;
        source.currentPath = request.extend ? request.sourceAnchorPath : result.sourceAnchorPath;
        std::size_t index = kExplorerOrderWindowInvalidIndex;
        if (!ValidateFocusedAndSelectedCurrent(source, view, capturedCwd, casePolicy, itemCount,
                index, reason, shouldCancel)) { result.reason = reason; return false; }
        if (index != (request.extend ? request.sourceAnchorIndex : result.sourceAnchorIndex)) {
            result.reason = ExplorerOrderWindowReason::ViewChanged; return false;
        }
        return true;
    };

    if (!request.extend) {
        std::size_t focusedIndex = kExplorerOrderWindowInvalidIndex;
        auto source = request;
        if (request.refreshCurrent && !request.discoverDirectorySource) source.currentPath = request.sourceAnchorPath;
        if (!request.discoverDirectorySource && !ValidateFocusedAndSelectedCurrent(
                source, view, capturedCwd, casePolicy, itemCount,
                focusedIndex, reason, shouldCancel)) {
            result.reason = reason;
            return result;
        }
        result.sourceAnchorPath = request.discoverDirectorySource ? L"" : source.currentPath;
        result.sourceAnchorIndex = focusedIndex;
        if (request.discoverDirectorySource || request.refreshCurrent) {
            int focus = -1;
            std::wstring focusedPath;
            if (SUCCEEDED(view.folderView->GetFocusedItem(&focus)) && focus >= 0 &&
                FolderViewItemPath(view.folderView, view.folderView2, view.shellFolder, focus, focusedPath) &&
                SameLogicalExplorerPath(focusedPath, request.currentPath, capturedCwd, casePolicy)) {
                focusedIndex = static_cast<std::size_t>(focus);
            } else if (!FindExplorerCurrentIndex(view, request.currentPath, result.totalItemCount, focusedIndex,
                           capturedCwd, casePolicy, shouldCancel)) {
                result.reason = shouldCancel && shouldCancel() ? ExplorerOrderWindowReason::Cancelled
                    : ExplorerOrderWindowReason::CurrentItemMismatch;
                return result;
            }
        }
        ExplorerOrderWindowRange range = ComputeExplorerOrderWindowRange(
            result.totalItemCount, focusedIndex,
            request.targetWindowSize, request.backwardLimit, request.forwardLimit);
        if (range.endIndex <= range.beginIndex ||
            !ReadExplorerOrderRange(view, range.beginIndex, range.endIndex,
                result.items, reason, shouldCancel)) {
            result.reason = reason;
            return result;
        }
        if (!SameLogicalExplorerPath(result.items[focusedIndex - range.beginIndex].displayPath,
                request.currentPath, capturedCwd, casePolicy)) {
            result.items.clear(); result.reason = ExplorerOrderWindowReason::ViewChanged; return result;
        }
        for (auto& item : result.items)
            item.logicalPathKey = MakeLogicalPathKey(item.displayPath, capturedCwd, casePolicy);
        result.windowStartIndex = range.beginIndex;
        result.windowEndIndex = range.endIndex;
        result.currentExplorerIndex = focusedIndex;
        result.currentWindowOffset = focusedIndex - range.beginIndex;
        if (!validateRead()) { result.items.clear(); return result; }
        result.authoritative = true;
        result.reason = ExplorerOrderWindowReason::OrderWindowHit;
        ReleaseExplorerViewHandles(view);
        return result;
    }

    if (request.previousSortSignature.empty() ||
        request.previousWindowStartIndex == kExplorerOrderWindowInvalidIndex ||
        request.previousWindowEndIndex == kExplorerOrderWindowInvalidIndex ||
        request.previousCenterIndex == kExplorerOrderWindowInvalidIndex ||
        request.previousCenterPath.empty() ||
        request.previousWindowStartIndex >= request.previousWindowEndIndex ||
        request.previousWindowEndIndex > result.totalItemCount ||
        request.previousCenterIndex < request.previousWindowStartIndex ||
        request.previousCenterIndex >= request.previousWindowEndIndex) {
        result.reason = ExplorerOrderWindowReason::InvalidRequest;
        ReleaseExplorerViewHandles(view);
        return result;
    }
    if (request.previousSortSignature != result.sortSignature) {
        result.reason = ExplorerOrderWindowReason::SortChanged;
        ReleaseExplorerViewHandles(view);
        return result;
    }

    if (request.previousTotalItemCount != result.totalItemCount) {
        result.reason = ExplorerOrderWindowReason::ViewChanged;
        ReleaseExplorerViewHandles(view);
        return result;
    }
    ExplorerOrderWindowRequest sourceCheck = request;
    sourceCheck.currentPath = request.sourceAnchorPath;
    std::size_t sourceFocused = kExplorerOrderWindowInvalidIndex;
    if (!request.discoverDirectorySource && (!ValidateFocusedAndSelectedCurrent(sourceCheck, view, capturedCwd, casePolicy,
            itemCount, sourceFocused, reason, shouldCancel) || sourceFocused != request.sourceAnchorIndex)) {
        result.reason = reason == ExplorerOrderWindowReason::InvalidRequest
            ? ExplorerOrderWindowReason::ViewChanged : reason;
        ReleaseExplorerViewHandles(view);
        return result;
    }

    std::wstring anchorPath;
    if (!FolderViewItemPath(view.folderView, view.folderView2, view.shellFolder,
            static_cast<int>(request.previousCenterIndex), anchorPath) ||
        !SameLogicalExplorerPath(anchorPath, request.previousCenterPath,
            capturedCwd, casePolicy)) {
        result.reason = ExplorerOrderWindowReason::ViewChanged;
        ReleaseExplorerViewHandles(view);
        return result;
    }

    if (request.validateOnly) {
        if (!validateRead()) return result;
        result.reason = ExplorerOrderWindowReason::OrderWindowHit;
        return result;
    }

    const std::size_t requestedBatch = std::max(
        request.backwardLimit, request.forwardLimit);
    const std::size_t batch = std::max<std::size_t>(
        1u, std::min(
            std::max<std::size_t>(1u, request.targetWindowSize),
            requestedBatch == 0u ? kExplorerOrderWindowBackwardLimit : requestedBatch));
    std::size_t beginIndex = request.previousWindowStartIndex;
    std::size_t endIndex = request.previousWindowEndIndex;
    if (request.extendForward) {
        beginIndex = request.previousWindowEndIndex;
        endIndex = std::min(result.totalItemCount, beginIndex + batch);
    } else {
        endIndex = request.previousWindowStartIndex;
        beginIndex = endIndex > batch ? endIndex - batch : 0u;
    }

    result.currentExplorerIndex = request.previousCenterIndex;
    result.windowStartIndex = beginIndex;
    result.windowEndIndex = endIndex;
    result.authoritative = true;
    result.reason = ExplorerOrderWindowReason::OrderWindowExtend;
    if (beginIndex < endIndex &&
        !ReadExplorerOrderRange(view, beginIndex, endIndex,
            result.items, reason, shouldCancel)) {
        result.items.clear();
        result.authoritative = false;
        result.reason = reason;
    }
    if (result.authoritative && !validateRead()) { result.items.clear(); result.authoritative = false; }
    for (auto& item : result.items)
        item.logicalPathKey = MakeLogicalPathKey(item.displayPath, capturedCwd, casePolicy);
    ReleaseExplorerViewHandles(view);
    return result;
}

const wchar_t* ExplorerOrderWindowReasonName(ExplorerOrderWindowReason reason) noexcept {
    switch (reason) {
    case ExplorerOrderWindowReason::OrderWindowHit: return L"ORDER_WINDOW_HIT";
    case ExplorerOrderWindowReason::OrderWindowExtend: return L"ORDER_WINDOW_EXTEND";
    default: return L"ORDER_FALLBACK_LOCAL";
    }
}

const wchar_t* ExplorerOrderWindowReasonDetail(ExplorerOrderWindowReason reason) noexcept {
    switch (reason) {
    case ExplorerOrderWindowReason::OrderWindowHit: return L"verified-initial-window";
    case ExplorerOrderWindowReason::OrderWindowExtend: return L"verified-window-extension";
    case ExplorerOrderWindowReason::NoSourceWindow: return L"no-source-window";
    case ExplorerOrderWindowReason::SourceWindowNotFound: return L"source-window-not-found";
    case ExplorerOrderWindowReason::SourceWindowAmbiguous: return L"source-window-ambiguous";
    case ExplorerOrderWindowReason::SourceDirectoryMismatch: return L"source-directory-mismatch";
    case ExplorerOrderWindowReason::CurrentItemMismatch: return L"focused-current-mismatch";
    case ExplorerOrderWindowReason::NoFocusedItem: return L"focused-item-unavailable";
    case ExplorerOrderWindowReason::CurrentItemNotSelected: return L"focused-item-not-selected";
    case ExplorerOrderWindowReason::SortUnavailable: return L"sort-signature-unavailable";
    case ExplorerOrderWindowReason::SortChanged: return L"sort-signature-changed";
    case ExplorerOrderWindowReason::ViewChanged: return L"view-anchor-changed";
    case ExplorerOrderWindowReason::ItemPathUnavailable: return L"item-path-unavailable";
    case ExplorerOrderWindowReason::Cancelled: return L"cancelled";
    case ExplorerOrderWindowReason::ComUnavailable: return L"com-unavailable";
    case ExplorerOrderWindowReason::InvalidRequest: return L"invalid-request";
    }
    return L"unknown";
}

FolderScanSnapshot ScanImageFolderNavigationList(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    BrowseSortMode sortMode,
    const std::function<bool()>& shouldCancel) {
    FolderScanSnapshot result;
    result.requestedPath = currentPath;
    const std::wstring capturedCwd = FullPath(L".");
    const auto capturedPath = MakeLogicalPathKey(currentPath, capturedCwd);
    const std::filesystem::path path(capturedPath.empty() ? currentPath : capturedPath.DisplayPath());
    const std::filesystem::path directory = path.parent_path();
    const auto casePolicy = QueryFolderPathCasePolicy(directory.wstring());
    result.pathCasePolicy = casePolicy;
    result.capturedWorkingDirectory = capturedCwd;
    const auto stemKey = [&](const std::wstring& candidate) {
        const std::filesystem::path value(candidate);
        return MakeLogicalPathKey((value.parent_path() / value.stem()).wstring(), capturedCwd, casePolicy);
    };
    const std::wstring pattern = (directory / L"*").wstring();
    std::vector<std::wstring> all;
    constexpr std::size_t kMaximumIndexedBrowseFiles = 100000u;

    WIN32_FIND_DATAW data{};
    HANDLE search = FindFirstFileExW(
        pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (search == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER) {
        search = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    }
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES) {
            result.scanSucceeded = true;
            result.directoryEnumerationComplete = true;
        }
        else result.errorCode = static_cast<std::uint32_t>(error);
        return result;
    }

    result.scanSucceeded = true;
    do {
        if (shouldCancel && shouldCancel()) {
            result.cancelled = true;
            result.scanSucceeded = false;
            FindClose(search);
            return result;
        }
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        const std::wstring_view fileName(data.cFileName);
        const bool acceptedByName = IsImage(fileName) || IsBrowseDocument(fileName);
        const bool specialRouteCandidate = !acceptedByName &&
            qiewer::integration::MayIncludeInBrowseByExtension(fileName);
        if (!acceptedByName && !specialRouteCandidate) continue;
        std::wstring candidate = (directory / data.cFileName).wstring();
        if (specialRouteCandidate && !qiewer::integration::ShouldIncludeInBrowse(candidate)) continue;
        if (all.size() >= kMaximumIndexedBrowseFiles) {
            result.truncated = true;
            break;
        }
        all.push_back(candidate);
        FolderFileFingerprint fingerprint;
        fingerprint.path = candidate;
        fingerprint.logicalPathKey = MakeLogicalPathKey(candidate, capturedCwd, casePolicy);
        fingerprint.fileSize = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32u) |
            static_cast<std::uint64_t>(data.nFileSizeLow);
        fingerprint.modified = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32u) |
            static_cast<std::uint64_t>(data.ftLastWriteTime.dwLowDateTime);
        fingerprint.created = (static_cast<std::uint64_t>(data.ftCreationTime.dwHighDateTime) << 32u) |
            static_cast<std::uint64_t>(data.ftCreationTime.dwLowDateTime);
        result.fingerprints.push_back(std::move(fingerprint));
    } while (FindNextFileW(search, &data));
    const DWORD enumerationError = result.truncated ? ERROR_NO_MORE_FILES : GetLastError();
    FindClose(search);
    if (enumerationError != ERROR_NO_MORE_FILES) {
        result.scanSucceeded = false;
        result.errorCode = static_cast<std::uint32_t>(enumerationError);
        result.fingerprints.clear();
        return result;
    }
    result.directoryEnumerationComplete = !result.truncated;

    std::unordered_set<LogicalPathKey> rasterStems;
    std::unordered_set<LogicalPathKey> rawStems;
    rasterStems.reserve(all.size());
    rawStems.reserve(all.size());
    // A multi-RAW stem is ambiguous; never pick by enumeration order.
    std::unordered_map<LogicalPathKey, std::size_t> rawCounts;
    rawCounts.reserve(all.size());
    for (const std::wstring& candidate : all) {
        if (IsPreferredRaster(candidate)) rasterStems.insert(stemKey(candidate));
        else if (IsRaw(candidate)) {
            const auto stem = stemKey(candidate);
            rawStems.insert(stem);
            ++rawCounts[stem];
        }
    }
    std::unordered_map<LogicalPathKey, std::wstring> rawByStem;
    rawByStem.reserve(rawStems.size());
    for (const std::wstring& candidate : all) {
        if (IsRaw(candidate) && rasterStems.count(stemKey(candidate)) != 0u &&
            rawCounts.at(stemKey(candidate)) == 1u) {
            rawByStem.emplace(stemKey(candidate), candidate);
        }
    }

    result.files.reserve(all.size() + 1u);
    for (const std::wstring& candidate : all) {
        if (shouldCancel && shouldCancel()) {
            result.cancelled = true;
            result.scanSucceeded = false;
            result.files.clear();
            return result;
        }
        if (preferRasterCompanion && sortMode != BrowseSortMode::FollowExplorer && IsRaw(candidate) &&
            rasterStems.count(stemKey(candidate)) != 0u &&
            rawCounts.at(stemKey(candidate)) == 1u) continue;
        result.files.push_back(candidate);
    }
    if (std::none_of(result.files.begin(), result.files.end(), [&](const std::wstring& item) {
            return MakeLogicalPathKey(item, capturedCwd, casePolicy) == MakeLogicalPathKey(currentPath, capturedCwd, casePolicy);
        })) {
        result.files.push_back(path.wstring());
        result.currentPathInjected = true;
    }

    // The provisional pass must never enter Explorer COM/property handlers. For
    // FollowExplorer, natural order is the deterministic low-latency fallback used
    // by the full scan for large folders. Explicit filesystem-only sort modes can
    // still be honored immediately from the fingerprints collected above.
    if (sortMode == BrowseSortMode::FollowExplorer) SortImagePathsNaturally(result.files);
    else SortImagePathsByMode(result.files, directory.wstring(), sortMode, result.fingerprints, shouldCancel);

    result.sequenceCandidates.assign(result.files.size(), 0u);
    result.assets.reserve(result.files.size());
    for (const std::wstring& display : result.files) {
        PhotoAsset asset;
        asset.displayPath = display;
        asset.casePolicy = casePolicy;
        asset.displayKey = MakeLogicalPathKey(display, capturedCwd, casePolicy);
        const auto raw = rawByStem.find(stemKey(display));
        if (raw != rawByStem.end() && IsPreferredRaster(display)) asset.rawPath = raw->second;
        else if (IsRaw(display)) asset.rawPath = display;
        result.assets.push_back(std::move(asset));
    }
    for (std::size_t index = 0; index < result.files.size(); ++index) {
        if (MakeLogicalPathKey(result.files[index], capturedCwd, casePolicy) == MakeLogicalPathKey(currentPath, capturedCwd, casePolicy)) {
            result.currentIndex = index;
            if (result.currentPathInjected) result.injectedCurrentIndex = index;
            break;
        }
    }
    return result;
}

FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    const std::function<bool()>& shouldCancel) {
    return ScanImageFolder(currentPath, preferRasterCompanion, true, BrowseSortMode::FollowExplorer, shouldCancel);
}

FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    BrowseSortMode sortMode,
    const std::function<bool()>& shouldCancel) {
    return ScanImageFolder(currentPath, preferRasterCompanion, true, sortMode, shouldCancel);
}

FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    bool includeCurrentIfMissing,
    const std::function<bool()>& shouldCancel) {
    return ScanImageFolder(currentPath, preferRasterCompanion, includeCurrentIfMissing, BrowseSortMode::FollowExplorer, shouldCancel);
}

FolderScanSnapshot ScanImageFolder(
    const std::wstring& currentPath,
    bool preferRasterCompanion,
    bool includeCurrentIfMissing,
    BrowseSortMode sortMode,
    const std::function<bool()>& shouldCancel) {
    FolderScanSnapshot result;
    result.requestedPath = currentPath;
    const std::wstring capturedCwd = FullPath(L".");
    const auto capturedPath = MakeLogicalPathKey(currentPath, capturedCwd);
    const std::filesystem::path path(capturedPath.empty() ? currentPath : capturedPath.DisplayPath());
    const std::filesystem::path directory = path.parent_path();
    const auto casePolicy = QueryFolderPathCasePolicy(directory.wstring());
    result.pathCasePolicy = casePolicy;
    result.capturedWorkingDirectory = capturedCwd;
    const auto stemKey = [&](const std::wstring& candidate) {
        const std::size_t nameStart = FileNameOffset(candidate);
        const std::size_t dot = candidate.find_last_of(L'.');
        const std::size_t stemEnd = (dot != std::wstring::npos && dot > nameStart) ? dot : candidate.size();
        return MakeLogicalPathKey(candidate.substr(0u, stemEnd), capturedCwd, casePolicy);
    };
    const std::wstring dirString = directory.wstring();
    std::wstring dirPrefix = dirString;
    if (!dirPrefix.empty() && dirPrefix.back() != L'\\' && dirPrefix.back() != L'/') {
        dirPrefix.push_back(L'\\');
    }
    const std::wstring pattern = dirPrefix + L"*";
    std::vector<std::wstring> all;
    constexpr std::size_t kMaximumIndexedBrowseFiles = 100000u;

    // Fast path: enumerate via GetFileInformationByHandleEx(FileIdBothDirectoryInfo)
    // in 64 KiB batches so NTFS/ReFS directories supply 64-bit FileId, size,
    // creation/write/change timestamps without a per-file CreateFileW open.
    // Reparse points, zero FileIds, or filesystems that reject
    // FileIdBothDirectoryInfo fall back cleanly to QueryFileIdentity / FindFirstFileExW.
    bool enumeratedViaDirHandle = false;
    HANDLE dirHandle = dirString.empty()
        ? INVALID_HANDLE_VALUE
        : CreateFileW(
              dirString.c_str(),
              FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
              nullptr,
              OPEN_EXISTING,
              FILE_FLAG_BACKUP_SEMANTICS,
              nullptr);
    if (dirHandle != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION dirInfo{};
        const bool hasVolumeSerial =
            GetFileInformationByHandle(dirHandle, &dirInfo) != FALSE &&
            dirInfo.dwVolumeSerialNumber != 0u;
        if (hasVolumeSerial) {
            constexpr DWORD kDirInfoBufferBytes = 65536u;
            std::vector<std::uint8_t> dirBuffer(kDirInfoBufferBytes);
            bool firstBatch = true;
            DWORD batchError = ERROR_SUCCESS;
            for (;;) {
                if (shouldCancel && shouldCancel()) {
                    result.cancelled = true;
                    result.scanSucceeded = false;
                    CloseHandle(dirHandle);
                    return result;
                }
                const BOOL ok = GetFileInformationByHandleEx(
                    dirHandle,
                    FileIdBothDirectoryInfo,
                    dirBuffer.data(),
                    kDirInfoBufferBytes);
                if (!ok) {
                    batchError = GetLastError();
                    break;
                }
                if (firstBatch) {
                    enumeratedViaDirHandle = true;
                    result.scanSucceeded = true;
                    firstBatch = false;
                }
                std::size_t offset = 0u;
                bool hitLimit = false;
                for (;;) {
                    if (shouldCancel && shouldCancel()) {
                        result.cancelled = true;
                        result.scanSucceeded = false;
                        CloseHandle(dirHandle);
                        return result;
                    }
                    const auto* entry = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(
                        dirBuffer.data() + offset);
                    if ((entry->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
                        const std::size_t nameChars = entry->FileNameLength / sizeof(wchar_t);
                        const std::wstring_view fileName(entry->FileName, nameChars);
                        const bool acceptedByName = IsImage(fileName) || IsBrowseDocument(fileName);
                        const bool specialRouteCandidate = !acceptedByName &&
                            qiewer::integration::MayIncludeInBrowseByExtension(fileName);
                        if (acceptedByName || specialRouteCandidate) {
                            std::wstring candidate;
                            candidate.reserve(dirPrefix.size() + fileName.size());
                            candidate.append(dirPrefix);
                            candidate.append(fileName);
                            if (!specialRouteCandidate ||
                                qiewer::integration::ShouldIncludeInBrowse(candidate)) {
                                if (all.size() >= kMaximumIndexedBrowseFiles) {
                                    result.truncated = true;
                                    hitLimit = true;
                                    break;
                                }
                                all.push_back(candidate);
                                FolderFileFingerprint fingerprint;
                                fingerprint.path = candidate;
                                fingerprint.logicalPathKey =
                                    MakeLogicalPathKey(candidate, capturedCwd, casePolicy);
                                const std::uint64_t fileIndex =
                                    static_cast<std::uint64_t>(entry->FileId.QuadPart);
                                const bool isReparse =
                                    (entry->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u;
                                if (!isReparse && fileIndex != 0u) {
                                    FileIdentityRecord id;
                                    id.logicalPathKey = fingerprint.logicalPathKey;
                                    id.fileSize = static_cast<std::uint64_t>(entry->EndOfFile.QuadPart);
                                    id.lastWrite.dwLowDateTime = static_cast<DWORD>(entry->LastWriteTime.LowPart);
                                    id.lastWrite.dwHighDateTime = static_cast<DWORD>(entry->LastWriteTime.HighPart);
                                    id.creationTime.dwLowDateTime = static_cast<DWORD>(entry->CreationTime.LowPart);
                                    id.creationTime.dwHighDateTime = static_cast<DWORD>(entry->CreationTime.HighPart);
                                    id.volumeSerialNumber = dirInfo.dwVolumeSerialNumber;
                                    id.fileIndex = fileIndex;
                                    id.changeTime = entry->ChangeTime.QuadPart;
                                    id.hasChangeTime = (entry->ChangeTime.QuadPart != 0);
                                    id.hasStableFileId = true;
                                    id.normalizedPath = id.logicalPathKey.empty()
                                        ? candidate
                                        : id.logicalPathKey.DisplayPath();
                                    id.normalizedPathCanonical = false;
                                    id.valid = true;
                                    fingerprint.identity = std::move(id);
                                } else {
                                    fingerprint.identity = QueryFileIdentity(
                                        candidate, FileIdentityQuerySite::Background, true,
                                        &fingerprint.logicalPathKey);
                                }
                                fingerprint.source = fingerprint.identity.valid
                                    ? FolderFingerprintSource::FullScan
                                    : FolderFingerprintSource::Unverified;
                                fingerprint.fileSize = static_cast<std::uint64_t>(entry->EndOfFile.QuadPart);
                                fingerprint.modified = static_cast<std::uint64_t>(entry->LastWriteTime.QuadPart);
                                fingerprint.created = static_cast<std::uint64_t>(entry->CreationTime.QuadPart);
                                result.fingerprints.push_back(std::move(fingerprint));
                            }
                        }
                    }
                    if (entry->NextEntryOffset == 0u) break;
                    offset += entry->NextEntryOffset;
                    if (offset + offsetof(FILE_ID_BOTH_DIR_INFO, FileName) > kDirInfoBufferBytes) break;
                }
                if (hitLimit) {
                    batchError = ERROR_NO_MORE_FILES;
                    break;
                }
            }
            if (batchError == ERROR_NO_MORE_FILES) {
                enumeratedViaDirHandle = true;
                result.scanSucceeded = true;
                result.directoryEnumerationComplete = !result.truncated;
            } else if (enumeratedViaDirHandle) {
                CloseHandle(dirHandle);
                result.scanSucceeded = false;
                result.errorCode = static_cast<std::uint32_t>(batchError);
                result.files.clear();
                result.fingerprints.clear();
                return result;
            } else {
                all.clear();
                result.fingerprints.clear();
                result.truncated = false;
                result.scanSucceeded = false;
            }
        }
        CloseHandle(dirHandle);
    }

    if (!enumeratedViaDirHandle) {
        WIN32_FIND_DATAW data{};
        HANDLE search = FindFirstFileExW(
            pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (search == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER) {
            search = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
        }
        if (search == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES) {
                result.scanSucceeded = true;
                result.directoryEnumerationComplete = true;
            } else {
                result.errorCode = static_cast<std::uint32_t>(error);
            }
            return result;
        }

        result.scanSucceeded = true;
        do {
            if (shouldCancel && shouldCancel()) {
                result.cancelled = true;
                result.scanSucceeded = false;
                FindClose(search);
                return result;
            }
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                continue;
            }
            const std::wstring_view fileName(data.cFileName);
            const bool acceptedByName = IsImage(fileName) || IsBrowseDocument(fileName);
            const bool specialRouteCandidate = !acceptedByName &&
                qiewer::integration::MayIncludeInBrowseByExtension(fileName);
            if (acceptedByName || specialRouteCandidate) {
                std::wstring candidate;
                candidate.reserve(dirPrefix.size() + fileName.size());
                candidate.append(dirPrefix);
                candidate.append(fileName);
                if (specialRouteCandidate && !qiewer::integration::ShouldIncludeInBrowse(candidate)) continue;
                if (all.size() >= kMaximumIndexedBrowseFiles) {
                    result.truncated = true;
                    break;
                }
                all.push_back(candidate);
                FolderFileFingerprint fingerprint;
                fingerprint.path = candidate;
                fingerprint.logicalPathKey = MakeLogicalPathKey(candidate, capturedCwd, casePolicy);
                fingerprint.identity = QueryFileIdentity(
                    candidate, FileIdentityQuerySite::Background, true, &fingerprint.logicalPathKey);
                fingerprint.source = fingerprint.identity.valid
                    ? FolderFingerprintSource::FullScan
                    : FolderFingerprintSource::Unverified;
                fingerprint.fileSize = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32u) |
                    static_cast<std::uint64_t>(data.nFileSizeLow);
                fingerprint.modified = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32u) |
                    static_cast<std::uint64_t>(data.ftLastWriteTime.dwLowDateTime);
                fingerprint.created = (static_cast<std::uint64_t>(data.ftCreationTime.dwHighDateTime) << 32u) |
                    static_cast<std::uint64_t>(data.ftCreationTime.dwLowDateTime);
                result.fingerprints.push_back(std::move(fingerprint));
            }
        } while (FindNextFileW(search, &data));
        const DWORD enumerationError = result.truncated ? ERROR_NO_MORE_FILES : GetLastError();
        FindClose(search);
        if (enumerationError != ERROR_NO_MORE_FILES) {
            result.scanSucceeded = false;
            result.errorCode = static_cast<std::uint32_t>(enumerationError);
            result.files.clear();
            result.fingerprints.clear();
            return result;
        }
        result.directoryEnumerationComplete = !result.truncated;
    }

    if (shouldCancel && shouldCancel()) {
        result.cancelled = true;
        result.scanSucceeded = false;
        return result;
    }

    // AdvancedPreview PBR capability detection must not rescan the directory on
    // every left/right navigation step. Reuse the filenames already collected by
    // this single background folder scan to prime PreviewCore's O(1) name index.
    qiewer::preview::PrimePbrDirectoryIndex(all);

    // Build RAW/raster companion indexes in the same directory pass. The
    // preference controls whether the RAW entry is browsed separately; the
    // relationship remains available for opening/processing and paired actions.
    std::unordered_set<LogicalPathKey> rasterStems;
    std::unordered_set<LogicalPathKey> rawStems;
    rasterStems.reserve(all.size());
    rawStems.reserve(all.size());
    // A multi-RAW stem is ambiguous; never pick by enumeration order.
    std::unordered_map<LogicalPathKey, std::size_t> rawCounts;
    rawCounts.reserve(all.size());
    for (const std::wstring& candidate : all) {
        if (shouldCancel && shouldCancel()) {
            result.cancelled = true;
            result.scanSucceeded = false;
            return result;
        }
        if (IsPreferredRaster(candidate)) rasterStems.insert(stemKey(candidate));
        else if (IsRaw(candidate)) {
            const auto stem = stemKey(candidate);
            rawStems.insert(stem);
            ++rawCounts[stem];
        }
    }
    const auto rasterRank = [](const std::wstring& candidate) {
        const std::wstring extension = ToLower(std::filesystem::path(candidate).extension().wstring());
        if (extension == L".jpg" || extension == L".jpeg") return 0;
        if (extension == L".png") return 1;
        if (extension == L".webp") return 2;
        return 3;
    };
    std::unordered_map<LogicalPathKey, std::wstring> bestRasterByStem;
    std::unordered_map<LogicalPathKey, std::wstring> rawByStem;
    bestRasterByStem.reserve(rasterStems.size());
    rawByStem.reserve(rawStems.size());
    result.rawRasterCompanionPaths.reserve(std::min(rasterStems.size(), rawStems.size()));
    for (const std::wstring& candidate : all) {
        const LogicalPathKey stem = stemKey(candidate);
        if (IsPreferredRaster(candidate) && rawStems.count(stem) != 0u && rawCounts.at(stem) == 1u) {
            result.rawRasterCompanionPaths.push_back(candidate);
            const auto existing = bestRasterByStem.find(stem);
            if (existing == bestRasterByStem.end() ||
                rasterRank(candidate) < rasterRank(existing->second)) {
                bestRasterByStem[stem] = candidate;
            }
        } else if (IsRaw(candidate) && rasterStems.count(stem) != 0u && rawCounts.at(stem) == 1u) {
            rawByStem.emplace(stem, candidate);
        }
    }

    result.files.reserve(all.size() + 1);
    for (const std::wstring& candidate : all) {
        if (shouldCancel && shouldCancel()) {
            result.cancelled = true;
            result.scanSucceeded = false;
            result.files.clear();
            return result;
        }
        if (preferRasterCompanion && sortMode != BrowseSortMode::FollowExplorer && IsRaw(candidate) &&
            rasterStems.count(stemKey(candidate)) != 0u &&
            rawCounts.at(stemKey(candidate)) == 1u) {
            continue;
        }
        result.files.push_back(candidate);
    }
    if (includeCurrentIfMissing) {
        const auto currentKey = MakeLogicalPathKey(currentPath, capturedCwd, casePolicy);
        if (std::none_of(result.files.begin(), result.files.end(), [&](const std::wstring& item) {
                return MakeLogicalPathKey(item, capturedCwd, casePolicy) == currentKey;
            })) {
            result.files.push_back(path.wstring());
            result.currentPathInjected = true;
        }
    }

    if (shouldCancel && shouldCancel()) {
        result.cancelled = true;
        result.scanSucceeded = false;
        result.files.clear();
        return result;
    }
    SortImagePathsByMode(result.files, directory.wstring(), sortMode, result.fingerprints, shouldCancel);

    // Pre-index sequence availability while already off the UI thread. A file is
    // a candidate when at least one numeric token has an immediately adjacent
    // number with the same extension/prefix/suffix. That is exactly the minimum
    // condition DetectImageSequence() needs to produce more than one frame.
    result.sequenceCandidates = IndexFolderSequenceCandidates(result.files, shouldCancel);
    if (!result.files.empty() && result.sequenceCandidates.empty()) {
        result.cancelled = true;
        result.scanSucceeded = false;
        result.files.clear();
        return result;
    }

    std::unordered_map<LogicalPathKey, const FolderFileFingerprint*> fingerprintIndex;
    fingerprintIndex.reserve(result.fingerprints.size());
    for (const auto& fingerprint : result.fingerprints)
        fingerprintIndex.emplace(fingerprint.logicalPathKey, &fingerprint);
    result.assets.reserve(result.files.size());
    for (const std::wstring& display : result.files) {
        PhotoAsset asset;
        asset.displayPath = display;
        asset.casePolicy = casePolicy;
        asset.displayKey = MakeLogicalPathKey(display, capturedCwd, casePolicy);
        const LogicalPathKey stem = stemKey(display);
        const auto raw = rawByStem.find(stem);
        if (raw != rawByStem.end() && IsPreferredRaster(display)) {
            asset.rawPath = raw->second;
        } else if (IsRaw(display)) {
            asset.rawPath = display;
        }
        if (!asset.rawPath.empty() && asset.rawPath != display) {
            const auto displayFingerprint = fingerprintIndex.find(asset.displayKey);
            const auto rawKey = MakeLogicalPathKey(asset.rawPath, capturedCwd, casePolicy);
            const auto rawFingerprint = fingerprintIndex.find(rawKey);
            if (displayFingerprint != fingerprintIndex.end()) asset.displayIdentity = displayFingerprint->second->identity;
            if (rawFingerprint != fingerprintIndex.end()) asset.rawIdentity = rawFingerprint->second->identity;
        }
        result.assets.push_back(std::move(asset));
    }

    for (std::size_t index = 0; index < result.files.size(); ++index) {
        if (MakeLogicalPathKey(result.files[index], capturedCwd, casePolicy) == MakeLogicalPathKey(currentPath, capturedCwd, casePolicy)) {
            result.currentIndex = index;
            if (result.currentPathInjected) result.injectedCurrentIndex = index;
            break;
        }
    }
    return result;
}

SequenceDetection DetectImageSequence(
    const std::vector<std::wstring>& files,
    const std::wstring& currentPath) {
    SequenceDetection best;
    if (files.empty() || currentPath.empty()) {
        return best;
    }
    const std::filesystem::path currentFile(currentPath);
    const std::wstring currentStem = currentFile.stem().wstring();
    const std::wstring currentExtension = ToLower(currentFile.extension().wstring());
    if (!qiewer::integration::ShouldRunSequenceDetection(currentPath)) return best;
    const std::vector<DigitRun> runs = FindDigitRuns(currentStem);
    if (runs.empty()) {
        return best;
    }

    // Mature sequence viewers normally prefer the final numeric token. Evaluate
    // right-to-left, while still allowing an earlier token to win when it creates
    // a substantially longer contiguous sequence.
    int bestScore = -1;
    for (std::size_t reverseIndex = 0; reverseIndex < runs.size(); ++reverseIndex) {
        const DigitRun& run = runs[runs.size() - 1 - reverseIndex];
        const std::wstring prefix = currentStem.substr(0, run.start);
        const std::wstring suffix = currentStem.substr(run.start + run.length);
        std::uint64_t currentNumber = 0;
        if (!ParseNumber(currentStem.substr(run.start, run.length), currentNumber)) {
            continue;
        }

        struct Match {
            std::wstring path;
            std::size_t digits = 0;
        };
        std::unordered_map<std::uint64_t, Match> matches;
        for (const std::wstring& candidatePath : files) {
            const std::filesystem::path candidate(candidatePath);
            if (!EqualInsensitive(ToLower(candidate.extension().wstring()), currentExtension)) {
                continue;
            }
            const std::wstring stem = candidate.stem().wstring();
            if (stem.size() < prefix.size() + suffix.size() + 1 ||
                !EqualInsensitive(stem.substr(0, prefix.size()), prefix)) {
                continue;
            }
            if (!suffix.empty()) {
                if (stem.size() < suffix.size() ||
                    !EqualInsensitive(stem.substr(stem.size() - suffix.size()), suffix)) {
                    continue;
                }
            }
            const std::size_t numberStart = prefix.size();
            const std::size_t numberLength = stem.size() - prefix.size() - suffix.size();
            const std::wstring digits = stem.substr(numberStart, numberLength);
            std::uint64_t number = 0;
            if (!ParseNumber(digits, number)) {
                continue;
            }
            auto found = matches.find(number);
            if (found == matches.end() || numberLength > found->second.digits) {
                matches[number] = Match{candidatePath, numberLength};
            }
        }
        matches[currentNumber] = Match{currentPath, run.length};
        if (matches.size() < 2) {
            continue;
        }

        std::uint64_t first = currentNumber;
        while (first > 0 && matches.find(first - 1) != matches.end()) {
            --first;
        }
        std::uint64_t last = currentNumber;
        while (last < std::numeric_limits<std::uint64_t>::max() && matches.find(last + 1) != matches.end()) {
            ++last;
        }

        SequenceDetection candidate;
        candidate.prefix = prefix;
        candidate.suffix = suffix;
        candidate.minimumDigits = std::numeric_limits<std::size_t>::max();
        candidate.maximumDigits = 0;
        for (std::uint64_t number = first;; ++number) {
            const auto found = matches.find(number);
            if (found == matches.end()) {
                break;
            }
            candidate.frames.push_back(found->second.path);
            candidate.frameNumbers.push_back(number);
            candidate.minimumDigits = std::min(candidate.minimumDigits, found->second.digits);
            candidate.maximumDigits = std::max(candidate.maximumDigits, found->second.digits);
            if (number == currentNumber) {
                candidate.currentIndex = candidate.frames.size() - 1;
            }
            if (number == last || number == std::numeric_limits<std::uint64_t>::max()) {
                break;
            }
        }
        if (candidate.frames.size() < 2) {
            continue;
        }

        const int lastRunBonus = reverseIndex == 0
            ? 1000
            : std::max(0, 200 - static_cast<int>(reverseIndex) * 40);
        const int score = static_cast<int>(candidate.frames.size() * 100) + lastRunBonus;
        if (score > bestScore) {
            bestScore = score;
            best = std::move(candidate);
        }
    }
    return best;
}

}  // namespace fasticc
