import hashlib
import importlib.machinery
import importlib.util
import json
import os
import pathlib
import stat
import subprocess
import sys
import tempfile
import textwrap
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "bench"
BASELINE = ROOT / "bench" / "baseline.json"
STUB = textwrap.dedent(
    """\
    #!/usr/bin/env python3
    import json
    import os
    import sys
    from pathlib import Path
    args = sys.argv[1:]
    log = os.environ.get("NESSO_ARGV_LOG")
    if log:
        path = Path(log)
        current = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else []
        current.append({
            "args": args,
            "xdg": os.environ.get("XDG_CACHE_HOME"),
            "cache": os.environ.get("NESSO_CACHE"),
            "cap": os.environ.get("NESSO_CACHE_MAX_BYTES"),
        })
        path.write_text(json.dumps(current), encoding="utf-8")
    if args[0] != "grep":
        raise SystemExit(2)
    warm = False
    if "--cache" in args:
        segment = Path(os.environ["XDG_CACHE_HOME"]) / "nesso" / "embeddings" / "v1" / "ns" / "seg-1.nec"
        warm = segment.is_file()
        if os.environ.get("NESSO_STUB_INERT") != "1":
            segment.parent.mkdir(parents=True, exist_ok=True)
            segment.write_bytes(b"x" * 5000)
    if warm and os.environ.get("NESSO_STUB_DIVERGE") == "1":
        sys.stdout.write("other\\n")
    else:
        sys.stdout.write("match\\n")
    raise SystemExit(0)
    """
)
FAKE_TIME = textwrap.dedent(
    """\
    #!/usr/bin/env python3
    import subprocess
    import sys
    from pathlib import Path
    args = sys.argv[1:]
    out = None
    index = 0
    while index < len(args):
        if args[index] == "-o":
            out = args[index + 1]
            index += 2
            continue
        if args[index] == "-f":
            index += 2
            continue
        break
    completed = subprocess.run(args[index:], check=False)
    counter = Path(__file__).with_suffix(".count")
    seen = int(counter.read_text(encoding="utf-8")) if counter.is_file() else 0
    counter.write_text(str(seen + 1), encoding="utf-8")
    walls = ("3.000000 4096", "3.500000 4200", "0.750000 2048")
    if out is not None:
        with open(out, "w", encoding="utf-8") as handle:
            handle.write(walls[min(seen, 2)] + "\\n")
    raise SystemExit(completed.returncode)
    """
)


def load_bench():
    loader = importlib.machinery.SourceFileLoader("nesso_bench_cache", str(SCRIPT))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    if spec is None:
        raise AssertionError(f"cannot load {SCRIPT}")
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


def write_executable(path: pathlib.Path, source: str) -> None:
    path.write_text(source, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IEXEC)


def model_dir(directory: pathlib.Path) -> pathlib.Path:
    model = directory / "model"
    model.mkdir()
    (model / "model.onnx").write_bytes(b"x")
    (model / "vocab.txt").write_bytes(b"x")
    return model


def baseline_digest() -> str | None:
    if not BASELINE.is_file():
        return None
    return hashlib.sha256(BASELINE.read_bytes()).hexdigest()


class BenchCacheTest(unittest.TestCase):
    def run_bench(self, directory: pathlib.Path, extra_env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
        binary = directory / "nesso"
        timer = directory / "time"
        write_executable(binary, STUB)
        write_executable(timer, FAKE_TIME)
        env = os.environ.copy()
        env.pop("GITHUB_SHA", None)
        env["NESSO_THREADS"] = "2"
        env["NESSO_BENCH_TIME"] = str(timer)
        env["NESSO_ARGV_LOG"] = str(directory / "argv.json")
        # A caller that asks for the cache must not move the bench into its cache.
        env["NESSO_CACHE"] = "1"
        env["XDG_CACHE_HOME"] = str(directory / "user-cache")
        env.update(extra_env or {})
        return subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                "--dataset",
                "cache",
                "--lines",
                "40",
                "--binary",
                str(binary),
                "--model-dir",
                str(model_dir(directory)),
                "--output",
                str(directory / "out.json"),
            ],
            capture_output=True,
            text=True,
            check=False,
            env=env,
        )

    def test_default_is_the_ten_thousand_line_profile_log(self) -> None:
        self.assertEqual(load_bench().CACHE_DEFAULT_LINES, 10_000)

    def test_times_cold_populate_and_warm_grep_with_identical_stdout(self) -> None:
        before = baseline_digest()
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_bench(directory)
            self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
            text = (directory / "out.json").read_text(encoding="utf-8")
            payload = json.loads(text)
            invocations = json.loads((directory / "argv.json").read_text(encoding="utf-8"))
            user_cache_exists = (directory / "user-cache").exists()

        self.assertEqual(text, json.dumps(payload, indent=2) + "\n")
        self.assertEqual(
            set(payload),
            {
                "sha",
                "binary",
                "dataset",
                "query",
                "seed",
                "cpuModel",
                "nproc",
                "threads",
                "lines",
                "ok",
                "cold",
                "populate",
                "warm",
                "cacheAllocatedBytes",
                "stdoutIdentical",
            },
        )
        self.assertEqual(payload["dataset"], "cache")
        self.assertEqual(payload["lines"], 40)
        self.assertEqual(payload["threads"], "2")
        self.assertTrue(payload["ok"])
        self.assertTrue(payload["stdoutIdentical"])
        self.assertEqual(payload["cold"], {"exitCode": 0, "wallSeconds": 3.0, "peakRssBytes": 4096 * 1024})
        self.assertEqual(payload["populate"], {"exitCode": 0, "wallSeconds": 3.5, "peakRssBytes": 4200 * 1024})
        self.assertEqual(payload["warm"], {"exitCode": 0, "wallSeconds": 0.75, "peakRssBytes": 2048 * 1024})
        self.assertGreater(payload["cacheAllocatedBytes"], 0)

        self.assertEqual([("--cache" in item["args"]) for item in invocations], [False, True, True])
        self.assertTrue(all(item["args"][0] == "grep" for item in invocations))
        self.assertEqual({item["xdg"] for item in invocations}, {invocations[0]["xdg"]})
        self.assertIn("nesso-bench-cache-", invocations[0]["xdg"])
        self.assertEqual({item["cache"] for item in invocations}, {""})
        self.assertEqual({item["cap"] for item in invocations}, {""})
        self.assertFalse(user_cache_exists)
        self.assertEqual(baseline_digest(), before)

    def test_stdout_that_changes_with_the_cache_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_bench(directory, {"NESSO_STUB_DIVERGE": "1"})
            payload = json.loads((directory / "out.json").read_text(encoding="utf-8"))

        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("grep stdout changed with the cache", result.stdout)
        self.assertFalse(payload["ok"])
        self.assertFalse(payload["stdoutIdentical"])

    def test_a_cache_that_stores_nothing_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_bench(directory, {"NESSO_STUB_INERT": "1"})
            payload = json.loads((directory / "out.json").read_text(encoding="utf-8"))

        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("grep --cache stored nothing", result.stdout)
        self.assertFalse(payload["ok"])

    def test_a_failed_run_stops_the_tier(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            binary = directory / "nesso"
            timer = directory / "time"
            write_executable(binary, "#!/bin/sh\nexit 2\n")
            write_executable(timer, FAKE_TIME)
            env = dict(os.environ, NESSO_BENCH_TIME=str(timer))
            env.pop("GITHUB_SHA", None)
            result = subprocess.run(
                [
                    sys.executable,
                    str(SCRIPT),
                    "--dataset",
                    "cache",
                    "--lines",
                    "10",
                    "--binary",
                    str(binary),
                    "--model-dir",
                    str(model_dir(directory)),
                    "--output",
                    str(directory / "out.json"),
                ],
                capture_output=True,
                text=True,
                check=False,
                env=env,
            )
            payload = json.loads((directory / "out.json").read_text(encoding="utf-8"))

        self.assertEqual(result.returncode, 1)
        self.assertEqual(payload["error"], "cold: nesso exited 2")
        self.assertIsNone(payload["populate"])
        self.assertIsNone(payload["warm"])

    def test_rejected_flags(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            binary = directory / "nesso"
            write_executable(binary, STUB)
            common = [
                sys.executable,
                str(SCRIPT),
                "--dataset",
                "cache",
                "--binary",
                str(binary),
                "--model-dir",
                str(model_dir(directory)),
            ]
            for extra, word in ((["--mib", "1"], "--mib"), (["--lines", "0"], "positive"), (["--sizes", "10"], "--sizes")):
                result = subprocess.run([*common, *extra], capture_output=True, text=True, check=False)
                self.assertEqual(result.returncode, 1)
                self.assertIn(word, result.stderr)


if __name__ == "__main__":
    unittest.main()
