// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_LINE_STRUCTURE_HPP
#define PARSER_LINE_STRUCTURE_HPP

#include <parser/line_header.hpp>
#include <parser/template_mask.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace nesso::parser
{

/// One line, split into named header fields, the masked template of the whole
/// line, and the variables that template replaced.
///
/// `fields`, `variables`, and `parts` point into the line passed to
/// `SplitLineStructure`. `templ` owns its bytes. `placeholder_at` is the offset
/// of each variable's placeholder in `templ`. `JoinLineStructure` puts those
/// variables back and is that line, byte for byte. The header cut is
/// `SplitLogLine` (`HEADER_RULE_VERSION` stays `message-v1`). The masked tokens
/// are `MaskTemplate` (`MASK_RULE_VERSION` stays `template-v2`).
struct LineStructure
{
    HeaderFields fields;
    std::string templ;
    std::vector<std::string_view> variables;
    std::vector<std::size_t> placeholder_at;
    LineParts parts;
};

[[nodiscard]] auto SplitLineStructure(std::string_view line) -> LineStructure;

[[nodiscard]] auto JoinLineStructure(const LineStructure &structure) -> std::string;

} // namespace nesso::parser

#endif // PARSER_LINE_STRUCTURE_HPP
