# Deferred transport/physical fixture references

These fixtures came from the prior DuckDB prototype. They are intentionally
outside normal unittest discovery (this directory is not a Python package).
Do not run them against production data. They preserve requirements, not the
retired implementation.

| Prior probe | Required Differential equivalent |
| --- | --- |
| Native writable checkpoint phase matrix | Existing native filesystem/control hooks, with acknowledged commits and VCS publication crash witnesses |
| Old archive checksum, magic, truncation, oversized and overflow lengths | Disposable local/provider export, descriptor or portable stream corruption; reject before ref publication |
| Unknown type, missing parent/root, duplicate parent, excessive graph depth, wrong child type | Proposed portable graph codec + verified receiver tests |
| Invalid ref target, traversal ref | Provider/portable ref validation with sentinel and atomic ref rollback |
| Corrupt peer, successful retry | Mutate disposable provider payload/descriptor; verify tracking refs, current head and retry |
| GC archive byte equality and replacement crashes | Logical dry-run invariance, real segment sync/remap/retire failpoints with reopen, no unsafe file copying |
| Loopback TLS CA/hostname/expiry, scope and credential leakage, interrupted transfer and GC races | Provider-native authenticated transport plus disposable hostile-peer fixtures; any custom server needs a product decision |

The old archive bytes/CLI must not become the new storage format or mandatory
server interface. The original exact tests remain in the old fork, and these
reference files retain their scenario logic as a starting point. Static
ledger validation checks both active and deferred proposed function calls.
