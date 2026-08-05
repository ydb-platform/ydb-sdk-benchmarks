import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

from tools import benchctl


class BenchctlTests(unittest.TestCase):
    def test_collect_runs_the_archived_scenario(self) -> None:
        with TemporaryDirectory() as temporary:
            directory = Path(temporary)
            scenario = directory / "input.json"
            scenario.write_text('{"name": "archived"}')
            run_dir = directory / "run"
            run_dir.mkdir()

            with (
                patch("tools.benchctl.subprocess.run"),
                patch("tools.benchctl.run_once") as run_once,
            ):
                benchctl.collect(scenario, 1, run_dir)

            archived_scenario = run_dir / "scenario.json"
            self.assertTrue(run_once.called)
            for call in run_once.call_args_list:
                self.assertEqual(call.args[1], archived_scenario)
                self.assertEqual(call.args[2], {"name": "archived"})

    def test_completed_comparison_is_promoted(self) -> None:
        with TemporaryDirectory() as temporary:
            root = Path(temporary)
            scenario = root / "topic.json"
            scenario.write_text("{}")

            def write_report(run_dir: Path) -> Path:
                report = run_dir / "topic.pdf"
                report.write_bytes(b"report")
                return report

            with (
                patch("tools.benchctl.ROOT", root),
                patch("tools.benchctl.collect"),
                patch("tools.benchctl.report", side_effect=write_report),
            ):
                report = benchctl.compare(scenario, 3)

            self.assertEqual(report.read_bytes(), b"report")
            self.assertEqual(
                (root / "results/topic/latest").resolve(), report.parent.resolve()
            )
            self.assertFalse((root / "results/incomplete").exists())

    def test_rotates_three_sdks(self) -> None:
        names = ("rust", "cpp", "go")
        sdks = tuple(
            benchctl.Sdk(name, name, "build", "binary") for name in names
        )
        expected_orders = (
            ("rust", "cpp", "go"),
            ("cpp", "go", "rust"),
            ("go", "rust", "cpp"),
            ("rust", "cpp", "go"),
        )

        for repetition, expected in enumerate(expected_orders, start=1):
            actual = tuple(
                sdk.language for sdk in benchctl.sdk_order(repetition, sdks)
            )
            self.assertEqual(actual, expected)

    def test_failed_report_preserves_previous_pdf(self) -> None:
        (benchctl.ROOT / ".cache").mkdir(exist_ok=True)
        with TemporaryDirectory(prefix="report-test.", dir=benchctl.ROOT / ".cache") as temporary:
            run_dir = Path(temporary)
            raw_dir = run_dir / "raw"
            raw_dir.mkdir()
            (raw_dir / "rust.json").write_text(
                '{"scenario": {"name": "topic"}}'
            )
            report = run_dir / "topic.pdf"
            report.write_bytes(b"previous report")
            with patch("tools.benchctl.subprocess.run", side_effect=OSError("typst failed")):
                with self.assertRaises(OSError):
                    benchctl.report(run_dir)
            self.assertEqual(report.read_bytes(), b"previous report")
            self.assertEqual(list(run_dir.glob(".report.*")), [])

    def test_rejects_wrong_result_shapes(self) -> None:
        with TemporaryDirectory() as temporary:
            result_path = Path(temporary) / "result.json"
            invalid_results = ([], {"scenario": {}, "implementation": None})

            for result in invalid_results:
                with self.subTest(result=result):
                    result_path.write_text(json.dumps(result))
                    with self.assertRaises(benchctl.BenchError):
                        benchctl.validate_result(result_path, "rust", {})

    def test_renders_report(self) -> None:
        latency = dict.fromkeys(("min", "max", "mean", "p50", "p95", "p99", "p99_9"), 40)
        metric = {"count": 1, "latency_us": latency}
        metrics = {
            "topic.write_ack": metric,
            "topic.end_to_end": metric,
            "topic.commit_ack": metric,
            "write_messages_per_second": 120,
            "write_bytes_per_second": 120,
            "read_messages_per_second": 120,
            "read_bytes_per_second": 120,
        }
        result = {
            "scenario": benchctl.read_json(benchctl.ROOT / "scenarios/topic-smoke.json"),
            "implementation": {"language": "rust", "build_profile": "test"},
            "metrics": metrics,
        }

        with TemporaryDirectory(prefix="report-test.", dir=benchctl.ROOT / ".cache") as temporary:
            run_dir = Path(temporary)
            raw_dir = run_dir / "raw"
            raw_dir.mkdir()
            (raw_dir / "rust.json").write_text(json.dumps(result))
            result["implementation"]["language"] = "cpp"
            (raw_dir / "cpp.json").write_text(json.dumps(result))
            result["implementation"]["language"] = "go"
            (raw_dir / "go.json").write_text(json.dumps(result))
            report = benchctl.report(run_dir)

            self.assertEqual(report.name, "topic-smoke.pdf")
            self.assertGreater(report.stat().st_size, 0)
            self.assertFalse((run_dir / "report.pdf").exists())
            self.assertFalse((run_dir / "report-data.json").exists())


if __name__ == "__main__":
    unittest.main()
