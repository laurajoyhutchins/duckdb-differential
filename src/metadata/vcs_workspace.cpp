#include "control_internal.hpp"
#include <limits>

namespace differential {
namespace {
[[noreturn]] void VcsError(const char *code, const char *message) {
    throw std::runtime_error(std::string("[differential:") + code + "] " + message);
}
} // namespace

void Control::CreateVcsMetadataTx() {
    // All portable commit/checkpoint mappings and staging roots live in the
    // existing SQLite FULL authority. No second reference or payload store.
    Execute(store->db, R"SQL(
CREATE TABLE IF NOT EXISTS vcs_manifests(
 database_id TEXT NOT NULL REFERENCES databases(id), state_id TEXT NOT NULL, manifest BLOB NOT NULL,
 PRIMARY KEY(database_id,state_id)
) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS vcs_commits(
 database_id TEXT NOT NULL, commit_id TEXT NOT NULL, snapshot_id INTEGER NOT NULL,
 envelope BLOB NOT NULL,
 PRIMARY KEY(database_id,commit_id), UNIQUE(database_id,snapshot_id),
 FOREIGN KEY(database_id,snapshot_id) REFERENCES snapshots(database_id,id)
) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS vcs_workspaces(
 branch_id TEXT PRIMARY KEY REFERENCES branches(id),
 database_id TEXT NOT NULL, head_commit TEXT NOT NULL,
 revision INTEGER NOT NULL CHECK(revision>=0),
 stage_root TEXT REFERENCES roots(hash), stage_state_id TEXT,
 CHECK((stage_root IS NULL)=(stage_state_id IS NULL)),
 FOREIGN KEY(database_id,head_commit) REFERENCES vcs_commits(database_id,commit_id)
) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS vcs_workspaces_stage ON vcs_workspaces(stage_root);
CREATE TRIGGER IF NOT EXISTS gc_vcs_stage_release AFTER UPDATE OF stage_root ON vcs_workspaces
 WHEN OLD.stage_root IS NOT NULL AND OLD.stage_root IS NOT NEW.stage_root BEGIN
 INSERT OR IGNORE INTO gc_roots VALUES(OLD.stage_root); END;
CREATE TRIGGER IF NOT EXISTS gc_vcs_workspace_release AFTER DELETE ON vcs_workspaces
 WHEN OLD.stage_root IS NOT NULL BEGIN INSERT OR IGNORE INTO gc_roots VALUES(OLD.stage_root); END;
-- Until portable reachability collection is implemented, mapped snapshots
-- must not be retired or evicted by any legacy mutation or bulk expiry.
CREATE TRIGGER IF NOT EXISTS vcs_snapshot_retained BEFORE UPDATE OF retired,evicted ON snapshots
 WHEN (NEW.retired!=0 OR NEW.evicted!=0)
 AND EXISTS(SELECT 1 FROM vcs_commits WHERE database_id=OLD.database_id AND snapshot_id=OLD.id)
 BEGIN SELECT RAISE(ABORT,'[differential:vcs_retained] Snapshot belongs to portable history'); END;
)SQL");
}

void Control::RejectLegacyVcsBranchTx(const std::string &branch) {
    Query q(store->db, "SELECT 1 FROM vcs_workspaces WHERE branch_id=?");
    q.Text(1, branch);
    if (q.Step()) VcsError("vcs_workspace", "Use version control publication for the checked-out workspace");
}

Branch Control::CheckVcsWriterTx(const BranchLock &lease, const std::string &working_root) {
    if (lease.fd < 0) VcsError("writer_busy", "VCS publication requires a writer lease");
    auto branch = GetBranch(lease.branch.database, lease.branch.id, true);
    if (branch.epoch != lease.branch.epoch) VcsError("stale_epoch", "Stale VCS writer epoch");
    if (Profile(branch.database) != "local" || Writers(branch.database) != "single")
        VcsError("vcs_unsupported", "Portable VCS workspaces currently require local single-writer storage");
    Query q(store->db, "SELECT g.root FROM files f JOIN generations g ON g.file=f.id WHERE f.name=?");
    q.Text(1, branch.FileName());
    if (working_root.empty() || !q.Step() || q.Text(0) != working_root)
        VcsError("stale_generation", "Working checkpoint has changed");
    Query wal(store->db, "SELECT 1 FROM files WHERE name IN (?,?,?) AND size>0 LIMIT 1");
    wal.Text(1, branch.FileName() + ".wal").Text(2, branch.FileName() + ".wal.checkpoint")
        .Text(3, branch.FileName() + ".wal.recovery");
    if (wal.Step()) VcsError("vcs_dirty_checkpoint", "Working branch has an uncheckpointed native WAL");
    // This is a checkpoint fence, not a SQL transaction fence: caller must
    // finish all SQL transactions and serialize mutations before invoking it.
    store->RootSizeTx(working_root);
    return branch;
}

vcs::VcsWorkspaceState Control::ReadVcsWorkspaceTx(const Branch &branch) {
    Query q(store->db, "SELECT w.database_id,w.head_commit,w.revision,w.stage_root,w.stage_state_id,c.snapshot_id,"
                       "s.root,s.retired,s.evicted,c.envelope FROM vcs_workspaces w JOIN vcs_commits c ON c.database_id=w.database_id "
                       "AND c.commit_id=w.head_commit JOIN snapshots s ON s.database_id=c.database_id "
                       "AND s.id=c.snapshot_id WHERE w.branch_id=?");
    q.Text(1, branch.id);
    if (!q.Step()) VcsError("not_found", "Not a portable VCS workspace");
    vcs::VcsWorkspaceState result{q.Text(0), branch.id, q.Text(1), q.Int(5), q.Int(2), q.Text(3), q.Text(4)};
    if (result.database != branch.database || result.snapshot != branch.head ||
        q.Text(6) != branch.root || q.Int(7) || q.Int(8))
        VcsError("stale_head", "Native and logical workspace heads disagree");
    auto commit = vcs::DecodeCommit(q.Text(9));
    if (vcs::CommitId(commit) != result.head) VcsError("corrupt_data", "Workspace head envelope hash mismatch");
    ReadVcsManifestTx(result.database, commit.state_id);
    if (!result.stage_state_id.empty()) ReadVcsManifestTx(result.database, result.stage_state_id);
    return result;
}

vcs::VcsWorkspaceState Control::ReadVcsWorkspace(const std::string &database, const std::string &branch_id) {
    std::lock_guard<std::recursive_mutex> guard(store->mutex);
    ReadTransaction tx(store->db);
    return ReadVcsWorkspaceTx(GetBranch(database, branch_id, true));
}

vcs::VcsCommitRecord Control::ReadVcsCommit(const std::string &database, const std::string &commit_id) {
    std::lock_guard<std::recursive_mutex> guard(store->mutex);
    ReadTransaction tx(store->db);
    Query q(store->db, "SELECT snapshot_id,envelope FROM vcs_commits WHERE database_id=? AND commit_id=?");
    q.Text(1, DatabaseID(database)).Text(2, commit_id);
    if (!q.Step()) VcsError("not_found", "Portable commit not found");
    auto commit = vcs::DecodeCommit(q.Text(1));
    if (vcs::CommitId(commit) != commit_id)
        VcsError("corrupt_data", "Portable commit envelope hash mismatch");
    ReadVcsManifestTx(DatabaseID(database), commit.state_id);
    return {commit_id, q.Int(0), std::move(commit)};
}

void Control::CheckVcsWorkspaceTx(const vcs::VcsWorkspaceState &current, const vcs::VcsWorkspaceState &expected) {
    if (current.database != expected.database || current.branch != expected.branch ||
        current.head != expected.head || current.snapshot != expected.snapshot || current.revision != expected.revision)
        VcsError("stale_workspace", "VCS workspace revision or head has changed");
    if (current.revision == std::numeric_limits<int64_t>::max())
        VcsError("vcs_limit", "VCS workspace revision exhausted");
}

std::string Control::RecordVcsManifestTx(const std::string &database, const vcs::StateManifest &manifest) {
    auto id = vcs::ManifestId(manifest), bytes = vcs::EncodeManifest(manifest);
    Query(store->db, "INSERT OR IGNORE INTO vcs_manifests VALUES(?,?,?)")
        .Text(1,database).Text(2,id).Blob(3,bytes.data(),int(bytes.size())).Run();
    Query q(store->db, "SELECT manifest FROM vcs_manifests WHERE database_id=? AND state_id=?");
    q.Text(1,database).Text(2,id);
    if (!q.Step() || q.Text(0)!=bytes) VcsError("corrupt_data", "Manifest identity collision");
    return id;
}

vcs::StateManifest Control::ReadVcsManifestTx(const std::string &database, const std::string &state_id) {
    Query q(store->db, "SELECT manifest FROM vcs_manifests WHERE database_id=? AND state_id=?");
    q.Text(1,database).Text(2,state_id);
    if (!q.Step()) VcsError("corrupt_data", "Missing logical state manifest");
    auto manifest = vcs::DecodeManifest(q.Text(0));
    if (vcs::ManifestId(manifest)!=state_id) VcsError("corrupt_data", "Logical state manifest hash mismatch");
    return manifest;
}

vcs::StateManifest Control::ReadVcsManifest(const std::string &database, const std::string &state_id) {
    std::lock_guard<std::recursive_mutex> guard(store->mutex);
    ReadTransaction tx(store->db);
    return ReadVcsManifestTx(DatabaseID(database),state_id);
}

void Control::RecordVcsCommitTx(const Snapshot &snapshot, const vcs::PortableCommit &commit) {
    ReadVcsManifestTx(snapshot.database, commit.state_id);
    auto id = vcs::CommitId(commit), bytes = vcs::EncodeCommit(commit);
    for (const auto &parent : commit.parents) {
        Query q(store->db, "SELECT 1 FROM vcs_commits WHERE database_id=? AND commit_id=?");
        q.Text(1, snapshot.database).Text(2, parent);
        if (!q.Step()) VcsError("not_found", "Portable commit parent missing");
    }
    Query(store->db, "INSERT INTO vcs_commits VALUES(?,?,?,?)")
        .Text(1, snapshot.database).Text(2, id).Int(3, snapshot.id).Blob(4, bytes.data(), int(bytes.size())).Run();
}

vcs::VcsWorkspaceState Control::InitializeVcsWorkspace(const BranchLock &lease, const Root &checkpoint,
                                                      const vcs::StateManifest &manifest, uint64_t timestamp) {
    std::lock_guard<std::recursive_mutex> guard(store->mutex);
    Transaction tx(store->db);
    auto branch = CheckVcsWriterTx(lease, checkpoint.id);
    RejectLegacyVcsBranchTx(branch.id);
    if (branch.head != 0 || store->RootSizeTx(checkpoint.id) != checkpoint.size)
        VcsError("vcs_invalid", "Genesis requires a fresh branch and a valid checkpoint");
    vcs::PortableCommit commit{RecordVcsManifestTx(branch.database, manifest), {}, timestamp, "", "genesis"};
    auto id = vcs::CommitId(commit);
    auto snapshot = Publish(branch, checkpoint, {"", "", "genesis", ""}, Timestamp(), std::nullopt, true);
    RecordVcsCommitTx(snapshot, commit);
    Query(store->db, "INSERT INTO vcs_workspaces VALUES(?,?,?,0,NULL,NULL)")
        .Text(1, branch.id).Text(2, branch.database).Text(3, id).Run();
    // Version gate and first workspace publication are atomic. Format-1
    // readers cannot collect format-2 roots. Existing repositories must be
    // opened exclusively during activation (caller-side activation gate).
    Query(store->db, "UPDATE control_format SET version=?").Int(1, VCS_CONTROL_FORMAT).Run();
    control::Crash("vcs_genesis_recorded");
    tx.Commit();
    return {branch.database, branch.id, id, snapshot.id, 0, "", ""};
}

vcs::VcsWorkspaceState Control::CreateVcsBranch(const BranchLock &lease,
    const vcs::VcsWorkspaceState &expected, const std::string &working_root, const std::string &name) {
    control::ValidateName(name);
    std::lock_guard<std::recursive_mutex> guard(store->mutex);
    Transaction tx(store->db);
    auto source = CheckVcsWriterTx(lease, working_root);
    auto current = ReadVcsWorkspaceTx(source);
    CheckVcsWorkspaceTx(current, expected);
    auto snapshot = GetSnapshot(source.database, current.snapshot);
    auto branch = NewBranch(source.database, name, snapshot.root, snapshot.id, source.database, snapshot.id);
    Event(branch, snapshot.id, branch.created_at);
    Query(store->db, "INSERT INTO vcs_workspaces VALUES(?,?,?,0,NULL,NULL)")
        .Text(1, branch.id).Text(2, branch.database).Text(3, current.head).Run();
    control::Crash("vcs_branch_recorded");
    tx.Commit();
    return {branch.database, branch.id, current.head, snapshot.id, 0, "", ""};
}

vcs::VcsWorkspaceState Control::StageVcsCheckpoint(const BranchLock &lease,
    const vcs::VcsWorkspaceState &expected, const std::string &working_root, const Root &candidate,
    const vcs::StateManifest &manifest) {
    std::lock_guard<std::recursive_mutex> guard(store->mutex);
    Transaction tx(store->db);
    auto branch = CheckVcsWriterTx(lease, working_root);
    auto current = ReadVcsWorkspaceTx(branch);
    CheckVcsWorkspaceTx(current, expected);
    if (candidate.id.empty() || store->RootSizeTx(candidate.id) != candidate.size)
        VcsError("vcs_invalid", "Staged candidate checkpoint missing or invalid");
    auto state_id = RecordVcsManifestTx(branch.database, manifest);
    Query(store->db, "UPDATE vcs_workspaces SET stage_root=?,stage_state_id=?,revision=revision+1 WHERE branch_id=?")
        .Text(1, candidate.id).Text(2, state_id).Text(3, branch.id).Run();
    control::Crash("vcs_stage_recorded");
    tx.Commit();
    current.stage_root = candidate.id; current.stage_state_id = state_id; ++current.revision;
    return current;
}

vcs::VcsWorkspaceState Control::PublishVcsStage(const BranchLock &lease,
    const vcs::VcsWorkspaceState &expected, const std::string &working_root, uint64_t timestamp,
    const std::string &author, const std::string &message) {
    std::lock_guard<std::recursive_mutex> guard(store->mutex);
    Transaction tx(store->db);
    auto branch = CheckVcsWriterTx(lease, working_root);
    auto current = ReadVcsWorkspaceTx(branch);
    CheckVcsWorkspaceTx(current, expected);
    if (current.stage_root.empty()) VcsError("vcs_unstaged", "No staged candidate checkpoint");
    if (author.size() > 1024 || message.size() > 65536)
        VcsError("vcs_limit", "Author/message exceed native snapshot metadata bounds");
    vcs::PortableCommit commit{current.stage_state_id, {current.head}, timestamp, author, message};
    auto id = vcs::CommitId(commit);
    Root root{current.stage_root, store->RootSizeTx(current.stage_root)};
    // Publish creates the native immutable snapshot and history edge. It does
    // not install the selected root into the working file, truncate its WAL,
    // or overwrite the current native generation.
    Snapshot snapshot;
    Query existing(store->db, "SELECT snapshot_id,envelope FROM vcs_commits WHERE database_id=? AND commit_id=?");
    existing.Text(1, branch.database).Text(2, id);
    if (existing.Step()) {
        // Equal logical commit identity can occur on independent branches.
        // Reuse the canonical local snapshot binding and preserve the working
        // file just as for a newly published commit. The caller has validated
        // logical equivalence of the candidate state, not physical bytes.
        if (existing.Text(1) != vcs::EncodeCommit(commit))
            VcsError("corrupt_data", "Portable commit identity collision");
        snapshot = GetSnapshot(branch.database, existing.Int(0));
        if (snapshot.evicted) VcsError("corrupt_data", "Portable commit has been evicted");
        Query(store->db, "UPDATE branches SET head=?,root=? WHERE id=?")
            .Int(1, snapshot.id).Text(2, snapshot.root).Text(3, branch.id).Run();
        Event(branch, snapshot.id, Timestamp());
    } else {
        snapshot = Publish(branch, root, {"", author, message, ""}, Timestamp(), std::nullopt, true);
        RecordVcsCommitTx(snapshot, commit);
    }
    Query(store->db, "UPDATE vcs_workspaces SET head_commit=?,stage_root=NULL,stage_state_id=NULL,"
                     "revision=revision+1 WHERE branch_id=?")
        .Text(1, id).Text(2, branch.id).Run();
    control::Crash("vcs_publication_recorded");
    tx.Commit();
    return {branch.database, branch.id, id, snapshot.id, current.revision + 1, "", ""};
}

} // namespace differential
