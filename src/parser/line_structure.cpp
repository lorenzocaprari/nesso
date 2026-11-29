// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <parser/line_structure.hpp>

#include <parser/line_header.hpp>
#include <parser/template_mask.hpp>

#include <string>
#include <string_view>
#include <utility>

namespace nesso::parser
{

auto SplitLineStructure(std::string_view line) -> LineStructure
{
    MaskResult masked = MaskTemplateParts(line);
    return {.fields = ReadHeaderFields(line),
            .templ = std::move(masked.templ),
            .variables = std::move(masked.variables),
            .placeholder_at = std::move(masked.placeholder_at),
            .parts = SplitLogLine(line)};
}

auto JoinLineStructure(const LineStructure &structure) -> std::string
{
    return ApplyTemplateVariables(structure.templ, structure.variables, structure.placeholder_at);
}

} // namespace nesso::parser
