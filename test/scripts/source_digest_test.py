import hashlib
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "cmake" / "nesso_source_digest.cmake"


def cmake_command() -> str | None:
    return os.environ.get("NESSO_CMAKE_COMMAND") or shutil.which("cmake")


def reference_digest(root: pathlib.Path) -> str:
    """The algorithm cmake/nesso_source_digest.cmake documents."""
    src = root / "src"
    if not src.is_dir():
        return ""
    paths = sorted(
        (path.relative_to(root).as_posix() for path in src.rglob("*") if path.is_file()),
        key=lambda name: name.encode(),
    )
    if not paths:
        return ""
    manifest = "".join(
        f"{len(name.encode())}:{name}:{hashlib.sha256((root / name).read_bytes()).hexdigest()}\n" for name in paths
    )
    return hashlib.sha256(manifest.encode()).hexdigest()


def write_tree(root: pathlib.Path) -> None:
    (root / "src" / "core").mkdir(parents=True)
    (root / "src" / "CMakeLists.txt").write_text("add_subdirectory(core)\n")
    (root / "src" / "core" / "a.cpp").write_bytes(b"int a = 1;\n")
    (root / "src" / "core" / "b.hpp").write_bytes(b"#pragma once\n\x00\xff binary\n")
    (root / "outside.txt").write_text("not under src\n")


class SourceDigestTest(unittest.TestCase):
    def setUp(self) -> None:
        self.cmake = cmake_command()
        if self.cmake is None:
            self.skipTest("cmake is not available")
        temp = tempfile.TemporaryDirectory(prefix="nesso-source-digest-")
        self.addCleanup(temp.cleanup)
        self.temp = pathlib.Path(temp.name)

    def digest(self, root: pathlib.Path) -> str:
        output = self.temp / f"digest-{root.name}.txt"
        result = subprocess.run(
            [
                self.cmake,
                f"-DNESSO_DIGEST_ROOT={root}",
                f"-DNESSO_DIGEST_OUTPUT={output}",
                "-P",
                str(SCRIPT),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        return output.read_text()

    def test_equal_trees_in_two_directories_have_one_digest(self) -> None:
        first = self.temp / "first"
        second = self.temp / "second"
        write_tree(first)
        write_tree(second)
        digest = self.digest(first)
        self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertEqual(digest, self.digest(second))
        self.assertEqual(digest, reference_digest(first))

    def test_one_changed_byte_changes_the_digest(self) -> None:
        tree = self.temp / "tree"
        write_tree(tree)
        before = self.digest(tree)
        (tree / "src" / "core" / "a.cpp").write_bytes(b"int a = 2;\n")
        self.assertNotEqual(before, self.digest(tree))

    def test_a_renamed_file_changes_the_digest(self) -> None:
        tree = self.temp / "tree"
        write_tree(tree)
        before = self.digest(tree)
        (tree / "src" / "core" / "a.cpp").rename(tree / "src" / "core" / "c.cpp")
        self.assertNotEqual(before, self.digest(tree))

    def test_a_file_outside_src_does_not_change_the_digest(self) -> None:
        tree = self.temp / "tree"
        write_tree(tree)
        before = self.digest(tree)
        (tree / "outside.txt").write_text("changed\n")
        self.assertEqual(before, self.digest(tree))

    def test_a_tree_without_src_files_has_no_digest(self) -> None:
        missing = self.temp / "missing"
        missing.mkdir()
        self.assertEqual(self.digest(missing), "")
        empty = self.temp / "empty"
        (empty / "src").mkdir(parents=True)
        self.assertEqual(self.digest(empty), "")

    def test_an_unreadable_file_leaves_no_digest(self) -> None:
        if hasattr(os, "geteuid") and os.geteuid() == 0:
            self.skipTest("root can read a file without read permission")
        tree = self.temp / "tree"
        write_tree(tree)
        blocked = tree / "src" / "core" / "a.cpp"
        blocked.chmod(0)
        self.addCleanup(blocked.chmod, 0o644)
        self.assertEqual(self.digest(tree), "")

    def test_the_repository_digest_follows_the_documented_algorithm(self) -> None:
        self.assertEqual(self.digest(ROOT), reference_digest(ROOT))


if __name__ == "__main__":
    unittest.main()
