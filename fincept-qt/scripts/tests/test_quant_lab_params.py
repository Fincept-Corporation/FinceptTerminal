"""AI Quant Lab parameters on stdin (run: python -m unittest discover -s <this dir>).

The terminal starts a module as `<script> <command> --stdin` and writes the JSON parameters to
stdin: a Windows command line ends at 32,767 characters, and a few years of daily data for several
symbols are longer. A JSON argument typed by hand still works.
"""
import importlib.util
import json
import os
import re
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPTS = os.path.abspath(os.path.join(HERE, ".."))
MODULE_TABLE = os.path.abspath(os.path.join(SCRIPTS, "..", "src", "services", "ai_quant_lab", "AIQuantLabTypes.h"))
WINDOWS_LIMIT = 32767

DAYS = 1259  # five years
# Repeatable daily returns with as many digits as the terminal sends; no random numbers needed.
SERIES = [[round(0.02 * ((7919 * (d + 1) * (s + 3)) % 1009 / 1009.0 - 0.5), 12) for d in range(DAYS)] for s in range(5)]
NAMES = ["SPY", "QQQ", "IWM", "TLT", "GLD"]


def run(script, command, params, by_argument=False):
    """The JSON a script prints. The parameters travel as the terminal sends them."""
    text = json.dumps(params)
    argv = [sys.executable, "-B", os.path.join(SCRIPTS, *script.split("/")), command]
    env = dict(os.environ, PYTHONUTF8="1", PYTHONDONTWRITEBYTECODE="1")
    if by_argument:
        p = subprocess.run(argv + [text], capture_output=True, text=True, encoding="utf-8", env=env, timeout=300)
    else:
        p = subprocess.run(argv + ["--stdin"], input=text, capture_output=True, text=True, encoding="utf-8", env=env,
                           timeout=300)
    lines = [line for line in p.stdout.splitlines() if line.strip()]
    if not lines:
        raise AssertionError(f"{script} {command} printed nothing\n{p.stderr[-2000:]}")
    try:
        return json.loads(p.stdout)
    except ValueError:
        return json.loads(lines[-1])


class LargeParameters(unittest.TestCase):
    """Runs that did not start at all on three- and five-year periods."""

    def check(self, script, command, params):
        self.assertGreater(len(json.dumps(params)), WINDOWS_LIMIT)
        out = run(script, command, params)
        self.assertTrue(out.get("success"), out.get("error"))
        return out

    def test_risk_parity(self):
        out = self.check("ai_quant_lab/qlib_strategy.py", "create_risk_parity",
                         {"returns": [list(day) for day in zip(*SERIES)], "assets": NAMES})
        self.assertEqual(sorted(out["weights"]), sorted(NAMES))

    def test_combine_factors(self):
        out = self.check("ai_quant_lab/qlib_evaluation.py", "combine_factors",
                         {"factors": dict(zip(NAMES, SERIES)), "returns": SERIES[0], "method": "equal_weight"})
        self.assertEqual(out["observations"], DAYS)

    def test_feature_selection(self):
        self.check("ai_quant_lab/qlib_feature_engineering.py", "select_features_by_ic",
                   {"features": dict(zip(NAMES, SERIES)), "returns": SERIES[0], "top_k": 3})

    def test_expression_engine(self):
        prices = {k: [100.0 + x for x in s] for k, s in zip(("open", "high", "low", "close", "volume"), SERIES)}
        self.check("ai_quant_lab/qlib_feature_engineering.py", "evaluate_expression",
                   {"expression": "Mean($close, 5)", "data": prices})

    def test_statsmodels(self):
        if importlib.util.find_spec("statsmodels") is None:
            self.skipTest("statsmodels is not installed")
        out = self.check("Analytics/statsmodels_wrapper/statsmodels_service.py", "descriptive",
                         {"values": SERIES[0] + SERIES[1]})
        self.assertEqual(out["operation"], "descriptive")


class EveryModule(unittest.TestCase):
    def scripts(self):
        if not os.path.exists(MODULE_TABLE):
            self.skipTest("the C++ sources are not next to the scripts")
        with open(MODULE_TABLE, encoding="utf-8") as f:
            table = "\n".join(line for line in f.read().splitlines() if not line.strip().startswith("//"))
        found = sorted(set(re.findall(r'"((?:ai_quant_lab|Analytics)/[\w/]+\.py)"', table)))
        self.assertGreater(len(found), 15)
        return found

    def test_every_module_script_takes_them(self):
        for script in self.scripts():
            with self.subTest(script=script):
                with open(os.path.join(SCRIPTS, *script.split("/")), encoding="utf-8") as f:
                    entry = f.read().split("__name__ ==")[-1]
                self.assertIn('if sys.argv[2:3] == ["--stdin"]:', entry)
                self.assertIn("sys.argv[2] = sys.stdin.read()", entry)

    def test_non_ascii_text_arrives_whole(self):
        params = {"model_name": "Größe – 動量", "predictions": SERIES[0][:60], "returns": SERIES[1][:60]}
        by_stdin = run("ai_quant_lab/qlib_reporting.py", "model_performance", params)
        self.assertEqual(by_stdin["data"]["model_name"], params["model_name"])
        self.assertEqual(run("ai_quant_lab/qlib_reporting.py", "model_performance", params, by_argument=True), by_stdin)


if __name__ == "__main__":
    unittest.main()
