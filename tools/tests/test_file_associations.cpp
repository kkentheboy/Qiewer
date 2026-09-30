#include "file_associations.h"

#include <cstdlib>
#include <iostream>
#include <utility>
#include <vector>

namespace {

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::cerr << "CHECK failed: " << expression << " at line " << line << '\n';
        std::exit(EXIT_FAILURE);
    }
}

#define CHECK(expression) Check(static_cast<bool>(expression), #expression, __LINE__)

class FakeRegistryBackend final : public fasticc::AssociationRegistryBackend {
public:
    bool failNext = false;
    bool imageIconHandlerExists = false;
    std::wstring currentUserDefaultIcon;
    std::vector<fasticc::AssociationOperation> calls;

    bool SetString(const std::wstring& subkey, const std::wstring& valueName,
        const std::wstring& value) override {
        return Record(fasticc::AssociationOperationKind::SetString, subkey, valueName, value);
    }
    bool SetEmpty(const std::wstring& subkey, const std::wstring& valueName) override {
        return Record(fasticc::AssociationOperationKind::SetEmpty, subkey, valueName, {});
    }
    bool DeleteValueIfPresent(const std::wstring& subkey, const std::wstring& valueName) override {
        return Record(fasticc::AssociationOperationKind::DeleteValueIfPresent, subkey, valueName, {});
    }
    bool DeleteTreeIfPresent(const std::wstring& subkey) override {
        return Record(fasticc::AssociationOperationKind::DeleteTreeIfPresent, subkey, {}, {});
    }
    std::wstring ReadString(fasticc::AssociationRegistryHive hive, const std::wstring& subkey,
        const std::wstring& valueName) override {
        if (hive == fasticc::AssociationRegistryHive::CurrentUser &&
            subkey == L"Software\\Classes\\Qiewer.Image\\DefaultIcon" && valueName.empty()) {
            return currentUserDefaultIcon;
        }
        if (hive == fasticc::AssociationRegistryHive::ClassesRoot &&
            subkey == L"CLSID\\{9D35BC11-E109-43B2-A212-DBB33846FE16}\\InprocServer32" &&
            valueName.empty()) {
            return imageIconHandlerExists ? L"C:\\Qiewer\\QiewerThumbnail.dll" : L"";
        }
        return {};
    }
    bool FileExistsAndIsNotDirectory(const std::wstring& path) override { return !path.empty(); }

private:
    bool Record(fasticc::AssociationOperationKind kind, const std::wstring& subkey,
        const std::wstring& valueName, const std::wstring& value) {
        calls.push_back({kind, fasticc::AssociationOperationPhase::Always, subkey, valueName, value});
        const bool result = !failNext;
        failNext = false;
        return result;
    }
};

bool HasOperation(const fasticc::AssociationPlan& plan, fasticc::AssociationOperationKind kind,
    const std::wstring& subkey, const std::wstring& valueName, const std::wstring& value = {}) {
    for (const auto& operation : plan.operations) {
        if (operation.kind == kind && operation.subkey == subkey &&
            operation.valueName == valueName && operation.value == value) {
            return true;
        }
    }
    return false;
}

}  // namespace

int main() {
    CHECK(fasticc::AssociationExtensionCount() == 55u);
    CHECK(fasticc::AssociationGroupCount() == 5u);
    CHECK(fasticc::AssociationExtensionAt(19u) == L".psd");
    CHECK(fasticc::AssociationExtensionAt(51u) == L".ai");
    CHECK(fasticc::AssociationExtensionAt(52u) == L".svg");
    CHECK(fasticc::AssociationGroupLabel(fasticc::AssociationGroup::Photoshop) == L"PSD / PSB");
    CHECK((fasticc::DefaultAssociationExtensionMask() &
        fasticc::AssociationGroupMask(fasticc::AssociationGroup::Photoshop)) == 0u);
    CHECK((fasticc::DefaultAssociationExtensionMask() &
        fasticc::AssociationGroupMask(fasticc::AssociationGroup::Illustrator)) == 0u);

    const auto plan = fasticc::BuildRegistrationPlan(
        L"C:\\Qiewer\\Qiewer.exe", fasticc::DefaultAssociationExtensionMask(), true);
    CHECK(plan.requestsShellAssociationRefresh);
    CHECK(HasOperation(plan, fasticc::AssociationOperationKind::SetString,
        L"Software\\Classes\\Qiewer.Image\\DefaultIcon", L"", L"%1"));
    CHECK(HasOperation(plan, fasticc::AssociationOperationKind::SetString,
        L"Software\\Classes\\Qiewer.Image\\ShellEx\\IconHandler", L"",
        L"{9D35BC11-E109-43B2-A212-DBB33846FE16}"));
    CHECK(HasOperation(plan, fasticc::AssociationOperationKind::SetEmpty,
        L"Software\\Classes\\.jpg\\OpenWithProgids", L"Qiewer.Image"));
    CHECK(HasOperation(plan, fasticc::AssociationOperationKind::SetEmpty,
        L"Software\\Classes\\.svg\\OpenWithProgids", L"Qiewer.Image"));
    CHECK(HasOperation(plan, fasticc::AssociationOperationKind::DeleteValueIfPresent,
        L"Software\\Qiewer\\Capabilities\\FileAssociations", L".psd"));
    CHECK(HasOperation(plan, fasticc::AssociationOperationKind::DeleteTreeIfPresent,
        L"Software\\Classes\\FastICCView.Image", L""));

    FakeRegistryBackend backend;
    CHECK(fasticc::ExecuteAssociationPlan(plan, backend));
    CHECK(!backend.calls.empty());

    FakeRegistryBackend failingBackend;
    failingBackend.failNext = true;
    CHECK(!fasticc::ExecuteAssociationPlan(plan, failingBackend));
    bool legacyCleanupExecuted = false;
    for (const auto& call : failingBackend.calls) {
        legacyCleanupExecuted |= call.subkey == L"Software\\Classes\\FastICCView.Image";
    }
    CHECK(!legacyCleanupExecuted);

    FakeRegistryBackend repairBackend;
    repairBackend.currentUserDefaultIcon = L"C:\\Qiewer\\build\\vscode\\Qiewer.exe";
    repairBackend.imageIconHandlerExists = true;
    const auto repair = fasticc::RepairDevelopmentAssociationBinding(
        L"C:\\Qiewer\\build\\vscode\\Qiewer.exe", repairBackend);
    CHECK(repair.success);
    CHECK(!repair.requestsShellAssociationRefresh);
    CHECK(!repairBackend.calls.empty());
    CHECK(repairBackend.calls.front().subkey == L"Software\\Classes\\Qiewer.Image\\DefaultIcon");
    CHECK(repairBackend.calls.front().value == L"%1");

    const auto removePlan = fasticc::BuildUnregistrationPlan();
    CHECK(removePlan.requestsShellAssociationRefresh);
    CHECK(HasOperation(removePlan, fasticc::AssociationOperationKind::DeleteValueIfPresent,
        L"Software\\Classes\\.ai\\OpenWithProgids", L"FastICCView.Image"));
    std::cout << "file association tests passed\n";
    return 0;
}
