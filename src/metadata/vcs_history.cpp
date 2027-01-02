#include "differential_vcs/history.hpp"
#include <openssl/evp.h>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace differential::vcs {
namespace {
constexpr char MAGIC[] = "differential-vcs-commit-v1";
constexpr size_t MAX_METADATA = 1024 * 1024;
constexpr size_t MAX_PARENTS = 64;
[[noreturn]] void Invalid(const char *message) {
    throw std::runtime_error(std::string("[differential:vcs_history] ") + message);
}
bool IsHash(const std::string &id) {
    return id.size() == 64 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
void CheckHash(const std::string &id) {
    if (!IsHash(id)) Invalid("invalid lowercase SHA-256 identity");
}
void U64(std::string &out, uint64_t n) {
    for (int shift = 56; shift >= 0; shift -= 8) out += static_cast<char>((n >> shift) & 255);
}
struct Decoder {
    const std::string &bytes;
    size_t offset = 0;
    std::string Take(size_t n) {
        if (n > bytes.size() - offset) Invalid("truncated commit");
        auto result = bytes.substr(offset, n);
        offset += n;
        return result;
    }
    uint64_t Number() {
        uint64_t result = 0;
        for (unsigned char c : Take(8)) result = (result << 8) | c;
        return result;
    }
    std::string Text() {
        auto length = Number();
        if (length > MAX_METADATA) Invalid("metadata limit exceeded");
        return Take(static_cast<size_t>(length));
    }
};
std::string Digest(const std::string &bytes) {
    unsigned char digest[32];
    unsigned length = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest, &length, EVP_sha256(), nullptr) != 1 || length != 32)
        Invalid("cannot hash commit");
    const char *hex = "0123456789abcdef";
    std::string result;
    for (auto c : digest) { result += hex[c >> 4]; result += hex[c & 15]; }
    return result;
}
void Validate(const PortableCommit &commit) {
    CheckHash(commit.state_id);
    if (commit.parents.size() > MAX_PARENTS || commit.author.size() > MAX_METADATA ||
        commit.message.size() > MAX_METADATA - commit.author.size())
        Invalid("commit metadata or parent limit exceeded");
    std::set<std::string> seen;
    for (const auto &parent : commit.parents) {
        CheckHash(parent);
        if (!seen.insert(parent).second) Invalid("duplicate commit parent");
    }
}
} // namespace

std::string EncodeCommit(const PortableCommit &commit) {
    Validate(commit);
    std::string bytes(MAGIC, sizeof(MAGIC)); // includes domain separator NUL
    bytes += commit.state_id;
    U64(bytes, commit.parents.size());
    for (const auto &parent : commit.parents) bytes += parent;
    U64(bytes, commit.timestamp);
    U64(bytes, commit.author.size()); bytes += commit.author;
    U64(bytes, commit.message.size()); bytes += commit.message;
    return bytes;
}

PortableCommit DecodeCommit(const std::string &bytes) {
    Decoder reader{bytes};
    if (reader.Take(sizeof(MAGIC)) != std::string(MAGIC, sizeof(MAGIC)))
        Invalid("unknown commit encoding");
    PortableCommit commit;
    commit.state_id = reader.Take(64);
    auto count = reader.Number();
    if (count > MAX_PARENTS) Invalid("parent limit exceeded");
    for (uint64_t i = 0; i < count; ++i) commit.parents.push_back(reader.Take(64));
    commit.timestamp = reader.Number();
    commit.author = reader.Text();
    commit.message = reader.Text();
    if (reader.offset != bytes.size()) Invalid("trailing commit data");
    Validate(commit);
    return commit;
}
std::string CommitId(const PortableCommit &commit) {
    return Digest(EncodeCommit(commit));
}

CommitGraph VerifyCommitHistory(const std::vector<std::string> &tips,
                                const CommitReader &read, HistoryLimits limits) {
    if (!limits.max_commits || !limits.max_bytes || !limits.max_depth) Invalid("invalid history limits");
    CommitGraph result;
    std::set<std::string> pending;
    for (const auto &id : tips) {
        CheckHash(id);
        pending.insert(id);
        if (pending.size() > limits.max_commits) Invalid("history commit limit exceeded");
    }
    uint64_t bytes_read = 0;
    while (!pending.empty()) {
        auto id = *pending.begin(); pending.erase(pending.begin());
        if (result.count(id)) continue;
        if (result.size() >= limits.max_commits) Invalid("history commit limit exceeded");
        std::string bytes;
        try { bytes = read(id); }
        catch (const std::out_of_range &) { Invalid("missing commit"); }
        if (bytes.size() > limits.max_bytes - bytes_read) Invalid("history byte limit exceeded");
        bytes_read += bytes.size();
        if (Digest(bytes) != id) Invalid("commit hash mismatch");
        auto commit = DecodeCommit(bytes);
        for (const auto &p : commit.parents) if (!result.count(p)) {
            pending.insert(p);
            if (pending.size() > limits.max_commits - result.size() - 1)
                Invalid("history commit limit exceeded");
        }
        result.emplace(id, std::move(commit));
    }
    // Kahn traversal from tips towards ancestors, computing LONGEST path even
    // when an ancestor was also supplied as a tip or reached by a shorter path.
    std::map<std::string, uint64_t> children, depth;
    for (const auto &entry : result) {
        children.try_emplace(entry.first, 0);
        for (const auto &p : entry.second.parents) ++children[p];
    }
    std::vector<std::string> ready;
    for (const auto &entry : children) if (!entry.second) {
        ready.push_back(entry.first); depth[entry.first] = 1;
    }
    size_t visited = 0;
    while (!ready.empty()) {
        auto id = std::move(ready.back()); ready.pop_back(); ++visited;
        for (const auto &p : result.at(id).parents) {
            if (depth[id] >= limits.max_depth) Invalid("history depth limit exceeded");
            depth[p] = std::max(depth[p], depth[id] + 1);
            if (--children.at(p) == 0) ready.push_back(p);
        }
    }
    if (visited != result.size()) Invalid("cycle in commit graph");
    return result;
}

std::vector<std::string> BestMergeBases(const CommitGraph &graph,
                                       const std::string &left, const std::string &right) {
    std::map<std::string, unsigned> reach;
    for (const auto &side : {std::make_pair(left, 1U), std::make_pair(right, 2U)}) {
        std::vector<std::string> pending{side.first};
        while (!pending.empty()) {
            auto id = std::move(pending.back()); pending.pop_back();
            auto found = graph.find(id);
            if (found == graph.end()) Invalid("incomplete commit graph");
            auto &mask = reach[id];
            if (mask & side.second) continue;
            mask |= side.second;
            for (const auto &p : found->second.parents) pending.push_back(p);
        }
    }
    std::set<std::string> dominated;
    for (const auto &entry : reach) if (entry.second == 3)
        for (const auto &parent : graph.at(entry.first).parents) dominated.insert(parent);
    std::vector<std::string> result;
    for (const auto &entry : reach)
        if (entry.second == 3 && !dominated.count(entry.first)) result.push_back(entry.first);
    return result;
}
} // namespace differential::vcs
