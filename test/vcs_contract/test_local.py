import unittest
from harness import Engine, RepositoryCase, SQLError, sql


class EngineSmoke(unittest.TestCase):
    def test_engine_smoke(self):
        engine = Engine()
        self.addCleanup(engine.close)
        self.assertEqual(engine.execute("SELECT 'duckdb', 7, NULL"),
                         [("duckdb", "7", None)])
        with self.assertRaises(SQLError):
            engine.execute("SELECT * FROM missing_engine_smoke_table")


class LocalVersionControl(RepositoryCase):
    def test_sql_transaction_is_not_version_commit(self):
        base = self.items()
        self.q("BEGIN")
        self.q("INSERT INTO repo.main.items VALUES (3, 'rollback')")
        self.q("ROLLBACK")
        self.q("BEGIN")
        self.q("INSERT INTO repo.main.items VALUES (4, 'durable')")
        self.q("COMMIT")
        self.q("CHECKPOINT repo")
        self.assertEqual(self.head(), base)
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b"), ("4", "durable")])
        self.assertEqual(self.q("SELECT branch, dirty FROM differential_vcs_status()"), [("main", "true")])
        tip = self.commit("explicit version")
        self.assertEqual(self.parents(tip), [(base,)])
        self.assertEqual(self.q(f"SELECT message FROM differential_vcs_log() WHERE commit_id={sql(tip)}"),
                         [("explicit version",)])
        self.assertEqual(self.q("SELECT branch, dirty FROM differential_vcs_status()"), [("main", "false")])

    def test_branch_pin_and_read_only(self):
        base = self.items()
        self.call("differential_vcs_branch", "feature")
        self.call("differential_vcs_checkout", "feature")
        self.q("UPDATE repo.main.items SET val='feature' WHERE id=1")
        feature = self.commit("feature")
        self.call("differential_vcs_attach", "main", "hist")
        self.call("differential_vcs_checkout", "main")
        self.assertEqual(self.head(), base)
        self.q("UPDATE repo.main.items SET val='main' WHERE id=2")
        self.commit("main advances")
        self.assertEqual(self.rows("hist"), [("1", "a"), ("2", "b")])
        self.call("differential_vcs_attach", feature, "feature_history")
        self.assertEqual(self.rows("feature_history"), [("1", "feature"), ("2", "b")])
        with self.assertRaisesRegex(SQLError, "(?i)read.only|immutable"):
            self.q("DELETE FROM hist.main.items")
        self.assertEqual(self.rows("hist"), [("1", "a"), ("2", "b")])
        self.assertEqual(self.q("SELECT name FROM differential_vcs_branches() ORDER BY name"), [("feature",), ("main",)])

    def test_dirty_checkout_and_reset_refuse_data_loss(self):
        base = self.items()
        self.call("differential_vcs_branch", "feature")
        self.q("DELETE FROM repo.main.items WHERE id=1")
        for operation in [("differential_vcs_checkout", "feature"), ("differential_vcs_reset", base)]:
            with self.assertRaisesRegex(SQLError, "(?i)dirty|uncommitted|unstaged"):
                self.call(*operation)
            self.assertEqual(self.head(), base)
            self.assertEqual(self.rows(), [("2", "b")])
            self.assertEqual(self.q("SELECT branch FROM differential_vcs_status()"), [("main",)])

    def test_selective_staging_does_not_publish_unstaged_rows(self):
        self.items()
        self.q("CREATE TABLE repo.main.other(id INTEGER)")
        self.q("INSERT INTO repo.main.other VALUES (10)")
        self.commit("other")
        self.q("UPDATE repo.main.items SET val='staged' WHERE id=1")
        self.q("INSERT INTO repo.main.other VALUES (20)")
        tip = self.commit("items only", "items")
        self.call("differential_vcs_attach", tip, "hist")
        self.assertEqual(self.rows("hist"), [("1", "staged"), ("2", "b")])
        self.assertEqual(self.rows("hist", "other"), [("10",)])
        self.assertEqual(self.rows(table="other"), [("10",), ("20",)])
        self.assertEqual(self.q("SELECT dirty FROM differential_vcs_status()"), [("true",)])

    def test_primary_key_diff(self):
        base = self.items()
        self.q("UPDATE repo.main.items SET val=NULL WHERE id=1")
        self.q("DELETE FROM repo.main.items WHERE id=2")
        self.q("INSERT INTO repo.main.items VALUES (3, 'added')")
        tip = self.commit("row changes")
        self.assertEqual(self.q(f"""
            SELECT change_type, json_extract_string(old_row, '$.id'),
                json_extract_string(old_row, '$.val'),
                json_extract_string(new_row, '$.id'),
                json_extract_string(new_row, '$.val')
            FROM differential_vcs_diff({sql(base)}, {sql(tip)}, 'items')
            ORDER BY change_type
        """), [("delete", "2", "b", None, None),
               ("insert", None, None, "3", "added"),
               ("update", "1", "a", "1", None)])

    def test_keyless_duplicate_multiplicity(self):
        self.q("CREATE TABLE repo.main.bag(v VARCHAR)")
        self.q("INSERT INTO repo.main.bag VALUES ('x'), ('x'), ('x'), (NULL)")
        base = self.commit("bag")
        self.q("DELETE FROM repo.main.bag")
        self.q("INSERT INTO repo.main.bag VALUES ('x'), (NULL), (NULL)")
        tip = self.commit("bag changes")
        self.assertEqual(self.q(f"""
            SELECT change_type, json_extract_string(old_row,'$.v'),
                   json_extract_string(new_row,'$.v')
            FROM differential_vcs_diff({sql(base)}, {sql(tip)}, 'bag') ORDER BY ALL
        """), [("delete", "x", None), ("delete", "x", None), ("insert", None, None)])

    def test_schema_rename_preserves_identity(self):
        base = self.items()
        self.q("ALTER TABLE repo.main.items RENAME TO renamed")
        tip = self.commit("rename")
        self.assertEqual(self.q(f"""
          SELECT change_type, old_name, new_name FROM differential_vcs_schema_diff({sql(base)}, {sql(tip)})
          WHERE object_type='table' ORDER BY ALL
        """), [("rename", "items", "renamed")])
        self.assertEqual(self.q(f"SELECT * FROM differential_vcs_diff({sql(base)}, {sql(tip)}, 'renamed')"), [])
        self.call("differential_vcs_attach", base, "old")
        self.assertEqual(self.rows("old"), self.rows(table="renamed"))

    def test_reopen_preserves_acknowledged_dirty_state(self):
        head = self.items()
        self.call("differential_vcs_branch", "work")
        self.call("differential_vcs_checkout", "work")
        self.q("INSERT INTO repo.main.items VALUES (3, 'saved')")
        self.reopen()
        self.assertEqual(self.head(), head)
        self.assertEqual(self.q("SELECT branch, dirty FROM differential_vcs_status()"), [("work", "true")])
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b"), ("3", "saved")])
        tip = self.commit("after restart")
        self.reopen()
        self.assertEqual(self.head(), tip)
        self.assertEqual(self.q("SELECT dirty FROM differential_vcs_status()"), [("false",)])

    def test_clean_reset_and_branch_delete(self):
        base = self.items()
        self.call("differential_vcs_branch", "scratch")
        self.call("differential_vcs_checkout", "scratch")
        self.q("INSERT INTO repo.main.items VALUES (3, 'later')")
        tip = self.commit("later")
        self.call("differential_vcs_reset", base)
        self.assertEqual(self.head(), base)
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b")])
        self.call("differential_vcs_attach", tip, "old")
        self.assertEqual(self.rows("old"), [("1", "a"), ("2", "b"), ("3", "later")])
        with self.assertRaisesRegex(SQLError, "(?i)current|checked.out|active"):
            self.call("differential_vcs_branch_delete", "scratch")
        self.call("differential_vcs_checkout", "main")
        self.call("differential_vcs_branch_delete", "scratch")
        self.assertEqual(self.q("SELECT name FROM differential_vcs_branches()"), [("main",)])
