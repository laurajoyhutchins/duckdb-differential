#pragma once

#include <cstdint>
#include "duckdb/common/types/value.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace duckdb {
class DatabaseInstance;
class ClientContext;
} // namespace duckdb

namespace differential::vcs {

// Proposed portable VCS object identity; NOT a Differential snapshot number,
// root checksum, or physical block identifier. Canonical encoding must be
// specified before implementation. Native checkpoints remain in Differential.
using Hash = std::string;
struct NativeCheckpoint {
    std::string root_id;
    uint64_t size_bytes;
};
struct NativeSnapshot {
    std::string database_uuid;
    int64_t snapshot_id;
};

using LogicalId = std::string;

struct RepositoryStatus {
	std::string branch;
	bool dirty;
};
struct BranchInfo {
	std::string name;
};
struct LogEntry {
	Hash commit_id;
	std::string message;
};
struct ParentEntry {
	uint64_t parent_index;
	Hash parent_id;
};

enum class ChangeKind { INSERT, DELETE, UPDATE };
enum class SchemaChangeKind { CREATE, DROP, RENAME, ALTER };

// Identity, name and native typed value are independent. SQL JSON projection
// is presentation only; never use JSON strings as canonical equality or keys.
struct TypedField {
	LogicalId column_id;
	std::string name;
	duckdb::Value value;
};
using TypedRow = std::vector<TypedField>;

struct RowChange {
	ChangeKind change_type;
	std::optional<TypedRow> old_row;
	std::optional<TypedRow> new_row;
};
struct SchemaChange {
	SchemaChangeKind change_type;
	std::string object_type;
	LogicalId object_id;
	std::optional<std::string> old_name;
	std::optional<std::string> new_name;
};

// Minimal shared storage orchestration contract. Compare-and-swap operations
// use Differential metadata and durable publication, not a parallel store. Null expectation
// means absence; null next means deletion, never an empty revision ID.
struct RefEdit {
	std::string name;
	std::optional<Hash> expected;
	std::optional<Hash> next;
};
struct WorkspaceVersion {
	Hash base_commit;
	uint64_t generation;
};
struct PreparedPublication {
	std::string branch;
	WorkspaceVersion expected_workspace;
	NativeCheckpoint candidate_checkpoint;
	std::vector<Hash> ordered_parents;
	uint64_t timestamp;
	std::string author;
	std::string message;
};

class RepositoryPublication {
public:
	virtual ~RepositoryPublication() = default;

	// Seal/check candidate and durable versioned catalog identities before this
	// boundary. Atomically publish refs and reconcile the workspace; preserve
	// acknowledged unstaged data and reject stale generation/branch expectations.
	virtual Hash PublishPrepared(const PreparedPublication &request) = 0;

	// Apply the entire verified batch or no ref edits. May implement recoverable
	// intent and replay; must not expose a partially published tracking set.
	virtual void CompareExchangeRefs(const std::vector<RefEdit> &edits) = 0;
};

// One service per ClientContext, using the existing Differential catalog and
// staged/working state. It must never create a new independent SQL connection
// to execute user mutations. The same session is used by sibling services.
class VersionedRepository {
public:
	virtual ~VersionedRepository() = default;

	virtual Hash Init(const std::string &path) = 0;
	virtual Hash Open(const std::string &path) = 0;
	virtual Hash Attach(const std::string &revision, const std::string &alias) = 0;

	virtual void Add(const std::string &table_or_all) = 0;
	virtual Hash CommitStaged(const std::string &message) = 0;
	virtual void CreateBranch(const std::string &name) = 0;
	virtual void DeleteBranch(const std::string &name) = 0;
	virtual Hash Checkout(const std::string &branch) = 0;
	virtual Hash Reset(const std::string &revision) = 0;

	virtual Hash Head() const = 0;
	virtual RepositoryStatus Status() const = 0;
	virtual std::vector<BranchInfo> Branches() const = 0;
	virtual std::vector<LogEntry> Log() const = 0;
	virtual std::vector<ParentEntry> Parents(const std::string &commit) const = 0;
	virtual std::vector<RowChange> Diff(const std::string &from, const std::string &to,
	                                    const std::string &table) const = 0;
	virtual std::vector<SchemaChange> SchemaDiff(const std::string &from, const std::string &to) const = 0;
};

// The SQL adapters acquire this same caller-bound service. These declarations
// have no implementation yet; never register placeholder SQL functions.
VersionedRepository &GetVersionedRepository(duckdb::ClientContext &context);
void RegisterLocalVcsFunctions(duckdb::DatabaseInstance &database);

} // namespace differential::vcs
