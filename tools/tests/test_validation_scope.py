"""Behavior tests for production validation selection; all fixtures stay local."""
from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("validation_scope", ROOT / "tools/validation_scope.py")
SCOPE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(SCOPE)


class SelectionTests(unittest.TestCase):
    def setUp(self):
        (ROOT / "test_artifacts").mkdir(exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(prefix="validation-scope-", dir=ROOT / "test_artifacts")
        self.root = Path(self.temporary.name).resolve()
        self.addCleanup(self.temporary.cleanup)
        self.build = self.root / "build"
        self.build.mkdir()
        self.paths = []
        self.policy = {"application_targets": ["App"], "full_paths": ["CMakeLists.txt", "cmake/**"],
                       "soak_label": "soak", "full_test_ratio": 0.75}
        self.write("src/a.cpp", '#include "a.h"\n')
        self.write("src/a.h", '#include "shared.h"\n')
        self.write("src/b.cpp", '#include "shared.h"\n')
        self.write("src/shared.h", "// shared interface\n")
        self.targets = {
            "a": self.target("A", ["src/a.cpp"], artifact="a.lib"),
            "b": self.target("B", ["src/b.cpp"], artifact="b.lib"),
            "ta": self.target("TestA", [], ["a"], "TestA.exe"),
            "tb": self.target("TestB", [], ["b"], "TestB.exe"),
            "app": self.target("App", [], ["a", "b"], "App.exe"),
            "soak": self.target("Soak", [], ["a"], "Soak.exe"),
        }
        self.inventory = {"tests": [
            self.make_test("TestA", "TestA.exe"),
            self.make_test("TestB", "TestB.exe"),
            self.make_test("Soak", "Soak.exe", ["soak"]),
            self.make_test("Aggregate", "TestA.exe", ["core-aggregate"]),
            self.make_test("Interactive", "TestA.exe", ["gui-interactive"]),
        ]}
        self.policy["test_check_inputs"] = {"Interactive": ["src/gui.cpp"]}

    def write(self, path, text):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8")
        if path not in self.paths:
            self.paths.append(path)

    @staticmethod
    def target(name, sources, dependencies=(), artifact=None):
        return {"name": name, "sources": [{"path": p} for p in sources],
                "dependencies": [{"id": d} for d in dependencies],
                "artifacts": [{"path": artifact}] if artifact else []}

    def make_test(self, name, executable, labels=()):
        return {"name": name, "command": [str(self.build / executable)],
                "properties": [{"name": "LABELS", "value": list(labels)}]}

    def plan(self, *changed):
        return SCOPE.make_plan(self.root, self.build, list(changed), self.policy,
                               self.targets, self.inventory, self.paths)

    def test_local_implementation_excludes_other_function_and_soak(self):
        plan = self.plan("src/a.cpp")
        self.assertEqual(plan["tests"], ["TestA"])
        self.assertEqual(plan["targets"], ["App", "TestA"])

    def test_core_aggregate_is_never_selected_for_targeted_validation(self):
        plan = self.plan("src/a.cpp")
        self.assertNotIn("Aggregate", plan["tests"])

    def test_gui_test_is_selected_only_for_declared_ui_inputs(self):
        self.write("src/gui.cpp", "// interactive UI input\n")
        plan = self.plan("src/gui.cpp")
        self.assertEqual(plan["tests"], ["Interactive"])

    def test_gui_test_is_not_selected_from_shared_executable_without_scope(self):
        self.policy["test_check_inputs"] = {}
        plan = self.plan("src/a.cpp")
        self.assertEqual(plan["tests"], ["TestA"])

    def test_shared_transitive_header_selects_full_when_all_tests_are_affected(self):
        with self.assertRaisesRegex(SCOPE.FullRequired, "Dependency impact selects 2/2"):
            self.plan("src/shared.h")

    def test_new_include_is_seen_without_object_depfiles(self):
        self.write("src/new.h", "// new interface\n")
        self.write("src/a.h", '#include "new.h"\n')
        self.assertEqual(self.plan("src/new.h")["tests"], ["TestA"])

    def test_deleted_header_remains_in_include_graph(self):
        (self.root / "src/a.h").unlink()
        self.assertEqual(self.plan("src/a.h")["tests"], ["TestA"])

    def test_rename_uses_old_and_new_paths_and_escalates_when_all_tests_are_affected(self):
        (self.root / "src/a.h").unlink()
        self.write("src/renamed.h", "// renamed\n")
        self.write("src/b.cpp", '#include "renamed.h"\n')
        with self.assertRaisesRegex(SCOPE.FullRequired, "Dependency impact selects 2/2"):
            self.plan("src/a.h", "src/renamed.h")

    def test_mixed_local_changes_escalate_when_the_union_is_the_full_suite(self):
        with self.assertRaisesRegex(SCOPE.FullRequired, "Dependency impact selects 2/2"):
            self.plan("src/a.cpp", "src/b.cpp")

    def test_unknown_production_falls_back(self):
        with self.assertRaisesRegex(SCOPE.FullRequired, "No reliable dependency"):
            self.plan("src/unmapped.cpp")

    def test_build_input_falls_back(self):
        with self.assertRaisesRegex(SCOPE.FullRequired, "Shared build"):
            self.plan("CMakeLists.txt")

    def test_application_only_change_is_build_only_not_full(self):
        self.write("src/main.cpp", "int main() {}")
        self.targets["app"]["sources"] = [{"path": "src/main.cpp"}]
        plan = self.plan("src/main.cpp")
        self.assertEqual(plan["tests"], [])
        self.assertEqual(plan["targets"], ["App"])
        self.assertEqual(plan["build_only_files"], ["src/main.cpp"])

    def test_mixed_application_change_reports_build_only_file_without_borrowing_coverage(self):
        self.write("src/main.cpp", "int main() {}")
        self.targets["app"]["sources"] = [{"path": "src/main.cpp"}]
        plan = self.plan("src/main.cpp", "src/a.cpp")
        self.assertEqual(plan["tests"], ["TestA"])
        self.assertEqual(plan["build_only_files"], ["src/main.cpp"])

    def test_untracked_bridge_header_still_reaches_project_interface(self):
        self.write("src/a.cpp", '#include "../build/bridge.h"\n')
        (self.build / "bridge.h").write_text('#include "../src/shared.h"\n')
        with self.assertRaisesRegex(SCOPE.FullRequired, "Dependency impact selects 2/2"):
            self.plan("src/shared.h")

    def test_optional_macro_hook_is_inactive_until_configured(self):
        self.write("src/a.cpp", '#include "a.h"\n#if defined(CUSTOM_HEADER)\n#include CUSTOM_HEADER\n#endif\n')
        self.assertEqual(self.plan("src/a.h")["tests"], ["TestA"])
        self.targets["a"]["compileGroups"] = [{"defines": [{"define": 'CUSTOM_HEADER="a.h"'}]}]
        with self.assertRaisesRegex(SCOPE.FullRequired, "Macro include"):
            self.plan("src/a.h")

    def test_macro_include_explains_full_fallback(self):
        self.write("src/a.cpp", "#include INPUT_HEADER\n")
        with self.assertRaisesRegex(SCOPE.FullRequired, "Macro include"):
            self.plan("src/a.cpp")

    def test_literal_source_checks_follow_their_inputs(self):
        self.write("tools/check_a.py", 'from pathlib import Path\nROOT = Path(__file__).resolve().parents[1]\n'
                   'text = (ROOT / "src/a.cpp").read_text()\n')
        self.inventory["tests"].append({"name": "CheckA", "command": ["python", str(self.root / "tools/check_a.py")]})
        self.assertEqual(self.plan("src/a.cpp")["tests"], ["CheckA", "TestA"])
        self.assertEqual(self.plan("src/b.cpp")["tests"], ["TestB"])

    def test_dynamic_reader_runs_conservatively(self):
        self.write("tools/check_dynamic.py", 'from pathlib import Path\n'
                   'known = Path("src/a.cpp").read_text()\n'
                   'def read(name):\n    return Path(name).read_text()\n')
        self.inventory["tests"].append({"name": "Dynamic", "command": ["python", str(self.root / "tools/check_dynamic.py")]})
        self.assertIn("Dynamic", self.plan("src/b.cpp")["tests"])

    def test_declared_computed_reader_uses_policy_scope(self):
        self.write("tools/check.ps1", "# computed reader verified separately\n")
        self.policy["source_check_inputs"] = {"tools/check.ps1": ["src/a.*"]}
        self.inventory["tests"].append({"name": "Computed", "command": ["powershell", str(self.root / "tools/check.ps1")]})
        self.assertIn("Computed", self.plan("src/a.cpp")["tests"])
        self.assertNotIn("Computed", self.plan("src/b.cpp")["tests"])

    def test_imported_reader_is_a_dependency(self):
        self.write("tools/reader.py", 'from pathlib import Path\ntext = Path("src/a.cpp").read_text()\n')
        self.write("tools/check.py", "import reader\n")
        self.inventory["tests"].append({"name": "Imported", "command": ["python", str(self.root / "tools/check.py")]})
        self.assertIn("Imported", self.plan("src/a.cpp")["tests"])
        self.assertNotIn("Imported", self.plan("src/b.cpp")["tests"])

    def test_test_check_inputs_narrows_suite_without_conservative_fallback(self):
        self.write("tools/run_contract_suite.py", "import runpy\n")
        self.policy["test_check_inputs"] = {
            "SuiteA": ["src/a.*"],
            "SuiteB": ["src/b.*"],
        }
        self.inventory["tests"].extend([
            {"name": "SuiteA", "command": ["python", str(self.root / "tools/run_contract_suite.py"), "--suite", "a"]},
            {"name": "SuiteB", "command": ["python", str(self.root / "tools/run_contract_suite.py"), "--suite", "b"]},
        ])
        plan = self.plan("src/a.cpp")
        self.assertEqual(plan["tests"], ["SuiteA", "TestA"])
        self.assertEqual(plan["conservative_checks"], [])

    def test_unbuilt_known_target_resolves_without_full_fallback(self):
        self.inventory["tests"][0]["command"] = []
        plan = self.plan("src/a.cpp")
        self.assertEqual(plan["tests"], ["TestA"])
        self.assertEqual(plan["targets"], ["App", "TestA"])

    def test_explicit_native_test_inputs_override_shared_executable_dependencies(self):
        self.inventory = {"tests": [
            self.make_test("SuiteA", "TestA.exe"),
            self.make_test("SuiteB", "TestA.exe"),
            self.make_test("Other", "TestB.exe"),
            self.make_test("Soak", "Soak.exe", ["soak"]),
        ]}
        self.policy["test_check_inputs"] = {
            "SuiteA": ["src/a.*"],
            "SuiteB": ["src/b.*"],
        }
        plan = self.plan("src/a.cpp")
        self.assertEqual(plan["tests"], ["SuiteA"])

    def test_module_cmake_change_uses_declared_module_tests(self):
        self.write("external/PsdQuickEdit/CMakeLists.txt", "add_library(Psd)")
        self.policy["test_check_inputs"] = {
            "TestA": ["external/PsdQuickEdit/CMakeLists.txt"],
        }
        plan = self.plan("external/PsdQuickEdit/CMakeLists.txt")
        self.assertEqual(plan["tests"], ["TestA"])
        self.assertIn("TestA", plan["targets"])

    def test_resource_change_is_scoped_not_full(self):
        self.write("resources/toolbar/icon.svg", "<svg/>")
        self.policy["test_check_inputs"] = {
            "TestA": ["resources/**"],
        }
        plan = self.plan("resources/toolbar/icon.svg")
        self.assertEqual(plan["tests"], ["TestA"])

    def test_missing_test_command_is_not_silent_skip(self):
        self.inventory["tests"].append({"name": "Unavailable", "command": []})
        with self.assertRaisesRegex(SCOPE.FullRequired, "CTest command unavailable"):
            self.plan("src/a.cpp")

    def test_missing_configuration_is_not_wrong_config_pass(self):
        reply = self.build / ".cmake/api/v1/reply"
        reply.mkdir(parents=True)
        (reply / "index-1.json").write_text(json.dumps({"reply": {"codemodel-v2": {"jsonFile": "model.json"}}}))
        (reply / "model.json").write_text(json.dumps({"paths": {"source": str(self.root)},
                                                     "configurations": [{"name": "Debug", "targets": []}]}))
        with self.assertRaisesRegex(SCOPE.FullRequired, "configuration"):
            SCOPE.read_model(self.root, self.build, "Release")

    def test_real_cmake_graph_and_ctest_selection(self):
        # LANGUAGES NONE keeps this cheap enough for G0 and independent of MSVC.
        self.write("CMakeLists.txt", '''cmake_minimum_required(VERSION 3.20)
project(ScopeFixture LANGUAGES NONE)
enable_testing()
add_custom_target(A SOURCES src/a.cpp)
add_custom_target(B SOURCES src/b.cpp)
add_custom_target(App)
add_dependencies(App A B)
add_custom_target(TestA)
add_dependencies(TestA A)
add_custom_target(TestB)
add_dependencies(TestB B)
add_test(NAME TestA COMMAND "${CMAKE_COMMAND}" -E true)
add_test(NAME TestB COMMAND "${CMAKE_COMMAND}" -E false)
''')
        query = self.build / ".cmake/api/v1/query/codemodel-v2"
        query.parent.mkdir(parents=True)
        query.touch()
        subprocess.run(["cmake", "-S", str(self.root), "-B", str(self.build)], check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        targets = SCOPE.read_model(self.root, self.build, "Release")
        # Utility targets have no artifact; pair the actual dependency graph
        # with executable-shaped commands without needing a compiler in G0.
        for target in targets.values():
            if target["name"] in {"TestA", "TestB"}:
                target["artifacts"] = [{"path": target["name"] + ".exe"}]
        self.targets = targets
        plan = self.plan("src/a.cpp")
        self.assertEqual(plan["tests"], ["TestA"])
        subprocess.run(["cmake", "--build", str(self.build), "--config", "Release", "--target", *plan["targets"]], check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        # TestB deliberately fails. An accidentally broadened selection fails
        # this real CTest execution rather than passing a command-shape mock.
        subprocess.run(["ctest", "--test-dir", str(self.build), "-C", "Release", "--no-tests=error", "-R",
                        "^(" + "|".join(plan["tests"]) + ")$"], check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


if __name__ == "__main__":
    unittest.main()
