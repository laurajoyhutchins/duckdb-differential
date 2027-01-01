from harness import RepositoryCase, SQLError, sql


class RelationalMerge(RepositoryCase):
    def divergent(self, ours, theirs):
        base = self.items()
        self.call("differential_vcs_branch", "feature")
        self.q(ours)
        main = self.commit("ours")
        self.call("differential_vcs_checkout", "feature")
        self.q(theirs)
        feature = self.commit("theirs")
        self.call("differential_vcs_checkout", "main")
        return base, main, feature

    def merge_commit(self, ours, theirs):
        self.assertEqual(self.head(), ours)
        self.call("differential_vcs_add", ".")
        self.call("differential_vcs_commit", "merge")
        tip = self.head()
        self.assertNotIn(tip, (ours, theirs))
        self.assertEqual(self.parents(tip), [(ours,), (theirs,)])
        return tip

    def test_disjoint_changes_and_ordered_parents(self):
        base, ours, theirs = self.divergent(
            "UPDATE repo.main.items SET val='ours' WHERE id=1",
            "UPDATE repo.main.items SET val='theirs' WHERE id=2")
        self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.rows(), [("1", "ours"), ("2", "theirs")])
        self.assertEqual(self.q("SELECT * FROM differential_vcs_conflicts()"), [])
        tip = self.merge_commit(ours, theirs)
        self.reopen()
        self.assertEqual(self.head(), tip)
        for rev, alias, expected in [
            (base, "b", [("1", "a"), ("2", "b")]),
            (ours, "o", [("1", "ours"), ("2", "b")]),
            (theirs, "t", [("1", "a"), ("2", "theirs")]),
        ]:
            self.call("differential_vcs_attach", rev, alias)
            self.assertEqual(self.rows(alias), expected)

    def test_identical_edits_are_not_conflicts(self):
        _, ours, theirs = self.divergent(
            "UPDATE repo.main.items SET val='same' WHERE id=1",
            "UPDATE repo.main.items SET val='same' WHERE id=1")
        self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.q("SELECT * FROM differential_vcs_conflicts()"), [])
        self.assertEqual(self.rows(), [("1", "same"), ("2", "b")])
        self.merge_commit(ours, theirs)

    def test_conflicting_edits_require_explicit_resolution_and_survive_reopen(self):
        _, ours, theirs = self.divergent(
            "UPDATE repo.main.items SET val='ours' WHERE id=1",
            "UPDATE repo.main.items SET val='theirs' WHERE id=1")
        self.call("differential_vcs_merge", "feature")
        conflict_query = """SELECT table_name, kind, json_extract_string(key,'$.id'),
            json_extract_string(base_row,'$.val'), json_extract_string(our_row,'$.val'),
            json_extract_string(their_row,'$.val') FROM differential_vcs_conflicts()"""
        expected = [("items", "update/update", "1", "a", "ours", "theirs")]
        self.assertEqual(self.q(conflict_query), expected)
        self.assertEqual(self.head(), ours)
        with self.assertRaisesRegex(SQLError, "(?i)conflict|unresolved"):
            self.call("differential_vcs_commit", "invalid")
        self.assertEqual(self.head(), ours)
        self.reopen()
        self.assertEqual(self.q(conflict_query), expected)
        self.call("differential_vcs_resolve", "items", '{"id":1}', "theirs")
        self.assertEqual(self.q("SELECT * FROM differential_vcs_conflicts()"), [])
        self.assertEqual(self.rows(), [("1", "theirs"), ("2", "b")])
        self.merge_commit(ours, theirs)

    def test_delete_update_conflict_and_abort(self):
        _, ours, _ = self.divergent(
            "DELETE FROM repo.main.items WHERE id=1",
            "UPDATE repo.main.items SET val='theirs' WHERE id=1")
        self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.q("""SELECT kind, our_row IS NULL,
            json_extract_string(their_row,'$.val') FROM differential_vcs_conflicts()"""),
            [("delete/update", "true", "theirs")])
        self.call("differential_vcs_merge_abort")
        self.assertEqual(self.head(), ours)
        self.assertEqual(self.rows(), [("2", "b")])
        self.assertEqual(self.q("SELECT dirty FROM differential_vcs_status()"), [("false",)])
        self.assertEqual(self.q("SELECT * FROM differential_vcs_conflicts()"), [])

    def test_fast_forward_and_ancestor_noop(self):
        base = self.items()
        self.call("differential_vcs_branch", "feature")
        self.call("differential_vcs_checkout", "feature")
        self.q("INSERT INTO repo.main.items VALUES (3,'fast')")
        tip = self.commit("feature")
        self.call("differential_vcs_checkout", "main")
        self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.head(), tip)
        self.assertEqual(self.parents(tip), [(base,)])
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b"), ("3", "fast")])
        self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.head(), tip)

    def test_dirty_merge_refuses_without_discarding_rows(self):
        _, ours, _ = self.divergent(
            "UPDATE repo.main.items SET val='ours' WHERE id=1",
            "UPDATE repo.main.items SET val='theirs' WHERE id=2")
        self.q("INSERT INTO repo.main.items VALUES (9,'dirty')")
        with self.assertRaisesRegex(SQLError, "(?i)dirty|uncommitted|unstaged"):
            self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.head(), ours)
        self.assertEqual(self.rows(), [("1", "ours"), ("2", "b"), ("9", "dirty")])

    def test_unique_constraint_conflict_never_publishes_invalid_revision(self):
        self.q("CREATE TABLE repo.main.items(id INTEGER PRIMARY KEY, val VARCHAR UNIQUE)")
        self.commit("base")
        self.call("differential_vcs_branch", "feature")
        self.q("INSERT INTO repo.main.items VALUES (1,'duplicate')")
        ours = self.commit("ours")
        self.call("differential_vcs_checkout", "feature")
        self.q("INSERT INTO repo.main.items VALUES (2,'duplicate')")
        self.commit("theirs")
        self.call("differential_vcs_checkout", "main")
        # Either a transactional rejection or explicitly materialized constraint
        # conflict is allowed. Silent success and publication are not.
        try:
            self.call("differential_vcs_merge", "feature")
        except SQLError as error:
            self.assertRegex(str(error), "(?i)unique|constraint|conflict")
            self.assertEqual(self.rows(), [("1", "duplicate")])
        else:
            self.assertTrue(self.q("SELECT * FROM differential_vcs_conflicts()"))
            with self.assertRaisesRegex(SQLError, "(?i)conflict|constraint"):
                self.call("differential_vcs_commit", "invalid")
        self.assertEqual(self.head(), ours)
        self.call("differential_vcs_attach", ours, "original")
        self.assertEqual(self.rows("original"), [("1", "duplicate")])

    def test_table_rename_and_row_edit_merge_by_identity(self):
        _, ours, theirs = self.divergent(
            "ALTER TABLE repo.main.items RENAME TO renamed",
            "UPDATE repo.main.items SET val='theirs' WHERE id=2")
        self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.q("SELECT * FROM differential_vcs_conflicts()"), [])
        self.assertEqual(self.rows(table="renamed"), [("1", "a"), ("2", "theirs")])
        self.merge_commit(ours, theirs)

    def test_cherry_pick_and_revert_create_new_commits(self):
        base = self.items()
        self.call("differential_vcs_branch", "feature")
        self.call("differential_vcs_checkout", "feature")
        self.q("INSERT INTO repo.main.items VALUES (3,'picked')")
        feature = self.commit("feature")
        self.call("differential_vcs_checkout", "main")
        self.call("differential_vcs_cherry_pick", feature)
        picked = self.head()
        self.assertNotIn(picked, (base, feature))
        self.assertEqual(self.parents(picked), [(base,)])
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b"), ("3", "picked")])
        self.call("differential_vcs_revert", picked)
        reverted = self.head()
        self.assertNotIn(reverted, (base, picked))
        self.assertEqual(self.parents(reverted), [(picked,)])
        self.assertEqual(self.rows(), [("1", "a"), ("2", "b")])
