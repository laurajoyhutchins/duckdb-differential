"""Authenticated loopback transport acceptance; no mock or public network."""
import json
import os
from pathlib import Path
import secrets
import subprocess
import time
from concurrent.futures import ThreadPoolExecutor

from harness import RepositoryCase, SQLError, sql


class NetworkTransport(RepositoryCase):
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
        self.remote = self.commit("remote")
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_open", self.clone)
        self.path = self.clone
        self.tls = Path(self.tmp.name) / "tls"
        self.tls.mkdir()
        self.make_certificates()
        self.read_token = secrets.token_hex(32)
        self.write_token = secrets.token_hex(32)
        self.invalid_token = secrets.token_hex(32)
        self.auth = self.private_file("server-auth.json", json.dumps({
            "tokens": [{"token": self.read_token, "scope": "read"},
                       {"token": self.write_token, "scope": "read-write"}]}))
        self.process = None
        self.addCleanup(self.stop_server)

    def openssl(self, *args):
        subprocess.run(["openssl", *args], cwd=self.tls, check=True,
                       capture_output=True, timeout=30)

    def make_certificates(self):
        for ca in ("ca", "untrusted"):
            self.openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes",
                         "-keyout", ca + ".key", "-out", ca + ".pem",
                         "-days", "1", "-subj", "/CN=VCS test " + ca)
        self.openssl("req", "-newkey", "rsa:2048", "-nodes", "-keyout",
                     "server.key", "-out", "server.csr", "-subj", "/CN=localhost")
        (self.tls / "ext.cnf").write_text("subjectAltName=DNS:localhost\nextendedKeyUsage=serverAuth\n")
        self.openssl("x509", "-req", "-in", "server.csr", "-CA", "ca.pem",
                     "-CAkey", "ca.key", "-CAcreateserial", "-days", "1",
                     "-out", "server.pem", "-extfile", "ext.cnf")

    def private_file(self, name, data):
        path = self.tls / name
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w") as file:
            file.write(data)
        return path

    def start_server(self, fault=None):
        executable = Path(os.environ["DIFFERENTIAL_VCS_SERVER"]).resolve(strict=True)
        ready = self.tls / "ready.json"
        self.log = self.tls / "server.log"
        self.events = self.tls / "events.jsonl"
        args = [str(executable), "--archive", str(self.source), "--listen", "127.0.0.1:0",
                "--tls-cert", str(self.tls / "server.pem"), "--tls-key", str(self.tls / "server.key"),
                "--auth-file", str(self.auth), "--ready-file", str(ready)]
        if fault:
            args += ["--test-fault", fault, "--test-events-file", str(self.events)]
            if fault == "pause-transfer-after-inventory":
                self.release = self.tls / "release"
                args += ["--test-release-file", str(self.release)]
        with self.log.open("w") as log:
            self.process = subprocess.Popen(args, stdout=log, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                self.fail("server exited before becoming ready")
            if ready.exists():
                try:
                    payload = json.loads(ready.read_text())
                    port = int(payload["port"])
                    if 0 < port < 65536:
                        return port
                except (ValueError, KeyError):
                    pass
            time.sleep(0.05)
        self.fail("server startup timed out")

    def stop_server(self):
        if self.process is not None:
            if self.process.poll() is None:
                self.process.terminate()
                try:
                    self.process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait(timeout=5)
            self.process = None
            output = self.log.read_text(errors="replace")
            for token in (self.read_token, self.write_token, self.invalid_token):
                self.assertNotIn(token, output, "server log exposed credentials")

    def configure(self, port, token=None, ca="ca.pem", hostname="localhost"):
        self.call("differential_vcs_remote_add", "network", f"https://{hostname}:{port}")
        if token is not None:
            token_file = self.private_file("client-token", token)
            self.call("differential_vcs_remote_auth", "network", self.tls / ca, token_file)
        else:
            self.call("differential_vcs_remote_auth", "network", self.tls / ca, "")

    def tracking(self):
        return self.q("SELECT commit_id FROM differential_vcs_refs() WHERE name='network/main'")

    def assert_rejected(self, reason):
        before = self.q("SELECT name,commit_id FROM differential_vcs_refs() ORDER BY 1")
        with self.assertRaisesRegex(SQLError, reason) as caught:
            self.call("differential_vcs_fetch", "network")
        for token in (self.read_token, self.write_token, self.invalid_token):
            self.assertNotIn(token, str(caught.exception))
        self.assertEqual(self.q("SELECT name,commit_id FROM differential_vcs_refs() ORDER BY 1"), before)
        self.assertEqual(self.head(), self.base)
        self.assertEqual(self.rows(), [("1","a"),("2","b")])

    def test_trusted_tls_authenticated_fetch(self):
        self.configure(self.start_server(), self.read_token)
        self.call("differential_vcs_fetch", "network")
        self.assertEqual(self.tracking(), [(self.remote,)])
        self.assertEqual(self.head(), self.base)
        self.call("differential_vcs_attach", "network/main", "verified")
        self.assertEqual(self.rows("verified"), [("1","a"),("2","b"),("3","remote")])
        self.call("differential_vcs_fetch", "network")
        self.assertEqual(self.q("SELECT objects_received,bytes_received FROM differential_vcs_fetch_stats()"), [("0","0")])

    def test_untrusted_certificate(self):
        self.configure(self.start_server(), self.read_token, ca="untrusted.pem")
        self.assert_rejected("(?i)certificate|trust|TLS|verify")

    def test_hostname_verification(self):
        self.configure(self.start_server(), self.read_token, hostname="127.0.0.1")
        self.assert_rejected("(?i)hostname|certificate|TLS|verify")

    def test_missing_credentials(self):
        self.configure(self.start_server())
        self.assert_rejected("(?i)auth|credential|401|unauthorized")

    def test_invalid_token(self):
        self.configure(self.start_server(), self.invalid_token)
        self.assert_rejected("(?i)auth|credential|401|unauthorized|403")

    def test_read_token_cannot_push(self):
        self.configure(self.start_server(), self.read_token)
        self.call("differential_vcs_fetch", "network")
        self.call("differential_vcs_fast_forward", "network/main")
        self.q("INSERT INTO repo.main.items VALUES (4,'denied')")
        tip = self.commit("attempt")
        with self.assertRaisesRegex(SQLError, "(?i)permission|forbidden|scope|403|auth"):
            self.call("differential_vcs_push", "network", "main", self.remote)
        self.assertEqual(self.head(), tip)
        self.stop_server()
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_open", self.source)
        self.assertEqual(self.head(), self.remote)
        self.assertEqual(self.rows(), [("1","a"),("2","b"),("3","remote")])

    def test_write_token_push_and_remote_reopen(self):
        self.configure(self.start_server(), self.write_token)
        self.call("differential_vcs_fetch", "network")
        self.call("differential_vcs_fast_forward", "network/main")
        self.q("INSERT INTO repo.main.items VALUES (4,'accepted')")
        tip = self.commit("network push")
        self.call("differential_vcs_push", "network", "main", self.remote)
        # Archive must not embed client secrets, even after an authorized push.
        self.stop_server()
        for path in (self.source, self.clone):
            data = path.read_bytes()
            for token in (self.read_token, self.write_token, self.invalid_token):
                self.assertNotIn(token.encode(), data)
        self.engine.close()
        self.engine = self.new_engine()
        self.call("differential_vcs_open", self.source)
        self.assertEqual(self.head(), tip)
        self.assertEqual(self.rows(), [("1","a"),("2","b"),("3","remote"),("4","accepted")])

    def test_gc_preserves_inflight_transfer_snapshot_or_refuses_busy(self):
        self.configure(self.start_server("pause-transfer-after-inventory"), self.read_token)
        # Fetch runs on its own C-API connection while the server pins the
        # negotiated graph. The server must witness an actual paused stream.
        worker = ThreadPoolExecutor(max_workers=1)
        pending = worker.submit(self.call, "differential_vcs_fetch", "network")
        try:
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                if pending.done():
                    pending.result()
                    self.fail("transfer completed without real pause")
                if self.events.exists():
                    events = [json.loads(line) for line in self.events.read_text().splitlines() if line]
                    if any(e.get("fault") == "pause-transfer-after-inventory" and
                           e.get("stage") == "paused" for e in events):
                        break
                time.sleep(0.05)
            else:
                self.fail("transfer pause not reached")
            other = self.new_engine()
            try:
                other.execute("CALL differential_vcs_open(" + sql(self.source) + ")")
            except SQLError as error:
                self.assertRegex(str(error), "(?i)lock|busy|writer|active")
            else:
                # If concurrent access is allowed, removing the published root
                # must not remove the actual in-flight snapshot.
                try:
                    other.execute("CALL differential_vcs_reset(" + sql(self.base) + ")")
                    other.execute("CALL differential_vcs_gc('compact')")
                except SQLError as error:
                    self.assertRegex(str(error), "(?i)lock|busy|active|transfer|pin")
                else:
                    self.assertEqual(other.execute(f"SELECT object_id FROM differential_vcs_objects() WHERE object_id={sql(self.remote)}"),
                                     [(self.remote,)])
            finally:
                other.close()
        finally:
            self.release.touch()
            try:
                pending.result(timeout=30)
            finally:
                # On a transport deadlock, terminate the test server so the
                # client unblocks rather than hanging the suite.
                if not pending.done():
                    self.stop_server()
                worker.shutdown(wait=True)
        self.assertEqual(self.tracking(), [(self.remote,)])
        self.call("differential_vcs_attach", "network/main", "verified")
        self.assertEqual(self.rows("verified"), [("1","a"),("2","b"),("3","remote")])

    def check_network_fault(self, name, diagnostic):
        port = self.start_server(name)
        self.configure(port, self.read_token)
        self.assert_rejected(diagnostic)
        # Witness that the genuine server sent the malformed/truncated transfer;
        # a disabled endpoint or unused hook cannot satisfy a negative test.
        events = [json.loads(line) for line in self.events.read_text().splitlines()]
        self.assertTrue(any(e.get("fault") == name and e.get("stage") == "sent" for e in events))
        self.stop_server()


FAULTS = [
    ("wrong-object-hash", "(?i)hash|checksum|integrity"),
    ("missing-dependency", "(?i)missing|dependency|graph"),
    ("conflicting-duplicate-object", "(?i)duplicate|hash|integrity"),
    ("cyclic-dependency", "(?i)cycle|hash|graph|dependency"),
    ("excessive-graph-depth", "(?i)depth|limit|graph"),
    ("oversized-declared-length", "(?i)length|limit|size"),
    ("incompatible-protocol", "(?i)version|protocol|capability"),
    ("disconnect-mid-object", "(?i)disconnect|truncat|incomplete|connection|EOF"),
]


def fault_test(name, diagnostic):
    def run(self):
        self.check_network_fault(name, diagnostic)
    return run


for name, diagnostic in FAULTS:
    setattr(NetworkTransport, "test_fault_" + name.replace("-", "_"), fault_test(name, diagnostic))
