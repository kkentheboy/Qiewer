#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <cwchar>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// This test deliberately includes the production translation unit, but every
// registry entry point is redirected to the in-memory implementation below.
// Nothing in this test can open or mutate the host registry.
namespace qiewer_thumbnail_registration_test {

[[noreturn]] void Fail(int line) {
    std::fprintf(stderr, "thumbnail registration assertion failed at line %d\n", line);
    std::abort();
}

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
    std::wstring missingFilePath;
    std::wstring directoryFilePath;
    unsigned int failedWrites = 0u;

    void Reset() {
        nodes.clear();
        handles.clear();
        failSetPath.clear();
        missingFilePath.clear();
        directoryFilePath.clear();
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

void StoreTypedString(Hive hive, const std::wstring& path, LPCWSTR valueName,
    DWORD type, const std::wstring& value) {
    const DWORD bytes = static_cast<DWORD>((value.size() + 1u) * sizeof(wchar_t));
    std::vector<BYTE> encoded(bytes, 0u);
    std::memcpy(encoded.data(), value.c_str(), bytes);
    StoreValue(hive, path, valueName, type, encoded.data(), bytes);
}

void StoreDwordValue(Hive hive, const std::wstring& path, LPCWSTR valueName,
    DWORD value) {
    StoreValue(hive, path, valueName, REG_DWORD,
        reinterpret_cast<const BYTE*>(&value), sizeof(value));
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

DWORD ValueType(Hive hive, const std::wstring& path, LPCWSTR valueName) {
    const RegistryNode* node = FindNode(hive, path);
    const RegistryValue* value = node ? FindValue(*node, valueName) : nullptr;
    return value ? value->type : 0u;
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
    if (!path || !*path) return INVALID_FILE_ATTRIBUTES;
    if (!State().missingFilePath.empty() &&
        SamePath(path, State().missingFilePath)) {
        return INVALID_FILE_ATTRIBUTES;
    }
    if (!State().directoryFilePath.empty() &&
        SamePath(path, State().directoryFilePath)) {
        return FILE_ATTRIBUTE_DIRECTORY;
    }
    return FILE_ATTRIBUTE_NORMAL;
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
using qiewer_thumbnail_registration_test::StoreDwordValue;
using qiewer_thumbnail_registration_test::StoreString;
using qiewer_thumbnail_registration_test::StoreTypedString;
using qiewer_thumbnail_registration_test::ValueType;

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

std::wstring ProgIdCommandPath(const std::wstring& progId) {
    return progId + L"\\shell\\open\\command";
}

std::wstring PsbSfaPath() {
    return SystemOverlayPath(L".psb");
}

constexpr wchar_t kPhotoshopProgId[] = L"Photoshop.PSBFile";
constexpr wchar_t kPhotoshopExecutable[] =
    L"C:\\Program Files\\Adobe\\Adobe Photoshop CC 2019\\Photoshop.exe";
constexpr wchar_t kDerivedPhotoshopOverlay[] =
    L"C:\\Program Files\\Adobe\\Adobe Photoshop CC 2019\\Photoshop.exe,1";
constexpr wchar_t kPsbCaptured[] = L"PsbPhotoshopOverlayCaptured";
constexpr wchar_t kPsbHadPrevious[] = L"PsbPhotoshopOverlayHadPrevious";
constexpr wchar_t kPsbPreviousRaw[] = L"PsbPhotoshopOverlayPreviousRaw";
constexpr wchar_t kPsbDerivedValue[] = L"PsbPhotoshopOverlayDerivedValue";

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
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
}

void AssertStringValue(Hive hive, const std::wstring& path, LPCWSTR valueName,
    const std::wstring& expected) {
    std::wstring actual;
    if (!ReadString(hive, path, valueName, actual) || actual != expected) {
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
}

void AssertMissingOverlayAt(Hive hive, const std::wstring& path, int line) {
    std::wstring actual;
    if (ReadString(hive, path, L"TypeOverlay", actual)) qiewer_thumbnail_registration_test::Fail(line);
}

#define AssertMissingOverlay(hive, path) AssertMissingOverlayAt(hive, path, __LINE__)

void AssertValueType(Hive hive, const std::wstring& path, LPCWSTR valueName,
    DWORD expected) {
    if (ValueType(hive, path, valueName) != expected) qiewer_thumbnail_registration_test::Fail(__LINE__);
}

std::wstring PhotoshopCommand(const std::wstring& executable) {
    return std::wstring(L"\"") + executable + L"\" \"%1\"";
}

void SeedPsbClassDefault() {
    StoreString(Hive::ClassesRoot, L".psb", nullptr, kPhotoshopProgId);
}

void SeedDirectPsbPhotoshopCommand() {
    SeedPsbClassDefault();
    StoreString(Hive::ClassesRoot, ProgIdCommandPath(kPhotoshopProgId), nullptr,
        PhotoshopCommand(kPhotoshopExecutable));
}

void SeedPsdPhotoshopCommand() {
    StoreString(Hive::CurrentUser, UserChoicePath(L".psd"), L"ProgId",
        L"Applications\\Photoshop.exe");
    StoreString(Hive::ClassesRoot,
        ProgIdCommandPath(L"Applications\\Photoshop.exe"), nullptr,
        PhotoshopCommand(kPhotoshopExecutable));
}

void SeedPsbOwnedHandlers() {
    StoreString(Hive::ClassesRoot,
        std::wstring(L".psb\\ShellEx\\") + kDirectHandlerId,
        nullptr, kProviderClsid);
    StoreString(Hive::ClassesRoot,
        std::wstring(L"SystemFileAssociations\\.psb\\ShellEx\\") + kDirectHandlerId,
        nullptr, kProviderClsid);
}

void AssertPsbBackupCleared() {
    const std::wstring backup = TakeoverBackupPath(L".psb");
    if (HasValue(Hive::CurrentUser, backup, kPsbCaptured) ||
        HasValue(Hive::CurrentUser, backup, kPsbHadPrevious) ||
        HasValue(Hive::CurrentUser, backup, kPsbPreviousRaw) ||
        HasValue(Hive::CurrentUser, backup, kPsbDerivedValue)) {
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
}

void TestPsbPhotoshopOverlayOwnership() {
    // A real PSB open command is preferred and yields only the verified
    // absolute Photoshop executable plus the native icon resource index.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    bool changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    AssertMissingOverlay(Hive::CurrentUser, DirectOverlayPath(L".psb"));
    std::wstring psbClassDefault;
    if (!ReadString(Hive::ClassesRoot, std::wstring(L".psb"), nullptr, psbClassDefault) ||
        psbClassDefault != kPhotoshopProgId ||
        HasValue(Hive::CurrentUser, UserChoicePath(L".psb"), L"ProgId")) {
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
    const std::wstring backup = TakeoverBackupPath(L".psb");
    if (!HasValue(Hive::CurrentUser, backup, kPsbCaptured) ||
        !HasValue(Hive::CurrentUser, backup, kPsbDerivedValue)) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertStringValue(Hive::CurrentUser, backup, kPsbDerivedValue,
        kDerivedPhotoshopOverlay);

    // The same derived value remains owned only when both its registry type
    // and its text match exactly; a normal derived pass is idempotent.
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    AssertValueType(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", REG_SZ);

    // Photoshop.PSBFile is allowed to fall back only when its command is
    // genuinely missing and the PSD real-default command proves Photoshop.
    ResetRegistry();
    SeedPsbClassDefault();
    SeedPsdPhotoshopCommand();
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);

    // Invalid, ambiguous and other-executable PSB commands must not fall
    // through to the PSD command.
    for (const std::wstring command : {
            L"Photoshop.exe \"%1\"",
            L"C:\\Program Files\\Adobe\\Adobe Photoshop CC 2019\\Photoshop.exe \"%1\"",
            L"C:\\Program Files\\Adobe\\Adobe Photoshop CC 2019\\Notepad.exe \"%1\""}) {
        ResetRegistry();
        SeedPsbClassDefault();
        StoreString(Hive::ClassesRoot, ProgIdCommandPath(kPhotoshopProgId), nullptr, command);
        SeedPsdPhotoshopCommand();
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
            changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
        AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());
        AssertPsbBackupCleared();
    }

    // A missing or directory path is not a valid Photoshop executable.
    for (const bool directory : {false, true}) {
        ResetRegistry();
        SeedDirectPsbPhotoshopCommand();
        if (directory) {
            State().directoryFilePath = kPhotoshopExecutable;
        } else {
            State().missingFilePath = kPhotoshopExecutable;
        }
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
            changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
        AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());
        AssertPsbBackupCleared();
    }

    // An unsupported pre-existing TypeOverlay type is unsafe to replace; the
    // value remains unchanged and no ownership record is created.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    StoreDwordValue(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", 1u);
    changed = false;
    if (fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        changed || ValueType(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay") != REG_DWORD ||
        !HasValue(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay")) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertPsbBackupCleared();

    // A user's other real default and any non-empty direct/SFA/ProgID overlay
    // retain ownership and prevent a Photoshop-derived write.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    StoreString(Hive::CurrentUser, UserChoicePath(L".psb"), L"ProgId",
        L"Other.PSBFile");
    StoreString(Hive::ClassesRoot, ProgIdCommandPath(L"Other.PSBFile"), nullptr,
        PhotoshopCommand(L"C:\\Other\\Other.exe"));
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());

    const std::array<std::pair<Hive, std::wstring>, 3> externalOverlays = {{
        {Hive::CurrentUser, DirectOverlayPath(L".psb")},
        {Hive::CurrentUser, PsbSfaPath()},
        {Hive::ClassesRoot, std::wstring(kPhotoshopProgId)}}};
    for (const auto& entry : externalOverlays) {
        ResetRegistry();
        SeedDirectPsbPhotoshopCommand();
        StoreString(entry.first, entry.second, L"TypeOverlay", L"ThirdPartyOverlay");
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
            changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
        AssertOverlay(entry.first, entry.second, L"ThirdPartyOverlay");
        if (entry.first != Hive::CurrentUser || entry.second != PsbSfaPath())
            AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());
        AssertPsbBackupCleared();
    }

    // The previous value is restored with its registry type, and derived
    // ownership is released when the real default changes.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    StoreTypedString(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay",
        REG_EXPAND_SZ, L"");
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    AssertValueType(Hive::CurrentUser, backup, kPsbPreviousRaw, REG_EXPAND_SZ);
    StoreString(Hive::CurrentUser, UserChoicePath(L".psb"), L"ProgId",
        L"Other.PSBFile");
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), L"");
    AssertValueType(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", REG_EXPAND_SZ);
    AssertPsbBackupCleared();

    // A foreign REG_EXPAND_SZ with the same text is not owned by Qiewer and
    // survives synchronization/disable unchanged.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    StoreTypedString(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay",
        REG_EXPAND_SZ, kDerivedPhotoshopOverlay);
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    AssertValueType(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", REG_EXPAND_SZ);
    AssertPsbBackupCleared();

    // Case-different REG_SZ text is also foreign and must survive the
    // disable/restore path without being normalized over.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    std::wstring caseDifferent = kDerivedPhotoshopOverlay;
    std::transform(caseDifferent.begin(), caseDifferent.end(), caseDifferent.begin(),
        [](wchar_t character) { return std::towupper(character); });
    StoreString(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", caseDifferent);
    changed = false;
    if (!fasticc::RestoreActualDefaultOverlayState(L".psb", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertStringValue(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", caseDifferent);
    AssertValueType(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", REG_SZ);
    AssertPsbBackupCleared();

    // Disabling takeover/uninstall uses the same owner restore path even while
    // Photoshop remains the current real default.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    changed = false;
    if (!fasticc::RestoreActualDefaultOverlayState(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());
    AssertPsbBackupCleared();

    // A later external replacement is never restored over; the old marker is
    // discarded so a future run can treat the value as foreign state.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    StoreString(Hive::CurrentUser, PsbSfaPath(), L"TypeOverlay", L"ThirdPartyOverlay");
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), L"ThirdPartyOverlay");
    AssertPsbBackupCleared();

    // A failed target write leaves complete evidence and the next owner pass
    // can retry after the failure is removed.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    State().failSetPath = PsbSfaPath();
    changed = false;
    if (fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        changed || !HasValue(Hive::CurrentUser, backup, kPsbCaptured) ||
        !HasValue(Hive::CurrentUser, backup, kPsbDerivedValue)) qiewer_thumbnail_registration_test::Fail(__LINE__);
    State().failSetPath.clear();
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".psb", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);

    // The public repair entry point only repairs an already-owned PSB
    // thumbnail handler and leaves both effective handler values untouched.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    SeedPsbOwnedHandlers();
    if (!fasticc::RepairPsbPhotoshopProgramOverlay(false, false)) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    std::wstring directHandler;
    std::wstring systemHandler;
    if (!ReadString(Hive::ClassesRoot,
            L".psb\\ShellEx\\" + std::wstring(kDirectHandlerId),
            nullptr, directHandler) || directHandler != kProviderClsid ||
        !ReadString(Hive::ClassesRoot,
            L"SystemFileAssociations\\.psb\\ShellEx\\" +
                std::wstring(kDirectHandlerId), nullptr, systemHandler) ||
        systemHandler != kProviderClsid) {
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
    if (!fasticc::RepairPsbPhotoshopProgramOverlay(false, false)) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    if (!fasticc::RepairPsbPhotoshopProgramOverlay(true, false)) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());
    AssertPsbBackupCleared();

    // Without existing Qiewer ownership the repair entry point only attempts
    // restore and never creates a PSB overlay from the command association.
    ResetRegistry();
    SeedDirectPsbPhotoshopCommand();
    if (!fasticc::RepairPsbPhotoshopProgramOverlay(false, false)) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());
    AssertPsbBackupCleared();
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
            qiewer_thumbnail_registration_test::Fail(__LINE__);
        }
        AssertOverlay(Hive::CurrentUser, direct, L"ThirdPartyOverlay");
        AssertOverlay(Hive::CurrentUser, system, L"ThirdPartyOverlay");
        if (HasNode(Hive::CurrentUser, backup)) qiewer_thumbnail_registration_test::Fail(__LINE__);

        // Without a default application, an already non-empty overlay is still
        // external state and must not be replaced or claimed by Qiewer.
        ResetRegistry();
        StoreString(Hive::CurrentUser, direct, L"TypeOverlay", L"ThirdPartyOverlay");
        StoreString(Hive::CurrentUser, system, L"TypeOverlay", L"ThirdPartyOverlay");
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || changed) {
            qiewer_thumbnail_registration_test::Fail(__LINE__);
        }
        AssertOverlay(Hive::CurrentUser, direct, L"ThirdPartyOverlay");
        AssertOverlay(Hive::CurrentUser, system, L"ThirdPartyOverlay");
        if (HasNode(Hive::CurrentUser, backup)) qiewer_thumbnail_registration_test::Fail(__LINE__);

        // An existing empty value was not written by this invocation. It must
        // not create ownership evidence that a later restore could misapply.
        ResetRegistry();
        StoreString(Hive::CurrentUser, direct, L"TypeOverlay", L"");
        StoreString(Hive::CurrentUser, system, L"TypeOverlay", L"");
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || changed) {
            qiewer_thumbnail_registration_test::Fail(__LINE__);
        }
        AssertOverlay(Hive::CurrentUser, direct, L"");
        AssertOverlay(Hive::CurrentUser, system, L"");
        if (HasNode(Hive::CurrentUser, backup)) qiewer_thumbnail_registration_test::Fail(__LINE__);

        // A missing value is suppressed with an explicit ownership record, then
        // restored and released when a real default application appears.
        ResetRegistry();
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || !changed) {
            qiewer_thumbnail_registration_test::Fail(__LINE__);
        }
        AssertOverlay(Hive::CurrentUser, direct, L"");
        AssertOverlay(Hive::CurrentUser, system, L"");
        if (!HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectCaptured") ||
            !HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemCaptured")) qiewer_thumbnail_registration_test::Fail(__LINE__);

        StoreString(Hive::CurrentUser, userChoice, L"ProgId", L"ThirdParty.Image");
        changed = false;
        if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(extension, &changed) || !changed) {
            qiewer_thumbnail_registration_test::Fail(__LINE__);
        }
        AssertMissingOverlay(Hive::CurrentUser, direct);
        AssertMissingOverlay(Hive::CurrentUser, system);
        if (HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectCaptured") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectHadPrevious") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultDirectPreviousValue") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemCaptured") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemHadPrevious") ||
            HasValue(Hive::CurrentUser, backup, L"ActualDefaultSystemPreviousValue")) qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
}

void TestPsbInstallerLifecycle() {
    ResetRegistry();
    SeedPsbClassDefault();
    SeedPsdPhotoshopCommand();
    // The installer invokes this production entry point, not a second
    // installer-specific TypeOverlay rule. All registry calls remain mocked.
    if (!fasticc::RetakeAllThumbnailFormats(nullptr, false))
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    AssertStringValue(Hive::ClassesRoot, L".psb", nullptr, kPhotoshopProgId);
    if (HasValue(Hive::CurrentUser, UserChoicePath(L".psb"), L"ProgId"))
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    if (!fasticc::RetakeAllThumbnailFormats(nullptr, false))
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, PsbSfaPath(), kDerivedPhotoshopOverlay);
    if (!fasticc::RestoreAllThumbnailFormats(false))
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, PsbSfaPath());
    AssertPsbBackupCleared();
    AssertStringValue(Hive::ClassesRoot, L".psb", nullptr, kPhotoshopProgId);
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
        if (fasticc::SetThumbnailFormatEnabled(extension, true, false)) qiewer_thumbnail_registration_test::Fail(__LINE__);
        if (State().failedWrites != 1u) qiewer_thumbnail_registration_test::Fail(__LINE__);

        // The failed ProgID write is allowed to leave its own empty key, but no
        // extension takeover or backup key may have been created afterward.
        if (HasNode(Hive::CurrentUser,
                L"Software\\Classes\\" + extension + L"\\ShellEx\\" + kDirectHandlerId) ||
            HasNode(Hive::CurrentUser,
                L"Software\\Classes\\SystemFileAssociations\\" + extension +
                    L"\\ShellEx\\" + kDirectHandlerId) ||
            HasNode(Hive::CurrentUser, TakeoverBackupPath(extension))) qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
}

}  // namespace

void TestRasterClassOwnedCleanup() {
    constexpr wchar_t classPath[] = L"Software\\Classes\\CLSID\\{754A66FE-D13E-445B-BA7E-579086FF282B}";
    const std::wstring inproc = std::wstring(classPath) + L"\\InprocServer32";
    for (bool thirdParty : {false, true}) {
        State().Reset();
        const auto dll = fasticc::RasterProviderDllPath();
        StoreString(Hive::CurrentUser, classPath, nullptr, L"Qiewer Raster Thumbnail Provider");
        StoreString(Hive::CurrentUser, classPath, L"Version", fasticc::thumbnail_versions::kRasterProvider);
        StoreString(Hive::CurrentUser, classPath, L"ThirdParty", L"retain");
        StoreString(Hive::CurrentUser, inproc, nullptr, thirdParty ? L"C:\\ThirdParty\\provider.dll" : dll);
        StoreString(Hive::CurrentUser, inproc, L"ThreadingModel", L"Apartment");
        if (!fasticc::DeleteRasterClass(HKEY_CURRENT_USER)) qiewer_thumbnail_registration_test::Fail(__LINE__);
        if (HasValue(Hive::CurrentUser, inproc, nullptr) != thirdParty) qiewer_thumbnail_registration_test::Fail(__LINE__);
        if (HasValue(Hive::CurrentUser, classPath, L"Version") != thirdParty) qiewer_thumbnail_registration_test::Fail(__LINE__);
        if (!HasValue(Hive::CurrentUser, classPath, L"ThirdParty")) qiewer_thumbnail_registration_test::Fail(__LINE__);
    }
}

void TestQiewerObjProgIdOverlayOwnership() {
    constexpr wchar_t kQiewerExe[] = L"C:\\Program Files\\Qiewer\\Qiewer.exe";
    constexpr wchar_t kDerivedObjOverlay[] = L"C:\\Program Files\\Qiewer\\Qiewer.exe,0";
    constexpr wchar_t kObjProgId[] = L"Qiewer.OBJ";
    constexpr wchar_t kObjProgIdUserPath[] = L"Software\\Classes\\Qiewer.OBJ";
    const std::wstring objBackup = TakeoverBackupPath(L".obj");

    auto seedObjDefault = [&]() {
        StoreString(Hive::CurrentUser, UserChoicePath(L".obj"), L"ProgId", kObjProgId);
        StoreString(Hive::ClassesRoot, L".obj", L"PerceivedType", L"Image");
        StoreString(Hive::CurrentUser,
            std::wstring(kObjProgIdUserPath) + L"\\shell\\open\\command",
            nullptr, PhotoshopCommand(kQiewerExe));
    };

    // When Qiewer.OBJ is the actual default and .obj carries PerceivedType=Image,
    // runtime sync sets TypeOverlay solely on HKCU Qiewer.OBJ with typed backup.
    ResetRegistry();
    seedObjDefault();
    bool changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".obj", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, kObjProgIdUserPath, kDerivedObjOverlay);
    AssertMissingOverlay(Hive::CurrentUser, DirectOverlayPath(L".obj"));
    AssertMissingOverlay(Hive::CurrentUser, SystemOverlayPath(L".obj"));
    if (!HasValue(Hive::CurrentUser, objBackup, L"QiewerObjProgIdOverlayCaptured") ||
        !HasValue(Hive::CurrentUser, objBackup, L"QiewerObjProgIdOverlayDerivedValue")) {
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    }

    // Idempotent second pass.
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".obj", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertOverlay(Hive::CurrentUser, kObjProgIdUserPath, kDerivedObjOverlay);

    // Switching UserChoice to a third-party ProgID removes our owned HKCU
    // Qiewer.OBJ overlay and leaves .obj and the third-party ProgID untouched.
    StoreString(Hive::CurrentUser, UserChoicePath(L".obj"), L"ProgId", L"Blender.OBJ");
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".obj", &changed) ||
        !changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, kObjProgIdUserPath);
    AssertMissingOverlay(Hive::CurrentUser, L"Blender.OBJ");
    if (HasValue(Hive::CurrentUser, objBackup, L"QiewerObjProgIdOverlayCaptured")) {
        qiewer_thumbnail_registration_test::Fail(__LINE__);
    }

    // Existing HKLM Qiewer.OBJ\TypeOverlay (from formal installer) is external
    // authority and prevents redundant HKCU write, cleaning up any HKCU copy.
    ResetRegistry();
    seedObjDefault();
    StoreString(Hive::LocalMachine, kObjProgIdUserPath, L"TypeOverlay", kDerivedObjOverlay);
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".obj", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, kObjProgIdUserPath);
    AssertOverlay(Hive::LocalMachine, kObjProgIdUserPath, kDerivedObjOverlay);

    // Without PerceivedType=Image on .obj, no Qiewer.OBJ overlay is needed/written.
    ResetRegistry();
    StoreString(Hive::CurrentUser, UserChoicePath(L".obj"), L"ProgId", kObjProgId);
    StoreString(Hive::CurrentUser,
        std::wstring(kObjProgIdUserPath) + L"\\shell\\open\\command",
        nullptr, PhotoshopCommand(kQiewerExe));
    changed = false;
    if (!fasticc::SynchronizeShellTypeOverlayWithActualDefault(L".obj", &changed) ||
        changed) qiewer_thumbnail_registration_test::Fail(__LINE__);
    AssertMissingOverlay(Hive::CurrentUser, kObjProgIdUserPath);
}

int main() {
    TestRasterClassOwnedCleanup();
    TestPsbPhotoshopOverlayOwnership();
    TestPsbInstallerLifecycle();
    TestHdrAndPicOverlayOwnership();
    TestQiewerObjProgIdOverlayOwnership();
    TestProgIdWriteFailuresDoNotForceTakeover();
    return 0;
}
