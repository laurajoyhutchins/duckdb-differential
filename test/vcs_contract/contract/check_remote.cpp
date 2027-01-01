#include "differential_vcs/remote_contract.hpp"

#include <type_traits>

using namespace differential::vcs;

static_assert(std::is_abstract<RemoteService>::value, "remote service is declaration-only");
static_assert(std::is_abstract<ObjectReadStream>::value && std::is_abstract<ObjectWriteStream>::value,
              "local and network transports implement the same stream contract");
static_assert(std::is_same<decltype(&RemoteService::Push),
                           Hash (RemoteService::*)(const std::string &, const std::string &, const Hash &)>::value,
              "push always requires an expected remote head");
static_assert(std::is_same<decltype(&GetRemoteService), RemoteService &(*)(duckdb::ClientContext &)>::value,
              "remote service must use the caller's repository session");
