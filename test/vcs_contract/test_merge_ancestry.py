from harness import RepositoryCase, SQLError, sql


class MergeAncestry(RepositoryCase):
    def bases(self, left, right):
        rows = self.q(f"SELECT commit_id FROM differential_vcs_merge_bases({sql(left)},{sql(right)}) ORDER BY 1")
        return [row[0] for row in rows]

    def merge_tip(self, branch, first, second):
        self.call("differential_vcs_merge", branch)
        self.assertEqual(self.head(), first)
        self.assertEqual(self.q("SELECT * FROM differential_vcs_conflicts()"), [])
        tip = self.commit("merge " + branch)
        self.assertEqual(self.parents(tip), [(first,), (second,)])
        return tip

    def test_diamond_returns_nearest_common_ancestor_not_root(self):
        root = self.items()
        self.call("differential_vcs_branch", "alternate")
        self.q("UPDATE repo.main.items SET val='shared' WHERE id=1")
        shared = self.commit("shared")
        self.call("differential_vcs_checkout", "alternate")
        self.q("UPDATE repo.main.items SET val='other' WHERE id=2")
        alternate = self.commit("alternate")
        self.call("differential_vcs_checkout", "main")
        merged = self.merge_tip("alternate", shared, alternate)
        self.call("differential_vcs_branch", "later")
        self.q("INSERT INTO repo.main.items VALUES (3,'main')")
        main = self.commit("main later")
        self.call("differential_vcs_checkout", "later")
        self.q("INSERT INTO repo.main.items VALUES (4,'later')")
        later = self.commit("later")
        self.assertEqual(self.bases(main, later), [merged])
        self.assertEqual(self.bases(later, main), [merged])
        self.assertEqual(self.bases(root, later), [root])
        self.assertEqual(self.bases(later, later), [later])
        self.merge_tip("main", later, main)
        self.assertEqual(self.rows(), [("1","shared"),("2","other"),("3","main"),("4","later")])

    def test_crisscross_two_incomparable_bases_or_explicit_safe_refusal(self):
        self.items()
        self.call("differential_vcs_branch", "right")
        self.q("UPDATE repo.main.items SET val='left' WHERE id=1")
        left = self.commit("left")
        self.call("differential_vcs_branch", "left-frozen")
        self.call("differential_vcs_checkout", "right")
        self.q("UPDATE repo.main.items SET val='right' WHERE id=2")
        right = self.commit("right")
        self.call("differential_vcs_branch", "right-frozen")
        self.call("differential_vcs_checkout", "main")
        left_merge = self.merge_tip("right-frozen", left, right)
        self.call("differential_vcs_checkout", "right")
        right_merge = self.merge_tip("left-frozen", right, left)
        self.assertNotEqual(left_merge, right_merge)
        self.assertEqual(self.bases(left_merge, right_merge), sorted([left, right]))
        self.assertEqual(self.bases(right_merge, left_merge), sorted([left, right]))
        self.q("INSERT INTO repo.main.items VALUES (4,'right later')")
        right_tip = self.commit("right later")
        self.call("differential_vcs_checkout", "main")
        self.q("INSERT INTO repo.main.items VALUES (3,'left later')")
        left_tip = self.commit("left later")
        self.assertEqual(self.bases(left_tip, right_tip), sorted([left, right]))
        before = self.rows()
        try:
            self.call("differential_vcs_merge", "right")
        except SQLError as error:
            # Conservative MVP: reject ambiguity without losing data.
            self.assertRegex(str(error), "(?i)multiple.*base|ambiguous.*base|criss.cross")
            self.assertEqual(self.head(), left_tip)
            self.assertEqual(self.rows(), before)
            self.assertEqual(self.q("SELECT dirty FROM differential_vcs_status()"), [("false",)])
        else:
            # A recursive-base implementation must actually produce the
            # correct combination, not arbitrarily choose a single ancestor.
            self.assertEqual(self.q("SELECT * FROM differential_vcs_conflicts()"), [])
            self.assertEqual(self.head(), left_tip)
            self.assertEqual(self.rows(), [("1","left"),("2","right"),("3","left later"),("4","right later")])
            tip = self.commit("crisscross merge")
            self.assertEqual(self.parents(tip), [(left_tip,), (right_tip,)])

    def test_second_parent_ancestry_fast_forward(self):
        self.items()
        self.call("differential_vcs_branch", "feature")
        self.q("UPDATE repo.main.items SET val='ours' WHERE id=1")
        ours = self.commit("ours")
        self.call("differential_vcs_checkout", "feature")
        self.q("UPDATE repo.main.items SET val='theirs' WHERE id=2")
        theirs = self.commit("theirs")
        self.call("differential_vcs_checkout", "main")
        merged = self.merge_tip("feature", ours, theirs)
        self.call("differential_vcs_checkout", "feature")
        self.assertEqual(self.bases(theirs, merged), [theirs])
        self.call("differential_vcs_merge", "main")
        self.assertEqual(self.head(), merged)
        self.assertEqual(self.parents(merged), [(ours,), (theirs,)])
        self.call("differential_vcs_merge", "main")
        self.assertEqual(self.head(), merged)

    def test_deep_shared_ancestry_and_reopened_graph(self):
        root = self.items()
        common = root
        for i in range(12):
            self.q(f"INSERT INTO repo.main.items VALUES ({10+i},'shared')")
            common = self.commit("shared " + str(i))
        self.call("differential_vcs_branch", "feature")
        main = common
        for i in range(5):
            self.q(f"INSERT INTO repo.main.items VALUES ({100+i},'main')")
            main = self.commit("main " + str(i))
        self.call("differential_vcs_checkout", "feature")
        feature = common
        for i in range(3):
            self.q(f"INSERT INTO repo.main.items VALUES ({200+i},'feature')")
            feature = self.commit("feature " + str(i))
        self.reopen()
        self.assertEqual(self.bases(feature, main), [common])
        self.assertEqual(self.bases(root, feature), [root])
        last = self.merge_tip("main", feature, main)
        self.assertEqual(self.q("SELECT count(*) FROM repo.main.items"), [("22",)])
        self.reopen()
        self.assertEqual(self.parents(last), [(feature,), (main,)])
        self.assertEqual(self.bases(last, main), [main])

    def test_insert_insert_conflict_has_no_base_row(self):
        self.items()
        self.call("differential_vcs_branch", "feature")
        self.q("INSERT INTO repo.main.items VALUES (3,'ours')")
        ours = self.commit("ours")
        self.call("differential_vcs_checkout", "feature")
        self.q("INSERT INTO repo.main.items VALUES (3,'theirs')")
        theirs = self.commit("theirs")
        self.call("differential_vcs_checkout", "main")
        self.call("differential_vcs_merge", "feature")
        self.assertEqual(self.q("""SELECT kind,base_row IS NULL,
            json_extract_string(our_row,'$.val'),json_extract_string(their_row,'$.val')
            FROM differential_vcs_conflicts()"""), [("insert/insert","true","ours","theirs")])
        self.assertEqual(self.head(), ours)
        self.call("differential_vcs_resolve", "items", '{"id":3}', "ours")
        tip = self.commit("resolved")
        self.assertEqual(self.parents(tip), [(ours,), (theirs,)])
        self.assertEqual(self.rows(), [("1","a"),("2","b"),("3","ours")])

    def test_keyless_ambiguous_duplicate_removal_never_silently_loses_count(self):
        self.q("CREATE TABLE repo.main.bag(v INTEGER)")
        self.q("INSERT INTO repo.main.bag VALUES (1),(1),(1)")
        self.commit("bag")
        self.call("differential_vcs_branch", "feature")
        self.q("DELETE FROM repo.main.bag WHERE rowid=(SELECT min(rowid) FROM repo.main.bag)")
        ours = self.commit("remove one")
        self.call("differential_vcs_checkout", "feature")
        self.q("DELETE FROM repo.main.bag WHERE rowid IN (SELECT rowid FROM repo.main.bag LIMIT 2)")
        self.commit("remove two")
        self.call("differential_vcs_checkout", "main")
        try:
            self.call("differential_vcs_merge", "feature")
        except SQLError as error:
            self.assertRegex(str(error), "(?i)keyless|multiset|ambiguous|conflict")
        else:
            self.assertTrue(self.q("SELECT * FROM differential_vcs_conflicts()"))
            with self.assertRaisesRegex(SQLError, "(?i)conflict|unresolved"):
                self.call("differential_vcs_commit", "unsafe")
            self.call("differential_vcs_merge_abort")
        self.assertEqual(self.head(), ours)
        self.assertEqual(self.rows(table="bag"), [("1",),("1",)])
