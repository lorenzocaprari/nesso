// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include "embed/session_policy.hpp"
#include "nesso/field_filter.hpp"
#include "nesso/nesso.hpp"
#include "nesso/overview.hpp"
#include <cli/cli.hpp>
#include <cli/cli_messages.hpp>
#include <cli/cli_parser.hpp>
#include <cli/grep_session.hpp>
#include <cli/value_display.hpp>
#include <cli/version.hpp>
#include <core/embedding_cache.hpp>

#include <expected>
#include <filesystem>
#include <memory>
#include <parser/archive_source.hpp>

#include <cli/thread_count.hpp>

#include <CLI/CLI.hpp>

#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace nesso::cli
{

// `rejected` receives the first FILE that fails, so the parse error can name it and say why.
static auto InputFile(std::string &rejected) -> CLI::Validator
{
    return CLI::Validator{[&rejected](std::string &value) -> std::string
                          {
                              const InputProblem problem = ClassifyInput(value);
                              if (problem == InputProblem::None)
                              {
                                  return std::string{};
                              }
                              if (rejected.empty())
                              {
                                  rejected = value;
                              }
                              return InputProblemMessage(value, problem);
                          },
                          "FILE", "existing file or directory, or - for stdin"};
}

// Prints a rejected FILE as `<path>: <reason>`, with a quoting hint when a later argument is an input
// that exists, and returns the usage exit code.
static auto ReportRejectedInput(const std::string &rejected, std::span<char *const> args) -> int
{
    const auto rejected_arg =
        std::ranges::find_if(args, [&rejected](const char *arg) -> bool { return rejected == arg; });
    std::vector<InputProblem> later;
    if (rejected_arg != args.end())
    {
        for (const char *arg : std::span{std::next(rejected_arg), args.end()})
        {
            const std::string_view text{arg};
            if (!text.starts_with('-'))
            {
                later.push_back(ClassifyInput(std::string{text}));
            }
        }
    }
    std::cerr << InputProblemMessage(rejected, ClassifyInput(rejected)) << '\n';
    if (ShouldHintQuoting(later))
    {
        std::cerr << QUOTE_HINT << '\n';
    }
    std::cerr << "Run with --help for more information.\n";
    return 2;
}

// The command word is missing or unknown: name the commands and, for a typo, the closest one.
static auto ReportCommandProblem(const CLI::App &app, std::span<char *const> args) -> int
{
    std::vector<std::string> commands;
    for (const CLI::App *command : app.get_subcommands([](const CLI::App *) -> bool { return true; }))
    {
        commands.push_back(command->get_name());
    }
    const std::optional<std::string> word = CommandWord(args);
    if (!word)
    {
        std::cerr << MissingCommandMessage(commands);
    }
    else
    {
        // The word is an argument after the program name, so the search skips the program name.
        const std::span<char *const> after_program = args.subspan(1);
        const auto word_arg =
            std::ranges::find_if(after_program, [&word](const char *arg) -> bool { return *word == arg; });
        std::vector<InputProblem> later;
        for (const char *arg : std::span{std::next(word_arg), after_program.end()})
        {
            const std::string_view text{arg};
            if (!text.starts_with('-'))
            {
                later.push_back(ClassifyInput(std::string{text}));
            }
        }
        std::cerr << UnknownCommandMessage(*word, commands, ShouldHintQuoting(later));
    }
    std::cerr << "Run with --help for more information.\n";
    return 2;
}

// The corpus is a binary file written through `<output>.tmp` and a rename, and
// `search` maps it, so stdout and a directory are not places to write it.
static auto CorpusOutput() -> CLI::Validator
{
    return CLI::Validator{[](std::string &value) -> std::string
                          {
                              if (value == "-")
                              {
                                  return std::string{"cannot be -: a corpus is a binary file, not a stream. "
                                                     "For a file named -, pass ./-"};
                              }
                              std::error_code error;
                              if (std::filesystem::is_directory(value, error))
                              {
                                  return value + " is a directory; name the corpus file to write";
                              }
                              return std::string{};
                          },
                          "FILE", "corpus file"};
}

static auto PositiveCount() -> CLI::Validator
{
    return CLI::Validator{[](std::string &value) -> std::string
                          {
                              if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos ||
                                  value.find_first_not_of('0') == std::string::npos)
                              {
                                  return std::string{"must be a positive integer"};
                              }
                              return std::string{};
                          },
                          "POSITIVE", "positive integer"};
}

static constexpr const char *TRACE_HELP = "Print every line that shares a trace_id with the top N hits "
                                          "(--trace=N, default 1) instead of the matches";

static auto TraceHitCount() -> CLI::Validator
{
    return CLI::Validator{[](std::string &value) -> std::string
                          {
                              std::size_t parsed = 0;
                              const char *const first = std::to_address(value.begin());
                              const char *const last = std::to_address(value.end());
                              const std::from_chars_result result = std::from_chars(first, last, parsed);
                              if (result.ec != std::errc{} || result.ptr != last || parsed == 0 ||
                                  parsed > MAX_TRACE_HITS)
                              {
                                  return std::string{"takes a hit count from 1 to 1000"};
                              }
                              return std::string{};
                          },
                          "HITS", "hit count from 1 to 1000"};
}

static void AddTraceOption(CLI::App *command, std::size_t &trace, CLI::Option *top_k, CLI::Option *group)
{
    command->add_option("--trace", trace, TRACE_HELP)
        ->expected(0, 1)
        ->default_str("1")
        ->check(TraceHitCount())
        ->excludes(top_k)
        ->excludes(group);
}

static auto NonEmptyValue() -> CLI::Validator
{
    return CLI::Validator{[](std::string &value) -> std::string
                          {
                              if (value.empty())
                              {
                                  return std::string{"must not be empty"};
                              }
                              return std::string{};
                          },
                          "TEXT", "non-empty text"};
}

static constexpr const char *HOST_HELP = "(experimental) Only lines whose host is this exact value. Repeat for "
                                         "alternatives. See docs/usage.md";
static constexpr const char *LEVEL_HELP = "(experimental) Only lines whose level is this value, ignoring ASCII case "
                                          "(WARN is not WARNING). Repeat for alternatives";
static constexpr const char *SERVICE_HELP = "(experimental) Only lines whose service is this exact value. Repeat for "
                                            "alternatives";

// One value per occurrence, so a value never takes the file operands that follow.
// A vector option takes extra words by default, so that is turned off.
static void AddFilterValues(CLI::App *command, const char *name, std::vector<std::string> &values, const char *help)
{
    command->add_option(name, values, help)->expected(1)->allow_extra_args(false)->take_all()->check(NonEmptyValue());
}

static void AddFilterOptions(CLI::App *command, nesso::FieldFilter &filter)
{
    AddFilterValues(command, "--host", filter.host, HOST_HELP);
    AddFilterValues(command, "--level", filter.level, LEVEL_HELP);
    AddFilterValues(command, "--service", filter.service, SERVICE_HELP);
}

static constexpr const char *PRIVACY_HELP =
    "Print masked templates instead of variable values (IPs, ids, hosts, addresses). See docs/usage.md";
static constexpr const char *REVEAL_VALUES_HELP = "With --privacy, print the values after all";

static void AddPrivacyFlags(CLI::App *command, bool &privacy, bool &reveal_values)
{
    auto *privacy_opt = command->add_flag("--privacy", privacy, PRIVACY_HELP);
    command->add_flag("--reveal-values", reveal_values, REVEAL_VALUES_HELP)->needs(privacy_opt);
}

static constexpr const char *MODEL_DIR_HELP = "Directory containing model.onnx and vocab.txt. "
                                              "Default: NESSO_MODEL_DIR, ./models, XDG data, /usr/share/nesso";

// `--quiet` is the older name. It keeps working: it never meant grep's -q.
static constexpr const char *NO_PROGRESS_HELP = "No progress line or provisional view on stderr";

static constexpr const char *TEXT_FILES_HELP = "Text files, directories, or tar/zip bundles. - reads stdin as lines";
static constexpr const char *TEXT_FILES_INPUT_HELP =
    "Text files, directories, or tar/zip bundles. - reads stdin as lines; with none, a piped stdin is read";

static constexpr const char *NO_INPUT_MESSAGE = "No input: pass FILE... or pipe text on stdin, "
                                                "as in: cat app.log | nesso grep \"disk full\"\n"
                                                "Run with --help for more information.\n";

// Decimal digits only, and within uint64_t.
static auto ParseUint64(std::string_view value) -> std::optional<std::uint64_t>
{
    if (value.empty() || value.find_first_not_of("0123456789") != std::string_view::npos)
    {
        return std::nullopt;
    }
    std::uint64_t parsed = 0;
    const char *const first = std::to_address(value.begin());
    const char *const last = std::to_address(value.end());
    const std::from_chars_result result = std::from_chars(first, last, parsed);
    if (result.ec != std::errc{} || result.ptr != last)
    {
        return std::nullopt;
    }
    return parsed;
}

// Decimal digits only, at least 1, and within uint64_t.
static auto ParsePositiveUint64(std::string_view value) -> std::optional<std::uint64_t>
{
    const std::optional<std::uint64_t> parsed = ParseUint64(value);
    if (!parsed || *parsed == 0)
    {
        return std::nullopt;
    }
    return parsed;
}

static auto Uint64() -> CLI::Validator
{
    return CLI::Validator{[](std::string &value) -> std::string
                          {
                              if (!ParseUint64(value))
                              {
                                  return std::string{"must be a whole number of bytes, 0 or more"};
                              }
                              return std::string{};
                          },
                          "BYTES", "whole number"};
}

static auto PositiveUint64() -> CLI::Validator
{
    return CLI::Validator{[](std::string &value) -> std::string
                          {
                              if (!ParsePositiveUint64(value))
                              {
                                  return std::string{"must be a positive integer"};
                              }
                              return std::string{};
                          },
                          "POSITIVE", "positive integer"};
}

static constexpr const char *SESSION_MEMORY_HELP =
    "Bytes grep may keep between calls to skip reading unchanged files again. 0 keeps nothing. Default 1073741824";
static_assert(DEFAULT_SESSION_MEMORY_BYTES == 1073741824, "SESSION_MEMORY_HELP names the default");

static constexpr const char *CACHE_HELP =
    "Reuse and store embeddings under the user cache directory (also NESSO_CACHE=1). See docs/usage.md";
static constexpr const char *CACHE_MAX_BYTES_HELP =
    "Cap on the cache's allocated bytes (also NESSO_CACHE_MAX_BYTES). Default 1610612736";

namespace
{
struct CacheOptions
{
    const CLI::Option *cache = nullptr;
    const CLI::Option *max_bytes = nullptr;
};

struct CacheChoice
{
    bool enabled = false;
    std::uint64_t max_bytes = nesso::core::DEFAULT_CACHE_MAX_BYTES;
};
} // namespace

static auto AddCacheOptions(CLI::App *command, bool &cache, std::uint64_t &max_bytes) -> CacheOptions
{
    return CacheOptions{
        .cache = command->add_flag("--cache", cache, CACHE_HELP),
        .max_bytes =
            command->add_option("--cache-max-bytes", max_bytes, CACHE_MAX_BYTES_HELP)->check(PositiveUint64())};
}

// A present flag wins, as for --threads. Otherwise NESSO_CACHE is 1 (on), or
// empty or unset (off), and NESSO_CACHE_MAX_BYTES is a positive integer. Any
// other value is a usage error.
static auto ResolveCache(const CacheOptions &options, bool flagged, std::uint64_t flagged_max)
    -> std::expected<CacheChoice, int>
{
    CacheChoice choice{.enabled = flagged, .max_bytes = flagged_max};
    if (options.cache->count() == 0)
    {
        // getenv is not thread-safe. The CLI reads the environment once on the
        // main thread. NOLINTNEXTLINE(concurrency-mt-unsafe)
        const char *const value = std::getenv("NESSO_CACHE");
        const std::string_view setting = value == nullptr ? std::string_view{} : std::string_view{value};
        if (!setting.empty() && setting != "1")
        {
            std::cerr << "NESSO_CACHE must be 1 or empty\n";
            return std::unexpected(2);
        }
        choice.enabled = setting == "1";
    }
    if (options.max_bytes->count() == 0)
    {
        // NOLINTNEXTLINE(concurrency-mt-unsafe)
        const char *const value = std::getenv("NESSO_CACHE_MAX_BYTES");
        if (value != nullptr && *value != '\0')
        {
            const auto parsed = ParsePositiveUint64(value);
            if (!parsed)
            {
                std::cerr << "NESSO_CACHE_MAX_BYTES must be a positive integer\n";
                return std::unexpected(2);
            }
            choice.max_bytes = *parsed;
        }
    }
    return choice;
}

static void AddArchiveLimits(CLI::App *command, nesso::parser::ArchiveLimits &limits)
{
    command->add_option("--archive-max-entry-bytes", limits.max_entry_bytes, "Maximum bytes of one archive entry")
        ->default_val(limits.max_entry_bytes)
        ->check(PositiveUint64());
    command->add_option("--archive-max-bytes", limits.max_total_bytes, "Maximum uncompressed bytes from one archive")
        ->default_val(limits.max_total_bytes)
        ->check(PositiveUint64());
    command->add_option("--archive-max-entries", limits.max_entries, "Maximum regular-file entries in one archive")
        ->default_val(limits.max_entries)
        ->check(PositiveUint64());
    command->add_option("--archive-max-ratio", limits.max_ratio, "Maximum uncompressed-to-archive size ratio")
        ->default_val(limits.max_ratio)
        ->check(PositiveUint64());
}

static constexpr const char *THREADS_HELP = "CPU budget N from 1 to 1024. Default and layout rules: docs/usage.md.";

static auto MakeThreadCountValidator() -> CLI::Validator
{
    return CLI::Validator{[](std::string &value) -> std::string
                          {
                              const auto parsed = ThreadCount::Parse(value);
                              if (!parsed)
                              {
                                  if (parsed.error() == ThreadCountError::OutOfRange)
                                  {
                                      return std::string{"must be an integer from 1 to 1024"};
                                  }
                                  return std::string{"must be a positive integer"};
                              }
                              return std::string{};
                          },
                          "THREADS", "integer from 1 to 1024"};
}

static void PrintThreadsEnvironmentError(ThreadCountError error)
{
    if (error == ThreadCountError::OutOfRange)
    {
        std::cerr << "NESSO_THREADS must be an integer from 1 to 1024\n";
        return;
    }
    std::cerr << "NESSO_THREADS must be a positive integer\n";
}

static constexpr const char *HELP_FOOTER = "Examples:\n"
                                           "  nesso grep \"database connection error\" app.log\n"
                                           "  nesso grep \"payment timeout\" app.log events.jsonl -k 5\n"
                                           "  nesso index -o corpus.nesso app.log\n"
                                           "  nesso search \"payment timeout\" -i corpus.nesso\n"
                                           "  nesso overview app.log --by new\n"
                                           "  nesso mcp   (experimental; started by an MCP client, see docs/usage.md)\n"
                                           "\n"
                                           "Exit codes: 0 matches printed or corpus written;\n"
                                           "1 nothing to search or index; 2 error.\n"
                                           "overview: 0 event types printed; 1 nothing to list; 2 error.\n"
                                           "mcp: 0 stdin closed; 2 usage error or I/O failure.";

namespace
{
struct TextOptions
{
    std::string query;
    std::string rejected_input;
    std::vector<std::string> files;
    std::string output;
    std::string index;
    size_t top_k = DEFAULT_TEXT_TOP_K;
    std::string model_dir;
    std::string json_field = "message";
    bool json_field_explicit = false;
    bool quiet = false;
    bool json = false;
    bool group = false;
    bool provisional = false;
    bool privacy = false;
    bool reveal_values = false;
    bool no_privacy = false;
    std::uint64_t session_memory = DEFAULT_SESSION_MEMORY_BYTES;
    std::size_t trace = 0;
    nesso::FieldFilter filter;
    const CLI::Option *provisional_opt = nullptr;
    size_t threads = 0;
    std::string mode = "auto";
    nesso::parser::ArchiveLimits grep_archive_limits{};
    nesso::parser::ArchiveLimits index_archive_limits{};
    size_t overview_top_k = DEFAULT_OVERVIEW_TOP_K;
    std::string order = "rare";
    nesso::parser::ArchiveLimits overview_archive_limits{};
    bool cache = false;
    std::uint64_t cache_max_bytes = nesso::core::DEFAULT_CACHE_MAX_BYTES;
};
} // namespace

static auto ParseSearchMode(std::string_view mode) -> SearchMode
{
    if (mode == "hybrid")
    {
        return SearchMode::Hybrid;
    }
    if (mode == "dense")
    {
        return SearchMode::Dense;
    }
    if (mode == "lexical")
    {
        return SearchMode::Lexical;
    }
    return SearchMode::Auto;
}

static auto ToPaths(const std::vector<std::string> &args) -> std::vector<std::filesystem::path>
{
    return {args.begin(), args.end()};
}

static auto ConfigFrom(const CLI::Option &model_dir_opt, const TextOptions &text, size_t threads,
                       const CacheChoice &cache = {}) -> Config
{
    Config config;
    if (!model_dir_opt.empty())
    {
        config.model_dir = text.model_dir;
    }
    config.threads = threads;
    config.cache = cache.enabled;
    config.cache_max_bytes = cache.max_bytes;
    return config;
}

static auto ThreadsFromEnvironment() -> std::expected<size_t, ThreadCountError>
{
    // getenv is not thread-safe. The CLI reads the environment once on the main
    // thread. NOLINTNEXTLINE(concurrency-mt-unsafe)
    const char *value = std::getenv("NESSO_THREADS");
    if (value == nullptr || std::string_view{value}.empty())
    {
        return 0;
    }
    const auto parsed = ThreadCount::Parse(value);
    if (!parsed)
    {
        return std::unexpected(parsed.error());
    }
    return parsed->Get();
}

static void ConfigureAppVersion(CLI::App &app, bool &verbose)
{
    app.add_flag("--verbose", verbose, "With --version, print the embedding session policy");
    app.set_version_flag("-V,--version",
                         [&verbose] -> std::string
                         {
                             const auto from_env = ThreadsFromEnvironment();
                             if (!from_env)
                             {
                                 PrintThreadsEnvironmentError(from_env.error());
                                 throw CLI::RuntimeError(2);
                             }
                             const size_t threads = *from_env;
                             std::string version{VERSION_TEXT};
                             if (verbose)
                             {
                                 version.push_back('\n');
                                 version += nesso::embed::SessionPolicyText(threads, nesso::embed::ReadMachine());
                             }
                             return version;
                         });
}

namespace
{
struct TextSubcommand
{
    CLI::App *cmd = nullptr;
    const CLI::Option *threads_opt = nullptr;
    const CLI::Option *model_dir_opt = nullptr;
    // Set on grep and index only. The braces let search and mcp omit it.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    CacheOptions cache{};
};
} // namespace

static auto AddGrepSubcommand(CLI::App &app, TextOptions &text) -> TextSubcommand
{
    auto *cmd = app.add_subcommand("grep", "Semantic search of text files. See docs/usage.md.");
    cmd->add_option("query", text.query, "Natural-language query")->required();
    cmd->add_option("files", text.files, TEXT_FILES_INPUT_HELP)
        ->required()
        ->expected(1, -1)
        ->check(InputFile(text.rejected_input));
    cmd->add_option("--json-field", text.json_field, "JSON object field to read")
        ->default_val("message")
        ->each([&text](const std::string &) -> void { text.json_field_explicit = true; });
    auto *top_k =
        cmd->add_option("-k,--top-k", text.top_k, "Maximum number of matches to return, or groups with --group")
            ->default_val(5)
            ->check(PositiveCount());
    cmd->add_flag("--no-progress,--quiet", text.quiet, NO_PROGRESS_HELP);
    cmd->add_flag("--json", text.json, "Print one JSON object per match");
    auto *group = cmd->add_flag("--group", text.group, "Print one row per masked dedup group");
    AddTraceOption(cmd, text.trace, top_k, group);
    AddFilterOptions(cmd, text.filter);
    AddPrivacyFlags(cmd, text.privacy, text.reveal_values);
    text.provisional_opt = cmd->add_flag("--provisional,!--no-provisional", text.provisional,
                                         "Show the running dense top-k while embedding. Default on a terminal");
    cmd->add_option("--mode", text.mode, "Ranking mode: auto, hybrid, dense, or lexical")
        ->default_val("auto")
        ->check(CLI::IsMember({"auto", "hybrid", "dense", "lexical"}));
    AddArchiveLimits(cmd, text.grep_archive_limits);
    return TextSubcommand{
        .cmd = cmd,
        .threads_opt = cmd->add_option("--threads", text.threads, THREADS_HELP)->check(MakeThreadCountValidator()),
        .model_dir_opt = cmd->add_option("--model-dir", text.model_dir, MODEL_DIR_HELP),
        .cache = AddCacheOptions(cmd, text.cache, text.cache_max_bytes)};
}

static auto AddIndexSubcommand(CLI::App &app, TextOptions &text) -> TextSubcommand
{
    auto *cmd = app.add_subcommand("index", "Embed text into a corpus file. See docs/usage.md.");
    cmd->add_option("-o,--output", text.output, "Corpus file to write. Default: the first FILE plus .nesso")
        ->check(CorpusOutput());
    cmd->add_option("files", text.files, TEXT_FILES_INPUT_HELP)
        ->required()
        ->expected(1, -1)
        ->check(InputFile(text.rejected_input));
    cmd->add_option("--json-field", text.json_field, "JSON object field to read")
        ->default_val("message")
        ->each([&text](const std::string &) -> void { text.json_field_explicit = true; });
    cmd->add_flag("--no-progress,--quiet", text.quiet, NO_PROGRESS_HELP);
    AddArchiveLimits(cmd, text.index_archive_limits);
    return TextSubcommand{
        .cmd = cmd,
        .threads_opt = cmd->add_option("--threads", text.threads, THREADS_HELP)->check(MakeThreadCountValidator()),
        .model_dir_opt = cmd->add_option("--model-dir", text.model_dir, MODEL_DIR_HELP),
        .cache = AddCacheOptions(cmd, text.cache, text.cache_max_bytes)};
}

static auto AddSearchSubcommand(CLI::App &app, TextOptions &text) -> TextSubcommand
{
    auto *cmd = app.add_subcommand("search", "Semantic search of a corpus file. Prints matches only.");
    cmd->add_option("query", text.query, "Natural-language query")->required();
    cmd->add_option("-i,--index", text.index, "Corpus file to search")->required()->check(CLI::ExistingFile);
    auto *top_k =
        cmd->add_option("-k,--top-k", text.top_k, "Maximum number of matches to return, or groups with --group")
            ->default_val(5)
            ->check(PositiveCount());
    cmd->add_flag("--json", text.json, "Print one JSON object per match");
    auto *group = cmd->add_flag("--group", text.group, "Print one row per masked dedup group");
    AddTraceOption(cmd, text.trace, top_k, group);
    AddFilterOptions(cmd, text.filter);
    AddPrivacyFlags(cmd, text.privacy, text.reveal_values);
    cmd->add_option("--mode", text.mode, "Ranking mode: auto, hybrid, dense, or lexical")
        ->default_val("auto")
        ->check(CLI::IsMember({"auto", "hybrid", "dense", "lexical"}));
    return TextSubcommand{
        .cmd = cmd,
        .threads_opt = cmd->add_option("--threads", text.threads, THREADS_HELP)->check(MakeThreadCountValidator()),
        .model_dir_opt = cmd->add_option("--model-dir", text.model_dir, MODEL_DIR_HELP)};
}

// No model is loaded, so there is no --model-dir or --threads.
static auto AddOverviewSubcommand(CLI::App &app, TextOptions &text) -> CLI::App *
{
    auto *cmd = app.add_subcommand("overview", "List rare or new event types of text files. No model is loaded.");
    cmd->add_option("files", text.files, TEXT_FILES_HELP)
        ->required()
        ->expected(1, -1)
        ->check(InputFile(text.rejected_input));
    cmd->add_option("--json-field", text.json_field, "JSON object field to read")
        ->default_val("message")
        ->each([&text](const std::string &) -> void { text.json_field_explicit = true; });
    cmd->add_option("-k,--top-k", text.overview_top_k, "Maximum number of event types to list")
        ->default_val(DEFAULT_OVERVIEW_TOP_K)
        ->check(PositiveCount());
    cmd->add_flag("--json", text.json, "Print one JSON object per event type");
    cmd->add_option("--by", text.order, "Order: rare (fewest lines first) or new (latest first appearance first)")
        ->default_val("rare")
        ->check(CLI::IsMember({"rare", "new"}));
    AddPrivacyFlags(cmd, text.privacy, text.reveal_values);
    AddArchiveLimits(cmd, text.overview_archive_limits);
    return cmd;
}

// Process-level options only. The query and the files come with each tool call.
static auto AddMcpSubcommand(CLI::App &app, TextOptions &text) -> TextSubcommand
{
    auto *cmd = app.add_subcommand("mcp", "Experimental: serve tools over MCP on stdin and stdout. See docs/usage.md.");
    cmd->add_flag("--no-privacy", text.no_privacy,
                  "Print variable values in tool results unless a call passes privacy: true");
    cmd->add_option("--session-memory", text.session_memory, SESSION_MEMORY_HELP)->check(Uint64());
    return TextSubcommand{
        .cmd = cmd,
        .threads_opt = cmd->add_option("--threads", text.threads, THREADS_HELP)->check(MakeThreadCountValidator()),
        .model_dir_opt = cmd->add_option("--model-dir", text.model_dir, MODEL_DIR_HELP)};
}

static auto MakeOverviewCommand(const TextOptions &text) -> ParsedCommand
{
    return ParsedCommand{.config = Config{},
                         .request =
                             OverviewCommand{.request = OverviewRequest{.files = ToPaths(text.files),
                                                                        .top_k = text.overview_top_k,
                                                                        .json_field = text.json_field,
                                                                        .json_field_explicit = text.json_field_explicit,
                                                                        .order = text.order == "new" ? EventOrder::New
                                                                                                     : EventOrder::Rare,
                                                                        .archive_limits = text.overview_archive_limits,
                                                                        .max_types = DEFAULT_MAX_EVENT_TYPES,
                                                                        .filter = {}},
                                             .json = text.json,
                                             .values = ValueDisplayFor(text.privacy, text.reveal_values)}};
}

static auto ResolveThreads(const CLI::Option &threads_opt, size_t flagged) -> std::expected<size_t, int>
{
    if (!threads_opt.empty())
    {
        return flagged;
    }
    const auto from_env = ThreadsFromEnvironment();
    if (!from_env)
    {
        PrintThreadsEnvironmentError(from_env.error());
        return std::unexpected(2);
    }
    return *from_env;
}

static auto MakeParsedCommand(const CLI::App &grep_cmd, const CLI::App &index_cmd, const CLI::Option &model_dir_opt,
                              const TextOptions &text, size_t threads, const CacheChoice &cache) -> ParsedCommand
{
    if (grep_cmd.parsed())
    {
        std::optional<bool> provisional;
        if (text.provisional_opt->count() > 0)
        {
            provisional = text.provisional;
        }
        return ParsedCommand{.config = ConfigFrom(model_dir_opt, text, threads, cache),
                             .request =
                                 GrepCommand{.request = GrepRequest{.query = text.query,
                                                                    .files = ToPaths(text.files),
                                                                    .top_k = text.top_k,
                                                                    .json_field = text.json_field,
                                                                    .json_field_explicit = text.json_field_explicit,
                                                                    .progress = !text.quiet,
                                                                    .json = text.json,
                                                                    .mode = ParseSearchMode(text.mode),
                                                                    .group = text.group,
                                                                    .trace = text.trace,
                                                                    .archive_limits = text.grep_archive_limits,
                                                                    .observer = nullptr,
                                                                    .filter = text.filter},
                                             .provisional = provisional,
                                             .values = ValueDisplayFor(text.privacy, text.reveal_values)}};
    }
    if (index_cmd.parsed())
    {
        return ParsedCommand{.config = ConfigFrom(model_dir_opt, text, threads, cache),
                             .request = IndexRequest{.files = ToPaths(text.files),
                                                     .output = text.output,
                                                     .json_field = text.json_field,
                                                     .json_field_explicit = text.json_field_explicit,
                                                     .progress = !text.quiet,
                                                     .archive_limits = text.index_archive_limits}};
    }
    return ParsedCommand{.config = ConfigFrom(model_dir_opt, text, threads),
                         .request = SearchCommand{.request = SearchRequest{.query = text.query,
                                                                           .index = text.index,
                                                                           .top_k = text.top_k,
                                                                           .json = text.json,
                                                                           .mode = ParseSearchMode(text.mode),
                                                                           .group = text.group,
                                                                           .trace = text.trace,
                                                                           .filter = text.filter},
                                                  .values = ValueDisplayFor(text.privacy, text.reveal_values)}};
}

// Parses the command line. Returns the exit code when parsing ends the run: 0 after --help or --version,
// 2 after a usage error, which is reported on stderr.
// The commands whose file operands may be left out to read stdin.
static constexpr std::array<std::string_view, 2> IMPLICIT_STDIN_COMMANDS{"grep", "index"};

// The file operands of `grep` and `index` stay required while parsing, so an
// option with an optional value (`--trace`) or several values never takes a
// file name. Help is printed after parsing stops, so it says they are optional.
static void ShowFilesOptional(const CLI::App &app)
{
    for (const std::string_view name : IMPLICIT_STDIN_COMMANDS)
    {
        app.get_subcommand(std::string{name})->get_option("files")->required(false);
    }
}

// True when `command` is `grep` or `index` and the file operands are the only
// required argument that is missing.
static auto MissingOnlyFiles(const CLI::App &command) -> bool
{
    if (!std::ranges::contains(IMPLICIT_STDIN_COMMANDS, command.get_name()))
    {
        return false;
    }
    const std::vector<const CLI::Option *> options =
        command.get_options([](const CLI::Option *option) -> bool { return option->get_required(); });
    return std::ranges::all_of(options, [](const CLI::Option *option) -> bool
                               { return option->get_name() == "files" ? option->count() == 0 : option->count() > 0; });
}

// Parses `args`. Returns the exit code when no command should run, or
// `IMPLICIT_STDIN` when `grep` or `index` lacks only its file operands.
static constexpr int IMPLICIT_STDIN = -1;

static auto ParseArguments(CLI::App &app, std::span<char *const> args, const std::string &rejected_input)
    -> std::optional<int>
{
    try
    {
        app.parse(static_cast<int>(args.size()), args.data());
    }
    catch (const CLI::ValidationError &error)
    {
        if (!rejected_input.empty())
        {
            return ReportRejectedInput(rejected_input, args);
        }
        return app.exit(error) == 0 ? 0 : 2;
    }
    catch (const CLI::RequiredError &error)
    {
        if (app.get_subcommands().empty())
        {
            return ReportCommandProblem(app, args);
        }
        if (MissingOnlyFiles(*app.get_subcommands().front()))
        {
            return IMPLICIT_STDIN;
        }
        return app.exit(error) == 0 ? 0 : 2;
    }
    catch (const CLI::ParseError &error)
    {
        ShowFilesOptional(app);
        return app.exit(error) == 0 ? 0 : 2;
    }
    return std::nullopt;
}

auto ParseCommandLine(int argc, char **argv) -> std::expected<ParsedCommand, int>
{
    return ParseCommandLine(argc, argv, ::isatty(STDIN_FILENO) != 0);
}

static constexpr const char *STDIN_OUTPUT_MESSAGE = "--output is required when the input is stdin\n"
                                                    "Run with --help for more information.\n";

// `index` with no `-o` writes `<first FILE>.nesso` next to that FILE. A
// directory gives its own name (`logs/` gives `logs.nesso`), `.` the name of
// the directory it is. Empty for stdin and for a root, which have no name.
static auto DefaultCorpusOutput(const std::string &first) -> std::string
{
    if (first == "-")
    {
        return {};
    }
    // `logs/` and `logs` name the same directory.
    const auto named = [](const std::filesystem::path &path) -> std::filesystem::path
    { return path.has_filename() ? path : path.parent_path(); };
    std::filesystem::path path = named(std::filesystem::path{first}.lexically_normal());
    if (path.empty() || path.filename() == "." || path.filename() == "..")
    {
        std::error_code error;
        path = named(std::filesystem::absolute(path.empty() ? "." : path, error).lexically_normal());
        if (error)
        {
            return {};
        }
    }
    if (!path.has_filename() || path == path.root_path())
    {
        return {};
    }
    path += ".nesso";
    return path.string();
}

// One parse of `args`. Fails with `IMPLICIT_STDIN` when `grep` or `index`
// lacks only its file operands.
static auto ParseOnce(std::span<char *const> args) -> std::expected<ParsedCommand, int>
{
    const auto argc = static_cast<int>(args.size());
    TextOptions text;
    CLI::App app{"Nesso - local semantic search for unstructured text"};
    bool verbose = false;
    for (int index = 1; index < argc; ++index)
    {
        if (std::string_view{args[static_cast<std::size_t>(index)]} == "--verbose")
        {
            verbose = true;
        }
    }
    ConfigureAppVersion(app, verbose);
    app.get_formatter()->enable_footer_formatting(false);
    app.footer(HELP_FOOTER);
    app.require_subcommand(1);

    const TextSubcommand grep = AddGrepSubcommand(app, text);
    const TextSubcommand index = AddIndexSubcommand(app, text);
    const TextSubcommand search = AddSearchSubcommand(app, text);
    const CLI::App *overview = AddOverviewSubcommand(app, text);
    const TextSubcommand mcp = AddMcpSubcommand(app, text);

    if (const std::optional<int> code = ParseArguments(app, args, text.rejected_input))
    {
        return std::unexpected(*code);
    }
    if (overview->parsed())
    {
        return MakeOverviewCommand(text);
    }

    if (index.cmd->parsed() && text.output.empty())
    {
        text.output = DefaultCorpusOutput(text.files.front());
        if (text.output.empty())
        {
            std::cerr << (text.files.front() == "-" ? STDIN_OUTPUT_MESSAGE : "--output is required for this input\n");
            return std::unexpected(2);
        }
    }

    if (text.trace != 0 && text.provisional && grep.cmd->parsed())
    {
        std::cerr << "--trace excludes --provisional\n";
        return std::unexpected(2);
    }

    const CLI::Option *threads_opt = grep.threads_opt;
    const CLI::Option *model_dir_opt = grep.model_dir_opt;
    if (index.cmd->parsed())
    {
        threads_opt = index.threads_opt;
        model_dir_opt = index.model_dir_opt;
    }
    else if (search.cmd->parsed())
    {
        threads_opt = search.threads_opt;
        model_dir_opt = search.model_dir_opt;
    }
    else if (mcp.cmd->parsed())
    {
        threads_opt = mcp.threads_opt;
        model_dir_opt = mcp.model_dir_opt;
    }

    const auto threads = ResolveThreads(*threads_opt, text.threads);
    if (!threads)
    {
        return std::unexpected(threads.error());
    }
    if (mcp.cmd->parsed())
    {
        return ParsedCommand{.config = ConfigFrom(*model_dir_opt, text, *threads),
                             .request = McpCommand{.privacy = !text.no_privacy, .session_memory = text.session_memory}};
    }
    // Only grep and index read the cache settings. search, overview, and mcp
    // never use the cache and ignore NESSO_CACHE and NESSO_CACHE_MAX_BYTES.
    CacheChoice cache;
    if (grep.cmd->parsed() || index.cmd->parsed())
    {
        const bool on_grep = grep.cmd->parsed();
        const auto resolved = ResolveCache(on_grep ? grep.cache : index.cache, text.cache, text.cache_max_bytes);
        if (!resolved)
        {
            return std::unexpected(resolved.error());
        }
        cache = *resolved;
    }
    return MakeParsedCommand(*grep.cmd, *index.cmd, *model_dir_opt, text, *threads, cache);
}

auto ParseCommandLine(int argc, char **argv, bool stdin_is_terminal) -> std::expected<ParsedCommand, int>
{
    const std::span<char *const> args{argv, static_cast<std::size_t>(argc)};
    auto parsed = ParseOnce(args);
    if (parsed || parsed.error() != IMPLICIT_STDIN)
    {
        return parsed;
    }
    // `grep` and `index` with no file operand read stdin as `-` when it is not
    // a terminal (ADR 0009, implicit stdin), so a line keeps its `-:` prefix.
    if (stdin_is_terminal)
    {
        std::cerr << NO_INPUT_MESSAGE;
        return std::unexpected(2);
    }
    std::string dash{"-"};
    std::vector<char *> with_stdin{args.begin(), args.end()};
    with_stdin.push_back(dash.data());
    parsed = ParseOnce(with_stdin);
    if (!parsed && parsed.error() == IMPLICIT_STDIN)
    {
        return std::unexpected(2);
    }
    return parsed;
}

auto SubcommandOptionNames(std::string_view subcommand) -> std::vector<std::string>
{
    TextOptions text;
    CLI::App app;
    const TextSubcommand grep = AddGrepSubcommand(app, text);
    const TextSubcommand index = AddIndexSubcommand(app, text);
    const CLI::App *command = nullptr;
    if (subcommand == "grep")
    {
        command = grep.cmd;
    }
    else if (subcommand == "index")
    {
        command = index.cmd;
    }
    std::vector<std::string> names;
    if (command == nullptr)
    {
        return names;
    }
    for (const CLI::Option *option : command->get_options())
    {
        std::string name = option->get_name();
        if (option != command->get_help_ptr() && name != "--help")
        {
            names.push_back(std::move(name));
        }
    }
    return names;
}

} // namespace nesso::cli
