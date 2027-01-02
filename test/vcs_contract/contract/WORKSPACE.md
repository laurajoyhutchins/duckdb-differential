# Local VCS workspace authority (experimental, internal)

The `Control` methods in `src/metadata/vcs_workspace.cpp` implement the
metadata portion of M3 using the existing byte store, native snapshots and
SQLite FULL transactions. They deliberately do not register SQL functions.

| Internal operation | Behavior |
| --- | --- |
| InitializeVcsWorkspace | Fresh local, single-writer branch with a sealed native checkpoint; atomic genesis snapshot, portable envelope, workspace and format gate |
| ReadVcsWorkspace / ReadVcsCommit | Consistent local head and stage; decode and hash-check the immutable envelope against its key |
| CreateVcsBranch | Fork the committed native snapshot map and portable head, with an empty stage, even if source has staged or dirty state |
| StageVcsCheckpoint | Expected head/revision, writer epoch, working checkpoint and sidecar guards; retain the sealed candidate root in the existing GC authority |
| PublishVcsStage | Publish staged candidate, native ancestry and portable identity in one FULL transaction; clear stage without installing candidate over working image; reuse an existing identical portable commit |

A caller must hold the real native branch writer lease and finish all SQL
transactions before checkpointing. The candidate must be independently
validated as a real DuckDB checkpoint and remain pinned until staging
commits. `working_root` is the sealed current working generation, not the
candidate root. The logical state ID must be the digest of the canonical
logical manifest, not a native snapshot root. That manifest builder and
validator are not implemented yet; this internal boundary takes its verified
digest as input. Native test fixtures intentionally use synthetic byte maps
and synthetic state IDs to isolate the metadata and durability invariants.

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
There is no downgrade. All mapped history snapshots remain conservatively
retained; stage replacement uses the existing GC queue, not a second
collector.

## Qualification

`vcs_workspace_test` is in the native integration CTest suite. It checks:

- create, stage, branch from committed head, reopen, publish and deduplicate;
- stale writer working generation and workspace token, nonempty WAL rejection;
- immutable historical native snapshot vs subsequent working edits;
- actual stage GC retention and reclamation of an abandoned candidate;
- format activation, legacy operation rejection and protected history;
- real process death before and after publication's SQLite FULL commit.

The acceptance suite in this directory remains required for the SQL-facing M3
through M5 guarantees, including typed diffs, stable logical object identities,
native SQL transaction fences, merge conflict durability, verified distributed
exchange and reachability GC. The test above is not a substitute for those.
