# Local VCS workspace authority (experimental, internal)

The `Control` methods in `src/metadata/vcs_workspace.cpp` implement the
metadata portion of M3 using the existing byte store, native snapshots and
SQLite FULL transactions. They deliberately do not register SQL functions.

| Internal operation | Behavior |
| --- | --- |
| InitializeVcsWorkspace | Fresh local, single-writer branch with a sealed native checkpoint; atomic genesis snapshot, canonical manifest, portable envelope, workspace and format gate |
| ReadVcsWorkspace / ReadVcsCommit | Consistent local head and stage; decode and hash-check the immutable envelope and referenced manifest against their keys |
| CreateVcsBranch | Fork the committed native snapshot map and portable head, with an empty stage, even if source has staged or dirty state |
| StageVcsCheckpoint | Expected head/revision, writer epoch, working checkpoint and sidecar guards; persist the canonical manifest and retain the sealed candidate root in the existing GC authority |
| PublishVcsStage | Publish staged candidate, native ancestry and portable identity in one FULL transaction; clear stage without installing candidate over working image; reuse an existing identical portable commit |

A caller must hold the real native branch writer lease and finish all SQL
transactions before checkpointing. The candidate must be independently
validated as a real DuckDB checkpoint and remain pinned until staging
commits. `working_root` is the sealed current working generation, not the
candidate root. The logical state ID is computed internally from the canonical manifest bytes
and persisted atomically with stage/genesis. The manifest codec verifies IDs,
names, ordered keys, references, bounds, and canonical encoding. A DuckDB
catalog/data manifest builder and checkpoint equivalence validator are not yet
implemented; this boundary takes the caller-validated structured manifest.
Native test fixtures intentionally use synthetic byte maps and synthetic table
content digests to isolate the metadata and durability invariants.

`differential-vcs-manifest-v1` is a domain-separated, length-framed big-endian
encoding; schemas and tables sort by stable ID, columns and key components
retain SQL ordinal order. Names are compared for ASCII case-insensitive
uniqueness. Object IDs are cryptographically generated 256-bit tokens; neither
names nor ordinal positions/OIDs determine identity. The type/definition fields
are opaque to the codec and require canonical descriptors from the future
DuckDB adapter. The table content hash similarly requires a verified typed-value
codec. The manifest is not a proof of native checkpoint equivalence.

`SelectTables` projects explicitly selected table identities from a working
manifest onto a staged manifest, including addition/removal and renames.
It rejects schema registry changes, missing/duplicate choices and resulting
catalog collisions. Building and validating the corresponding native candidate,
including relational dependencies, remains the adapter's responsibility.
`DiffSchema` detects stable-ID additions/removals and changes to names,
parent/type/ordinal/key/definition metadata. It does not infer identity across
drop/recreate or assign identities to DDL. All manifests are retained until
portable reachability collection is implemented.

The stage is durable across reopen and writer-epoch changes. CAS revisions
advance on stage replacement and publication; stale calls fail before any
persistent effect. If a process dies before the metadata commit, the old
head/stage survive; if it dies after the commit, the new head and empty stage
survive. The caller can read the workspace to determine the outcome; a
future SQL request-ID adapter will formalize command retries.

The first genesis activates control format 2. Existing ordinary format-1
repositories retain format 1; the new extension recognizes both. Format 1
clients cannot open newly activated format 2 repositories. Before activation
all legacy clients must close (there is no old-version lifetime lock); SQL
activation is not enabled until a safe operational upgrade boundary exists.
The pre-manifest internal format-2 test layout is not supported; no released
SQL activation used that layout. Do not run older experimental binaries against
this repository after activation. There is no downgrade. All mapped history snapshots remain conservatively
retained; stage replacement uses the existing GC queue, not a second
collector.

## Qualification

`vcs_workspace_test` is in the native integration CTest suite. It checks:

- create, stage, branch from committed head, reopen, publish and deduplicate;
- stale writer working generation and workspace token, nonempty WAL rejection;
- immutable historical native snapshot vs subsequent working edits;
- actual stage GC retention and reclamation of an abandoned candidate;
- format activation, legacy operation rejection and protected history;
- persisted canonical manifests and corruption rejection before publication;
- real process death before and after publication's SQLite FULL commit.

`make test_vcs_manifest` independently checks canonical encoding, ordering,
stable identity changes, selection, limits/validation and rejection of malformed
or truncated bytes.

The acceptance suite in this directory remains required for the SQL-facing M3
through M5 guarantees, including typed diffs, stable logical object identities,
native SQL transaction fences, merge conflict durability, verified distributed
exchange and reachability GC. The test above is not a substitute for those.
