"""Source views for C++ contracts and test drivers."""

from collections.abc import Callable, Iterator
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]
MAIN_CPP = Path("src/main.cpp")

# Consume comments and literals before looking for an include on a later line.
# Headers remain in the source view. The compiler evaluates conditional guards.
_SOURCE_TOKENS = re.compile(
    r'^[ \t]*#[ \t]*include[ \t]*"(?P<include>[^"\n]+\.inc)"'
    r'[ \t]*(?://[^\n]*|/\*[^\n]*?\*/[ \t]*)?(?:\n|$)'
    r'|//(?:[^\n]|(?<=\\)\n)*'
    r'|/\*[\s\S]*?\*/'
    r'|\b(?:u8|u|U|L)?R"(?P<delimiter>[^()\\\s]{0,16})\([\s\S]*?\)(?P=delimiter)"'
    r'|"(?:\\[\s\S]|[^"\\\n])*"'
    r"|'(?:\\[\s\S]|[^'\\\n])*'",
    re.MULTILINE,
)


def read_source_fragment(path: Path | str, root: Path = ROOT) -> str:
    """Read one physical file using normalized line endings."""
    return (root / path).read_text(encoding="utf-8-sig")


def read_main_cpp(root: Path = ROOT) -> str:
    """Read the physical main.cpp, including its literal include directives."""
    return read_source_fragment(MAIN_CPP, root)


def configured_viewer_app_slices(root: Path = ROOT) -> tuple[Path, ...]:
    """Read the slice list used by the production generator and Qiewer target."""
    cmake = read_source_fragment("CMakeLists.txt", root)
    match = re.search(r"(?m)^\s*set\(QIEWER_VIEWER_APP_SLICES\n([^)]*)\)", cmake)
    if match is None:
        raise ValueError("CMakeLists.txt: missing QIEWER_VIEWER_APP_SLICES")
    return tuple(Path(line.strip()) for line in match[1].splitlines() if line.strip())


def _expand(
    path: Path, stack: tuple[Path, ...], include: Callable[[Path], bool] | None
) -> Iterator[str]:
    path = path.resolve()
    chain = (*stack, path)
    if path in stack:
        raise ValueError("Circular .inc include: " + " -> ".join(map(str, chain)))
    try:
        source = read_source_fragment(path)
    except FileNotFoundError as error:
        raise FileNotFoundError("Missing source: " + " -> ".join(map(str, chain))) from error

    position = 0
    for token in _SOURCE_TOKENS.finditer(source):
        reference = token["include"]
        if reference is None:
            continue
        fragment = path.parent / reference
        if include is not None and not include(fragment):
            continue
        yield source[position:token.start()]
        expanded = "".join(_expand(fragment, chain, include))
        yield expanded
        if expanded and not expanded.endswith("\n") and token[0].endswith("\n"):
            yield "\n"
        position = token.end()
    yield source[position:]


def read_source_with_includes(path: Path | str, root: Path = ROOT) -> str:
    """Read a translation unit with its .inc files expanded in place."""
    return "".join(_expand(root / path, (), None))


def read_viewer_app_source(
    root: Path = ROOT, *, include: Callable[[Path], bool] | None = None
) -> str:
    """Expand referenced .inc files in place, retaining conditional directives.

    An optional include predicate narrows a contract to selected source files.
    """
    return "".join(_expand(root / MAIN_CPP, (), include))


def read_viewer_app_main_body(root: Path = ROOT, *, extra: tuple[str, ...] = ()) -> str:
    """Read code originating in main.cpp, optionally including named fragments.

    Existing fragments remain separate for contracts scoped to the main body or
    anchored on a literal include.
    """
    slices = {(root / path).resolve() for path in configured_viewer_app_slices(root)}
    slices.update((root / path).resolve() for path in extra)
    return read_viewer_app_source(root, include=lambda path: path.resolve() in slices)


def read_psd_quick_edit_source(root: Path = ROOT) -> str:
    """Read the PSD editor window with its .inc files expanded in place."""
    return read_source_with_includes("external/PsdQuickEdit/src/psd_quick_edit_window.cpp", root)


def read_production_source(path: Path | str) -> str:
    """Read a generated production translation unit or compiler preprocessor output."""
    return read_source_fragment(path)
