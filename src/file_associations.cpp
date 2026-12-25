#include "file_associations.h"

#include <windows.h>

#include <array>
#include <algorithm>
#include <cwctype>
#include <utility>
#include <vector>

namespace fasticc {
namespace {

constexpr std::array<std::wstring_view, 55> kAssociationExtensions = {
    L".bmp", L".dib", L".rle", L".jpg", L".jpeg", L".jpe", L".jfif", L".png",
    L".gif", L".tif", L".tiff", L".webp", L".heic", L".heif", L".avif", L".jxr",
    L".wdp", L".hdp", L".ico", L".psd", L".psb", L".3fr", L".ari", L".arw",
    L".bay", L".cr2", L".cr3", L".crw", L".dcr", L".dng", L".erf", L".fff",
    L".gpr", L".iiq", L".k25", L".kdc", L".mef", L".mos", L".mrw", L".nef",
    L".nrw", L".orf", L".pef", L".raf", L".raw", L".rw2", L".rwl", L".sr2",
    L".srf", L".srw", L".x3f", L".ai", L".svg", L".dds", L".tga"
};
constexpr std::uint64_t kAllAssociationExtensionMask =
    (std::uint64_t{1} << kAssociationExtensions.size()) - 1u;

constexpr std::uint64_t AssociationBit(std::size_t index) noexcept {
    return std::uint64_t{1} << index;
}

constexpr std::uint64_t kStaticImageAssociationMask =
    AssociationBit(0) | AssociationBit(1) | AssociationBit(2) |
    AssociationBit(3) | AssociationBit(4) | AssociationBit(5) | AssociationBit(6) |
    AssociationBit(7) | AssociationBit(9) | AssociationBit(10) |
    AssociationBit(12) | AssociationBit(13) | AssociationBit(14) |
    AssociationBit(15) | AssociationBit(16) | AssociationBit(17) | AssociationBit(18) |
    AssociationBit(52) | AssociationBit(53) | AssociationBit(54);
constexpr std::uint64_t kAnimatedImageAssociationMask = AssociationBit(8) | AssociationBit(11);
constexpr std::uint64_t kPhotoshopAssociationMask = AssociationBit(19) | AssociationBit(20);
constexpr std::uint64_t kIllustratorAssociationMask = AssociationBit(51);
constexpr std::uint64_t kRawAssociationMask = kAllAssociationExtensionMask &
    ~(kStaticImageAssociationMask | kAnimatedImageAssociationMask |
      kPhotoshopAssociationMask | kIllustratorAssociationMask);
constexpr std::array<std::wstring_view, static_cast<std::size_t>(AssociationGroup::Count)>
    kAssociationGroupLabels = {L"静态图片", L"动态图片", L"RAW", L"PSD / PSB", L"AI"};
constexpr std::array<std::uint64_t, static_cast<std::size_t>(AssociationGroup::Count)>
    kAssociationGroupMasks = {kStaticImageAssociationMask, kAnimatedImageAssociationMask,
        kRawAssociationMask, kPhotoshopAssociationMask, kIllustratorAssociationMask};
constexpr std::uint64_t kDefaultAssociationExtensionMask =
    kStaticImageAssociationMask | kAnimatedImageAssociationMask | kRawAssociationMask;
constexpr wchar_t kProgId[] = L"Qiewer.Image";
constexpr wchar_t kLegacyProgId[] = L"FastICCView.Image";
constexpr wchar_t kIconHandlerClsid[] = L"{9D35BC11-E109-43B2-A212-DBB33846FE16}";

std::wstring ClassesKey(std::wstring_view suffix) {
    return L"Software\\Classes\\" + std::wstring(suffix);
}

void AddOperation(
    AssociationPlan& plan,
    AssociationOperationKind kind,
    std::wstring subkey,
    std::wstring valueName = {},
    std::wstring value = {},
    AssociationOperationPhase phase = AssociationOperationPhase::Always) {
    plan.operations.push_back({kind, phase, std::move(subkey), std::move(valueName), std::move(value)});
}

bool ExecuteOperation(const AssociationOperation& operation, AssociationRegistryBackend& backend) {
    switch (operation.kind) {
        case AssociationOperationKind::SetString:
            return backend.SetString(operation.subkey, operation.valueName, operation.value);
        case AssociationOperationKind::SetEmpty:
            return backend.SetEmpty(operation.subkey, operation.valueName);
        case AssociationOperationKind::DeleteValueIfPresent:
            return backend.DeleteValueIfPresent(operation.subkey, operation.valueName);
        case AssociationOperationKind::DeleteTreeIfPresent:
            return backend.DeleteTreeIfPresent(operation.subkey);
    }
    return false;
}

std::wstring NormalizeWindowsPathForComparison(std::wstring value) {
    std::replace(value.begin(), value.end(), L'/', L'\\');
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t character) {
        return static_cast<wchar_t>(std::towlower(character));
    });
    return value;
}

bool IsDevelopmentExecutablePath(const std::wstring& executable) {
    const std::wstring normalized = NormalizeWindowsPathForComparison(executable);
    return normalized.find(L"\\build\\") != std::wstring::npos ||
        normalized.find(L"\\out\\") != std::wstring::npos ||
        normalized.find(L"\\cmake-build-") != std::wstring::npos;
}

bool RegistryValueReferencesDevelopmentBuild(const std::wstring& value) {
    if (value.empty()) return false;
    return IsDevelopmentExecutablePath(value);
}

bool ImageIconHandlerPresent(AssociationRegistryBackend& backend) {
    const std::wstring classPath =
        L"CLSID\\" + std::wstring(kIconHandlerClsid) + L"\\InprocServer32";
    return backend.FileExistsAndIsNotDirectory(
        backend.ReadString(AssociationRegistryHive::ClassesRoot, classPath, L""));
}

AssociationPlan BuildStableImageIconBindingPlan(bool iconHandlerPresent) {
    AssociationPlan plan;
    const std::wstring progIdKey = ClassesKey(kProgId);
    AddOperation(plan, AssociationOperationKind::SetString, progIdKey + L"\\DefaultIcon", {}, L"%1");
    if (iconHandlerPresent) {
        AddOperation(plan, AssociationOperationKind::SetString,
            progIdKey + L"\\ShellEx\\IconHandler", {}, kIconHandlerClsid);
    }
    return plan;
}

}  // namespace

bool ParseSelectedDefaultAppExtensions(std::wstring_view text,
    std::vector<std::wstring>& extensions) {
    extensions.clear();
    if (text.empty() || text.size() > 4096u) return false;
    std::vector<std::wstring> parsed;
    while (!text.empty()) {
        const auto separator = text.find(L';');
        const auto token = text.substr(0u, separator);
        if (token.size() < 2u || token.size() > 17u || token.front() != L'.') return false;
        std::wstring extension(1u, L'.');
        for (std::size_t index = 1u; index < token.size(); ++index) {
            const wchar_t ch = token[index];
            if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                (ch >= L'0' && ch <= L'9'))) return false;
            extension.push_back(static_cast<wchar_t>(std::towlower(ch)));
        }
        if (std::find(parsed.begin(), parsed.end(), extension) == parsed.end())
            parsed.push_back(std::move(extension));
        if (parsed.size() > 128u) return false;
        if (separator == std::wstring_view::npos) break;
        text.remove_prefix(separator + 1u);
        if (text.empty()) return false;
    }
    extensions = std::move(parsed);
    return true;
}

std::vector<SelectedDefaultAppResult> InspectSelectedDefaultApps(
    const std::vector<std::wstring>& extensions,
    const std::function<SelectedDefaultAppStatus(std::wstring_view)>& query) {
    std::vector<SelectedDefaultAppResult> results;
    results.reserve(extensions.size());
    for (const auto& extension : extensions) results.push_back({extension, query(extension)});
    return results;
}

bool CurrentUserRegistryBackend::SetString(
    const std::wstring& subkey,
    const std::wstring& valueName,
    const std::wstring& value) {
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0, nullptr,
        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return false;
    const LSTATUS written = RegSetValueExW(key, valueName.empty() ? nullptr : valueName.c_str(), 0,
        REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1u) * sizeof(wchar_t)));
    RegCloseKey(key);
    return written == ERROR_SUCCESS;
}

bool CurrentUserRegistryBackend::SetEmpty(
    const std::wstring& subkey,
    const std::wstring& valueName) {
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0, nullptr,
        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return false;
    const LSTATUS written = RegSetValueExW(key, valueName.c_str(), 0, REG_NONE, nullptr, 0);
    RegCloseKey(key);
    return written == ERROR_SUCCESS;
}

bool CurrentUserRegistryBackend::DeleteValueIfPresent(
    const std::wstring& subkey,
    const std::wstring& valueName) {
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0, KEY_SET_VALUE, &key);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) return false;
    const LSTATUS status = RegDeleteValueW(key, valueName.c_str());
    RegCloseKey(key);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

bool CurrentUserRegistryBackend::DeleteTreeIfPresent(const std::wstring& subkey) {
    const LSTATUS status = RegDeleteTreeW(HKEY_CURRENT_USER, subkey.c_str());
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
}

std::wstring CurrentUserRegistryBackend::ReadString(
    AssociationRegistryHive hive,
    const std::wstring& subkey,
    const std::wstring& valueName) {
    const std::wstring imageIconHandlerPath =
        L"CLSID\\" + std::wstring(kIconHandlerClsid) + L"\\InprocServer32";
    if (hive == AssociationRegistryHive::ClassesRoot && subkey != imageIconHandlerPath) {
        return {};
    }
    const HKEY root = hive == AssociationRegistryHive::CurrentUser ? HKEY_CURRENT_USER : HKEY_CLASSES_ROOT;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return {};
    DWORD type = 0;
    DWORD bytes = 0;
    const wchar_t* const name = valueName.empty() ? nullptr : valueName.c_str();
    const LSTATUS queried = RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes);
    if (queried != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        bytes < sizeof(wchar_t)) {
        RegCloseKey(key);
        return {};
    }
    std::vector<wchar_t> buffer((bytes / sizeof(wchar_t)) + 1u, L'\0');
    const LSTATUS read = RegQueryValueExW(key, name, nullptr, &type,
        reinterpret_cast<BYTE*>(buffer.data()), &bytes);
    RegCloseKey(key);
    if (read != ERROR_SUCCESS) return {};
    buffer.back() = L'\0';
    return std::wstring(buffer.data());
}

bool CurrentUserRegistryBackend::FileExistsAndIsNotDirectory(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u;
}

std::size_t AssociationExtensionCount() noexcept { return kAssociationExtensions.size(); }

std::wstring_view AssociationExtensionAt(std::size_t index) noexcept {
    return index < kAssociationExtensions.size() ? kAssociationExtensions[index] : std::wstring_view{};
}

std::size_t AssociationGroupCount() noexcept {
    return static_cast<std::size_t>(AssociationGroup::Count);
}

std::wstring_view AssociationGroupLabel(AssociationGroup group) noexcept {
    const std::size_t index = static_cast<std::size_t>(group);
    return index < kAssociationGroupLabels.size() ? kAssociationGroupLabels[index] : std::wstring_view{};
}

std::uint64_t AssociationGroupMask(AssociationGroup group) noexcept {
    const std::size_t index = static_cast<std::size_t>(group);
    return index < kAssociationGroupMasks.size() ? kAssociationGroupMasks[index] : 0u;
}

std::uint64_t AllAssociationExtensionMask() noexcept { return kAllAssociationExtensionMask; }
std::uint64_t DefaultAssociationExtensionMask() noexcept { return kDefaultAssociationExtensionMask; }

AssociationPlan BuildRegistrationPlan(
    const std::wstring& executable,
    std::uint64_t associationExtensionMask,
    bool iconHandlerPresent) {
    AssociationPlan plan;
    plan.requestsShellAssociationRefresh = true;
    associationExtensionMask &= kAllAssociationExtensionMask;
    const std::wstring progId = kProgId;
    const std::wstring progIdKey = ClassesKey(progId);
    const std::wstring capabilityKey = L"Software\\Qiewer\\Capabilities\\FileAssociations";

    AddOperation(plan, AssociationOperationKind::SetString, progIdKey, {}, L"Qiewer 图片");
    AddOperation(plan, AssociationOperationKind::SetString, progIdKey + L"\\DefaultIcon", {}, L"%1");
    if (iconHandlerPresent) {
        AddOperation(plan, AssociationOperationKind::SetString,
            progIdKey + L"\\ShellEx\\IconHandler", {}, kIconHandlerClsid);
    }
    AddOperation(plan, AssociationOperationKind::SetString,
        progIdKey + L"\\shell\\open\\command", {}, L"\"" + executable + L"\" \"%1\"");
    AddOperation(plan, AssociationOperationKind::SetString,
        L"Software\\RegisteredApplications", L"Qiewer", L"Software\\Qiewer\\Capabilities");
    AddOperation(plan, AssociationOperationKind::SetString,
        L"Software\\Qiewer\\Capabilities", L"ApplicationName", L"Qiewer");
    AddOperation(plan, AssociationOperationKind::SetString,
        L"Software\\Qiewer\\Capabilities", L"ApplicationDescription",
        L"快速图片、RAW、PSD、AI 和序列帧预览器");

    const std::wstring supportedTypesKey = L"Software\\Classes\\Applications\\Qiewer.exe\\SupportedTypes";
    for (std::size_t index = 0; index < kAssociationExtensions.size(); ++index) {
        const std::wstring extension(kAssociationExtensions[index]);
        const std::wstring openWithKey = ClassesKey(extension) + L"\\OpenWithProgids";
        const std::wstring fileExtsRoot = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" + extension;
        if ((associationExtensionMask & AssociationBit(index)) != 0u) {
            AddOperation(plan, AssociationOperationKind::SetString, capabilityKey, extension, progId);
            AddOperation(plan, AssociationOperationKind::SetEmpty, openWithKey, progId);
            // Registration only advertises Qiewer as an available handler. Windows owns
            // the actual per-extension default selection; do not overwrite it or clear
            // the user's Open With history from this explicit Settings action.
            AddOperation(plan, AssociationOperationKind::SetEmpty, supportedTypesKey, extension);
            AddOperation(plan, AssociationOperationKind::SetEmpty, fileExtsRoot + L"\\OpenWithProgids", progId);
        } else {
            AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, capabilityKey, extension);
            AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, openWithKey, progId);
            AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, supportedTypesKey, extension);
            AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, fileExtsRoot + L"\\OpenWithProgids", progId);
        }
    }

    AddOperation(plan, AssociationOperationKind::DeleteTreeIfPresent,
        ClassesKey(kLegacyProgId), {}, {}, AssociationOperationPhase::AfterSuccessfulRegistration);
    AddOperation(plan, AssociationOperationKind::DeleteTreeIfPresent,
        L"Software\\FastICCView", {}, {}, AssociationOperationPhase::AfterSuccessfulRegistration);
    AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent,
        L"Software\\RegisteredApplications", L"FastICCView", {},
        AssociationOperationPhase::AfterSuccessfulRegistration);
    for (const std::wstring_view extension : kAssociationExtensions) {
        AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent,
            ClassesKey(extension) + L"\\OpenWithProgids", kLegacyProgId, {},
            AssociationOperationPhase::AfterSuccessfulRegistration);
    }
    return plan;
}

AssociationPlan BuildUnregistrationPlan() {
    AssociationPlan plan;
    plan.requestsShellAssociationRefresh = true;
    AddOperation(plan, AssociationOperationKind::DeleteTreeIfPresent, ClassesKey(kProgId));
    AddOperation(plan, AssociationOperationKind::DeleteTreeIfPresent, L"Software\\Qiewer\\Capabilities");
    AddOperation(plan, AssociationOperationKind::DeleteTreeIfPresent, ClassesKey(kLegacyProgId));
    AddOperation(plan, AssociationOperationKind::DeleteTreeIfPresent, L"Software\\FastICCView");
    AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent,
        L"Software\\RegisteredApplications", L"Qiewer");
    AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent,
        L"Software\\RegisteredApplications", L"FastICCView");
    const std::wstring supportedTypesKey = L"Software\\Classes\\Applications\\Qiewer.exe\\SupportedTypes";
    for (const std::wstring_view extensionView : kAssociationExtensions) {
        const std::wstring extension(extensionView);
        const std::wstring openWithKey = ClassesKey(extension) + L"\\OpenWithProgids";
        const std::wstring fileExtsRoot = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" + extension;
        AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, openWithKey, kProgId);
        AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, openWithKey, kLegacyProgId);
        AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, supportedTypesKey, extension);
        AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, fileExtsRoot + L"\\OpenWithProgids", kProgId);
        AddOperation(plan, AssociationOperationKind::DeleteValueIfPresent, fileExtsRoot + L"\\OpenWithProgids", kLegacyProgId);
    }
    return plan;
}

bool ExecuteAssociationPlan(const AssociationPlan& plan, AssociationRegistryBackend& backend) {
    bool success = true;
    for (const AssociationOperation& operation : plan.operations) {
        if (operation.phase == AssociationOperationPhase::AfterSuccessfulRegistration && !success) {
            continue;
        }
        success = ExecuteOperation(operation, backend) && success;
    }
    return success;
}

AssociationApplyResult ApplyCurrentUserRegistration(
    const std::wstring& executable,
    std::uint64_t associationExtensionMask) {
    AssociationApplyResult result{};
    if (executable.empty()) return result;
    CurrentUserRegistryBackend backend;
    const AssociationPlan plan = BuildRegistrationPlan(
        executable, associationExtensionMask, ImageIconHandlerPresent(backend));
    result.success = ExecuteAssociationPlan(plan, backend);
    result.requestsShellAssociationRefresh = plan.requestsShellAssociationRefresh;
    return result;
}

AssociationApplyResult ApplyCurrentUserUnregistration() {
    CurrentUserRegistryBackend backend;
    const AssociationPlan plan = BuildUnregistrationPlan();
    AssociationApplyResult result{};
    result.success = ExecuteAssociationPlan(plan, backend);
    result.requestsShellAssociationRefresh = plan.requestsShellAssociationRefresh;
    return result;
}

AssociationApplyResult RepairDevelopmentAssociationBinding(
    const std::wstring& executable,
    AssociationRegistryBackend& backend) {
    AssociationApplyResult result{};
    if (!IsDevelopmentExecutablePath(executable)) {
        result.success = true;
        return result;
    }
    const std::wstring currentIcon = backend.ReadString(
        AssociationRegistryHive::CurrentUser,
        ClassesKey(kProgId) + L"\\DefaultIcon", L"");
    if (!RegistryValueReferencesDevelopmentBuild(currentIcon)) {
        result.success = true;
        return result;
    }
    const AssociationPlan plan = BuildStableImageIconBindingPlan(ImageIconHandlerPresent(backend));
    result.success = ExecuteAssociationPlan(plan, backend);
    return result;
}

AssociationApplyResult RepairCurrentUserDevelopmentAssociationBinding(
    const std::wstring& executable) {
    CurrentUserRegistryBackend backend;
    return RepairDevelopmentAssociationBinding(executable, backend);
}

}  // namespace fasticc
