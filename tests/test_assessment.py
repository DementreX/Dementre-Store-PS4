"""These constructed inputs test validation only and are never saved as device evidence."""
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from assess_ps4 import assess, read_report

class Assessment(unittest.TestCase):
    def setUp(self):
        self.build = ("a"*40, "0.7.0-alpha.2", "b"*64)
        self.identity = dict(commit=self.build[0], version=self.build[1], firmware="12.00")
        self.test = dict(self.identity, id="dns", backend="NATIVE", status="FAIL",
                         code=-5, duration_ms=8, unix_time=1000)
        self.report = dict(self.identity, target="orbis", tests=[self.test])

    def test_build_only(self):
        result = assess(*self.build)
        self.assertEqual(set(result["matrix"].values()), {"NOT TESTED"})
        self.assertEqual(result["stable_release"], "BLOCKED")

    def test_device_partial(self):
        result = assess(*self.build, self.report, "Slim")
        self.assertEqual(result["observed"]["dns"]["code"], -5)
        self.assertIn("pad", result["missing"])
        self.assertEqual(result["stable_release"], "BLOCKED")

    def test_interrupted_device(self):
        started = dict(self.report, tests=[], phase="running", active_test="dns", started_at=999)
        first = assess(*self.build, started, "Slim")
        self.assertEqual(first["observed"], {})
        self.assertEqual(first["last_checkpoint"], "dns")
        self.assertIn("dns", first["missing"])
        later = dict(started, tests=[self.test], active_test="github")
        result = assess(*self.build, later, "Slim")
        self.assertEqual(result["observed"]["dns"]["code"], -5)
        self.assertIn("github", result["missing"])
        self.assertEqual(result["stable_release"], "BLOCKED")
        for bad in (dict(later, active_test="dns"), dict(started, active_test="invalid"),
                    dict(later, phase="complete"), dict(started, started_at=0)):
            with self.assertRaises(ValueError):
                assess(*self.build, bad, "Pro")

    def test_certificate_checkpoint(self):
        run = dict(self.report, phase="running", active_test="tls_ca",
                   started_at=999, active_step="ca_parse")
        result = assess(*self.build, run, "Slim")
        self.assertEqual(result["last_step"], "ca_parse")
        self.assertIn("tls_ca", result["missing"])
        for bad in (dict(run, active_test="pad"), dict(run, active_step="whatever"),
                    dict(self.report, active_step="ca_read")):
            with self.assertRaises(ValueError):
                assess(*self.build, bad, "Slim")

    def test_pin_probe_is_not_a_parser_result(self):
        version = "0.7.0-alpha.5"
        run = dict(self.report, version=version, phase="running", active_test="ca_bundle",
                   tests=[], started_at=999, active_step="ca_digest")
        build = (self.build[0], version, self.build[2])
        result = assess(*build, run, "Slim")
        self.assertIn("ca_bundle", result["missing"])
        self.assertNotIn("tls_ca", result["missing"])
        with self.assertRaises(ValueError):
            assess(*build, dict(run, active_step="ca_parse"), "Slim")

    def test_mismatch_and_duplicates(self):
        for bad in (dict(self.report, target="host"), dict(self.report, version="1.0.0"),
                    dict(self.report, tests=[self.test, self.test]),
                    dict(self.report, tests=[dict(self.test, commit="0"*40)]),
                    dict(self.report, tests=[dict(self.test, status="PASS", backend="UNAVAILABLE")])):
            with self.assertRaises(ValueError):
                assess(*self.build, bad, "Pro")

    def test_bounded_input(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "report.json"
            for bad in (b'{"tests":[],"tests":[]}', b"x"*524289):
                path.write_bytes(bad)
                with self.assertRaises(ValueError):
                    read_report(path)

if __name__ == "__main__":
    unittest.main()
