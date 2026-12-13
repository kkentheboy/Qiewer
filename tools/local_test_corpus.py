"""Read-only inputs for local Qiewer tests."""

from pathlib import Path


def desktop_test_corpus() -> Path:
    return (Path.home() / "Desktop" / "testfile").resolve()


def desktop_sample(name: str) -> Path:
    corpus = desktop_test_corpus()
    sample = (corpus / name).resolve()
    if not sample.is_relative_to(corpus):
        raise ValueError(f"sample must stay inside the Desktop testfile directory: {sample}")
    return sample


def resolve_local_test_input(path: str | Path, project: Path) -> Path:
    sample = Path(path).resolve()
    if not (sample.is_relative_to(project.resolve()) or
            sample.is_relative_to(desktop_test_corpus())):
        raise ValueError(f"sample must be inside the project or Desktop testfile: {sample}")
    if not sample.is_file():
        raise FileNotFoundError(sample)
    return sample
