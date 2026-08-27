from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
main = (root / "src/main.cpp").read_text(encoding="utf-8")
header = (root / "src/compare_session_runtime.h").read_text(encoding="utf-8")
cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
errors = []

required_header = [
    "void ConfigureLayout(",
    "bool ApplyLayout(",
    "void PromoteRoleMru(",
    "bool SwapRoleOrderSlots(",
    "void CommitVersionItems(",
    "void ClearVersionItems(",
    "void SetPrefixRule(",
    "void ClearPrefixRule(",
    "void MarkPendingPrefixAfterFolderScan(",
    "void ClearPendingPrefixAfterFolderScan(",
    "void CommitDirectRecall(",
    "CompareDirectRecallSnapshot SnapshotDirectRecall() const",
    "void ClearDirectRecall()",
    "void SetInteractiveProxyImage(",
    "void ClearInteractiveProxyImage(",
    "void SwapInteractiveProxyImages(",
    "bool CaptureInteractiveProxyFromPane(",
]
for token in required_header:
    if token not in header:
        errors.append(f"CompareSessionRuntime missing behavior API: {token}")

# These business collections/flags must be read-only from ViewerApp. D2D bitmap arrays are
# intentionally excluded because their COM lifetime remains UI-owned.
forbidden_mutable_accessors = [
    r"(?m)^\s*(?!const\b)CompareLayout\s*&\s*Layout\s*\(",
    r"(?m)^\s*(?!const\b)std::array<CompareRole,\s*3>\s*&\s*RoleMru\s*\(",
    r"(?m)^\s*(?!const\b)std::array<CompareRole,\s*4>\s*&\s*RoleOrder\s*\(",
    r"(?m)^\s*(?!const\b)std::vector<CompareVersionItem>\s*&\s*VersionItems\s*\(",
    r"(?m)^\s*(?!const\b)bool\s*&\s*VersionStripActive\s*\(",
    r"(?m)^\s*(?!const\b)bool\s*&\s*DirectRecallSession\s*\(",
    r"(?m)^\s*(?!const\b)bool\s*&\s*RecallValid\s*\(",
    r"(?m)^\s*(?!const\b)std::wstring\s*&\s*RecallOwnerPath\s*\(",
    r"(?m)^\s*(?!const\b)FileIdentityRecord\s*&\s*RecallOwnerIdentity\s*\(",
    r"(?m)^\s*(?!const\b)std::array<std::wstring,\s*3>\s*&\s*RecallPaths\s*\(",
    r"(?m)^\s*(?!const\b)std::array<FileIdentityRecord,\s*3>\s*&\s*RecallIdentities\s*\(",
    r"(?m)^\s*(?!const\b)bool\s*&\s*PrefixRuleActive\s*\(",
    r"(?m)^\s*(?!const\b)std::wstring\s*&\s*PrefixRuleBase\s*\(",
    r"(?m)^\s*(?!const\b)bool\s*&\s*PendingPrefixAfterFolderScan\s*\(",
    r"(?m)^\s*(?!const\b)std::array<std::shared_ptr<DecodedImage>,\s*4>\s*&\s*InteractiveProxyImage\s*\(",
]
for pattern in forbidden_mutable_accessors:
    if re.search(pattern, header):
        errors.append(f"mutable Compare auxiliary accessor leaked: {pattern}")

# Old direct-mutation spellings must not return to ViewerApp.
forbidden_main_patterns = [
    r"compareSession_\.Layout\(\)\s*=(?!=)",
    r"compareSession_\.RoleMru\(\)\s*=(?!=)",
    r"compareSession_\.RoleOrder\(\)\s*=(?!=)",
    r"compareSession_\.VersionItems\(\)\.(?:clear|push_back|erase)\(",
    r"compareSession_\.VersionStripActive\(\)\s*=(?!=)",
    r"compareSession_\.DirectRecallSession\(\)\s*=(?!=)",
    r"compareSession_\.Recall(?:OwnerImage|OwnerPath|OwnerIdentity|Paths|Identities|Layout|RoleMru|Valid)\(\)",
    r"compareSession_\.PrefixRuleActive\(\)\s*=(?!=)",
    r"compareSession_\.PrefixRuleBase\(\)\s*=(?!=)",
    r"compareSession_\.PrefixRuleBase\(\)\.clear\(",
    r"compareSession_\.PendingPrefixAfterFolderScan\(\)\s*=(?!=)",
    r"compareSession_\.InteractiveProxyImage\(\)\s*\[[^]]+\]\s*=(?!=)",
    r"compareSession_\.InteractiveProxyImage\(\)\s*\[[^]]+\]\.reset\(",
]
for pattern in forbidden_main_patterns:
    if re.search(pattern, main):
        errors.append(f"ViewerApp still mutates Compare auxiliary state directly: {pattern}")

required_main_tokens = [
    "compareSession_.ConfigureLayout(",
    "compareSession_.PromoteRoleMru(",
    "compareSession_.CommitVersionItems(",
    "compareSession_.SetPrefixRule(",
    "compareSession_.SnapshotDirectRecall()",
    "compareSession_.CommitDirectRecall(",
    "compareSession_.CaptureInteractiveProxyFromPane(",
]
for token in required_main_tokens:
    if token not in main:
        errors.append(f"ViewerApp is not routed through Compare auxiliary behavior: {token}")

if "QiewerModularizationV3Phase15CompareAuxOwnershipContract" not in cmake:
    errors.append("Phase 15 Compare auxiliary ownership contract is not registered in CMake")

if errors:
    print("PHASE 15 COMPARE AUX OWNERSHIP CONTRACT FAILED")
    for error in errors:
        print(f"- {error}")
    sys.exit(1)
print("PASS: Compare layout/MRU/version/prefix/recall/proxy business state is behavior-owned by CompareSessionRuntime")
