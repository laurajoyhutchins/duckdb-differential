# M5 verified exchange, authentication and lifecycle contract

Sibling of M4, depending on M3.
[remote_contract.hpp](../../../src/include/differential_vcs/remote_contract.hpp)
and [sql_m5.json](sql_m5.json) extend the same caller-bound publication and
repository session. Thirteen experimental operations and one test-only
registration are proposed, not implemented.

## Transport and refs

* Clone constructs an independent destination repository, attaches it as
  repo, records origin and origin/main, and returns its checked-out commit.
  Failure may not replace a pre-existing destination or expose a partial
  graph. A local endpoint is a Differential repository, not an old DVCSM0
  archive file. Treat peer names, URIs and bytes as untrusted.
* Negotiate compatible versions and bounded object size, total bytes,
  object count and graph depth. Validate before allocation. Verify typed
  canonical SHA-256, dependency kind, closure, cycles, missing objects,
  duplicate IDs with inconsistent payload, unsupported format, truncation,
  oversized length and path-traversal names.
* ObjectEnvelope is a proposed logical exchange envelope, not an on-disk
  segment, manifest page or DIX2 export. Reuse Differential native provider
  verification (including S3 descriptor bounds and integrity checks).
  Specify the portable object codec and limits before implementing exchange.
* Pin negotiated ref snapshot through ObjectReadStream completion/destruction;
  truncated streams fail. ObjectWriteStream stages verified objects, validates
  complete graph and authorization, then atomically publishes ref edits with
  expected leases. Unreachable unpublished immutable objects may be collected.
* Fetch updates tracking refs atomically, not HEAD/workspace. Stats count
  newly received unique objects and canonical payload bytes, not overhead.
  Unchanged repeat fetch returns 0,0. Push requires exact expected remote head
  and descendant or identical target. No implicit force, merge or loss of
  acknowledged dirty state. Fast-forward rejects a dirty workspace.
* Historical pins may target local or tracking refs. Ref names never become
  arbitrary host paths.

## Authentication

Reuse Differential's S3 credential chain, DuckDB secrets, TLS verification
and IAM boundaries. Credentials must not enter graph metadata, SQL results,
URLs, logs, status or descriptors. Authorization failure must preserve refs.
Verify trusted CA chain, certificate validity and hostname; read-only
credentials must not authorize publication.

The original CA/token-file and dedicated loopback server acceptance tests
are retained in reference/ as a design proposal, not an approved daemon or
an alternate credential mechanism. Review provider-native authorization
and a transport-neutral hostile-peer fixture before enabling the optional
ConfigureAuth operation or adopting a custom network protocol. No server,
new credential storage, HTTP downgrade or daemon is introduced by migration.

## Reachability and compaction

* Objects and GcPlan enumerate logical inventory IDs once, with typed kind,
  canonical payload size, reachability and nonempty reason. Reuse Differential
  retention accounting; shared physical blocks can remain live for other roots.
* Roots include refs, tracking refs, durable explicit pins, active historical
  readers, acknowledged/staged working generations, pending operations and
  in-flight transfers. Pin/unpin survives reopen and does not remove other
  retention reasons. Reject busy when safe revalidation is not possible.
* Dry run must preserve logical inventory, refs, reachability and visible
  data. Compact reclaims exactly unmarked logical objects under a fresh
  consistent plan. Reclaim counts sum canonical payload bytes, not OS file
  allocation; SQLite housekeeping may change bytes without changing state.
* Use existing segment compaction and transactional remap, not replacement of
  an old archive inode. Preserve fsync ordering, reader leases, provider
  ownership and every live native root. Port crash checks to real segment
  copy/sync, metadata remap and retirement/unlink phases. Crash/retry must
  preserve acknowledged data and reachable objects.
* Fault hooks only in DIFFERENTIAL_TEST_HOOKS builds: the experimental
  differential_vcs_test_fault gate proposes named real phases. No fake
  success or production fault registration.

The old byte-level and loopback fixture files are non-discovered references.
They document mandatory safety scenarios; their archive framing and
server command line are not adopted. Active tests cover provider-independent
clone/fetch/push, stale leases, history, differential inventory, pinning and
GC. Remaining fault/hostile-provider scenarios must be adapted and made
active before M5 qualification.
