# Experimental logical version control — migrated development contract

This directory ports the unique specification and acceptance tests from
[Laura's DuckDB fork](https://github.com/laurajoyhutchins/duckdb). Source
revisions: M3 `88133f09588`, M4 sibling `45c6a65032e`, M5
`d5385a71017`, native boundary `a4e562b0100`. Differential baseline
`add8cf3f42e7185965653c9ba354e9db36bc9c29`.

**Runtime services not implemented:** the 37 proposed functions are not registered; the
runtime suite is intentionally RED until implementation. No separate storage
engine, DuckDB source patch, existing Differential SQL alias, or daemon is
introduced. Explicit experimental workspace activation requires control format
2; ordinary repositories remain on format 1. A native portable commit envelope and
bounded history verification implementation are available as foundational
primitives; see [history codec](contract/HISTORY.md). The internal workspace
publication layer now binds sealed native checkpoints to portable commits and
persists staging and branch refs in the existing metadata store. See
[workspace authority](contract/WORKSPACE.md). SQL candidate construction,
logical state manifests, caller-bound session integration and history exchange
are still outstanding.

## Run

Without submodules, from repository root:

    cd test/vcs_contract && python3 -m unittest test_contract_spec.ContractSpec -v

With the normal Differential submodules initialized, from repository root:

    make test_vcs_contract_spec

This validates ledger/declaration consistency and coverage including the
deferred references. Compile C++ interface checks against the checked-out
pinned DuckDB submodule:

    make test_vcs_contract_headers

Full opt-in runtime qualification on the actual extension artifact:

    DUCKDB_LIBRARY=/absolute/path/to/libduckdb.so \
    DIFFERENTIAL_EXTENSION=/absolute/path/to/differential.duckdb_extension \
    make test_vcs_contract

For an explicitly trusted, locally compiled integration-test extension,
set `DIFFERENTIAL_VCS_LOCAL_BUILD=1` (not for downloaded unsigned artifacts).
No wheel fallback or automatic extension download. The harness loads the
specified extension and verifies its status before testing. The project
normal tests and build remain unchanged.

For engine-only SQL oracle controls, explicitly run only:

    cd test/vcs_contract
    DUCKDB_LIBRARY=/absolute/path/to/libduckdb.so DIFFERENTIAL_VCS_ENGINE_ONLY=1 \
      python3 -m unittest test_local.EngineSmoke test_typed_values.TypedOracleSmoke -v

The engine-only path does not qualify this extension. Runtime registration
tests report individual missing or incompatible SQL signatures; behavioral
tests never skip missing functions or substitute mock repositories.

## Contents

* [Architecture and native crash acceptance crosswalk](contract/ARCHITECTURE.md).
* [Local changes, stable typed identity and staging](contract/LOCAL.md)
  and [M3 SQL ledger](contract/sql_m3.json).
* [Merge, DAG, constraint and conflict semantics](contract/MERGE.md)
  and [M4 SQL ledger](contract/sql_m4.json).
* [Portable history, verification, authorization and retention](contract/REMOTES.md)
  and [M5 SQL ledger](contract/sql_m5.json).
* Active typed-value oracle, local VCS, merge ancestry, conflict, remote
  and logical GC tests. Headers live under `src/include/differential_vcs/`.
* [Deferred fixture inventory](reference/README.md): old physical archive and
  proposed server probes are retained separately, with migration criteria.

Implementation order: M3 on Differential's existing catalog and metadata;
M4 and M5 extend the same service. Do not create a second storage subsystem.
