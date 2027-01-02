#pragma once
#include "differential_vcs/history.hpp"
#include "differential_vcs/manifest.hpp"
#include <cstdint>
#include <string>

namespace differential::vcs {

// Local mapping to a native snapshot: portable identity is in the envelope,
// which never includes the local snapshot number or physical root.
struct VcsCommitRecord {
    std::string id;
    int64_t snapshot = 0;
    PortableCommit commit;
};

// Compare-and-swap token for one writer-owned branch. Revision advances on
// every stage edit or publication, even if the captured root is identical.
struct VcsWorkspaceState {
    std::string database, branch, head;
    int64_t snapshot = 0, revision = 0;
    std::string stage_root, stage_state_id;
};

} // namespace differential::vcs
