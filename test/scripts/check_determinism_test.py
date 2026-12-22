import json
import os
import pathlib
import stat
import subprocess
import tempfile
import textwrap
import unittest


ROOT = pathlib.Path(__file__).resolve().parents[2]
GATE = ROOT / "scripts" / "check-determinism"


FAKE_BINARY = textwrap.dedent(
    """\
    #!/usr/bin/env python3
    import json
    import os
    import pathlib
    import sys

    args = sys.argv[1:]
    mode = args[0]
    output = pathlib.Path(args[args.index("-o") + 1]) if "-o" in args else None
    here = pathlib.Path(sys.argv[0]).parent
    cached = "--cache" in args
    ranking = args[args.index("--mode") + 1] if "--mode" in args else "auto"
    with (here / "cache-log").open("a") as handle:
        fields = (mode, str(cached), os.environ.get("XDG_CACHE_HOME", ""),
                  os.environ.get("NESSO_THREADS", ""), os.environ.get("NESSO_CACHE", "unset"), ranking)
        handle.write("|".join(fields) + "\\n")
    # Like nesso: an identifier query under auto ranks by BM25 and embeds
    # nothing, so it neither reads nor writes the cache.
    embeds = not (mode == "grep" and ranking == "auto" and (here / "auto-embeds-nothing").exists())
    warm = False
    if cached and embeds:
        home = os.environ.get("XDG_CACHE_HOME")
        if not home:
            raise SystemExit(3)
        segment = pathlib.Path(home) / "nesso" / "embeddings" / "v1" / "ns" / "seg-0000000000000001.nec"
        warm = segment.exists()
        if not (here / "cache-inert").exists():
            segment.parent.mkdir(parents=True, exist_ok=True)
            segment.write_bytes(b"entry")
    if mode == "index" and warm and (here / "cache-index-sensitive").exists():
        output.write_bytes(b"warm")
    elif mode == "grep" and warm and (here / "cache-sensitive").exists():
        sys.stdout.write(args[1] + "-warm\\n")
    elif mode == "index":
        marker = pathlib.Path(sys.argv[0]).with_name("unstable")
        if marker.exists():
            counter = marker.with_name("counter")
            value = int(counter.read_text()) if counter.exists() else 0
            counter.write_text(str(value + 1))
            output.write_bytes(f"unstable-{value}".encode())
        elif pathlib.Path(sys.argv[0]).with_name("thread-sensitive").exists():
            output.write_bytes(os.environ.get("NESSO_THREADS", "unset").encode())
        else:
            output.write_bytes(b"stable")
    elif mode in ("search", "grep"):
        query = args[1]
        log = pathlib.Path(sys.argv[0]).with_name("searches")
        with log.open("a") as handle:
            handle.write(query + "\\n")
        unstable_query_path = pathlib.Path(sys.argv[0]).with_name("unstable-query")
        unstable_query = unstable_query_path.read_text().strip() if unstable_query_path.exists() else None
        marker = pathlib.Path(sys.argv[0]).with_name("ranking-unstable")
        if marker.exists() or query == unstable_query:
            counter = marker.with_name("ranking-counter")
            value = int(counter.read_text()) if counter.exists() else 0
            counter.write_text(str(value + 1))
            sys.stdout.write(f"{query}-{value}\\n")
        else:
            sys.stdout.write(query + "\\n")
    elif mode == "mcp":
        seen = 0
        calls_logged = []
        for raw in sys.stdin:
            raw = raw.strip()
            if not raw:
                continue
            request = json.loads(raw)
            method = request.get("method")
            if method == "initialize":
                reply = {
                    "jsonrpc": "2.0",
                    "id": request["id"],
                    "result": {
                        "protocolVersion": "2025-11-25",
                        "capabilities": {"tools": {"listChanged": False}},
                        "serverInfo": {"name": "nesso", "version": "0.0.0"},
                    },
                }
                sys.stdout.write(json.dumps(reply, separators=(",", ":")) + "\\n")
            elif method == "notifications/initialized":
                continue
            elif method == "tools/call":
                seen += 1
                arguments = request["params"]["arguments"]
                calls_logged.append(arguments)
                if (here / "mcp-bad-json").exists():
                    sys.stdout.write("not-json\\n")
                    continue
                is_error = (here / "mcp-tool-error").exists()
                text = json.dumps(arguments, sort_keys=True, separators=(",", ":"))
                if (here / "mcp-warm-drift").exists() and seen > 1:
                    text += "-warm"
                reply = {
                    "jsonrpc": "2.0",
                    "id": request["id"],
                    "result": {
                        "content": [{"type": "text", "text": text}],
                        "isError": is_error,
                    },
                }
                sys.stdout.write(json.dumps(reply, separators=(",", ":")) + "\\n")
            else:
                raise SystemExit(4)
        with (here / "mcp-log").open("a") as handle:
            record = {
                "calls": len(calls_logged),
                "threads": os.environ.get("NESSO_THREADS", "unset"),
                "top_ks": [item.get("top_k") for item in calls_logged],
                "modes": [item.get("mode") for item in calls_logged],
            }
            handle.write(json.dumps(record, separators=(",", ":")) + "\\n")
    else:
        raise SystemExit(2)
    """
)


class CheckDeterminismTest(unittest.TestCase):
    def write_binary(self, directory: pathlib.Path, unstable: str | None) -> pathlib.Path:
        binary = directory / "fake-nesso"
        binary.write_text(FAKE_BINARY)
        binary.chmod(binary.stat().st_mode | stat.S_IXUSR)
        if unstable is not None:
            (directory / unstable).touch()
        return binary

    def run_gate(
        self,
        binary: pathlib.Path,
        directory: pathlib.Path,
        stress: str = "python3 -c 'import time; time.sleep(60)'",
        runs: str | None = "3",
        index_runs: str | None = None,
        mode: str | None = None,
        mcp_calls: str | None = None,
        env: dict[str, str] | None = None,
        model_bytes: bytes | None = None,
    ) -> subprocess.CompletedProcess[str]:
        model_dir = directory / "models"
        model_dir.mkdir()
        if model_bytes is not None:
            (model_dir / "model.onnx").write_bytes(model_bytes)
        input_file = directory / "events.log"
        input_file.write_text("PAY-E1042\n")
        command = [
            str(GATE),
            "--binary",
            str(binary),
            "--model-dir",
            str(model_dir),
            "--input",
            str(input_file),
            "--stress-command",
            stress,
        ]
        if runs is not None:
            command.extend(["--runs", runs])
        if index_runs is not None:
            command.extend(["--index-runs", index_runs])
        if mode is not None:
            command.extend(["--mode", mode])
        if mcp_calls is not None:
            command.extend(["--mcp-calls", mcp_calls])
        return subprocess.run(
            command,
            capture_output=True,
            text=True,
            check=False,
            env=env,
        )

    def test_accepts_identical_corpora_and_rankings(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable=None), directory)

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("3 runs", result.stdout)

    def test_reports_a_changed_corpus(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="unstable"), directory)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("corpus differs", result.stderr)

    def test_reports_changed_rankings(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="ranking-unstable"), directory)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("ranking differs", result.stderr)

    def test_fails_when_stress_exits_before_a_comparison(self) -> None:
        # The default 0.5s warmup races process exit on a loaded ASan runner:
        # a command that outlives it is accepted and restarted, and the gate
        # finishes with OK. A long warmup returns as soon as the command exits,
        # so every start attempt is seen to die.
        stress = "sh -c 'echo stress-died-now >&2; exit 9'"
        env = dict(os.environ, NESSO_STRESS_WARMUP_SECONDS="60")
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable=None), directory, stress, env=env
            )

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("stress command exited before the gate completed", result.stderr)
        self.assertIn("exit 9", result.stderr)
        self.assertIn("stress-died-now", result.stderr)
        self.assertNotIn("determinism OK", result.stdout)

    def test_restarts_stress_after_an_early_exit(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            marker = directory / "stress-marker"
            launcher = directory / "flaky-stress.py"
            launcher.write_text(
                textwrap.dedent(
                    f"""\
                    import pathlib
                    import sys
                    import time

                    marker = pathlib.Path({str(marker)!r})
                    if not marker.exists():
                        marker.write_text("1")
                        sys.stderr.write("first-start-died\\n")
                        raise SystemExit(3)
                    time.sleep(60)
                    """
                )
            )
            result = self.run_gate(
                self.write_binary(directory, unstable=None),
                directory,
                f"python3 {launcher}",
            )

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("3 runs", result.stdout)
        self.assertNotIn("first-start-died", result.stderr)

    def test_index_runs_search_four_queries_including_pay_e1042(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            binary = self.write_binary(directory, unstable=None)
            result = self.run_gate(binary, directory, runs="2", index_runs="2")
            searches = (directory / "searches").read_text().splitlines()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("index-runs 2", result.stdout)
        for query in (
            "PAY-E1042",
            "connection refused",
            "database connection error",
            "payment timeout",
        ):
            self.assertGreaterEqual(searches.count(query), 2, searches)

    def test_index_runs_names_the_query_whose_ranking_changed(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            binary = self.write_binary(directory, unstable=None)
            (directory / "unstable-query").write_text("payment timeout\n")
            result = self.run_gate(binary, directory, runs="2", index_runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("payment timeout", result.stderr)
        self.assertIn("ranking", result.stderr)

    def test_full_mode_defaults_to_ten_runs_without_index_runs(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable=None), directory, runs=None)

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("determinism OK (full): 10 runs", result.stdout)
        self.assertNotIn("index-runs", result.stdout)

    def test_pr_mode_defaults_to_two_runs_and_two_index_runs(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            binary = self.write_binary(directory, unstable=None)
            result = self.run_gate(binary, directory, runs=None, mode="pr")
            searches = (directory / "searches").read_text().splitlines()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("determinism OK (pr): 2 runs", result.stdout)
        self.assertIn("index-runs 2", result.stdout)
        for query in (
            "PAY-E1042",
            "connection refused",
            "database connection error",
            "payment timeout",
        ):
            self.assertGreaterEqual(searches.count(query), 2, searches)

    def test_explicit_runs_override_pr_mode_and_env(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            env = dict(**os.environ)
            env["NESSO_DETERMINISM_MODE"] = "pr"
            result = self.run_gate(
                self.write_binary(directory, unstable=None),
                directory,
                runs="4",
                index_runs="3",
                mode="full",
                env=env,
            )

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("determinism OK (full): 4 runs", result.stdout)
        self.assertIn("index-runs 3", result.stdout)

    def test_pr_mode_still_reports_a_changed_corpus(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable="unstable"),
                directory,
                runs=None,
                mode="pr",
            )

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("corpus differs", result.stderr)
        self.assertNotIn("determinism OK", result.stdout)

    def test_rejects_an_unknown_mode_from_the_environment(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = pathlib.Path(temp) / "determinism-input.log"
            env = dict(**os.environ)
            env["NESSO_DETERMINISM_MODE"] = "weekly"
            result = subprocess.run(
                [str(GATE), "--emit-input", str(path)],
                capture_output=True,
                text=True,
                check=False,
                env=env,
            )

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("mode", result.stderr)
        self.assertFalse(path.exists())

    def test_emit_input_writes_at_least_3500_lines(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = pathlib.Path(temp) / "determinism-input.log"
            result = subprocess.run(
                [str(GATE), "--emit-input", str(path)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            lines = path.read_text().splitlines()

        self.assertGreaterEqual(len(lines), 3500)
        self.assertTrue(any("PAY-E1042" in line for line in lines))
        self.assertTrue(any(line.startswith("2026-11-23T10:") for line in lines))

    def test_pr_mode_emit_input_is_eight_batches(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = pathlib.Path(temp) / "determinism-input.log"
            result = subprocess.run(
                [str(GATE), "--mode", "pr", "--emit-input", str(path)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            lines = path.read_text().splitlines()

        self.assertEqual(len(lines), 256)
        self.assertEqual(len(lines) % 32, 0)
        self.assertTrue(any("PAY-E1042" in line for line in lines))
        self.assertTrue(any(line.startswith("2026-11-23T10:") for line in lines))

    def test_full_flag_overrides_pr_environment_for_emit(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = pathlib.Path(temp) / "determinism-input.log"
            env = dict(**os.environ)
            env["NESSO_DETERMINISM_MODE"] = "pr"
            result = subprocess.run(
                [str(GATE), "--mode", "full", "--emit-input", str(path)],
                capture_output=True,
                text=True,
                check=False,
                env=env,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            lines = path.read_text().splitlines()

        self.assertGreaterEqual(len(lines), 3500)

    def test_one_thread_and_n_threads_must_match(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="thread-sensitive"), directory, runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("corpus differs between 1 and", result.stderr)
        self.assertIn("threads", result.stderr)
        self.assertNotIn("determinism OK", result.stdout)

    def test_one_thread_and_n_threads_pass_when_bytes_match(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable=None), directory, runs="2")

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout, r"1 and [0-9]+ threads identical")

    def test_fp32_model_skips_the_thread_count_compare(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable="thread-sensitive"),
                directory,
                runs="2",
                model_bytes=b"not-quantized",
            )

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("threads identical", result.stdout)
        self.assertNotIn("corpus differs between", result.stderr)

    def test_quantized_model_still_compares_thread_counts(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable="thread-sensitive"),
                directory,
                runs="2",
                model_bytes=b"graph MatMulInteger",
            )

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("corpus differs between 1 and", result.stderr)

    def cache_log(self, directory: pathlib.Path) -> list[list[str]]:
        return [line.split("|") for line in (directory / "cache-log").read_text().splitlines()]

    def test_cache_runs_match_cold_runs_at_both_thread_counts(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            user_cache = directory / "user-cache"
            env = dict(os.environ, NESSO_CACHE="1", NESSO_CACHE_MAX_BYTES="10", XDG_CACHE_HOME=str(user_cache))
            result = self.run_gate(self.write_binary(directory, unstable=None), directory, runs="2", env=env)
            log = self.cache_log(directory)
            user_cache_exists = user_cache.exists()

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("cache: warm and cold grep and index identical (NESSO_THREADS=1 and", result.stdout)
        cached = [entry for entry in log if entry[1] == "True"]
        self.assertTrue(any(entry[0] == "grep" for entry in cached), log)
        self.assertTrue(any(entry[0] == "index" for entry in cached), log)
        thread_counts = set(entry[3] for entry in cached)
        self.assertGreaterEqual(len(thread_counts), 2, cached)
        self.assertIn("1", thread_counts)
        for entry in cached:
            self.assertIn("nesso-determinism-", entry[2])
            self.assertNotEqual(entry[2], str(user_cache))
        # No run inherits the caller's NESSO_CACHE, so only --cache runs cache.
        self.assertEqual(set(entry[4] for entry in log), set(["unset"]))
        self.assertFalse(user_cache_exists)
        # The cached greps run in dense, which always embeds, and in auto.
        cached_grep_modes = set(entry[5] for entry in cached if entry[0] == "grep")
        self.assertEqual(cached_grep_modes, set(["dense", "auto"]))

    def test_an_auto_grep_that_embeds_nothing_still_checks_the_cache(self) -> None:
        # The default query PAY-E1042 is an identifier: under auto it ranks by
        # BM25 alone and never reaches the cache. The dense runs still fill it.
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="auto-embeds-nothing"), directory, runs="2")

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("cache: warm and cold grep and index identical", result.stdout)

    def test_reports_a_grep_that_changes_with_the_cache(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="cache-sensitive"), directory, runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("grep --mode dense stdout differs with the cache (reading) at 1 threads", result.stderr)

    def test_reports_an_index_that_changes_with_the_cache(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="cache-index-sensitive"), directory, runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("corpus differs with the cache at 1 threads", result.stderr)

    def test_reports_a_cache_that_stores_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="cache-inert"), directory, runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("grep --mode dense --cache stored nothing at 1 threads", result.stderr)

    def test_quantized_model_reads_a_cache_filled_at_the_other_thread_count(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable=None),
                directory,
                runs="2",
                model_bytes=b"graph MatMulInteger",
            )

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("reads back at", result.stdout)

    def test_fp32_model_keeps_cache_checks_within_one_thread_count(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable="thread-sensitive"),
                directory,
                runs="2",
                model_bytes=b"not-quantized",
            )

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("cache: warm and cold grep and index identical", result.stdout)
        self.assertNotIn("reads back at", result.stdout)

    def test_default_stress_command_pins_a_cpu_loop(self) -> None:
        result = subprocess.run([str(GATE), "--help"], capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(
            "stress-ng --cpu 1 --cpu-method loop --timeout 0 --cache-size 2M",
            " ".join(result.stdout.split()),
        )


    def mcp_log(self, directory: pathlib.Path) -> list[dict[str, object]]:
        return [json.loads(line) for line in (directory / "mcp-log").read_text().splitlines()]

    def test_mcp_session_matches_fresh_processes_at_default_thread_policy(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            env = dict(os.environ)
            env.pop("NESSO_THREADS", None)
            result = self.run_gate(self.write_binary(directory, unstable=None), directory, runs="2", env=env)
            log = self.mcp_log(directory)

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("mcp session: 6 calls identical to fresh processes", result.stdout)
        self.assertEqual(len(log), 7, log)
        self.assertEqual(log[0]["calls"], 6)
        self.assertEqual([entry["calls"] for entry in log[1:]], [1, 1, 1, 1, 1, 1])
        self.assertEqual(set(entry["threads"] for entry in log), {"unset"})
        self.assertEqual(set(log[0]["top_ks"]), {1000})

    def test_pr_mode_runs_four_mcp_session_calls(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable=None),
                directory,
                runs=None,
                mode="pr",
            )
            log = self.mcp_log(directory)

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("mcp session: 4 calls identical to fresh processes", result.stdout)
        self.assertEqual(log[0]["calls"], 4)
        self.assertEqual(len(log), 5)

    def test_reports_mcp_warm_call_that_differs_from_fresh_process(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="mcp-warm-drift"), directory, runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("mcp session response differs from fresh process on call 2", result.stderr)
        self.assertNotIn("determinism OK", result.stdout)

    def test_reports_mcp_tool_error_even_when_session_and_fresh_match(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="mcp-tool-error"), directory, runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("returned tool error", result.stderr)

    def test_reports_invalid_json_from_mcp_session(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(self.write_binary(directory, unstable="mcp-bad-json"), directory, runs="2")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("returned invalid JSON", result.stderr)

    def test_rejects_mcp_calls_below_two(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            directory = pathlib.Path(temp)
            result = self.run_gate(
                self.write_binary(directory, unstable=None),
                directory,
                runs="2",
                mcp_calls="1",
            )

        self.assertEqual(result.returncode, 2)
        self.assertIn("--mcp-calls must be at least 2", result.stderr)

if __name__ == "__main__":
    unittest.main()
