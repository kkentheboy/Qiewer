"""Select validation from the current CMake codemodel and CTest inventory.

run_validation.ps1 owns configuration, building and execution. This helper only
reads dependency inputs and returns a plan; it never records reusable PASS state.
"""
from __future__ import annotations

import argparse
import ast
import fnmatch
import json
from pathlib import Path
import re
import subprocess


class FullRequired(Exception):
    pass


def matches(path: str, pattern: str) -> bool:
    return fnmatch.fnmatchcase(path.lower(), pattern.lower())


def relative(root: Path, path: Path) -> str | None:
    try:
        return path.resolve().relative_to(root).as_posix()
    except ValueError:
        return None


def read_model(root: Path, build: Path, configuration: str) -> dict:
    reply = build / ".cmake/api/v1/reply"
    indexes = sorted(reply.glob("index-*.json"))
    if not indexes:
        raise FullRequired("CMake codemodel is unavailable")
    index = json.loads(indexes[-1].read_text(encoding="utf-8"))
    ref = index["reply"].get("codemodel-v2", {})
    if "jsonFile" not in ref:
        raise FullRequired("CMake did not answer the codemodel-v2 query")
    model = json.loads((reply / ref["jsonFile"]).read_text(encoding="utf-8"))
    if Path(model["paths"]["source"]).resolve() != root:
        raise FullRequired("CMake codemodel belongs to another source tree")
    configs = model["configurations"]
    selected = [c for c in configs if c["name"].lower() == configuration.lower()]
    if not selected and len(configs) == 1 and not configs[0]["name"]:
        selected = configs
    if len(selected) != 1:
        raise FullRequired(f"CMake configuration {configuration!r} is unavailable")
    return {t["id"]: json.loads((reply / t["jsonFile"]).read_text(encoding="utf-8"))
            for t in selected[0]["targets"]}


class Dependencies:
    def __init__(self, root: Path, paths: list[str], script_inputs: dict | None = None,
                 include_directories: set[Path] | None = None,
                 test_inputs: dict | None = None):
        self.root = root
        self.paths = set(paths)
        self.by_name: dict[str, set[str]] = {}
        for path in paths:
            self.by_name.setdefault(Path(path).name.lower(), set()).add(path)
        self.include_cache: dict[str, set[str]] = {}
        self.text_cache: dict[str, str] = {}
        self.script_inputs = script_inputs or {}
        self.test_inputs = test_inputs or {}
        self.include_directories = include_directories or set()
        self.global_includes: dict[str, set[str]] = {}
        self.local_includes: dict[tuple[Path, str], set[str]] = {}

    def resolve_literal(self, value: str, parent: str) -> set[str]:
        value = value.replace("\\", "/")
        if not value or any(c in value for c in '\n\r\0'):
            return set()
        absolute = relative(self.root, self.root / value)
        local = relative(self.root, self.root / Path(parent).parent / value)
        if absolute in self.paths:
            return {absolute}
        if local in self.paths:
            return {local}
        # A split Path expression or an include resolved via an include directory
        # can name only the basename. Include every candidate, never guess one.
        return {p for p in self.by_name.get(Path(value).name.lower(), set())
                if "/" not in value or p.lower().endswith("/" + value.lower())}

    def includes(self, path: str) -> set[str]:
        if path in self.include_cache:
            return self.include_cache[path]
        dependencies = {path}
        self.include_cache[path] = dependencies
        source = self.root / path
        if not source.is_file():
            return dependencies  # deleted headers remain visible to includers
        text = source.read_text(encoding="utf-8-sig", errors="replace")
        self.text_cache[path] = text
        for value in re.findall(r'^\s*#\s*include\s*[<"]([^>"\r\n]+)[>"]', text, re.M):
            # Include generated and dependency headers too: an untracked bridge
            # header can itself include an edited tracked project interface.
            if value not in self.global_includes:
                found = {p for p in self.by_name.get(Path(value).name.lower(), set())
                         if "/" not in value or p.lower().endswith("/" + value.lower())}
                for directory in self.include_directories | {self.root}:
                    candidate = directory / value
                    if candidate.is_file() and (resolved := relative(self.root, candidate)) is not None:
                        found.add(resolved)
                self.global_includes[value] = found
            key = (source.parent, value)
            if key not in self.local_includes:
                candidate = source.parent / value
                resolved = relative(self.root, candidate)
                self.local_includes[key] = ({resolved} if resolved is not None
                                            and (candidate.is_file() or resolved in self.paths) else set())
            dependencies.update(self.global_includes[value] | self.local_includes[key])
        return dependencies

    def check_macro_includes(self, inputs: set[str], target: dict):
        defined = {entry["define"].split("=", 1)[0]
                   for group in target.get("compileGroups", []) for entry in group.get("defines", [])}
        for path in inputs:
            defined.update(re.findall(r'^\s*#\s*define\s+(\w+)', self.text_cache.get(path, ""), re.M))
        for path in inputs:
            # Untracked dependency sources are configured by the target's CMake
            # inputs, not editable candidate files. Their literal includes are
            # still traversed; macro configuration changes are Full via CMake.
            if path not in self.paths:
                continue
            guards = []
            for line in self.text_cache.get(path, "").splitlines():
                directive = re.match(r'^\s*#\s*(\w+)\s*(.*)', line)
                if not directive:
                    continue
                kind, value = directive.groups()
                if kind in {"if", "ifdef", "ifndef"}:
                    positive = (re.fullmatch(r'defined\s*\(?\s*(\w+)\s*\)?', value)
                                if kind == "if" else re.fullmatch(r'(\w+)', value) if kind == "ifdef" else None)
                    guards.append(positive[1] if positive else None)
                elif kind in {"else", "elif"} and guards:
                    guards[-1] = None
                elif kind == "endif" and guards:
                    guards.pop()
                elif kind == "include" and re.fullmatch(r'\w+', value):
                    # Optional vendor configuration hooks guarded by their own
                    # undefined macro are inactive. Active/computed macro paths
                    # remain a Full fallback, never guessed from a filename.
                    if value in guards and value not in defined:
                        continue
                    raise FullRequired(f"Macro include cannot be narrowed safely: {path}")

    def source_closure(self, initial: set[str]) -> set[str]:
        result = set(initial)
        pending = list(initial)
        while pending:
            path = pending.pop()
            if Path(path).suffix.lower() not in {".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".inl", ".inc"}:
                continue
            for dependency in self.includes(path):
                if dependency not in result:
                    result.add(dependency)
                    pending.append(dependency)
        return result

    def script_dependencies(self, path: str, visited: set[str] | None = None) -> set[str] | None:
        """Recognize literal source readers; opaque/dynamic scripts run conservatively.

        Script subprocesses and computed readers cannot safely be inferred from
        filenames. None means run this check for every production change.
        """
        visited = set() if visited is None else visited
        if path in visited:
            return set()
        visited.add(path)
        if path in self.script_inputs:
            return {path} | {candidate for candidate in self.paths
                             if any(matches(candidate, pattern) for pattern in self.script_inputs[path])}
        if Path(path).suffix != ".py" or not (self.root / path).is_file():
            return None
        tree = ast.parse((self.root / path).read_text(encoding="utf-8-sig"))
        # Calls that scan/execute inputs dynamically are deliberately conservative.
        opaque = {"glob", "rglob", "iterdir", "walk", "run", "Popen", "check_call", "check_output"}
        if any(isinstance(n, ast.Call) and isinstance(n.func, ast.Attribute)
               and n.func.attr in opaque for n in ast.walk(tree)):
            return None
        dependencies = {path}
        environment = {"__file__": str(self.root / path)}

        def evaluate(node):
            if isinstance(node, ast.Constant):
                return node.value
            if isinstance(node, ast.Name):
                return environment[node.id]
            if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Div):
                return Path(evaluate(node.left)) / evaluate(node.right)
            if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
                return evaluate(node.left) + evaluate(node.right)
            if isinstance(node, ast.Attribute) and node.attr in {"parent", "parents"}:
                return getattr(evaluate(node.value), node.attr)
            if isinstance(node, ast.Subscript):
                return evaluate(node.value)[evaluate(node.slice)]
            if isinstance(node, ast.Call):
                if isinstance(node.func, ast.Name) and node.func.id == "Path":
                    return Path(*(evaluate(arg) for arg in node.args))
                if isinstance(node.func, ast.Attribute) and node.func.attr in {"resolve", "joinpath", "with_name"}:
                    return getattr(evaluate(node.func.value), node.func.attr)(*(evaluate(arg) for arg in node.args))
            raise ValueError("computed script input")

        # Only literal path operations are evaluated, never script expressions,
        # imports, file reads or executable code. Computed readers run universally.
        for node in tree.body:
            if isinstance(node, ast.Assign):
                try:
                    value = evaluate(node.value)
                except (KeyError, ValueError, TypeError, AttributeError, IndexError, OSError):
                    for name in node.targets:
                        if isinstance(name, ast.Name):
                            environment.pop(name.id, None)
                    continue
                for name in node.targets:
                    if isinstance(name, ast.Name):
                        environment[name.id] = value
        for node in ast.walk(tree):
            reader = None
            if isinstance(node, ast.Call):
                if isinstance(node.func, ast.Attribute) and node.func.attr in {
                        "read_text", "read_bytes", "open", "exists", "is_file", "stat"}:
                    reader = node.func.value
                elif isinstance(node.func, ast.Name) and node.func.id == "open":
                    if not node.args:
                        return None
                    reader = node.args[0]
            if reader is not None:
                parameters = {arg.arg for arg in ast.walk(tree) if isinstance(arg, ast.arg)}
                if any(isinstance(n, ast.Name) and n.id in parameters for n in ast.walk(reader)):
                    return None
                try:
                    value = evaluate(reader)
                    dependencies.update(self.resolve_literal(str(value), path))
                except (KeyError, ValueError, TypeError, AttributeError, IndexError, OSError):
                    return None
            if isinstance(node, (ast.Import, ast.ImportFrom)):
                modules = ([node.module] if isinstance(node, ast.ImportFrom)
                           else [alias.name for alias in node.names])
                for module in modules:
                    if not module:
                        continue
                    imported = self.resolve_literal(module.replace(".", "/") + ".py", path)
                    for dependency in imported:
                        nested = self.script_dependencies(dependency, visited)
                        if nested is None:
                            return None
                        dependencies.update(nested)
        if len(dependencies) == 1:
            return None
        return dependencies

    def test_dependencies(self, test_name: str, scripts: list[str]) -> set[str]:
        patterns = self.test_inputs[test_name]
        matched = {candidate for candidate in self.paths
                   if any(matches(candidate, pattern) for pattern in patterns)}
        return set(scripts) | matched


def make_plan(root: Path, build: Path, files: list[str], policy: dict,
              targets: dict, inventory: dict, paths: list[str]) -> dict:
    for path in files:
        if any(matches(path, pattern) for pattern in policy["full_paths"]):
            raise FullRequired(f"Shared build/resource input changed: {path}")
    include_directories = {Path(entry["path"]).resolve()
                           for target in targets.values() for group in target.get("compileGroups", [])
                           for entry in group.get("includes", [])
                           if relative(root, Path(entry["path"])) is not None}
    dependencies = Dependencies(root, sorted(set(paths) | set(files)), policy.get("source_check_inputs"),
                                include_directories, policy.get("test_check_inputs"))
    changed = set(files)
    affected_by_file = {path: set() for path in files}
    affected = set()
    covered = set()
    for target_id, target in targets.items():
        initial = {p for source in target.get("sources", [])
                   if (p := relative(root, (build if source.get("isGenerated") else root) / source["path"])) is not None}
        for group in target.get("compileGroups", []):
            for entry in group.get("defines", []):
                _, _, value = entry["define"].partition("=")
                if value:
                    initial.update(dependencies.resolve_literal(value.strip('"'), "CMakeLists.txt"))
            if any(re.search(r'(?:^|\s)(?:/FI|-include)\S*', entry["fragment"])
                   for entry in group.get("compileCommandFragments", [])):
                raise FullRequired(f"Forced include needs complete validation: {target['name']}")
        inputs = dependencies.source_closure(initial)
        dependencies.check_macro_includes(inputs, target)
        if changed & inputs:
            affected.add(target_id)
            covered.update(changed & inputs)
            for path in changed & inputs:
                affected_by_file[path].add(target_id)
    # The codemodel supplies both link and add_dependencies edges. Follow all
    # reverse edges so a shared library change selects its test consumers too.
    for reach in affected_by_file.values():
        while True:
            consumers = {key for key, target in targets.items()
                         if any(dep["id"] in reach for dep in target.get("dependencies", []))}
            if consumers <= reach:
                break
            reach.update(consumers)
        affected.update(reach)
    artifact_targets: dict[str, str] = {}
    targets_by_name: dict[str, str] = {}
    for key, target in targets.items():
        if target.get("artifacts"):
            targets_by_name[target["name"]] = key
        for artifact in target.get("artifacts", []):
            artifact_targets[str((build / artifact["path"]).resolve()).lower()] = key
    selected = set()
    build_targets = set(policy["application_targets"])
    native_selected = set()
    conservative = set()
    for test in inventory["tests"]:
        properties = {p["name"]: p["value"] for p in test.get("properties", [])}
        labels = set(properties.get("LABELS", []))
        if policy["soak_label"] in labels or "core-aggregate" in labels:
            continue
        # Interactive GUI tests are opt-in for Auto. They must have an
        # explicit per-test UI input scope; shared executable dependencies
        # alone must never pull a desktop-interaction test into a fast run.
        if "gui-interactive" in labels and test["name"] not in dependencies.test_inputs:
            continue
        command = test.get("command", [])
        if not command:
            if test["name"] in targets_by_name:
                command_targets = {targets_by_name[test["name"]]}
            else:
                raise FullRequired(f"CTest command unavailable: {test['name']}")
        else:
            command_targets = {artifact_targets[str((build / arg).resolve()).lower()]
                               for arg in command
                               if str((build / arg).resolve()).lower() in artifact_targets}
        scripts = [p for arg in command if (p := relative(root, build / arg)) is not None
                   and Path(p).suffix.lower() in {".py", ".ps1", ".cmake", ".bat"}]
        if not command_targets and not scripts:
            raise FullRequired(f"Unrecognized CTest command: {test['name']}")
        if test["name"] in dependencies.test_inputs:
            # An explicit per-test input scope is authoritative. Do not also
            # select every test that happens to share a linked executable.
            inputs = dependencies.test_dependencies(test["name"], scripts)
            run = bool(inputs & changed)
            covered.update(inputs & changed)
        else:
            run = bool(command_targets & affected)
            for script in scripts:
                inputs = dependencies.script_dependencies(script)
                if inputs is None or inputs & changed:
                    run = True
                if inputs is None:
                    conservative.add(test["name"])
                if inputs:
                    covered.update(inputs & changed)
        if run:
            selected.add(test["name"])
            native_selected.update(command_targets)
            build_targets.update(targets[key]["name"] for key in command_targets)
    uncovered = changed - covered
    if uncovered:
        raise FullRequired("No reliable dependency coverage for: " + ", ".join(sorted(uncovered)))

    # Full is reserved for changes whose dependency scope reaches most of the
    # normal CTest inventory. A missing direct runtime test is build-only, not
    # a reason to execute unrelated modules.
    full_test_ratio = float(policy.get("full_test_ratio", 0.75))
    if not 0.0 < full_test_ratio <= 1.0:
        raise ValueError("full_test_ratio must be in (0, 1]")

    def labels_for(test: dict) -> set[str]:
        return {
            value for prop in test.get("properties", []) if prop.get("name") == "LABELS"
            for value in prop.get("value", [])
        }

    full_suite_tests = [
        test for test in inventory["tests"]
        if not labels_for(test).intersection({policy["soak_label"], "gui-interactive", "core-aggregate"})
    ]
    normal_test_count = len(full_suite_tests)
    full_impact_count = sum(
        1 for test in full_suite_tests if test["name"] in selected
    )
    if normal_test_count and full_impact_count / normal_test_count >= full_test_ratio:
        raise FullRequired(
            f"Dependency impact selects {full_impact_count}/{normal_test_count} non-soak, "
            f"non-interactive tests (Full threshold {full_test_ratio:.0%})"
        )

    # Report production files that are compiled through the application but
    # have no directly selected native test consumer. Their validation is the
    # affected-target build plus any selected static/source-reader checks.
    build_only = [
        path for path, reach in affected_by_file.items()
        if reach and Path(path).suffix.lower() not in {".py", ".ps1"}
        and not (reach & native_selected)
    ]
    reason = ("dependency-scoped CTest selection" if selected
              else "affected application targets build; no direct CTest mapping")
    return {"mode": "Targeted", "reason": reason,
            "targets": sorted(build_targets), "tests": sorted(selected),
            "build_only_files": sorted(build_only),
            "conservative_checks": sorted(conservative)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--configuration", default="Release")
    parser.add_argument("--changed-file", action="append", default=[])
    args = parser.parse_args()
    root = args.root.resolve()
    build = args.build_dir.resolve()
    try:
        if not build.is_relative_to(root) or build == root:
            raise ValueError("Build directory must be inside the project")
        policy = json.loads((root / "tools/validation_policy.json").read_text(encoding="utf-8-sig"))
        tracked = subprocess.run(["git", "-C", str(root), "ls-files", "-z"], check=True,
                                 stdout=subprocess.PIPE).stdout.decode("utf-8").split("\0")
        inventory = json.loads(subprocess.run(
            ["ctest", "--test-dir", str(build), "-C", args.configuration, "--show-only=json-v1"],
            check=True, stdout=subprocess.PIPE, encoding="utf-8").stdout)
        plan = make_plan(root, build, args.changed_file,
                         {**policy["production_validation"], "soak_label": policy["soak"]["label"]},
                         read_model(root, build, args.configuration), inventory, [p for p in tracked if p])
    except (FullRequired, KeyError, ValueError, OSError, subprocess.CalledProcessError) as error:
        plan = {"mode": "Full", "reason": str(error), "targets": [], "tests": []}
    print(json.dumps(plan, ensure_ascii=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
