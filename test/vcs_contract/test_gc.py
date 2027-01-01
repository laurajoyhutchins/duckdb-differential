"""GC must protect live graph roots, working data and interrupted replacements."""
from pathlib import Path

from harness import RepositoryCase, SQLError, sql


class GarbageCollection(RepositoryCase):
    def orphan(self, name, value):
        self.call("differential_vcs_branch", name)
        self.call("differential_vcs_checkout", name)
        self.q(f"INSERT INTO repo.main.items VALUES ({value},'orphan')")
        commit = self.commit(name)
        self.call("differential_vcs_checkout", "main")
        self.call("differential_vcs_branch_delete", name)
        return commit

    def inventory(self):
        rows = self.q("SELECT object_id,object_type,size_bytes FROM differential_vcs_objects() ORDER BY 1")
        self.assertEqual(len(rows), len({row[0] for row in rows}))
        for object_id, kind, size in rows:
            self.assertRegex(object_id, r"^[0-9a-f]{64}$")
            self.assertTrue(kind)
            self.assertGreater(int(size), 0)
        return {row[0] for row in rows}

    def plan(self):
        rows = self.q("SELECT object_id,reachable,reason FROM differential_vcs_gc_plan() ORDER BY 1")
        self.assertEqual(len(rows), len({row[0] for row in rows}))
        self.assertEqual({row[0] for row in rows}, self.inventory())
        for _, reachable, reason in rows:
            self.assertIn(reachable, ("true","false"))
            self.assertTrue(reason)
        return {row[0] for row in rows if row[1] == "true"}, {row[0] for row in rows if row[1] == "false"}

    def test_dry_run_then_compact_exact_unreachable_set(self):
        base = self.items()
        self.call("differential_vcs_branch", "retained")
        self.call("differential_vcs_checkout", "retained")
        self.q("INSERT INTO repo.main.items VALUES (6,'retained')")
        retained = self.commit("retained")
        self.call("differential_vcs_checkout", "main")
        orphan = self.orphan("discard", 9)
        self.q("INSERT INTO repo.main.items VALUES (3,'main')")
        main = self.commit("main")
        before = self.inventory()
        live, dead = self.plan()
        self.assertTrue({base, retained, main} <= live)
        self.assertIn(orphan, dead)
        self.call("differential_vcs_gc", "dry-run")
        self.assertEqual(self.inventory(), before)
        self.assertEqual(self.plan(), (live, dead))
        reclaimed = self.call("differential_vcs_gc", "compact")
        self.assertEqual(len(reclaimed), 1)
        self.assertGreater(int(reclaimed[0][0]), 0)
        self.assertGreater(int(reclaimed[0][1]), 0)
        self.assertEqual(self.inventory(), live)
        self.reopen()
        self.assertEqual(self.head(), main)
        self.assertEqual(self.rows(), [("1","a"),("2","b"),("3","main")])
        self.call("differential_vcs_attach", retained, "retained_history")
        self.assertEqual(self.rows("retained_history"), [("1","a"),("2","b"),("6","retained")])
        self.call("differential_vcs_attach", base, "old")
        self.assertEqual(self.rows("old"), [("1","a"),("2","b")])
        with self.assertRaisesRegex(SQLError, "(?i)unknown|missing|not found|commit"):
            self.call("differential_vcs_attach", orphan, "removed")
        self.assertEqual(self.inventory(), live)
        self.assertEqual(self.plan()[1], set())

    def test_persistent_pin_protects_unreferenced_commit_until_unpinned(self):
        base = self.items()
        orphan = self.orphan("pinned", 7)
        self.call("differential_vcs_pin", orphan)
        self.reopen()
        live, dead = self.plan()
        self.assertIn(orphan, live)
        self.assertIn(base, live)
        self.assertNotIn(orphan, dead)
        self.call("differential_vcs_gc", "compact")
        self.call("differential_vcs_attach", orphan, "pinned_history")
        self.assertEqual(self.rows("pinned_history"), [("1","a"),("2","b"),("7","orphan")])
        self.q("DETACH pinned_history")
        self.call("differential_vcs_unpin", orphan)
        self.reopen()
        self.assertIn(orphan, self.plan()[1])
        self.call("differential_vcs_gc", "compact")
        self.assertNotIn(orphan, self.inventory())
        self.assertEqual(self.head(), base)

    def test_active_historical_attachment_is_root_or_compaction_is_busy(self):
        base = self.items()
        orphan = self.orphan("attached", 8)
        self.call("differential_vcs_attach", orphan, "active")
        try:
            self.call("differential_vcs_gc", "compact")
        except SQLError as error:
            self.assertRegex(str(error), "(?i)busy|pinned|active|lock|reader")
        self.assertIn(orphan, self.inventory())
        self.assertEqual(self.rows("active"), [("1","a"),("2","b"),("8","orphan")])
        self.assertEqual(self.head(), base)
        self.q("DETACH active")
        self.assertIn(orphan, self.plan()[1])
        self.call("differential_vcs_gc", "compact")
        self.assertNotIn(orphan, self.inventory())

    def test_dirty_and_staged_working_generations_survive_gc(self):
        base = self.items()
        self.orphan("discard", 8)
        self.q("CREATE TABLE repo.main.other(id INTEGER)")
        self.q("INSERT INTO repo.main.other VALUES (99)")
        self.call("differential_vcs_add", "other")
        self.q("UPDATE repo.main.items SET val='dirty' WHERE id=1")
        try:
            self.call("differential_vcs_gc", "compact")
        except SQLError as error:
            self.assertRegex(str(error), "(?i)dirty|working|staged|busy|lock")
        self.reopen()
        self.assertEqual(self.head(), base)
        self.assertEqual(self.rows(), [("1","dirty"),("2","b")])
        self.assertEqual(self.rows(table="other"), [("99",)])
        self.call("differential_vcs_commit", "staged")
        tip = self.head()
        self.call("differential_vcs_attach", tip, "staged")
        self.assertEqual(self.rows("staged", "other"), [("99",)])
        self.assertEqual(self.rows("staged"), [("1","a"),("2","b")])
        self.assertEqual(self.rows(), [("1","dirty"),("2","b")])

    def test_remote_tracking_root_is_reachable_without_local_branch(self):
        base = self.items()
        source = self.path
        destination = Path(self.tmp.name) / "clone"
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_clone", source, destination)
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_open", source)
        self.q("INSERT INTO repo.main.items VALUES (3,'remote')")
        remote = self.commit("remote")
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_open", destination)
        self.path = destination
        self.call("differential_vcs_fetch", "origin")
        self.assertEqual(self.head(), base)
        self.assertIn(remote, self.plan()[0])
        self.call("differential_vcs_gc", "compact")
        self.reopen()
        self.assertIn(remote, self.inventory())
        self.call("differential_vcs_attach", "origin/main", "remote")
        self.assertEqual(self.rows("remote"), [("1","a"),("2","b"),("3","remote")])
