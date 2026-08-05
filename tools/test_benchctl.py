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

            with (
                patch("tools.benchctl.ROOT", root),
                patch("tools.benchctl.collect"),
            ):
                run_dir = benchctl.compare(scenario, 3)

            self.assertEqual(
                (root / "results/topic/latest").resolve(), run_dir.resolve()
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

    def test_rejects_wrong_result_shapes(self) -> None:
        with TemporaryDirectory() as temporary:
            result_path = Path(temporary) / "result.json"
            invalid_results = ([], {"scenario": {}, "implementation": None})

            for result in invalid_results:
                with self.subTest(result=result):
                    result_path.write_text(json.dumps(result))
                    with self.assertRaises(benchctl.BenchError):
                        benchctl.validate_result(result_path, "rust", {})


if __name__ == "__main__":
    unittest.main()
