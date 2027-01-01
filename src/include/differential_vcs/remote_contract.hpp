#pragma once

#include "repository_contract.hpp"

namespace differential::vcs {

// Transport-independent immutable object envelope. Canonical typed payload is
// the bytes hashed by the proposed portable object codec; do not hash transport framing or JSON.
// Logical exchange kinds; encoding is not the Differential segment/DIX2 format.
enum class ObjectKind { CHUNK, MANIFEST, CHECKPOINT, COMMIT };
struct ObjectEnvelope {
	Hash object_id;
	ObjectKind object_type;
	std::string canonical_payload;
};
struct RefInfo {
	std::string name;
	Hash commit_id;
};
struct TransferLimits {
	uint64_t max_object_bytes;
	uint64_t max_total_bytes;
	uint64_t max_objects;
	uint64_t max_graph_depth;
};
struct NegotiatedTransfer {
	uint64_t protocol_version;
	TransferLimits limits;
	std::vector<RefInfo> pinned_refs;
};

// An instance pins its negotiated graph until Complete or destruction. A
// truncated stream throws; it must never be presented as successful EOF.
class ObjectReadStream {
public:
	virtual ~ObjectReadStream() = default;
	virtual const NegotiatedTransfer &Offer() const = 0;
	virtual std::optional<ObjectEnvelope> Next() = 0;
	virtual void Complete() = 0;
};

// Receiver stages verified objects; disconnect/destruction drops unpublished
// refs. Commit validates closure, authorization and every ref lease before
// using the same atomic publication contract as M3.
class ObjectWriteStream {
public:
	virtual ~ObjectWriteStream() = default;
	virtual const NegotiatedTransfer &Offer() const = 0;
	virtual void Accept(const ObjectEnvelope &object) = 0;
	virtual void Commit(const std::vector<RefEdit> &edits) = 0;
};

struct FetchStats {
	uint64_t objects_received;
	uint64_t bytes_received;
};
struct ObjectInfo {
	Hash object_id;
	ObjectKind object_type;
	uint64_t size_bytes;
};
struct GcPlanEntry {
	Hash object_id;
	bool reachable;
	std::string reason;
};
enum class GcMode { DRY_RUN, COMPACT };
struct GcResult {
	uint64_t objects_reclaimed;
	uint64_t bytes_reclaimed;
};

// A sibling extension of M3, not a merge engine or alternative repository.
// Provider-backed local and S3 transfers must share verification; other transports require a product decision.
class RemoteService {
public:
	virtual ~RemoteService() = default;

	virtual Hash Clone(const std::string &source, const std::string &destination) = 0;
	virtual void AddRemote(const std::string &name, const std::string &endpoint) = 0;
	virtual void ConfigureAuth(const std::string &name, const std::string &ca_file,
	                           const std::string &token_file) = 0;
	virtual FetchStats Fetch(const std::string &remote) = 0;
	virtual Hash Push(const std::string &remote, const std::string &branch, const Hash &expected_head) = 0;
	virtual Hash FastForward(const std::string &revision) = 0;
	virtual FetchStats LastFetchStats() const = 0;
	virtual std::vector<RefInfo> Refs() const = 0;

	virtual std::vector<ObjectInfo> Objects() const = 0;
	virtual std::vector<GcPlanEntry> GcPlan() const = 0;
	virtual GcResult Collect(GcMode mode) = 0;
	virtual void Pin(const Hash &commit) = 0;
	virtual void Unpin(const Hash &commit) = 0;
};

RemoteService &GetRemoteService(duckdb::ClientContext &context);
void RegisterRemoteVcsFunctions(duckdb::DatabaseInstance &database);

// This build flag is an implementation contract; it deliberately does not
// turn faults on in any current build. Enable only in a future test target.
#if defined(DIFFERENTIAL_TEST_HOOKS)
void ConfigureVcsTestFault(duckdb::ClientContext &context, const std::string &component,
                           const std::string &phase, const std::string &action);
void RegisterRemoteTestFunctions(duckdb::DatabaseInstance &database);
#endif

} // namespace differential::vcs
