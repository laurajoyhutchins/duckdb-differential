#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace differential::vcs {

// Portable commit envelope; state_id must identify the canonical logical
// catalog/data manifest, including stable object identities. It is NOT a native
// snapshot number, physical root, or a local repository identifier.
struct PortableCommit {
    std::string state_id;
    std::vector<std::string> parents;
    uint64_t timestamp; // UTC microseconds since the Unix epoch
    std::string author, message;
};
struct HistoryLimits {
    uint64_t max_commits, max_bytes, max_depth;
};
using CommitGraph = std::map<std::string, PortableCommit>;
using CommitReader = std::function<std::string(const std::string &)>;

std::string EncodeCommit(const PortableCommit &commit);
PortableCommit DecodeCommit(const std::string &bytes);
std::string CommitId(const PortableCommit &commit);

// Verify the complete history reachable from these tips; callers must pin
// their sources and enforce per-object bounds BEFORE allocating remote bytes.
// This verifies commit envelopes only, not state manifest/payload closure.
CommitGraph VerifyCommitHistory(const std::vector<std::string> &tips,
                                const CommitReader &read, HistoryLimits limits);

// Return all maximal common ancestors, in lexical order. Only use a graph
// returned by VerifyCommitHistory; missing endpoints are errors.
std::vector<std::string> BestMergeBases(const CommitGraph &graph,
                                       const std::string &left, const std::string &right);
} // namespace differential::vcs
