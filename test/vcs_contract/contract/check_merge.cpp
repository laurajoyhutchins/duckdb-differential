#include "differential_vcs/merge_contract.hpp"

#include <type_traits>

using namespace differential::vcs;

static_assert(std::is_abstract<MergeService>::value, "merge is an internal service contract");
static_assert(std::is_same<decltype(&MergeService::MergeBases),
                           std::vector<Hash> (MergeService::*)(const std::string &,
                                                              const std::string &) const>::value,
              "merge-base selection returns every maximal ancestor");
static_assert(std::is_same<decltype(&GetMergeService), MergeService &(*)(duckdb::ClientContext &)>::value,
              "merge service must use the caller's repository session");
