#include "differential_control.hpp"
#include "differential_vcs/workspace.hpp"
#include "differential_sql.hpp"
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <unistd.h>
#include <sys/wait.h>
#include <cstdlib>

using namespace differential;
void Check(bool ok) { if (!ok) throw std::runtime_error("VCS workspace invariant failed"); }
template <class F> void Reject(F f) {
    bool failed = false;
    try { f(); } catch (const std::exception &) { failed = true; }
    Check(failed);
}
static vcs::StateManifest Manifest(char c) {
    return {{{std::string(64,'1'),"main"}},
        {{std::string(64,'2'),std::string(64,'1'),"data",
        {{std::string(64,'3'),"value","VARCHAR"}},{},"",std::string(64,c)}}};
}
static int64_t Format(const char *directory) {
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2((std::string(directory) + "/engine.sqlite").c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        throw std::runtime_error("Cannot inspect control format");
    }
    int64_t version;
    {
        Query q(db, "SELECT version FROM control_format");
        Check(q.Step());
        version = q.Int(0);
    }
    sqlite3_close(db);
    return version;
}
static std::string BytesAt(Store &store, const std::string &root) {
    std::string bytes(store.RootSize(root), '\0');
    store.ReadRoot(root, bytes.data(), bytes.size(), 0);
    return bytes;
}

int main() {
    char path[] = "/tmp/differential-vcs-workspace-XXXXXX";
    if (!mkdtemp(path)) return 2;
    try {
        auto store = std::make_shared<Store>(path);
        auto control = std::make_unique<Control>(store);
        auto db = control->CreateDatabase("vcs", "").database;
        auto lease = control->Acquire(control->GetBranch(db, "main"));
        auto working = store->Open(lease->branch.FileName(), true, false, false);
        store->Write(working.id, "base", 4, 0);
        auto base = store->Seal(working.id);
        Check(Format(path) == CONTROL_FORMAT);
        auto initial = control->InitializeVcsWorkspace(*lease, base, Manifest('a'), 1);
        Check(Format(path) == VCS_CONTROL_FORMAT);
        Check(initial.revision == 0 && initial.snapshot == 1 && initial.stage_root.empty());
        Check(initial.head == vcs::CommitId({vcs::ManifestId(Manifest('a')), {}, 1, "", "genesis"}));

        store->Write(working.id, "work", 4, 0);
        auto work = store->Seal(working.id);
        auto candidate = store->Fork(base.id, "vcs_test_candidate");
        store->Write(candidate.id, "only", 4, 0);
        auto staged = store->Seal(candidate.id);
        auto stage = control->StageVcsCheckpoint(*lease, initial, work.id, staged, Manifest('b'));
        Check(stage.head == initial.head && stage.revision == 1 && stage.stage_root == staged.id);
        store->Remove("vcs_test_candidate");
        Check(!stage.stage_root.empty());
        // Tampering with a manifest must be detected on both workspace reads
        // and publication, before any native or logical head moves.
        {
            sqlite3 *raw = nullptr;
            Check(sqlite3_open((std::string(path)+"/engine.sqlite").c_str(), &raw)==SQLITE_OK);
            auto original = vcs::EncodeManifest(Manifest('b'));
            auto corrupt = vcs::EncodeManifest(Manifest('c'));
            auto write = [&](const std::string &bytes) {
                Query(raw,"UPDATE vcs_manifests SET manifest=? WHERE database_id=? AND state_id=?")
                    .Blob(1,bytes.data(),int(bytes.size())).Text(2,db).Text(3,stage.stage_state_id).Run();
            };
            write(corrupt);
            Reject([&] { control->ReadVcsWorkspace(db,lease->branch.id); });
            Reject([&] { control->PublishVcsStage(*lease,stage,work.id,2,"author","corrupt"); });
            write(original);
            sqlite3_close(raw);
        }
        auto roots = control->RetentionRoots();
        bool retained = false;
        for (const auto &r : roots) if (r.reason == "vcs_stage" && r.root == staged.id) retained = true;
        Check(retained);
        control->Collect(false, 1000, "");
        Check(BytesAt(*store, staged.id) == "only");
        // Fork the published head, not the dirty working or staged candidate.
        auto feature = control->CreateVcsBranch(*lease, stage, work.id, "feature");
        Check(feature.head == initial.head && feature.snapshot == initial.snapshot &&
              feature.stage_root.empty() && feature.revision == 0);
        auto feature_branch = control->GetBranch(db, "feature");
        Check(feature_branch.id == feature.branch && BytesAt(*store, feature_branch.root) == "base");
        Reject([&] { control->CreateVcsBranch(*lease, stage, work.id, "feature"); });
        // Another working checkpoint after staging must not change what is staged.
        store->Write(working.id, "edit", 4, 0);
        auto edited = store->Seal(working.id);
        Reject([&] { control->PublishVcsStage(*lease, stage, work.id, 2, "author", "stale"); });
        auto wal = store->Open(lease->branch.FileName() + ".wal", true, false, false);
        store->Write(wal.id, "wal", 3, 0);
        store->Flush();
        Reject([&] { control->PublishVcsStage(*lease, stage, edited.id, 2, "author", "uncheckpointed"); });
        store->Remove(lease->branch.FileName() + ".wal");
        Reject([&] { control->StageVcsCheckpoint(*lease, initial, edited.id, base, Manifest('a')); });

        // Restart with a different native writer epoch, retaining the staged checkpoint.
        lease.reset(); control.reset(); store.reset();
        store = std::make_shared<Store>(path);
        control = std::make_unique<Control>(store);
        lease = control->Acquire(control->GetBranch(db, "main"));
        auto reopened = control->ReadVcsWorkspace(db, lease->branch.id);
        Check(reopened.head == stage.head && reopened.revision == stage.revision && reopened.stage_root == staged.id);
        auto tip = control->PublishVcsStage(*lease, reopened, edited.id, 2, "author", "selective");
        Check(tip.snapshot == 2 && tip.revision == 2 && tip.stage_root.empty());
        auto record = control->ReadVcsCommit(db, tip.head);
        Check(record.snapshot == 2 && record.commit.parents == std::vector<std::string>{initial.head});
        Check(record.commit.state_id == vcs::ManifestId(Manifest('b')) && record.commit.message == "selective");
        Check(vcs::EncodeManifest(control->ReadVcsManifest(db, record.commit.state_id)) ==
              vcs::EncodeManifest(Manifest('b')));
        Check(BytesAt(*store, control->GetSnapshot(db, tip.snapshot).root) == "only");
        auto file = store->Open(lease->branch.FileName(), false, false, false);
        Check(store->Generation(file.id) == edited.id && BytesAt(*store, edited.id) == "edit");
        Check(control->ReadVcsWorkspace(db, lease->branch.id).head == tip.head);
        // Identical portable commit identity on another branch reuses the
        // immutable commit mapping, not a newly minted local history identity.
        {
            auto other = control->Acquire(control->GetBranch(db, "feature"));
            auto state = control->ReadVcsWorkspace(db, other->branch.id);
            auto other_file = store->Open(other->branch.FileName(), false, false, false);
            Check(store->Seal(other_file.id).id == base.id);
            state = control->StageVcsCheckpoint(*other, state, base.id, staged, Manifest('b'));
            auto same = control->PublishVcsStage(*other, state, base.id, 2, "author", "selective");
            Check(same.head == tip.head && same.snapshot == tip.snapshot);
            Check(store->Generation(other_file.id) == base.id);
        }
        Reject([&] { control->PublishVcsStage(*lease, reopened, edited.id, 3, "", "repeat"); });
        Reject([&] { control->Retire(db, initial.snapshot, "expire-vcs"); });
        Reject([&] { control->BeginSnapshot(lease->branch, {}, "legacy"); });
        // Replacing a stage removes its retention reason. Actual collection
        // must keep remaining historical snapshots but reclaim the abandoned root.
        auto abandoned_file = store->Fork(base.id, "vcs_test_abandoned");
        store->Write(abandoned_file.id, "gone", 4, 0);
        auto abandoned = store->Seal(abandoned_file.id);
        auto pending = control->StageVcsCheckpoint(*lease, tip, edited.id, abandoned, Manifest('c'));
        store->Remove("vcs_test_abandoned");
        pending = control->StageVcsCheckpoint(*lease, pending, edited.id, base, Manifest('a'));
        for (int i = 0; i < 10 && control->Collect(false, 1000, "").remaining_candidates; ++i) {}
        Check(!store->HasRoot(abandoned.id) && store->HasRoot(base.id) && store->HasRoot(staged.id));
        lease.reset(); control.reset(); store.reset();

        // Kill a real publisher after materializing all SQL metadata but before
        // its FULL commit, then after that commit. Reopening must see exactly
        // the old or new tuple of native head, portable head, and stage.
        auto crash_publish = [&](const char *point) {
            auto pid = fork(); Check(pid >= 0);
            if (pid == 0) {
                try {
                    auto child_store = std::make_shared<Store>(path);
                    Control child(child_store);
                    auto child_lease = child.Acquire(child.GetBranch(db, "main"));
                    auto state = child.ReadVcsWorkspace(db, child_lease->branch.id);
                    setenv("DIFFERENTIAL_CONTROL_CRASH", point, 1);
                    child.PublishVcsStage(*child_lease, state, edited.id, 4, "author", "crash publication");
                } catch (...) { _exit(87); }
                _exit(88);
            }
            int status = 0; Check(waitpid(pid, &status, 0) == pid);
            Check(WIFEXITED(status) && WEXITSTATUS(status) == 86);
        };
        crash_publish("vcs_publication_recorded");
        {
            auto reopened_store = std::make_shared<Store>(path);
            Control reopened_control(reopened_store);
            auto branch = reopened_control.GetBranch(db, "main");
            auto state = reopened_control.ReadVcsWorkspace(db, branch.id);
            Check(branch.head == tip.snapshot && state.head == tip.head && state.stage_root == base.id);
        }
        crash_publish("after_commit");
        {
            auto reopened_store = std::make_shared<Store>(path);
            Control reopened_control(reopened_store);
            auto branch = reopened_control.GetBranch(db, "main");
            auto state = reopened_control.ReadVcsWorkspace(db, branch.id);
            Check(branch.head == tip.snapshot + 1 && state.snapshot == branch.head &&
                  state.head != tip.head && state.stage_root.empty());
            Check(reopened_control.ReadVcsCommit(db, state.head).commit.parents == std::vector<std::string>{tip.head});
            auto working_file = reopened_store->Open(branch.FileName(), false, false, false);
            Check(reopened_store->Generation(working_file.id) == edited.id);
        }
        std::filesystem::remove_all(path);
        std::cout << "durable VCS staging and publication checks passed\n";
    } catch (...) {
        std::filesystem::remove_all(path);
        throw;
    }
}
