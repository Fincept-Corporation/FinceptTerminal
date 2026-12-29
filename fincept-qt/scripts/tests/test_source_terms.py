"""source_terms.py: a source whose terms forbid programs is not asked, and the user is told why."""
import json
import os
import subprocess
import sys
import unittest

SCRIPTS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run(*args):
    done = subprocess.run([sys.executable, "-B", *args], cwd=SCRIPTS, capture_output=True, timeout=60)
    return json.loads(done.stdout)


class Switch(unittest.TestCase):
    def test_not_asked(self):
        for args, who in ((("exchange_listings.py", "list", "HKEX"), "HKEX"), (("exchange_listings.py", "list", "PARIS"), "Euronext"),
                          (("exchange_filings.py", "latest", "0700.HK"), "HKEX"), (("exchange_filings.py", "latest", "BHP.AX"), "ASX")):
            answer = run(*args)
            self.assertEqual((answer["ok"], answer["status"]), (False, "not_available"), args)
            self.assertIn(who, answer["message"])
            self.assertIn("terms of use", answer["message"])
        self.assertTrue(run("exchange_filings.py", "latest", "0700.HK")["link"].startswith("https://www1.hkexnews.hk/"))


if __name__ == "__main__":
    unittest.main()
