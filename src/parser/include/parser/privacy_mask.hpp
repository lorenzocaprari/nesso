// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_PRIVACY_MASK_HPP
#define PARSER_PRIVACY_MASK_HPP

#include <string>
#include <string_view>

namespace nesso::parser
{

/// Replaces each address `local@domain` in `text` with `MASKED_TOKEN`.
///
/// Display only: grouping keys, the corpus, and `MASK_RULE_VERSION` do not use
/// it. Like `MaskTemplate`, it is one left-to-right pass over the bytes, with
/// no locale and no regular expression.
///
/// - `local` is the longest run before `@` of units `A-Z`, `a-z`, `0-9`, `.`,
///   `_`, `%`, `+`, `-`, or a `<*>` placeholder. Leading dots are not part of
///   it, and it must keep at least one unit.
/// - `domain` is one or more labels joined by single dots. A label is a run of
///   `A-Z`, `a-z`, `0-9`, `-`, or `<*>`. A trailing dot is not part of it.
///
/// So `alice@example.org`, `postgres@db`, and `<*>@<*>` are each one `<*>`.
/// Two addresses that share bytes (`a@b@c`) become one `<*>`, and so does an
/// address right after an `@` that has a local part (`q@_a@b`), so the result
/// holds no address and masking it again changes nothing. `@here`, `a@`, and
/// `a@.org` stay. Text without `@` is returned unchanged.
[[nodiscard]] auto MaskEmails(std::string_view text) -> std::string;

/// The text printed in privacy mode: `MaskEmails(MaskTemplate(text))`.
///
/// The variables `MaskTemplate` masks (numbers, hex runs, UUIDs, IP addresses,
/// absolute paths with a digit, HDFS ids, timestamps, and tokens that mix
/// letters and digits), plus addresses. Letter-only names that are not part of
/// an address (`db-primary`, `user=alice`) and other free text stay.
[[nodiscard]] auto PrivacyMask(std::string_view text) -> std::string;

} // namespace nesso::parser

#endif // PARSER_PRIVACY_MASK_HPP
