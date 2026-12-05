// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <core/embedding_cache.hpp>

#include <core/sha256.hpp>
#include <platform/file.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/random.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace nesso::core
{

namespace
{
constexpr std::array<std::byte, 4> SEGMENT_MAGIC{std::byte{'N'}, std::byte{'E'}, std::byte{'C'}, std::byte{'S'}};
constexpr std::size_t FORMAT_OFFSET = 4;
constexpr std::size_t DIMENSIONS_OFFSET = 8;
constexpr std::size_t ENTRY_SIZE_OFFSET = 12;
constexpr std::size_t COUNT_OFFSET = 16;
constexpr std::size_t NAMESPACE_OFFSET = 24;
constexpr std::size_t HEADER_CHECK_OFFSET = 56;
constexpr std::size_t VECTOR_OFFSET = SEGMENT_KEY_BYTES;
constexpr std::size_t ENTRY_CHECK_OFFSET = SEGMENT_ENTRY_BYTES - SEGMENT_CHECK_BYTES;
constexpr std::size_t BITS_PER_BYTE = 8;
constexpr std::size_t SEGMENT_NAME_HEX = 16;
constexpr std::string_view SEGMENT_PREFIX = "seg-";
constexpr std::string_view SEGMENT_SUFFIX = ".nec";
// Entries copied into one write call.
constexpr std::size_t WRITE_CHUNK_ENTRIES = 640;
} // namespace

static void StoreLittle(std::span<std::byte> out, std::uint64_t value)
{
    for (std::byte &byte : out)
    {
        byte = static_cast<std::byte>(value & 0xffU);
        value >>= BITS_PER_BYTE;
    }
}

static auto LoadLittle(std::span<const std::byte> bytes) -> std::uint64_t
{
    std::uint64_t value = 0;
    std::size_t shift = 0;
    for (const std::byte byte : bytes)
    {
        value |= std::to_integer<std::uint64_t>(byte) << shift;
        shift += BITS_PER_BYTE;
    }
    return value;
}

// First SEGMENT_CHECK_BYTES of the SHA-256 of `bytes`.
static auto ShortCheck(std::span<const std::byte> bytes) -> std::array<std::byte, SEGMENT_CHECK_BYTES>
{
    const Sha256Digest digest = ComputeSha256(bytes);
    std::array<std::byte, SEGMENT_CHECK_BYTES> check{};
    std::ranges::transform(std::span{digest}.first<SEGMENT_CHECK_BYTES>(), check.begin(),
                           [](std::uint8_t value) -> std::byte { return static_cast<std::byte>(value); });
    return check;
}

static auto SameBytes(std::span<const std::byte> left, std::span<const std::byte> right) -> bool
{
    return std::ranges::equal(left, right);
}

static auto CompareKeys(std::span<const std::byte> left, std::span<const std::byte> right) -> int
{
    return std::memcmp(left.data(), right.data(), SEGMENT_KEY_BYTES);
}

auto CacheKeyOf(std::string_view message) -> CacheKey
{
    return ComputeSha256(std::as_bytes(std::span{message.data(), message.size()}));
}

auto EncodeSegmentEntry(const CacheKey &key, ConstCacheVector vector) -> SegmentEntry
{
    SegmentEntry entry{};
    const std::span<std::byte> bytes{entry};
    std::ranges::copy(std::as_bytes(std::span{key}), bytes.begin());
    for (std::size_t index = 0; index < CACHE_DIMENSIONS; ++index)
    {
        StoreLittle(bytes.subspan(VECTOR_OFFSET + (index * sizeof(float)), sizeof(float)),
                    std::bit_cast<std::uint32_t>(vector[index]));
    }
    std::ranges::copy(ShortCheck(bytes.first(ENTRY_CHECK_OFFSET)), bytes.subspan(ENTRY_CHECK_OFFSET).begin());
    return entry;
}

auto EncodeSegmentHeader(const Sha256Digest &name_space, std::uint64_t count)
    -> std::array<std::byte, SEGMENT_HEADER_BYTES>
{
    std::array<std::byte, SEGMENT_HEADER_BYTES> header{};
    const std::span<std::byte> bytes{header};
    std::ranges::copy(SEGMENT_MAGIC, bytes.begin());
    StoreLittle(bytes.subspan(FORMAT_OFFSET, sizeof(std::uint32_t)), SEGMENT_FORMAT);
    StoreLittle(bytes.subspan(DIMENSIONS_OFFSET, sizeof(std::uint32_t)), CACHE_DIMENSIONS);
    StoreLittle(bytes.subspan(ENTRY_SIZE_OFFSET, sizeof(std::uint32_t)), SEGMENT_ENTRY_BYTES);
    StoreLittle(bytes.subspan(COUNT_OFFSET, sizeof(std::uint64_t)), count);
    std::ranges::copy(std::as_bytes(std::span{name_space}), bytes.subspan(NAMESPACE_OFFSET).begin());
    std::ranges::copy(ShortCheck(bytes.first(HEADER_CHECK_OFFSET)), bytes.subspan(HEADER_CHECK_OFFSET).begin());
    return header;
}

auto EncodeSegment(const Sha256Digest &name_space, std::span<const SegmentEntryView> entries) -> std::vector<std::byte>
{
    const auto header = EncodeSegmentHeader(name_space, entries.size());
    std::vector<std::byte> bytes(header.begin(), header.end());
    bytes.reserve(SEGMENT_HEADER_BYTES + (entries.size() * SEGMENT_ENTRY_BYTES));
    for (const SegmentEntryView entry : entries)
    {
        bytes.insert(bytes.end(), entry.begin(), entry.end());
    }
    return bytes;
}

auto SegmentEntryIntact(SegmentEntryView entry) -> bool
{
    return SameBytes(ShortCheck(entry.first(ENTRY_CHECK_OFFSET)), entry.subspan(ENTRY_CHECK_OFFSET));
}

auto SegmentView::Parse(std::span<const std::byte> bytes, const Sha256Digest &name_space, std::uint64_t max_entries)
    -> std::expected<SegmentView, SegmentError>
{
    if (bytes.size() < SEGMENT_HEADER_BYTES)
    {
        return std::unexpected(SegmentError::BadSize);
    }
    const auto field = [bytes](std::size_t offset, std::size_t size) -> std::uint64_t
    { return LoadLittle(bytes.subspan(offset, size)); };
    if (!SameBytes(bytes.first(SEGMENT_MAGIC.size()), SEGMENT_MAGIC))
    {
        return std::unexpected(SegmentError::BadMagic);
    }
    if (field(FORMAT_OFFSET, sizeof(std::uint32_t)) != SEGMENT_FORMAT)
    {
        return std::unexpected(SegmentError::BadFormat);
    }
    if (field(DIMENSIONS_OFFSET, sizeof(std::uint32_t)) != CACHE_DIMENSIONS)
    {
        return std::unexpected(SegmentError::BadDimensions);
    }
    if (field(ENTRY_SIZE_OFFSET, sizeof(std::uint32_t)) != SEGMENT_ENTRY_BYTES)
    {
        return std::unexpected(SegmentError::BadEntrySize);
    }
    const std::uint64_t count = field(COUNT_OFFSET, sizeof(std::uint64_t));
    if (count == 0 || count > max_entries)
    {
        return std::unexpected(SegmentError::BadCount);
    }
    if (!SameBytes(bytes.subspan(NAMESPACE_OFFSET, name_space.size()), std::as_bytes(std::span{name_space})))
    {
        return std::unexpected(SegmentError::NamespaceMismatch);
    }
    if (!SameBytes(ShortCheck(bytes.first(HEADER_CHECK_OFFSET)),
                   bytes.subspan(HEADER_CHECK_OFFSET, SEGMENT_CHECK_BYTES)))
    {
        return std::unexpected(SegmentError::BadHeaderCheck);
    }
    const std::size_t body = bytes.size() - SEGMENT_HEADER_BYTES;
    if (body % SEGMENT_ENTRY_BYTES != 0 || body / SEGMENT_ENTRY_BYTES != count)
    {
        return std::unexpected(SegmentError::BadSize);
    }
    SegmentView view;
    view.entries_ = bytes.subspan(SEGMENT_HEADER_BYTES);
    view.count_ = count;
    return view;
}

auto SegmentView::Entry(std::uint64_t index) const -> SegmentEntryView
{
    return entries_.subspan(index * SEGMENT_ENTRY_BYTES).first<SEGMENT_ENTRY_BYTES>();
}

auto SegmentView::Find(const CacheKey &key, CacheVector out) const -> SegmentFind
{
    const std::span<const std::byte> wanted = std::as_bytes(std::span{key});
    std::uint64_t low = 0;
    std::uint64_t high = count_;
    // Keys already read bound the next one, so out-of-order keys on the search
    // path are caught.
    std::optional<SegmentEntryView> lower;
    std::optional<SegmentEntryView> upper;
    while (low < high)
    {
        const std::uint64_t middle = low + ((high - low) / 2);
        const SegmentEntryView entry = Entry(middle);
        if ((lower && CompareKeys(entry, *lower) <= 0) || (upper && CompareKeys(entry, *upper) >= 0))
        {
            return SegmentFind::Corrupt;
        }
        const int order = CompareKeys(wanted, entry);
        if (order == 0)
        {
            if (!SegmentEntryIntact(entry))
            {
                return SegmentFind::Corrupt;
            }
            for (std::size_t index = 0; index < CACHE_DIMENSIONS; ++index)
            {
                const auto bits = static_cast<std::uint32_t>(
                    LoadLittle(entry.subspan(VECTOR_OFFSET + (index * sizeof(float)), sizeof(float))));
                out[index] = std::bit_cast<float>(bits);
            }
            return SegmentFind::Hit;
        }
        if (order < 0)
        {
            high = middle;
            upper = entry;
        }
        else
        {
            low = middle + 1;
            lower = entry;
        }
    }
    return SegmentFind::Miss;
}

auto SegmentView::Verify() const -> bool
{
    for (std::uint64_t index = 0; index < count_; ++index)
    {
        if (!SegmentEntryIntact(Entry(index)) || (index > 0 && CompareKeys(Entry(index - 1), Entry(index)) >= 0))
        {
            return false;
        }
    }
    return true;
}

auto IsSegmentName(std::string_view name) noexcept -> bool
{
    if (name.size() != SEGMENT_PREFIX.size() + SEGMENT_NAME_HEX + SEGMENT_SUFFIX.size() ||
        !name.starts_with(SEGMENT_PREFIX) || !name.ends_with(SEGMENT_SUFFIX))
    {
        return false;
    }
    return std::ranges::all_of(name.substr(SEGMENT_PREFIX.size(), SEGMENT_NAME_HEX), [](char digit) -> bool
                               { return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'); });
}

static auto WriteAll(int file_descriptor, std::span<const std::byte> bytes) -> bool
{
    while (!bytes.empty())
    {
        const auto written = ::write(file_descriptor, bytes.data(), bytes.size());
        if (written < 0 && errno == EINTR)
        {
            continue;
        }
        if (written <= 0)
        {
            return false;
        }
        bytes = bytes.subspan(static_cast<std::size_t>(written));
    }
    return true;
}

static auto WriteSegmentFile(int file_descriptor, const Sha256Digest &name_space,
                             std::span<const SegmentEntryView> entries) -> bool
{
    if (!WriteAll(file_descriptor, EncodeSegmentHeader(name_space, entries.size())))
    {
        return false;
    }
    std::vector<std::byte> chunk;
    chunk.reserve(WRITE_CHUNK_ENTRIES * SEGMENT_ENTRY_BYTES);
    for (const SegmentEntryView entry : entries)
    {
        chunk.insert(chunk.end(), entry.begin(), entry.end());
        if (chunk.size() == chunk.capacity())
        {
            if (!WriteAll(file_descriptor, chunk))
            {
                return false;
            }
            chunk.clear();
        }
    }
    return WriteAll(file_descriptor, chunk);
}

auto PublishSegment(const std::filesystem::path &directory, const Sha256Digest &name_space,
                    std::span<const SegmentEntryView> entries)
    -> std::expected<std::filesystem::path, nesso::platform::FileError>
{
    std::array<std::uint8_t, SEGMENT_NAME_HEX / 2> random{};
    if (entries.empty() || std::cmp_not_equal(::getrandom(random.data(), random.size(), 0), random.size()))
    {
        return std::unexpected(nesso::platform::FileError::WriteFailure);
    }
    constexpr std::string_view digits = "0123456789abcdef";
    constexpr unsigned nibble = 4;
    std::string hex;
    for (const std::uint8_t value : random)
    {
        hex.push_back(digits[value >> nibble]);
        hex.push_back(digits[value & 0x0fU]);
    }
    const std::filesystem::path temporary = directory / (".seg-" + hex + ".tmp");
    std::filesystem::path destination = directory / (std::string{SEGMENT_PREFIX} + hex + std::string{SEGMENT_SUFFIX});
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg, hicpp-vararg)
    const int file_descriptor = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file_descriptor < 0)
    {
        return std::unexpected(nesso::platform::FileError::OpenFailure);
    }
    const bool written = WriteSegmentFile(file_descriptor, name_space, entries);
    const bool closed = ::close(file_descriptor) == 0;
    if (!written || !closed || !nesso::platform::ReplaceFileAtomically(temporary, destination))
    {
        static_cast<void>(::unlink(temporary.c_str()));
        return std::unexpected(nesso::platform::FileError::WriteFailure);
    }
    return destination;
}

static auto ProblemText(CacheProblem problem) -> std::string_view
{
    switch (problem)
    {
    case CacheProblem::NoLocation:
        return "Warning: neither XDG_CACHE_HOME nor HOME is set, so the embedding cache is off for this run.";
    case CacheProblem::CannotCreate:
        return "Warning: the embedding cache directory cannot be created, so the cache is off for this run.";
    case CacheProblem::NotDirectory:
        return "Warning: the embedding cache path is not a directory, so the cache is off for this run.";
    case CacheProblem::WrongOwner:
        return "Warning: the embedding cache directory belongs to another user, so the cache is off for this run.";
    case CacheProblem::OpenMode:
        return "Warning: the embedding cache directory is writable by group or others, so the cache is off for "
               "this run.";
    case CacheProblem::WriteFailed:
        return "Warning: cannot write to the embedding cache; nothing more is stored this run.";
    case CacheProblem::DamagedSegment:
        return "Warning: removed a damaged embedding cache file.";
    }
    std::unreachable();
}

void EmbeddingCache::Report(CacheProblem problem)
{
    if (std::ranges::find(problems_, problem) != problems_.end())
    {
        return;
    }
    problems_.push_back(problem);
    if (options_.warnings != nullptr)
    {
        const std::string line = std::string{ProblemText(problem)} + '\n';
        static_cast<void>(std::fputs(line.c_str(), options_.warnings));
    }
}

// Creates the missing parents of the cache root, such as $XDG_CACHE_HOME
// itself, with mode 0700. Their owner and mode are the user's business.
static void CreateParents(const std::filesystem::path &root)
{
    std::vector<std::filesystem::path> missing;
    for (std::filesystem::path parent = root.parent_path(); !parent.empty() && parent != parent.parent_path();
         parent = parent.parent_path())
    {
        struct stat status{};
        if (::stat(parent.c_str(), &status) == 0)
        {
            break;
        }
        missing.push_back(parent);
    }
    std::ranges::reverse(missing);
    for (const std::filesystem::path &parent : missing)
    {
        static_cast<void>(::mkdir(parent.c_str(), 0700));
    }
}

// Creates `path` with mode 0700 when it is missing. A directory another user
// owns, or that group or others can write, is not used (ADR 0020).
static auto EnsurePrivateDirectory(const std::filesystem::path &path, std::uint32_t owner)
    -> std::optional<CacheProblem>
{
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0)
    {
        if (::mkdir(path.c_str(), 0700) != 0 && errno != EEXIST)
        {
            return CacheProblem::CannotCreate;
        }
        if (::stat(path.c_str(), &status) != 0)
        {
            return CacheProblem::CannotCreate;
        }
    }
    if (!S_ISDIR(status.st_mode))
    {
        return CacheProblem::NotDirectory;
    }
    if (status.st_uid != owner)
    {
        return CacheProblem::WrongOwner;
    }
    constexpr unsigned shared_write = static_cast<unsigned>(S_IWGRP) | static_cast<unsigned>(S_IWOTH);
    if ((status.st_mode & shared_write) != 0U)
    {
        return CacheProblem::OpenMode;
    }
    return std::nullopt;
}

auto ResolveCacheRoot(const CacheRootEnvironment &environment) -> std::optional<std::filesystem::path>
{
    // The XDG base directory rules ignore a relative path.
    if (environment.xdg_cache_home.starts_with('/'))
    {
        return std::filesystem::path{environment.xdg_cache_home} / "nesso";
    }
    if (!environment.home.empty())
    {
        return std::filesystem::path{environment.home} / ".cache" / "nesso";
    }
    return std::nullopt;
}

auto EmbeddingCache::Open(EmbeddingCacheOptions options) -> std::expected<EmbeddingCache, CacheProblem>
{
    EmbeddingCache cache{std::move(options)};
    const std::filesystem::path &root = cache.options_.root;
    if (root.empty())
    {
        cache.Report(CacheProblem::NoLocation);
        return std::unexpected(CacheProblem::NoLocation);
    }
    const std::uint32_t owner = cache.options_.owner.value_or(::geteuid());
    const std::filesystem::path embeddings = root / "embeddings";
    const std::filesystem::path versioned = embeddings / ("v" + std::to_string(SEGMENT_FORMAT));
    const std::filesystem::path directory = versioned / HexSha256(cache.options_.name_space);
    CreateParents(root);
    for (const std::filesystem::path &path : {root, embeddings, versioned, directory})
    {
        if (const auto problem = EnsurePrivateDirectory(path, owner))
        {
            cache.Report(*problem);
            return std::unexpected(*problem);
        }
    }
    cache.versioned_ = versioned;
    cache.directory_ = directory;
    cache.LoadSegments();
    return cache;
}

void EmbeddingCache::LoadSegments()
{
    std::vector<std::filesystem::path> names;
    std::error_code error;
    for (const auto &item : std::filesystem::directory_iterator(directory_, error))
    {
        if (IsSegmentName(item.path().filename().string()))
        {
            names.push_back(item.path());
        }
    }
    // A fixed scan order, so a key found in two segments is read from the same one.
    std::ranges::sort(names);
    for (std::filesystem::path &path : names)
    {
        auto file = nesso::platform::MappedFile::Open(path);
        if (!file)
        {
            continue;
        }
        const auto view = SegmentView::Parse(file->Bytes(), options_.name_space, options_.max_segment_entries);
        if (!view)
        {
            static_cast<void>(::unlink(path.c_str()));
            Report(CacheProblem::DamagedSegment);
            continue;
        }
        segments_.push_back(Segment{.path = std::move(path), .file = std::move(*file), .view = *view});
    }
}

void EmbeddingCache::DropSegment(std::size_t index)
{
    // Other readers keep their mapping. Unlinking an immutable file is atomic.
    static_cast<void>(::unlink(segments_[index].path.c_str()));
    segments_.erase(segments_.begin() + static_cast<std::ptrdiff_t>(index));
    Report(CacheProblem::DamagedSegment);
}

auto EmbeddingCache::Lookup(const CacheKey &key, CacheVector out) -> bool
{
    std::size_t index = 0;
    while (index < segments_.size())
    {
        const SegmentFind found = segments_[index].view.Find(key, out);
        if (found == SegmentFind::Hit)
        {
            segments_[index].used = true;
            return true;
        }
        if (found == SegmentFind::Corrupt)
        {
            DropSegment(index);
            continue;
        }
        ++index;
    }
    return false;
}

auto EmbeddingCache::Present(const CacheKey &key) -> bool
{
    std::array<float, CACHE_DIMENSIONS> scratch{};
    return Lookup(key, scratch);
}

void EmbeddingCache::Store(const CacheKey &key, ConstCacheVector vector)
{
    if (!writable_)
    {
        return;
    }
    buffer_.push_back(EncodeSegmentEntry(key, vector));
    if (buffer_.size() >= options_.max_segment_entries)
    {
        Flush();
    }
}

static auto KeyOf(SegmentEntryView entry) -> CacheKey
{
    CacheKey key{};
    std::ranges::transform(entry.first<SEGMENT_KEY_BYTES>(), key.begin(),
                           [](std::byte value) -> std::uint8_t { return std::to_integer<std::uint8_t>(value); });
    return key;
}

static auto EntryBefore(SegmentEntryView left, SegmentEntryView right) -> bool { return CompareKeys(left, right) < 0; }

static auto SameKey(SegmentEntryView left, SegmentEntryView right) -> bool { return CompareKeys(left, right) == 0; }

void EmbeddingCache::Flush()
{
    if (buffer_.empty())
    {
        return;
    }
    std::vector<SegmentEntryView> entries(buffer_.begin(), buffer_.end());
    std::ranges::stable_sort(entries, EntryBefore);
    const auto duplicates = std::ranges::unique(entries, SameKey);
    entries.erase(duplicates.begin(), duplicates.end());
    std::erase_if(entries, [this](SegmentEntryView entry) -> bool { return Present(KeyOf(entry)); });
    if (!entries.empty())
    {
        auto published = PublishSegment(directory_, options_.name_space, entries);
        if (published)
        {
            published_.push_back(std::move(*published));
        }
        else
        {
            writable_ = false;
            Report(CacheProblem::WriteFailed);
        }
    }
    buffer_.clear();
}

namespace
{
struct CacheFile
{
    std::filesystem::path path;
    std::uint64_t allocated = 0;
    std::uint64_t size = 0;
    // st_mtim as (seconds, nanoseconds).
    std::pair<std::int64_t, std::int64_t> modified;
    bool segment = false;
    bool temporary = false;
    // In this run's namespace directory.
    bool current = false;
    // Published by this run.
    bool written_here = false;
};
} // namespace

static auto IsTemporaryName(std::string_view name) -> bool
{
    return name.starts_with(".seg-") && name.ends_with(".tmp");
}

static auto ReadCacheFile(const std::filesystem::path &path) -> std::optional<CacheFile>
{
    struct stat status{};
    if (::lstat(path.c_str(), &status) != 0 || !S_ISREG(status.st_mode))
    {
        return std::nullopt;
    }
    constexpr std::uint64_t block_bytes = 512;
    const std::string name = path.filename().string();
    return CacheFile{.path = path,
                     .allocated = static_cast<std::uint64_t>(status.st_blocks) * block_bytes,
                     .size = static_cast<std::uint64_t>(status.st_size),
                     .modified = {status.st_mtim.tv_sec, status.st_mtim.tv_nsec},
                     .segment = IsSegmentName(name),
                     .temporary = IsTemporaryName(name),
                     .current = false,
                     .written_here = false};
}

static void AppendCacheFile(std::vector<CacheFile> &files, const std::filesystem::path &path)
{
    if (auto file = ReadCacheFile(path))
    {
        files.push_back(std::move(*file));
    }
}

static void AppendDirectoryFiles(std::vector<CacheFile> &files, const std::filesystem::path &directory)
{
    std::error_code error;
    for (const auto &item : std::filesystem::directory_iterator(directory, error))
    {
        AppendCacheFile(files, item.path());
    }
}

// Regular files in `versioned` and one level of namespace directories below it.
static auto ListCacheFiles(const std::filesystem::path &versioned) -> std::vector<CacheFile>
{
    std::vector<CacheFile> files;
    std::error_code error;
    for (const auto &item : std::filesystem::directory_iterator(versioned, error))
    {
        std::error_code type_error;
        if (item.is_directory(type_error) && !item.is_symlink(type_error))
        {
            AppendDirectoryFiles(files, item.path());
        }
        else
        {
            AppendCacheFile(files, item.path());
        }
    }
    return files;
}

// Marks the files that sit directly in `directory`, the run's namespace.
static void MarkCurrent(std::vector<CacheFile> &files, const std::filesystem::path &directory)
{
    for (CacheFile &file : files)
    {
        file.current = file.path.parent_path() == directory;
    }
}

// Smaller first, then by path.
static auto MergesBefore(const CacheFile &left, const CacheFile &right) -> bool
{
    if (left.size != right.size)
    {
        return left.size < right.size;
    }
    return left.path < right.path;
}

// Least recently used first. On a tie, other namespaces go first, then by
// name. What this run wrote goes last.
static auto EvictsBefore(const CacheFile &left, const CacheFile &right) -> bool
{
    if (left.written_here != right.written_here)
    {
        return right.written_here;
    }
    if (left.modified != right.modified)
    {
        return left.modified < right.modified;
    }
    if (left.current != right.current)
    {
        return right.current;
    }
    return left.path < right.path;
}

auto AllocatedCacheBytes(const std::filesystem::path &versioned) -> std::uint64_t
{
    std::uint64_t total = 0;
    for (const CacheFile &file : ListCacheFiles(versioned))
    {
        total += file.allocated;
    }
    return total;
}

void EmbeddingCache::RefreshUsed()
{
    for (const Segment &segment : segments_)
    {
        if (segment.used)
        {
            // Best effort: a failure only makes the segment look older.
            static_cast<void>(::utimensat(AT_FDCWD, segment.path.c_str(), nullptr, 0));
        }
    }
}

void EmbeddingCache::RemoveStaleTemporaries()
{
    const auto now =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::int64_t limit = now - options_.stale_after.count();
    for (const CacheFile &file : ListCacheFiles(versioned_))
    {
        if (file.temporary && file.modified.first < limit)
        {
            static_cast<void>(::unlink(file.path.c_str()));
        }
    }
}

void EmbeddingCache::Compact()
{
    std::vector<CacheFile> own = ListCacheFiles(versioned_);
    MarkCurrent(own, directory_);
    std::erase_if(own, [](const CacheFile &file) -> bool { return !file.segment || !file.current; });
    if (own.size() <= options_.max_segments)
    {
        return;
    }
    std::ranges::sort(own, MergesBefore);
    own.resize(own.size() - options_.max_segments + 1);

    struct Input
    {
        std::filesystem::path path;
        nesso::platform::MappedFile file;
        SegmentView view;
    };
    std::vector<Input> inputs;
    for (CacheFile &candidate : own)
    {
        auto file = nesso::platform::MappedFile::Open(candidate.path);
        if (!file)
        {
            continue;
        }
        const auto view = SegmentView::Parse(file->Bytes(), options_.name_space, options_.max_segment_entries);
        if (!view || !view->Verify())
        {
            static_cast<void>(::unlink(candidate.path.c_str()));
            Report(CacheProblem::DamagedSegment);
            continue;
        }
        inputs.push_back(Input{.path = std::move(candidate.path), .file = std::move(*file), .view = *view});
    }
    if (inputs.size() < 2)
    {
        return;
    }
    std::vector<SegmentEntryView> entries;
    for (const Input &input : inputs)
    {
        for (std::uint64_t index = 0; index < input.view.Count(); ++index)
        {
            entries.push_back(input.view.Entry(index));
        }
    }
    std::ranges::stable_sort(entries, EntryBefore);
    const auto duplicates = std::ranges::unique(entries, SameKey);
    entries.erase(duplicates.begin(), duplicates.end());

    std::vector<std::filesystem::path> outputs;
    const std::span<const SegmentEntryView> all{entries};
    for (std::size_t offset = 0; offset < all.size(); offset += options_.max_segment_entries)
    {
        const std::size_t count = std::min<std::size_t>(options_.max_segment_entries, all.size() - offset);
        auto published = PublishSegment(directory_, options_.name_space, all.subspan(offset, count));
        if (!published)
        {
            // The inputs stay, so nothing is lost.
            for (const std::filesystem::path &output : outputs)
            {
                static_cast<void>(::unlink(output.c_str()));
            }
            Report(CacheProblem::WriteFailed);
            return;
        }
        outputs.push_back(std::move(*published));
    }
    for (const Input &input : inputs)
    {
        static_cast<void>(::unlink(input.path.c_str()));
    }
}

void EmbeddingCache::Evict()
{
    std::vector<CacheFile> files = ListCacheFiles(versioned_);
    MarkCurrent(files, directory_);
    std::uint64_t total = 0;
    for (const CacheFile &file : files)
    {
        total += file.allocated;
    }
    if (total <= options_.max_bytes)
    {
        return;
    }
    std::erase_if(files, [](const CacheFile &file) -> bool { return !file.segment; });
    for (CacheFile &file : files)
    {
        file.written_here = std::ranges::find(published_, file.path) != published_.end();
    }
    std::ranges::sort(files, EvictsBefore);
    for (const CacheFile &file : files)
    {
        if (total <= options_.max_bytes)
        {
            break;
        }
        if (::unlink(file.path.c_str()) == 0)
        {
            total -= std::min(total, file.allocated);
        }
    }
}

void EmbeddingCache::Finish()
{
    Flush();
    // Readers and writers never wait. A run that cannot take the lock at once
    // leaves the bookkeeping to the next one.
    const auto lock = nesso::platform::TryLockFile(versioned_ / "lock");
    if (!lock)
    {
        return;
    }
    RefreshUsed();
    RemoveStaleTemporaries();
    Compact();
    Evict();
}

} // namespace nesso::core
