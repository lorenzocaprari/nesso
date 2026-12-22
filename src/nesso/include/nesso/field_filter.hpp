// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_FIELD_FILTER_HPP
#define NESSO_FIELD_FILTER_HPP

#include <parser/json_fields.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace nesso
{

/// Experimental `--host`, `--level`, and `--service` filters, plus a trace-id
/// filter the MCP tools pass. Values of one field are alternatives (OR); the
/// fields combine with AND. A field with no value is not filtered. A line that
/// has no value for a filtered field is excluded.
struct FieldFilter
{
    // NOLINTBEGIN(readability-redundant-member-init)
    std::vector<std::string> host{};
    std::vector<std::string> level{};
    std::vector<std::string> service{};
    std::vector<std::string> trace{};
    // NOLINTEND(readability-redundant-member-init)

    friend auto operator==(const FieldFilter &, const FieldFilter &) -> bool = default;
};

/// True when at least one field has a value.
[[nodiscard]] inline auto IsActive(const FieldFilter &filter) noexcept -> bool
{
    return !filter.host.empty() || !filter.level.empty() || !filter.service.empty() || !filter.trace.empty();
}

/// The slots of one line. Every view is empty or points into the text and the
/// JSON header strings `FieldsOf` was given.
struct LineFields
{
    std::string_view host;
    std::string_view level;
    std::string_view service;
    std::string_view trace_id;
};

/// A slot is the record's own non-empty string (`json`), else the plain-line
/// field `parser::ReadHeaderFields` names in `text` (host and level only), else
/// empty. A level read from the text loses its `[x]`, `<x>`, or `x:` wrapper.
[[nodiscard]] auto FieldsOf(std::string_view text, const parser::JsonHeaderFields &json) noexcept -> LineFields;

/// True when `fields` passes every filtered field. host, service, and trace id
/// match byte for byte. level matches ignoring ASCII case, with no aliases.
[[nodiscard]] auto Matches(const FieldFilter &filter, const LineFields &fields) noexcept -> bool;

/// What a filter did to the lines it saw. `active` is false when no filter was
/// set, and the other counts are then 0.
struct FilterCounts
{
    bool active = false;
    /// Lines the filter looked at.
    size_t total = 0;
    /// Lines that passed.
    size_t kept = 0;
    /// Lines `search` could not check, because their source could not be read
    /// again. They are not kept.
    size_t unverified = 0;
};

/// The stderr summary line, without a newline. Empty when the filter is not
/// active.
[[nodiscard]] auto FormatFilterSummary(const FilterCounts &counts) -> std::string;

} // namespace nesso

#endif // NESSO_FIELD_FILTER_HPP
