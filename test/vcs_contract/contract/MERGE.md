> Migrated experimental requirements, not a released API. The migration architecture takes precedence over references to the retired archive implementation.

# M4 relational merge contract

Base: M3 (local repository), independent of M5. The internal
[merge_contract.hpp](../../../src/include/differential_vcs/merge_contract.hpp) extends the same repository session;
[sql_m4.json](sql_m4.json) owns seven SQL signatures. The M3 signature ledger
and shared publication, typed-row and identity semantics remain normative.

## Graph and state transitions

* All revisions resolve to immutable commit hashes. Traverse all parent edges,
  not just the first parent or timestamp. MergeBases returns every maximal
  common ancestor, with symmetric membership; no common ancestor yields an
  empty result and merge rejects unrelated histories. Multiple incomparable
  bases may be explicitly rejected without mutation or recursively reconciled
  deterministically. Never arbitrarily choose one.
* A clean current workspace is required to start a merge. Ancestor input is a
  no-op; a descendant may fast-forward by expected-head CAS. Merge returns
  state `no-op`, `fast-forward`, `prepared`, or `conflicted` and the current
  HEAD commit ID. On divergence, preserve both input heads; compute a candidate
  using the stable schema identities and native typed value semantics of M3.
* Persist PendingMerge (ours, theirs, maximal bases, expected workspace
  generation), tentative edits and conflict records atomically. Reopen resumes
  the same operation. The merge does not publish any ref until explicit
  differential_vcs_commit; commit calls the shared RepositoryPublication boundary with
  ordered parents [ours, theirs]. Unresolved conflicts prevent commit. M3
  checkout/reset/other publication must reject an active merge rather than
  silently discard it. Recheck expected ref/generation at publication.
* Merge result must satisfy actual DuckDB constraints. Incompatible schema,
  concurrent conflicting edits or ambiguous keyless multiplicity are explicit
  conflicts or transactional rejection, not silent mutation. An interrupted
  merge/resolution may not publish incomplete history.
* Resolve accepts ours/theirs and a JSON key literal; parse against the actual
  table's typed key schema, never compare serialized JSON strings. Keyless or
  schema-level records may have no key; reject unsupported resolution explicitly.
  Return success only after the new conflict/working state is durable. Abort
  restores the pre-merge clean workspace with no branch-head move.
* Cherry-pick/revert use one-parent publication with the current HEAD as first
  and only parent on success. Reject unsupported multi-parent source selection
  or unresolved conflicts rather than guessing the mainline.

## SQL conflict projection

differential_vcs_conflicts returns table_name, table_id, kind, nullable JSON key and nullable
base_row/our_row/their_row, plus nullable SQL-NULL name arrays for each row.
Kinds map to stable lowercase strings: update/update, delete/update,
update/delete, insert/insert, schema, constraint, keyless-ambiguity. A missing
side is SQL NULL; a present row containing SQL NULL follows the M3 row envelope.
Conflict identity uses logical table IDs and typed keys; SQL JSON is not the
internal conflict key. Empty conflict set returns zero rows.

The header is declaration-only; M4 should not register or return a fake merge
result until the actual unified repository and native validation exist.
