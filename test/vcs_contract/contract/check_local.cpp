#include "differential_vcs/repository_contract.hpp"

#include <type_traits>

using namespace differential::vcs;

static_assert(std::is_abstract<VersionedRepository>::value, "local service is declaration-only");
static_assert(std::is_abstract<RepositoryPublication>::value, "publication must use a real implementation");
static_assert(std::is_same<decltype(&VersionedRepository::CommitStaged),
                           Hash (VersionedRepository::*)(const std::string &)>::value,
              "SQL commit returns the durable commit ID");
static_assert(std::is_same<decltype(&VersionedRepository::Diff),
                           std::vector<RowChange> (VersionedRepository::*)(const std::string &,
                                                                          const std::string &,
                                                                          const std::string &) const>::value,
              "diff must return native typed row changes");
static_assert(std::is_same<decltype(&GetVersionedRepository),
                           VersionedRepository &(*)(duckdb::ClientContext &)>::value,
              "repository service must bind to the caller's context");
