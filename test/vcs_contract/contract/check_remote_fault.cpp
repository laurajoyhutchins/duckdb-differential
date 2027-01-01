#define DIFFERENTIAL_TEST_HOOKS
#include "differential_vcs/remote_contract.hpp"
#include <type_traits>

static_assert(std::is_same<decltype(&differential::vcs::ConfigureVcsTestFault),
                           void (*)(duckdb::ClientContext &, const std::string &, const std::string &,
                                    const std::string &)>::value,
              "test fault adapter requires the actual caller context and named phase/action");
