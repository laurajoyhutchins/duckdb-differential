from pathlib import Path
from harness import RepositoryCase, SQLError, sql


class DistributedRepositories(RepositoryCase):
    def setUp(self):
        super().setUp()
        self.base = self.items()
        self.source = self.path
        self.destination = Path(self.tmp.name) / "clone"
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_clone", self.source, self.destination)
        self.path = self.destination

    def switch(self, path):
        self.engine.close()
        self.engine = self.new_engine()
        self.path = path
        self.call("differential_vcs_open", path)

    def change_source(self, text):
        self.switch(self.source)
        self.q(f"UPDATE repo.main.items SET val={sql(text)} WHERE id=1")
        tip = self.commit(text)
        self.switch(self.destination)
        return tip

    def remote_head(self):
        return self.q("SELECT commit_id FROM differential_vcs_refs() WHERE name='origin/main'")

    def test_clone_has_independent_history(self):
        self.assertEqual(self.head(), self.base)
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b")])
        self.assertEqual(self.remote_head(), [(self.base,)])
        self.q("INSERT INTO repo.main.items VALUES (3,'local')")
        tip = self.commit("clone only")
        self.switch(self.source)
        self.assertEqual(self.head(), self.base)
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b")])
        self.switch(self.destination)
        self.assertEqual(self.head(), tip)
        self.call("differential_vcs_attach", self.base, "old")
        self.assertEqual(self.rows("old"), [("1", "a"), ("2", "b")])

    def test_incremental_fetch_is_idempotent_and_pins_history(self):
        tip = self.change_source("remote")
        self.call("differential_vcs_fetch", "origin")
        received = self.q("SELECT objects_received, bytes_received FROM differential_vcs_fetch_stats()")
        self.assertEqual(len(received), 1)
        self.assertGreater(int(received[0][0]), 0)
        self.assertGreater(int(received[0][1]), 0)
        self.assertEqual(self.remote_head(), [(tip,)])
        self.assertEqual(self.head(), self.base)
        self.call("differential_vcs_attach", "origin/main", "remote_snapshot")
        self.assertEqual(self.rows("remote_snapshot"), [("1", "remote"), ("2", "b")])
        self.call("differential_vcs_fetch", "origin")
        self.assertEqual(self.q("SELECT objects_received, bytes_received FROM differential_vcs_fetch_stats()"),
                         [("0", "0")])
        self.call("differential_vcs_fast_forward", "origin/main")
        self.assertEqual(self.head(), tip)
        self.assertEqual(self.rows(), self.rows("remote_snapshot"))
        self.assertEqual(self.parents(tip), [(self.base,)])

    def test_push_publishes_validated_graph_and_reopens_remotely(self):
        self.q("INSERT INTO repo.main.items VALUES (3, 'pushed')")
        tip = self.commit("push")
        self.call("differential_vcs_push", "origin", "main", self.base)
        self.switch(self.source)
        self.assertEqual(self.head(), tip)
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b"), ("3", "pushed")])
        self.call("differential_vcs_attach", self.base, "old")
        self.assertEqual(self.rows("old"), [("1", "a"), ("2", "b")])

    def test_stale_lease_and_non_fast_forward_reject(self):
        remote = self.change_source("remote edit")
        self.q("UPDATE repo.main.items SET val='local edit' WHERE id=2")
        local = self.commit("local divergence")
        with self.assertRaisesRegex(SQLError, "(?i)lease|stale|expected|head"):
            self.call("differential_vcs_push", "origin", "main", self.base)
        self.call("differential_vcs_fetch", "origin")
        self.assertEqual(self.remote_head(), [(remote,)])
        with self.assertRaisesRegex(SQLError, "(?i)non.fast.forward|diverg"):
            self.call("differential_vcs_push", "origin", "main", remote)
        with self.assertRaisesRegex(SQLError, "(?i)non.fast.forward|diverg"):
            self.call("differential_vcs_fast_forward", "origin/main")
        self.assertEqual(self.head(), local)
        self.assertEqual(self.rows(), [("1", "a"), ("2", "local edit")])
        self.switch(self.source)
        self.assertEqual(self.head(), remote)
        self.assertEqual(self.rows(), [("1", "remote edit"), ("2", "b")])

    def test_missing_peer_preserves_local_state(self):
        self.call("differential_vcs_remote_add", "missing", Path(self.tmp.name) / "missing")
        with self.assertRaisesRegex(SQLError, "(?i)missing|not found|no such|open|exist"):
            self.call("differential_vcs_fetch", "missing")
        self.assertEqual(self.head(), self.base)
        self.assertEqual(self.remote_head(), [(self.base,)])
        self.assertEqual(self.q("SELECT commit_id FROM differential_vcs_refs() WHERE name='missing/main'"), [])
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b")])

    def test_three_independent_repositories_preserve_same_hashes(self):
        self.q("INSERT INTO repo.main.items VALUES (3, 'replicated')")
        tip = self.commit("replicate")
        self.call("differential_vcs_push", "origin", "main", self.base)
        third = Path(self.tmp.name) / "third"
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_clone", self.source, third)
        self.assertEqual(self.head(), tip)
        self.assertEqual(self.parents(tip), [(self.base,)])
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b"), ("3", "replicated")])
        self.call("differential_vcs_attach", self.base, "old")
        self.assertEqual(self.rows("old"), [("1", "a"), ("2", "b")])
