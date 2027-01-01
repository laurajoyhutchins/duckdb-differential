#pragma once

#include "repository_contract.hpp"

namespace differential::vcs {

enum class MergeState { NO_OP, FAST_FORWARD, PREPARED, CONFLICTED };
enum class ResolutionSide { OURS, THEIRS };
enum class ConflictKind {
	UPDATE_UPDATE,
	DELETE_UPDATE,
	UPDATE_DELETE,
	INSERT_INSERT,
	SCHEMA,
	CONSTRAINT,
	KEYLESS_AMBIGUITY
};

struct MergeResult {
	MergeState state;
	Hash head;
};

struct MergeConflict {
	std::string table_name;
	LogicalId table_id;
	ConflictKind kind;
	std::optional<TypedRow> key;
	std::optional<TypedRow> base_row;
	std::optional<TypedRow> our_row;
	std::optional<TypedRow> their_row;
};

struct PendingMerge {
	WorkspaceVersion expected_workspace;
	Hash ours;
	Hash theirs;
	std::vector<Hash> merge_bases;
};

// Uses the same VersionedRepository and durable work/stage/ref publication
// boundary as M3. No dependency on remote transports or independent workspace.
class MergeService {
public:
	virtual ~MergeService() = default;

	virtual MergeResult Merge(const std::string &branch) = 0;
	virtual std::vector<Hash> MergeBases(const std::string &left, const std::string &right) const = 0;
	virtual std::vector<MergeConflict> Conflicts() const = 0;
	virtual void Resolve(const std::string &table, const std::string &key_json, ResolutionSide side) = 0;
	virtual void Abort() = 0;
	virtual Hash CherryPick(const std::string &commit) = 0;
	virtual Hash Revert(const std::string &commit) = 0;
};

// Both services are resolved from the same caller-bound session; dependency
// injection must never create a second independent repository writer.
MergeService &GetMergeService(duckdb::ClientContext &context);
void RegisterMergeVcsFunctions(duckdb::DatabaseInstance &database);

} // namespace differential::vcs
