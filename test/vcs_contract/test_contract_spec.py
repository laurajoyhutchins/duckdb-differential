"""Independent contract checks and per-function runtime registration gates."""
import ast
import json
from pathlib import Path
import re
import unittest

from harness import Engine, sql

SUITE = Path(__file__).resolve().parent
ROOT = SUITE.parents[1]
LEDGERS = sorted((SUITE / "contract").glob("sql_m*.json"))


def manifests():
    return [(path, json.loads(path.read_text())) for path in LEDGERS]


def interfaces():
    return {
        fn["name"]: fn
        for _, manifest in manifests()
        for fn in manifest["functions"]
    }


class ContractSpec(unittest.TestCase):
    def test_signature_ledgers_match_service_declarations_and_branch_ownership(self):
        names = set()
        for path, manifest in manifests():
            self.assertEqual(manifest["contract_version"], 1)
            self.assertEqual(path.name, "sql_" + manifest["milestone"].lower() + ".json")
            expected = {"M3": (16, ["Differential"]), "M4": (7, ["M3"]), "M5": (14, ["M3"])}
            count, dependencies = expected[manifest["milestone"]]
            self.assertEqual(len(manifest["functions"]), count)
            self.assertEqual(manifest["depends_on"], dependencies)
            header = (ROOT / manifest["header"]).read_text()
            self.assertRegex(header, r"\bclass\s+" + re.escape(manifest["service"]) + r"\b")
            for fn in manifest["functions"]:
                name = fn["name"]
                self.assertRegex(name, r"^differential_vcs_[a-z_]+$")
                self.assertNotIn(name, names)
                names.add(name)
                self.assertRegex(header, r"\b" + re.escape(fn["method"]) + r"\s*\(")
                self.assertIn(fn["kind"], ("query", "command"))
                self.assertIn(fn["visibility"], ("experimental", "test-only"))
                self.assertEqual(fn["kind"] == "query", fn["effect"] == "read")
                self.assertTrue(fn["result"])
                for fields in (fn["arguments"], fn["result"]):
                    self.assertEqual(len(fields), len({f["name"] for f in fields}))
                    for field in fields:
                        self.assertEqual(set(field), {"name", "type", "nullable"})
                        self.assertRegex(field["name"], r"^[a-z][a-z_]*$")
                        self.assertIn(field["type"], ("VARCHAR", "BOOLEAN", "UBIGINT", "JSON", "VARCHAR[]"))
                        self.assertIsInstance(field["nullable"], bool)

    def test_every_acceptance_function_is_declared_and_literal_call_arity_matches(self):
        declared = interfaces()
        referenced = set()
        for path in sorted(SUITE.glob("*.py")) + sorted((SUITE / "reference").glob("test_*.py")):
            if path == Path(__file__) or not (path.name.startswith("test_") or path.name == "harness.py"):
                continue
            source = path.read_text()
            # Includes SQL embedded in f-strings, dynamic test operation
            # tuples, and explicit self.call() arguments.
            referenced.update(re.findall(r"\bdifferential_vcs_[a-z_]+\b", source))
            for node in ast.walk(ast.parse(source)):
                if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute)
                        and node.func.attr == "call" and node.args
                        and isinstance(node.args[0], ast.Constant)
                        and isinstance(node.args[0].value, str)
                        and node.args[0].value.startswith("differential_vcs_")
                        and not any(isinstance(a, ast.Starred) for a in node.args)):
                    continue
                name = node.args[0].value
                self.assertIn(name, declared, path.name)
                self.assertEqual(len(node.args) - 1, len(declared[name]["arguments"]), name)
                self.assertEqual(declared[name]["kind"], "command", name)
        self.assertEqual(referenced, set(declared))


class SQLRegistration(unittest.TestCase):
    """Independent runtime gates: missing functions fail individually, not at init."""

    def check_registration(self, fn):
        engine = Engine()
        self.addCleanup(engine.close)
        rows = engine.execute(f"""
            SELECT function_type, coalesce(array_to_string(parameter_types, ','), '')
            FROM duckdb_functions() WHERE function_name={sql(fn['name'])}
        """)
        expected = ("table", ",".join(a["type"] for a in fn["arguments"]))
        self.assertIn(expected, rows, f"{fn['name']} missing or wrong registered signature")


def registration_test(fn):
    def run(self):
        self.check_registration(fn)
    return run


for function in interfaces().values():
    setattr(SQLRegistration, "test_registered_" + function["name"], registration_test(function))
