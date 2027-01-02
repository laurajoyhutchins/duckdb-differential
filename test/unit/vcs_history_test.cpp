#include "differential_vcs/history.hpp"
#include <algorithm>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace differential::vcs;
static void Check(bool ok) { if (!ok) throw std::runtime_error("portable history invariant failed"); }
static std::string Hash(char digit) { return std::string(64, digit); }

template <class F> void Reject(F f) {
    bool rejected = false;
    try { f(); } catch (const std::runtime_error &) { rejected = true; }
    Check(rejected);
}

int main() {
    PortableCommit genesis{Hash('a'), {}, 0, "", "genesis"};
    auto g = CommitId(genesis);
    Check(g == "7dfa7279636be8c49e9db3fd48a74c98ef89ecc2ff445db6cd373a9b763d1eda");
    Check(DecodeCommit(EncodeCommit(genesis)).message == "genesis");
    PortableCommit left{Hash('b'), {g}, 1, "a", "bc"};
    PortableCommit right{Hash('c'), {g}, 1, "ab", "c"};
    auto l = CommitId(left), r = CommitId(right);
    Check(l != r);
    auto ambiguous = left; ambiguous.author = "ab"; ambiguous.message = "c";
    Check(CommitId(ambiguous) != l);
    PortableCommit merged{Hash('d'), {l, r}, 2, "author", std::string("msg\0data", 8)};
    auto m = CommitId(merged);
    Check(DecodeCommit(EncodeCommit(merged)).message == merged.message);
    auto swapped = merged;
    swapped.parents = {r,l};
    Check(CommitId(swapped) != m);
    auto duplicate = merged;
    duplicate.parents = {l,l};
    Reject([&] { EncodeCommit(duplicate); });
    auto malformed = genesis; malformed.state_id = Hash('A');
    Reject([&] { EncodeCommit(malformed); });
    Reject([&] { VerifyCommitHistory({"not-a-hash"}, [](auto &) { return std::string(); }, {1,4096,1}); });
    Reject([&] { DecodeCommit(EncodeCommit(merged) + "trailing"); });
    Reject([&] { DecodeCommit(EncodeCommit(merged).substr(0, 30)); });
    std::map<std::string, std::string> graph{{g,EncodeCommit(genesis)}, {l,EncodeCommit(left)},
        {r,EncodeCommit(right)}, {m,EncodeCommit(merged)}};
    auto read = [&](const std::string &id) { return graph.at(id); };
    auto verified = VerifyCommitHistory({m}, read, {4, 4096, 3});
    Check(verified.size() == 4);
    Check(verified.at(m).parents == merged.parents);
    Check(BestMergeBases(verified,l,r) == std::vector<std::string>{g});
    Check(BestMergeBases(verified,m,l) == std::vector<std::string>{l});
    PortableCommit other{Hash('e'), {r,l}, 3, "", ""};
    auto o = CommitId(other); graph[o] = EncodeCommit(other);
    verified = VerifyCommitHistory({m,o}, read, {5,4096,3});
    auto bases = BestMergeBases(verified,m,o);
    Check(bases.size() == 2 && bases[0] == std::min(l,r) && bases[1] == std::max(l,r));
    Reject([&] { VerifyCommitHistory({m}, read, {3,4096,3}); });
    Reject([&] { VerifyCommitHistory({m}, read, {4,10,3}); });
    Reject([&] { VerifyCommitHistory({g,m}, read, {4,4096,2}); });
    graph.erase(r);
    Reject([&] { VerifyCommitHistory({m}, read, {4,4096,3}); });
    graph[r] = EncodeCommit(left);
    Reject([&] { VerifyCommitHistory({m}, read, {4,4096,3}); });
    std::cout << "portable history checks passed\n";
}
