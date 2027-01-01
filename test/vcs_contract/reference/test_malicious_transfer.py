"""Byte-level hostile archives with valid frame digests where appropriate."""
import hashlib
import struct
from harness import RepositoryCase, SQLError, sql
from pathlib import Path

MAGIC = b"DVCSM0\r\n"
MAX_RECORD = 64 * 1024 * 1024


def u64(n):
    return struct.pack("<Q", n)


def digest(data):
    return hashlib.sha256(data).digest()


def field(value):
    if isinstance(value, str):
        value = value.encode()
    return u64(len(value)) + value


def prefix(length):
    header = b"OBJ1" + u64(length)
    return header + digest(header)


def frame(payload):
    return prefix(len(payload)) + payload + digest(payload)


def payloads(data):
    assert data.startswith(MAGIC)
    offset = len(MAGIC)
    while offset < len(data):
        length = struct.unpack_from("<Q", data, offset + 4)[0]
        payload = data[offset + 44:offset + 44 + length]
        assert len(payload) == length
        assert data[offset:offset + 44] == prefix(length)
        assert data[offset + 44 + length:offset + 76 + length] == digest(payload)
        yield payload
        offset += 76 + length
    assert offset == len(data)


def commit(root, parents):
    return b"C" + field(root) + u64(len(parents)) + b"".join(map(field, parents)) + u64(1) + field("test") + field("fixture")


class MaliciousTransfer(RepositoryCase):
    def setUp(self):
        super().setUp()
        self.base = self.items()
        self.source = self.path
        self.clone = Path(self.tmp.name) / "clone"
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_clone", self.source, self.clone)
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_open", self.source)
        self.q("INSERT INTO repo.main.items VALUES (3,'remote')")
        self.remote = self.commit("remote advances")
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_open", self.clone)
        self.path = self.clone
        self.original = self.source.read_bytes()
        self.records = list(payloads(self.original))
        current = next(p for p in self.records if digest(p).hex() == self.remote)
        self.root = current[9:73].decode()
        self.assertEqual(current[:1], b"C")

    def reject_archive(self, content, reason):
        before = self.q("SELECT name,commit_id FROM differential_vcs_refs() ORDER BY 1")
        try:
            self.source.write_bytes(content)
            with self.assertRaisesRegex(SQLError, reason):
                self.call("differential_vcs_fetch", "origin")
            self.assertEqual(self.q("SELECT name,commit_id FROM differential_vcs_refs() ORDER BY 1"), before)
            self.assertEqual(self.head(), self.base)
            self.assertEqual(self.rows(), [("1","a"),("2","b")])
            self.reopen()
            self.assertEqual(self.q("SELECT name,commit_id FROM differential_vcs_refs() ORDER BY 1"), before)
        finally:
            self.source.write_bytes(self.original)
        self.call("differential_vcs_fetch", "origin")
        self.assertEqual(self.q("SELECT commit_id FROM differential_vcs_refs() WHERE name='origin/main'"), [(self.remote,)])
        self.call("differential_vcs_attach", self.remote, "verified")
        self.assertEqual(self.rows("verified"), [("1","a"),("2","b"),("3","remote")])

    def test_record_checksum_wrong(self):
        bad = bytearray(frame(b"Bexample"))
        bad[-1] ^= 1
        self.reject_archive(self.original + bad, "(?i)checksum|hash|integrity")

    def test_oversized_record_header(self):
        self.reject_archive(self.original + prefix(MAX_RECORD + 1), "(?i)length|size|limit")

    def test_integer_overflow_length(self):
        self.reject_archive(self.original + prefix(2**64 - 1), "(?i)length|size|limit|overflow")

    def test_unknown_object_kind(self):
        self.reject_archive(self.original + frame(b"Zbad"), "(?i)type|kind|unsupported")

    def test_truncated_transfer(self):
        self.reject_archive(self.original[:-5], "(?i)incomplete|truncat|short|corrupt")

    def test_missing_commit_root(self):
        self.reject_archive(self.original + frame(commit("0"*64, [self.remote])), "(?i)root|missing|invalid")

    def test_missing_parent(self):
        self.reject_archive(self.original + frame(commit(self.root, ["0"*64])), "(?i)parent|missing")

    def test_duplicate_parent(self):
        self.reject_archive(self.original + frame(commit(self.root, [self.remote]*2)), "(?i)parent|duplicate")

    def test_excessive_commit_parent_count(self):
        self.reject_archive(self.original + frame(b"C" + field(self.root) + u64(2**64 - 1)), "(?i)parent|limit|count")

    def test_manifest_excessive_depth(self):
        self.reject_archive(self.original + frame(b"M" + bytes([255, 0, 0])), "(?i)depth|manifest")

    def test_manifest_wrong_child_type(self):
        self.reject_archive(self.original + frame(b"M" + bytes([15,1,0]) + self.remote.encode()), "(?i)chunk|child|type|manifest")

    def test_ref_target_missing(self):
        self.reject_archive(self.original + frame(b"R" + field("main") + field(self.remote) + field("0"*64)), "(?i)target|commit|missing")

    def test_peer_path_traversal_ref_never_materialized(self):
        sentinel = Path(self.tmp.name) / "sentinel"
        sentinel.write_bytes(b"unchanged")
        record = b"R" + field("../../sentinel") + field("") + field(self.remote)
        self.reject_archive(self.original + frame(record), "(?i)branch|ref|path|name")
        self.assertEqual(sentinel.read_bytes(), b"unchanged")
