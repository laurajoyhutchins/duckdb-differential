"""Deferred archive-corruption fixture; adapt to the provider or portable codec."""
from test_remotes import DistributedRepositories
from harness import SQLError, sql

class LegacyArchiveCorruption(DistributedRepositories):
    def test_corrupt_peer_cannot_advance_tracking_ref_and_retry_works(self):
        tip = self.change_source("new remote")
        original = self.source.read_bytes()
        self.assertGreater(len(original), 32)
        corrupted = bytearray(original)
        corrupted[0] ^= 0xff
        try:
            self.source.write_bytes(corrupted)
            with self.assertRaisesRegex(SQLError, "(?i)corrupt|invalid|checksum|integrity|magic"):
                self.call("differential_vcs_fetch", "origin")
            self.assertEqual(self.remote_head(), [(self.base,)])
            self.assertEqual(self.head(), self.base)
            self.assertEqual(self.rows(), [("1", "a"), ("2", "b")])
        finally:
            self.source.write_bytes(original)
        self.call("differential_vcs_fetch", "origin")
        self.assertEqual(self.remote_head(), [(tip,)])
        self.call("differential_vcs_attach", tip, "verified")
        self.assertEqual(self.rows("verified"), [("1", "new remote"), ("2", "b")])
