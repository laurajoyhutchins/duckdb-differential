# Experimental Differential VCS contract, version 1

Status: **declarations and RED acceptance tests only**. No new SQL functions
are registered and no persistent format is changed. This specification is
independent of the existing, supported Differential SQL API.

## One storage authority

Use the existing extension and pinned DuckDB submodule, not a DuckDB fork.
The dependency graph is Differential native storage/control -> local logical
VCS (M3) -> merge (M4) and repository exchange/retention (M5). M4 and M5 are
siblings. The proposed `differential_vcs_*` names distinguish new semantics
from existing `differential_*` calls; they are not compatibility aliases.

| Prior DuckDB work | Differential integration boundary |
| --- | --- |
| Chunk store, manifests, checkpoints, writable overlay | Existing Store, segment journals, paged manifests and durable filesystem; no port of physical implementation |
| Native mount / snapshots | Existing Differential catalog, branch/generation leases, native transaction manager and read-only pins |
| Durable publication and reference CAS | Existing SQLite control store, durable intents, snapshot roots and conditional head writes |
| Typed logical diff and stable identity | New layer using native DuckDB Value; durable stable IDs retained with history |
| Selective staging | New staged candidate rooted in HEAD plus staged changes; preserve unstaged SQL changes |
| Multi-parent ancestry | Reuse existing ancestry logic for snapshot graph where applicable; portable commit DAG must preserve every ordered parent |
| Merge/conflicts | Extend existing logical_merge, preflight and native constraint validation; no duplicate merge engine |
| Verified exchange | Reuse local/S3 provider, descriptor validation, hash checks and conditional publication |
| GC | Extend existing retention roots, leases and compaction; no parallel GC or archive replacement |

Native database UUID + snapshot number identifies a Differential snapshot;
the proposed portable commit hash identifies canonical logical history,
including its ordered parents and metadata. The native root checksum is
neither a commit ID nor a table or column identity. A future implementation
must specify the portable codec, mapping to native snapshots and migration
of metadata before any format change. Do not publish two independent
authorities. `NativeCheckpoint` identifies an existing sealed root and
length, not a second block format.

SQL mutation stays bound to the caller's ClientContext; an internal isolated
candidate may be constructed via existing Differential staging facilities,
but must not silently mutate another connection or bypass validation.
No persistent side effects at bind/planning. Existing AT read-only pin
exception remains unchanged. Ordinary SQL COMMIT/CHECKPOINT must not advance
the experimental VCS head; use explicit publication and disable automatic
local checkpoint snapshots for the VCS workspace. Existing supported snapshot
behavior outside this experimental workspace remains unchanged.

## Native durability acceptance crosswalk

The retired DuckDB fork's M2c test used native checkpoint phase callbacks.
Use existing Differential I/O and metadata hooks for equivalent witnesses;
do not introduce synthetic hooks, new core patches or change fsync ordering.
The original test is preserved locally in
[reference/native_working_copy_test.cpp](../reference/native_working_copy_test.cpp)
(source commit `d5385a71017`), without its retired physical store. Maintain
these requirements when implementing M3:

- Native commit/rollback, process death and subsequent replay preserve every
  acknowledged transaction; SQL commit and checkpoint do not publish a VCS ref.
- Historical attachment stays pinned during branch movement and GC.
- Reject publication with active SQL transaction or stale head/generation.
- Interrupt at real WAL start, data block sync, native header sync, working
  metadata sync, WAL completion, durable commit and ref publication.
- Force concurrent commits while actual secondary WAL exists; test native
  block-size matrix, crash before/after header sync and secondary-WAL rename,
  then reopen and verify acknowledged writes. No fake callback or lock-held
  imitation of a concurrent writer.
- At publication failure, previous or new head and working state are
  consistent; acknowledged unstaged data remains reachable.

Existing baseline tests: `test/integration/sidecars.py`,
`checkpoint_boundaries.py`, `lifecycle_crash.py`, `native_matrix.py`,
`retention.py`, and the upstream storage/control fault tests. These are
not substitutes for the new VCS publication tests. Map the remaining
phase-specific probes to real Differential hooks as the new layer is built.

## Qualification

The migrated SQL API is proposed, not registered. Static header/ledger
checks and native SQL oracle tests can pass without implementing it.
Runtime acceptance remains RED until the extension actually provides
each operation. No test-only SQL registrations in release builds. Do not
loosen behavioral assertions or skip missing features to report green.
