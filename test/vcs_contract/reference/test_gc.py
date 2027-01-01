"""Deferred old archive replacement fixture; adapt to real segment compaction phases."""
import os
from pathlib import Path
import subprocess
import sys
from test_gc import GarbageCollection
from harness import sql

class LegacyArchiveCompaction(GarbageCollection):
    def test_crash_compaction_boundaries_and_retry(self):
        base = self.items()
        orphan = self.orphan("discard", 8)
        self.q("INSERT INTO repo.main.items VALUES (3,'main')")
        main = self.commit("main")
        live, dead = self.plan()
        self.assertIn(orphan, dead)
        self.engine.close()
        worker = """
import sys
from harness import Engine, sql
e = Engine()
e.execute('CALL differential_vcs_open(' + sql(sys.argv[1]) + ')')
e.execute("CALL differential_vcs_test_fault('gc'," + sql(sys.argv[2]) + ",'exit86')")
e.execute("CALL differential_vcs_gc('compact')")
sys.exit(92)
"""
        # Run on independent byte-identical copies so each transition starts
        # with actual garbage; copy only the cleanly closed archive.
        for phase in ("copying", "candidate-synced", "before-replace",
                      "after-replace", "directory-synced"):
            with self.subTest(phase=phase):
                candidate = Path(self.tmp.name) / ("gc-" + phase)
                candidate.write_bytes(self.path.read_bytes())
                proc = subprocess.run([sys.executable, "-c", worker, str(candidate), phase],
                                      cwd=Path(__file__).parent, timeout=40,
                                      capture_output=True, text=True, env=os.environ.copy())
                self.assertEqual(proc.returncode, 86, proc.stderr)
                engine = self.new_engine()
                old_engine = self.engine
                self.engine = engine
                try:
                    self.call("differential_vcs_open", candidate)
                    self.assertEqual(self.head(), main)
                    self.assertEqual(self.rows(), [("1","a"),("2","b"),("3","main")])
                    self.assertTrue(live <= self.inventory() <= live | dead)
                    self.call("differential_vcs_attach", base, "old")
                    self.assertEqual(self.rows("old"), [("1","a"),("2","b")])
                    self.q("DETACH old")
                    self.call("differential_vcs_gc", "compact")
                    self.assertEqual(self.inventory(), live)
                    self.assertEqual(self.head(), main)
                finally:
                    engine.close()
                    self.engine = old_engine
