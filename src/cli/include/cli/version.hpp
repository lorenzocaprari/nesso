// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_CLI_VERSION_HPP
#define NESSO_CLI_VERSION_HPP

#include <string_view>

// The build defines NESSO_VERSION for nesso_cli. A build that does not gets 0.0.0.
#ifndef NESSO_VERSION
#define NESSO_VERSION "0.0.0"
#endif

namespace nesso::cli
{

/// The version `-V` prints and `nesso mcp` reports as `serverInfo.version`.
inline constexpr std::string_view VERSION_TEXT = NESSO_VERSION;

} // namespace nesso::cli

#endif // NESSO_CLI_VERSION_HPP
