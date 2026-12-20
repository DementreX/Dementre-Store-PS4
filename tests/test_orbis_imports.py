import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from orbis_imports import resolve, symbols


class ImportAudit(unittest.TestCase):
    def test_imports_and_providers(self):
        table = """Symbol table '.dynsym' contains 3 entries:
            0: 0000000000000000 0 NOTYPE LOCAL DEFAULT UND
            1: 0000000000000000 0 FUNC GLOBAL DEFAULT UND scePadInit
            2: 0000000000000001 3 FUNC GLOBAL DEFAULT 7 sceNetInit
        """
        self.assertEqual(symbols(table, undefined=True), {"scePadInit"})
        self.assertEqual(symbols(table, undefined=False), {"sceNetInit"})
        self.assertEqual(resolve({"scePadInit"}, {"pad": {"scePadInit"}, "net": {"sceNetInit"}}),
                         {"pad": ["scePadInit"], "net": []})

    def test_wrong_table_or_provider(self):
        for table in ("", "0: 00 0 NOTYPE LOCAL DEFAULT UND", "1: malformed"):
            with self.assertRaises(ValueError):
                symbols(table, undefined=True)
        for exports in ({"net": {"sceNetInit"}}, {"one": {"f"}, "two": {"f"}}):
            with self.assertRaises(ValueError):
                resolve({"f"}, exports)


if __name__ == "__main__":
    unittest.main()
