#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace fasticc {

// The installer supplies the current request, not all historical capabilities.
bool ParseSelectedDefaultAppExtensions(std::wstring_view text,
    std::vector<std::wstring>& extensions);
enum class SelectedDefaultAppStatus { Ready, NeedsConfirmation, QueryFailed };
struct SelectedDefaultAppResult {
    std::wstring extension;
    SelectedDefaultAppStatus status = SelectedDefaultAppStatus::QueryFailed;
};
std::vector<SelectedDefaultAppResult> InspectSelectedDefaultApps(
    const std::vector<std::wstring>& extensions,
    const std::function<SelectedDefaultAppStatus(std::wstring_view)>& query);

enum class AssociationGroup : std::size_t {
    StaticImages = 0,
    AnimatedImages,
    Raw,
    Photoshop,
    Illustrator,
    Count
};

std::size_t AssociationExtensionCount() noexcept;
std::wstring_view AssociationExtensionAt(std::size_t index) noexcept;
std::size_t AssociationGroupCount() noexcept;
std::wstring_view AssociationGroupLabel(AssociationGroup group) noexcept;
std::uint64_t AssociationGroupMask(AssociationGroup group) noexcept;
std::uint64_t AllAssociationExtensionMask() noexcept;
std::uint64_t DefaultAssociationExtensionMask() noexcept;

enum class AssociationOperationKind : std::uint8_t {
    SetString,
    SetEmpty,
    DeleteValueIfPresent,
    DeleteTreeIfPresent
};

enum class AssociationOperationPhase : std::uint8_t {
    Always,
    AfterSuccessfulRegistration
};

enum class AssociationRegistryHive : std::uint8_t {
    CurrentUser,
    ClassesRoot
};

struct AssociationOperation {
    AssociationOperationKind kind = AssociationOperationKind::SetString;
    AssociationOperationPhase phase = AssociationOperationPhase::Always;
    std::wstring subkey;
    std::wstring valueName;
    std::wstring value;
};

struct AssociationPlan {
    std::vector<AssociationOperation> operations;
    // This records the existing shell-refresh contract. ExecuteAssociationPlan
    // deliberately does not broadcast it; the caller must make that explicit.
    bool requestsShellAssociationRefresh = false;
};

class AssociationRegistryBackend {
public:
    virtual ~AssociationRegistryBackend() = default;

    virtual bool SetString(
        const std::wstring& subkey,
        const std::wstring& valueName,
        const std::wstring& value) = 0;
    virtual bool SetEmpty(
        const std::wstring& subkey,
        const std::wstring& valueName) = 0;
    virtual bool DeleteValueIfPresent(
        const std::wstring& subkey,
        const std::wstring& valueName) = 0;
    virtual bool DeleteTreeIfPresent(const std::wstring& subkey) = 0;
    virtual std::wstring ReadString(
        AssociationRegistryHive hive,
        const std::wstring& subkey,
        const std::wstring& valueName) = 0;
    virtual bool FileExistsAndIsNotDirectory(const std::wstring& path) = 0;
};

class CurrentUserRegistryBackend final : public AssociationRegistryBackend {
public:
    bool SetString(const std::wstring& subkey, const std::wstring& valueName,
        const std::wstring& value) override;
    bool SetEmpty(const std::wstring& subkey, const std::wstring& valueName) override;
    bool DeleteValueIfPresent(const std::wstring& subkey, const std::wstring& valueName) override;
    bool DeleteTreeIfPresent(const std::wstring& subkey) override;
    std::wstring ReadString(AssociationRegistryHive hive, const std::wstring& subkey,
        const std::wstring& valueName) override;
    bool FileExistsAndIsNotDirectory(const std::wstring& path) override;
};

AssociationPlan BuildRegistrationPlan(
    const std::wstring& executable,
    std::uint64_t associationExtensionMask,
    bool iconHandlerPresent);
AssociationPlan BuildUnregistrationPlan();
bool ExecuteAssociationPlan(
    const AssociationPlan& plan,
    AssociationRegistryBackend& backend);

struct AssociationApplyResult {
    bool success = false;
    bool requestsShellAssociationRefresh = false;
};

AssociationApplyResult ApplyCurrentUserRegistration(
    const std::wstring& executable,
    std::uint64_t associationExtensionMask);
AssociationApplyResult ApplyCurrentUserUnregistration();
AssociationApplyResult RepairDevelopmentAssociationBinding(
    const std::wstring& executable,
    AssociationRegistryBackend& backend);
AssociationApplyResult RepairCurrentUserDevelopmentAssociationBinding(
    const std::wstring& executable);

}  // namespace fasticc
