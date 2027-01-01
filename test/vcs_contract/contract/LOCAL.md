> Migrated experimental requirements, not a released API. The migration architecture takes precedence over references to the retired archive implementation.

# M3 repository and SQL contract

Depends on Differential native storage and metadata, not on merge or replication. The internal service
surface is declared in [repository_contract.hpp](../../../src/include/differential_vcs/repository_contract.hpp).
[sql_m3.json](sql_m3.json) is the versioned machine-readable signature ledger;
names, arguments, output columns, nullability and effect categories in that
file are normative for the current RED tests. Return columns not previously
asserted are explicit proposed defaults, not a released API.

## SQL binding and lifetime

* Register only in the experimental implementation after the actual service is
  available. A table-function adapter obtains VersionedRepository from the
  caller's ClientContext. One active writable repo per caller session,
  attached under `repo` (schema `main`); init creates an empty durable genesis
  commit and branch `main`. Open resolves a durable workspace rather than
  replacing dirty acknowledged data with HEAD.
* All arguments are non-NULL unless explicitly listed nullable. IDs returned
  to SQL are 64 lowercase hex SHA-256 strings. Branch/ref arguments or revisions
  resolve once per operation; never turn a ref name into an OS path. Reject
  empty, absolute, dot/dot-dot segments, traversal, malformed names, and aliases
  colliding with current catalog names. Distinguish local branches, immutable
  IDs and (M5) qualified tracking refs.
* Commands are invoked with CALL; execute side effects exactly once, after
  successful binding/validation, never in bind, schema inference, EXPLAIN or
  optimizer passes. Return one result row only on success. Queries are
  side-effect-free table functions; callers can project/filter/order them.
  Error messages identify the actual error category, rather than unknown
  function or a generic success/error row. The service does not expose a new C ABI.
* Native history uses an immutable commit ID and holds a reader pin until
  DETACH or session close. It never re-resolves a branch name. SQL mutations
  against that alias fail as read-only.
* Each command operates at a consistent ref/workspace generation. Dirty
  checkout/reset reject; clean reset changes only the current branch with
  expected-head CAS. Branch deletion rejects the current branch. No implicit
  force or silent workspace discard.

## Working and staged state

The contract deliberately separates four identities: HEAD commit (immutable),
working generation (acknowledged SQL state), staged snapshot (selected table
or catalog changes), and candidate checkpoint (validated result to publish).
`differential_vcs_add(table)` captures that table's staged state; `differential_vcs_add('.')` captures all
changes. Staging is durable and does not move HEAD. Subsequent edits do not
retroactively alter an already staged snapshot. Committing staged changes must
retain unstaged work and must not publish it.

Differential’s whole-database snapshot publisher is not a selective staging implementation:
build a separate native candidate from HEAD plus staged changes, validate it
using DuckDB, seal its real checkpoint, then publish and reconcile the working
generation durably. Never publish a dirty whole working image as a staged-only
commit. Ordinary commits have one parent (HEAD); genesis has no parents; M4
provides ordered additional parents for a pending merge. An unresolved pending
operation prevents publication. A stale expected head or workspace generation
rejects the operation; recovery restores a consistent previous or new state
without losing acknowledged SQL data. RepositoryPublication is a shared
internal boundary for these operations; Differential’s metadata, durable roots and publication intents
remain the underlying authority, not a second source of truth.

Stable logical table/column identities and generation/staging metadata must
be durable and versioned with the authenticated reachable history, not an
unverified sidecar. A rename retains identity; a drop/recreate does not.
The exact durable metadata encoding must be specified and qualified before
enabling writes. Do not overload native physical block IDs as logical IDs.

## Logical values and diffs

TypedRow uses native DuckDB Value and stable column identities. Compare values
using DuckDB typed semantics, including NULL, collation, NaN, signed zero,
decimal precision, exact temporal precision, nested values and multiset
multiplicity. Preserve the native logical type; reject unsupported extension
types before publishing an incorrect diff. PKs use typed key components,
never concatenated strings. PK edits are delete+insert. Keyless diffs are
multiset differences, one output row per occurrence. Unchanged Merkle roots
are an optimization, never a substitute for logical equivalence.

The SQL row envelope is nullable JSON old_row/new_row: absent sides are SQL
NULL, and present objects use column names. Projection must losslessly round
trip tested types (exact digits for large integers/decimals, non-finite values,
binary and nested data). SQL NULL versus JSON null is additionally exposed in
old_sql_nulls/new_sql_nulls (nullable VARCHAR[] of SQL-NULL field names, NULL
when a row side is absent); this avoids making ambiguous JSON text canonical.
Use native typed comparison internally, not JSON equality. Schema diff exposes
stable object_id and nullable old/new names. Sorting is explicit SQL ORDER BY;
parent_index starts at zero and preserves original parent order.
