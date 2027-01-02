# Portable commit envelope v1 (experimental)

The isolated native codec in `src/metadata/vcs_history.cpp` defines a
commit identity independently of a local database UUID, integer snapshot
number, branch name, native physical image, or provider. It is an
implementation primitive, not an enabled storage or transfer format.

## Canonical bytes

All integers below are unsigned 64-bit values encoded big-endian.
Hash fields are exactly 64 lowercase ASCII hex digits.

1. Domain separator: ASCII `differential-vcs-commit-v1` followed by NUL.
2. Logical state manifest digest (SHA-256).
3. Parent count, followed by that many ordered commit digests.
4. UTC timestamp in microseconds since the Unix epoch (matching native Differential metadata).
5. Author byte length followed by exactly that many bytes.
6. Message byte length followed by exactly that many bytes.

The SHA-256 digest of all these bytes is the commit ID. There are no
padding bytes, optional fields, implicit normalization or trailing data.
The author and message are opaque bytes. At most 64 distinct parents
and 1 MiB of combined metadata are accepted. The state digest must
eventually be produced by an authenticated canonical logical manifest
containing stable catalog identities and typed contents; a physical
checkpoint checksum must not be substituted.

The codec rejects malformed fields, truncated or trailing payloads and
duplicate parents. The history verifier hashes each envelope before
decoding, checks closure and bounds total bytes, unique commits, and the
longest path in the graph. Its input callback must read from a pinned
source and bound each allocation before retrieving bytes. The verifier
does not perform state-manifest closure checks or authorization, and
must not be used alone as permission to publish a ref.

The verified graph supports best common ancestor selection, including
all incomparable criss-cross merge bases. These are candidates for the
merge service, not an instruction to pick an arbitrary one.

## Qualification

Run `make test_vcs_history` (C++17 and OpenSSL headers/library). It tests
a fixed cross-language digest, ordered parents, metadata framing,
corruption, missing parents, graph closure, resource limits and merge
base selection. The unit test is also included in the integration build.
The M3–M5 SQL acceptance suite remains authoritative for runtime features.
