#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

// This test deliberately includes the production translation unit, but every
// registry entry point is redirected to the in-memory implementation below.
// Nothing in this test can open or mutate the host registry.
namespace qiewer_thumbnail_registration_test {

enum class Hive {
    CurrentUser,
    LocalMachine,
    ClassesRoot,
};

struct RegistryValue final {
    std::wstring name;
    DWORD type = 0;
    std::vector<BYTE> data;
};

struct RegistryNode final {
    Hive hive = Hive::CurrentUser;
    std::wstring path;
    std::vector<RegistryValue> values;
};

struct OpenKey final {
    Hive hive = Hive::CurrentUser;
    std::wstring path;
};

struct Registry final {
    std::vector<RegistryNode> nodes;
    std::vector<std::unique_ptr<OpenKey>> handles;
    std::wstring failSetPath;
    unsigned int failedWrites = 0u;

    void Reset() {
        nodes.clear();
        handles.clear();
        failSetPath.clear();
        failedWrites = 0u;
    }
};

Registry& State() {
    static Registry registry;
    return registry;
}

std::wstring Fold(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
    return value;
}

std::wstring NormalizePath(std::wstring value) {
    std::replace(value.begin(), value.end(), L'/', L'\\');
    while (value.size() > 1u && value.back() == L'\\') value.pop_back();
    return value;
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    return Fold(NormalizePath(left)) == Fold(NormalizePath(right));
}

bool RootHive(HKEY key, Hive& hive) {
    if (key == HKEY_CURRENT_USER) {
        hive = Hive::CurrentUser;
        return true;
    }
    if (key == HKEY_LOCAL_MACHINE) {
        hive = Hive::LocalMachine;
        return true;
    }
    if (key == HKEY_CLASSES_ROOT) {
        hive = Hive::ClassesRoot;
        return true;
    }
    return false;
}

std::wstring JoinPath(const std::wstring& base, LPCWSTR child) {
    if (!child || !*child) return NormalizePath(base);
    if (base.empty()) return NormalizePath(child);
    return NormalizePath(base + L"\\" + child);
}

bool ResolveKey(HKEY key, Hive& hive, std::wstring& path) {
    if (RootHive(key, hive)) {
        path.clear();
        return true;
    }
    for (const auto& handle : State().handles) {
        if (reinterpret_cast<HKEY>(handle.get()) == key) {
            hive = handle->hive;
            path = handle->path;
            return true;
        }
    }
    return false;
}

RegistryNode* FindNode(Hive hive, const std::wstring& path) {
    for (auto& node : State().nodes) {
        if (node.hive == hive && SamePath(node.path, path)) return &node;
    }
    return nullptr;
}

RegistryNode& EnsureNode(Hive hive, const std::wstring& path) {
    const std::wstring normalized = NormalizePath(path);
    if (RegistryNode* existing = FindNode(hive, normalized)) return *existing;
    State().nodes.push_back(RegistryNode{hive, normalized, {}});
    return State().nodes.back();
}

RegistryValue* FindValue(RegistryNode& node, LPCWSTR valueName) {
    const std::wstring requested = valueName ? valueName : L"";
    for (auto& value : node.values) {
        if (SamePath(value.name, requested)) return &value;
    }
    return nullptr;
}

const RegistryValue* FindValue(const RegistryNode& node, LPCWSTR valueName) {
    const std::wstring requested = valueName ? valueName : L"";
    for (const auto& value : node.values) {
        if (SamePath(value.name, requested)) return &value;
    }
    return nullptr;
}

void StoreValue(Hive hive, const std::wstring& path, LPCWSTR valueName,
    DWORD type, const BYTE* data, DWORD bytes) {
    RegistryNode& node = EnsureNode(hive, path);
    RegistryValue* value = FindValue(node, valueName);
    if (!value) {
        node.values.push_back(RegistryValue{});
        value = &node.values.back();
        value->name = valueName ? valueName : L"";
    }
    value->type = type;
    value->data.clear();
    if (bytes != 0u) value->data.assign(data, data + bytes);
}

void StoreString(Hive hive, const std::wstring& path, LPCWSTR valueName,
    const std::wstring& value) {
    const DWORD bytes = static_cast<DWORD>((value.size() + 1u) * sizeof(wchar_t));
    std::vector<BYTE> encoded(bytes, 0u);
    std::memcpy(encoded.data(), value.c_str(), bytes);
    StoreValue(hive, path, valueName, REG_SZ, encoded.data(), bytes);
}

bool ReadString(Hive hive, const std::wstring& path, LPCWSTR valueName,
    std::wstring& value) {
    value.clear();
    const RegistryNode* node = FindNode(hive, path);
    const RegistryValue* entry = node ? FindValue(*node, valueName) : nullptr;
    if (!entry || (entry->type != REG_SZ && entry->type != REG_EXPAND_SZ) ||
        entry->data.size() % sizeof(wchar_t) != 0u) return false;
    value.resize(entry->data.size() / sizeof(wchar_t));
    if (!entry->data.empty()) {
        std::memcpy(value.data(), entry->data.data(), entry->data.size());
    }
    if (!value.empty() && value.back() == L'\0') value.pop_back();
    return true;
}

bool HasNode(Hive hive, const std::wstring& path) {
    return FindNode(hive, path) != nullptr;
}

bool HasValue(Hive hive, const std::wstring& path, LPCWSTR valueName) {
    const RegistryNode* node = FindNode(hive, path);
    return node && FindValue(*node, valueName);
}

HKEY NewHandle(Hive hive, const std::wstring& path) {
    auto handle = std::make_unique<OpenKey>();
    handle->hive = hive;
    handle->path = path;
    HKEY result = reinterpret_cast<HKEY>(handle.get());
    State().handles.push_back(std::move(handle));
    return result;
}

LSTATUS WINAPI MockRegOpenKeyExW(HKEY key, LPCWSTR subKey, DWORD, REGSAM,
    PHKEY result) {
    if (!result) return ERROR_INVALID_PARAMETER;
    *result = nullptr;
    Hive hive = Hive::CurrentUser;
    std::wstring base;
    if (!ResolveKey(key, hive, base)) return ERROR_INVALID_HANDLE;
    const std::wstring path = JoinPath(base, subKey);
    if (!FindNode(hive, path)) return ERROR_FILE_NOT_FOUND;
    *result = NewHandle(hive, path);
    return ERROR_SUCCESS;
}

LSTATUS WINAPI MockRegCreateKeyExW(HKEY key, LPCWSTR subKey, DWORD, LPWSTR,
    DWORD, REGSAM, const LPSECURITY_ATTRIBUTES, PHKEY result, LPDWORD disposition) {
    if (!result) return ERROR_INVALID_PARAMETER;
    *result = nullptr;
    Hive hive = Hive::CurrentUser;
    std::wstring base;
    if (!ResolveKey(key, hive, base)) return ERROR_INVALID_HANDLE;
    const std::wstring path = JoinPath(base, subKey);
    const bool existed = FindNode(hive, path) != nullptr;
    EnsureNode(hive, path);
    if (disposition) *disposition = existed ? REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY;
    *result = NewHandle(hive, path);
    return ERROR_SUCCESS;
}

LSTATUS WINAPI MockRegQueryValueExW(HKEY key, LPCWSTR valueName, LPDWORD,
    LPDWORD type, LPBYTE data, LPDWORD bytes) {
    if (!bytes) return ERROR_INVALID_PARAMETER;
    Hive hive = Hive::CurrentUser;
    std::wstring path;
    if (!ResolveKey(key, hive, path)) return ERROR_INVALID_HANDLE;
    const RegistryNode* node = FindNode(hive, path);
    const RegistryValue* value = node ? FindValue(*node, valueName) : nullptr;
    if (!value) return ERROR_FILE_NOT_FOUND;
    if (type) *type = value->type;
    const DWORD required = static_cast<DWORD>(value->data.size());
    if (!data) {
        *bytes = required;
        return ERROR_SUCCESS;
    }
    if (*bytes < required) {
        *bytes = required;
        return ERROR_MORE_DATA;
    }
    if (required != 0u) std::memcpy(data, value->data.data(), required);
    *bytes = required;
    return ERROR_SUCCESS;
}

LSTATUS WINAPI MockRegSetValueExW(HKEY key, LPCWSTR valueName, DWORD, DWORD type,
    const BYTE* data, DWORD bytes) {
    Hive hive = Hive::CurrentUser;
    std::wstring path;
    if (!ResolveKey(key, hive, path)) return ERROR_INVALID_HANDLE;
    if (State().failSetPath.size() != 0u && SamePath(path, State().failSetPath)) {
        ++State().failedWrites;
        return ERROR_ACCESS_DENIED;
    }
    if (bytes != 0u && !data) return ERROR_INVALID_PARAMETER;
    StoreValue(hive, path, valueName, type, data, bytes);
    return ERROR_SUCCESS;
}

LSTATUS WINAPI MockRegDeleteValueW(HKEY key, LPCWSTR valueName) {
    Hive hive = Hive::CurrentUser;
    std::wstring path;
    if (!ResolveKey(key, hive, path)) return ERROR_INVALID_HANDLE;
    RegistryNode* node = FindNode(hive, path);
    if (!node) return ERROR_FILE_NOT_FOUND;
    const std::wstring requested = valueName ? valueName : L"";
    for (auto iterator = node->values.begin(); iterator != node->values.end(); ++iterator) {
        if (SamePath(iterator->name, requested)) {
            node->values.erase(iterator);
            return ERROR_SUCCESS;
        }
    }
    return ERROR_FILE_NOT_FOUND;
}

LSTATUS WINAPI MockRegDeleteTreeW(HKEY key, LPCWSTR subKey) {
    Hive hive = Hive::CurrentUser;
    std::wstring base;
    if (!ResolveKey(key, hive, base)) return ERROR_INVALID_HANDLE;
    const std::wstring path = JoinPath(base, subKey);
    const std::wstring prefix = NormalizePath(path) + L"\\";
    bool removed = false;
    auto& nodes = State().nodes;
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](const RegistryNode& node) {
        const bool match = node.hive == hive &&
            (SamePath(node.path, path) ||
             (node.path.size() > prefix.size() &&
              Fold(node.path.substr(0u, prefix.size())) == Fold(prefix)));
        removed = removed || match;
        return match;
    }), nodes.end());
    return removed ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}

LSTATUS WINAPI MockRegCloseKey(HKEY key) {
    Hive root = Hive::CurrentUser;
    if (RootHive(key, root)) return ERROR_SUCCESS;
    auto& handles = State().handles;
    const auto iterator = std::find_if(handles.begin(), handles.end(),
        [&](const std::unique_ptr<OpenKey>& handle) {
            return reinterpret_cast<HKEY>(handle.get()) == key;
        });
    if (iterator == handles.end()) return ERROR_INVALID_HANDLE;
    handles.erase(iterator);
    return ERROR_SUCCESS;
}

LSTATUS WINAPI MockRegGetValueW(HKEY key, LPCWSTR subKey, LPCWSTR valueName, DWORD,
    LPDWORD type, PVOID data, LPDWORD bytes) {
    Hive hive = Hive::CurrentUser;
    std::wstring base;
    if (!ResolveKey(key, hive, base)) return ERROR_INVALID_HANDLE;
    const std::wstring path = JoinPath(base, subKey);
    const RegistryNode* node = FindNode(hive, path);
    const RegistryValue* value = node ? FindValue(*node, valueName) : nullptr;
    if (!value || !bytes) return ERROR_FILE_NOT_FOUND;
    if (type) *type = value->type;
    const DWORD required = static_cast<DWORD>(value->data.size());
    if (!data) {
        *bytes = required;
        return ERROR_SUCCESS;
    }
    if (*bytes < required) {
        *bytes = required;
        return ERROR_MORE_DATA;
    }
    if (required != 0u) std::memcpy(data, value->data.data(), required);
    *bytes = required;
    return ERROR_SUCCESS;
}

DWORD WINAPI MockGetModuleFileNameW(HMODULE, LPWSTR buffer, DWORD size) {
    constexpr wchar_t kModule[] = L"C:\\QiewerIsolation\\Qiewer.exe";
    const std::size_t length = std::wcslen(kModule);
    if (!buffer || size == 0u) return 0u;
    if (length >= size) {
        std::wmemcpy(buffer, kModule, size);
        return size;
    }
    std::wmemcpy(buffer, kModule, length + 1u);
    return static_cast<DWORD>(length);
}

DWORD WINAPI MockGetFileAttributesW(LPCWSTR path) {
    return path && *path ? FILE_ATTRIBUTE_NORMAL : INVALID_FILE_ATTRIBUTES;
}

DWORD WINAPI MockGetFullPathNameW(LPCWSTR path, DWORD size, LPWSTR buffer,
    LPWSTR* filePart) {
    if (!path || !buffer || size == 0u) return 0u;
    const std::wstring normalized = NormalizePath(path);
    const std::size_t length = normalized.size();
    if (length >= size) {
        std::wmemcpy(buffer, normalized.c_str(), size - 1u);
        buffer[size - 1u] = L'\0';
        if (filePart) *filePart = nullptr;
        return static_cast<DWORD>(length + 1u);
    }
    std::wmemcpy(buffer, normalized.c_str(), length + 1u);
    if (filePart) {
        const std::size_t slash = normalized.find_last_of(L'\\');
        *filePart = slash == std::wstring::npos
            ? buffer : buffer + slash + 1u;
    }
    return static_cast<DWORD>(length);
}

}  // namespace qiewer_thumbnail_registration_test

#define RegOpenKeyExW qiewer_thumbnail_registration_test::MockRegOpenKeyExW
#define RegCreateKeyExW qiewer_thumbnail_registration_test::MockRegCreateKeyExW
#define RegQueryValueExW qiewer_thumbnail_registration_test::MockRegQueryValueExW
#define RegSetValueExW qiewer_thumbnail_registration_test::MockRegSetValueExW
#define RegDeleteValueW qiewer_thumbnail_registration_test::MockRegDeleteValueW
#define RegDeleteTreeW qiewer_thumbnail_registration_test::MockRegDeleteTreeW
#define RegCloseKey qiewer_thumbnail_registration_test::MockRegCloseKey
#define RegGetValueW qiewer_thumbnail_registration_test::MockRegGetValueW
#define GetModuleFileNameW qiewer_thumbnail_registration_test::MockGetModuleFileNameW
#define GetFileAttributesW qiewer_thumbnail_registration_test::MockGetFileAttributesW
#define GetFullPathNameW qiewer_thumbnail_registration_test::MockGetFullPathNameW
#include "../../src/thumbnail_registration.cpp"
#undef GetFullPathNameW
#undef GetFileAttributesW
#undef GetModuleFileNameW
#undef RegGetValueW
#undef RegCloseKey
#undef RegDeleteTreeW
#undef RegDeleteValueW
#undef RegSetValueExW
#undef RegQueryValueExW
#undef RegCreateKeyExW
#undef RegOpenKeyExW

namespace {

using qiewer_thumbnail_registration_test::Hive;
using qiewer_thumbnail_registration_test::HasNode;
using qiewer_thumbnail_registration_test::HasValue;
using qiewer_thumbnail_registration_test::ReadString;
using qiewer_thumbnail_registration_test::State;
using qiewer_thumbnail_registration_test::StoreString;

constexpr wchar_t kDirectHandlerId[] = L"{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kProviderClsid[] = L"{ACC2EEBE-219F-4BD4-871C-B2F57AEB2B61}";
constexpr wchar_t kFakeProviderDll[] = L"C:\\QiewerIsolation\\QiewerThumbnail.dll";

std::wstring DirectOverlayPath(const std::wstring& extension) {
    return L"Software\\Classes\\" + extension;
}

std::wstring SystemOverlayPath(const std::wstring& extension) {
    return L"Software\\Classes\\SystemFileAssociations\\" + extension;
}

std::wstring UserChoicePath(const std::wstring& extension) {
    return L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" +
        extension + L"\\UserChoice";
}

std::wstring TakeoverBackupPath(const std::wstring& extension) {
    return L"Software\\Qiewer\\ThumbnailTakeoverBackup\\" + extension;
}

void SeedClassRegistration() {
    StoreString(Hive::ClassesRoot,
        L"CLSID\\" + std::wstring(kProviderClsid) + L"\\InprocServer32",
        nullptr, kFakeProviderDll);
    StoreString(Hive::ClassesRoot,
        L"CLSID\\" + std::wstring(kProviderClsid) + L"\\InprocServer32",
        L"ThreadingModel", L"Apartment");
    StoreString(Hive::ClassesRoot,
        L"CLSID\\" + std::wstring(kProviderClsid) + L"\\InprocServer32",
        L"QiewerThumbnailVersion", fasticc::thumbnail_versions::kShellProvider);
}

void ResetRegistry() {
    State().Reset();
    SeedClassRegistration();
}

void AssertOverlay(Hive hive, const std::wstring& path, const std::wstring& expected) {
    std::wstring actual;
    if (!ReadString(hive, path, L"TypeOverlay", actual) || actual != expected) {
        std::abort();
    }
}

void AssertMissingOverlay(Hive hive, const std::wstring& path) {
    std::wstring actual;
    if (ReadString(hive, path, L"TypeOverlay", actual)) std::abort();
}

void TestHdrAndPicOverlayOwnership() {
    for (const std::wstring extension : {L".hdr", L".pic"}) {
        const std::wstring direct = DirectOverlayPath(extension);
        const std::wstring system = SystemOverlayPath(extension);
        const std::wstring userChoice = UserChoicePath(extension);
        const std::wstring backup = TakeoverBackupPath(extension);

        // A real third-party default owns a non-empty overlay. Synchronization
        // must leave both the direct and SystemFileAssociations values intact.
        ResetRegistry();
        StoreString(Hive::CurrentUser, userChoice, L"ProgId", L"ThirdParty.Image");
        StoreString(Hive::CurrentUser, direct, L"TypeOverlay", L"ThirdPartyOverlay");
        StoreString(Hive::CurrentUser, system, L"TypeOverlay", L"ThirdPartyOverlay");
        bool changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || changed) {
            std::abort();
        }
        AssertOverlay(Hive::CurrentUser, direct, L"ThirdPartyOverlay");
        AssertOverlay(Hive::CurrentUser, system, L"ThirdPartyOverlay");
        if (HasNode(Hive::CurrentUser, backup)) std::abort();

        // Without a default application, an already non-empty overlay is still
        // external state and must not be replaced or claimed by Qiewer.
        ResetRegistry();
        StoreString(Hive::CurrentUser, direct, L"TypeOverlay", L"ThirdPartyOverlay");
        StoreString(Hive::CurrentUser, system, L"TypeOverlay", L"ThirdPartyOverlay");
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || changed) {
            std::abort();
        }
        AssertOverlay(Hive::CurrentUser, direct, L"ThirdPartyOverlay");
        AssertOverlay(Hive::CurrentUser, system, L"ThirdPartyOverlay");
        if (HasNode(Hive::CurrentUser, backup)) std::abort();

        // An existing empty value was not written by this invocation. It must
        // not create ownership evidence that a later restore could misapply.
        ResetRegistry();
        StoreString(Hive::CurrentUser, direct, L"TypeOverlay", L"");
        StoreString(Hive::CurrentUser, system, L"TypeOverlay", L"");
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || changed) {
            std::abort();
        }
        AssertOverlay(Hive::CurrentUser, direct, L"");
        AssertOverlay(Hive::CurrentUser, system, L"");
        if (HasNode(Hive::CurrentUser, backup)) std::abort();

        // A missing value is suppressed with an explicit ownership record, then
        // restored and released when a real default application appears.
        ResetRegistry();
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || !changed) {
            std::abort();
        }
        AssertOverlay(Hive::CurrentUser, direct, L"");
        AssertOverlay(Hive::CurrentUser, system, L"");
        if (!HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectCaptured") ||
            !HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemCaptured")) std::abort();

        StoreString(Hive::CurrentUser, userChoice, L"ProgId", L"ThirdParty.Image");
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || !changed) {
            std::abort();
        }
        AssertMissingOverlay(Hive::CurrentUser, direct);
        AssertMissingOverlay(Hive::CurrentUser, system);
        if (HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectCaptured") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectHadPrevious") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectPreviousValue") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemCaptured") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemHadPrevious") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemPreviousValue")) std::abort();
    }
}

void TestProgIdWriteFailuresDoNotForceTakeover() {
    const std::vector<std::wstring> cases = {L".psd", L".psb", L".ai", L".pdf"};
    for (const std::wstring& extension : cases) {
        ResetRegistry();
        const std::wstring progId = extension == L".psd" || extension == L".psb"
            ? L"Software\\Classes\\Qiewer.PSD\\ShellEx\\" + std::wstring(kDirectHandlerId)
            : extension == L".ai"
                ? L"Software\\Classes\\Qiewer.AI\\ShellEx\\" + std::wstring(kDirectHandlerId)
                : L"Software\\Classes\\Qiewer.PDF\\ShellEx\\" + std::wstring(kDirectHandlerId);
        State().failSetPath = progId;
        if (fasticc::SetThumbnailFormatEnabled(extension, true, false)) std::abort();
        if (State().failedWrites != 1u) std::abort();

        // The failed ProgID write is allowed to leave its own empty key, but no
        // extension takeover or backup key may have been created afterward.
        if (HasNode(Hive::CurrentUser,
                L"Software\\Classes\\" + extension + L"\\ShellEx\\" + kDirectHandlerId) ||
            HasNode(Hive::CurrentUser,
                L"Software\\Classes\\SystemFileAssociations\\" + extension +
                    L"\\ShellEx\\" + kDirectHandlerId) ||
            HasNode(Hive::CurrentUser, TakeoverBackupPath(extension))) std::abort();
    }
}

}  // namespace

int main() {
    TestHdrAndPicOverlayOwnership();
    TestProgIdWriteFailuresDoNotForceTakeover();
    return 0;
}
