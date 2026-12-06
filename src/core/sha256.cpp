// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <core/sha256.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace nesso::core
{
namespace
{

constexpr std::array<std::uint32_t, 64> ROUND_CONSTANTS{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U};

class Sha256
{
  public:
    void Update(std::span<const std::byte> bytes)
    {
        total_bytes_ += bytes.size();
        while (!bytes.empty())
        {
            const std::size_t count = std::min(bytes.size(), buffer_.size() - buffered_);
            std::ranges::copy(bytes.first(count), std::next(buffer_.begin(), static_cast<std::ptrdiff_t>(buffered_)));
            buffered_ += count;
            bytes = bytes.subspan(count);
            if (buffered_ == buffer_.size())
            {
                Transform(buffer_);
                buffered_ = 0;
            }
        }
    }

    [[nodiscard]] auto Finish() -> Sha256Digest
    {
        const std::uint64_t bits = total_bytes_ * 8U;
        const auto buffer = std::span{buffer_};
        buffer[buffered_++] = std::byte{0x80};
        if (buffered_ > 56)
        {
            std::ranges::fill(buffer.subspan(buffered_), std::byte{0});
            Transform(buffer_);
            buffered_ = 0;
        }
        std::ranges::fill(buffer.subspan(buffered_, 56 - buffered_), std::byte{0});
        for (std::size_t index = 0; index < 8; ++index)
        {
            buffer[56 + index] = static_cast<std::byte>(bits >> ((7U - index) * 8U));
        }
        Transform(buffer_);

        Sha256Digest digest{};
        const auto digest_bytes = std::span{digest};
        const auto state_words = std::span{state_};
        for (std::size_t index = 0; index < state_.size(); ++index)
        {
            for (std::size_t byte = 0; byte < 4; ++byte)
            {
                digest_bytes[(index * 4) + byte] = static_cast<std::uint8_t>(state_words[index] >> ((3U - byte) * 8U));
            }
        }
        return digest;
    }

  private:
    void Transform(std::span<const std::byte, 64> block)
    {
        std::array<std::uint32_t, 64> words{};
        const auto schedule = std::span{words};
        for (std::size_t index = 0; index < 16; ++index)
        {
            for (std::size_t byte = 0; byte < 4; ++byte)
            {
                schedule[index] = (schedule[index] << 8U) | std::to_integer<std::uint32_t>(block[(index * 4) + byte]);
            }
        }
        for (std::size_t index = 16; index < words.size(); ++index)
        {
            const auto first =
                std::rotr(schedule[index - 15], 7) ^ std::rotr(schedule[index - 15], 18) ^ (schedule[index - 15] >> 3U);
            const auto second =
                std::rotr(schedule[index - 2], 17) ^ std::rotr(schedule[index - 2], 19) ^ (schedule[index - 2] >> 10U);
            schedule[index] = schedule[index - 16] + first + schedule[index - 7] + second;
        }

        auto [a, b, c, d, e, f, g, h] = state_;
        const auto constants = std::span{ROUND_CONSTANTS};
        for (std::size_t index = 0; index < words.size(); ++index)
        {
            const auto sum1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
            const auto choose = (e & f) ^ (~e & g);
            const auto temp1 = h + sum1 + choose + constants[index] + schedule[index];
            const auto sum0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
            const auto majority = (a & b) ^ (a & c) ^ (b & c);
            const auto temp2 = sum0 + majority;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        const std::array<std::uint32_t, 8> result{a, b, c, d, e, f, g, h};
        const auto state_words = std::span{state_};
        const auto result_words = std::span{result};
        for (std::size_t index = 0; index < state_.size(); ++index)
        {
            state_words[index] += result_words[index];
        }
    }

    std::array<std::uint32_t, 8> state_{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};
    std::array<std::byte, 64> buffer_{};
    std::uint64_t total_bytes_ = 0;
    std::size_t buffered_ = 0;
};

// ctime is part of the stamp because a write updates it and userspace cannot
// set it backwards. A content change therefore cannot keep this stamp.
struct FileDigestStamp
{
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::uint64_t size = 0;
    std::int64_t modified_seconds = 0;
    std::int64_t modified_nanoseconds = 0;
    std::int64_t changed_seconds = 0;
    std::int64_t changed_nanoseconds = 0;

    // A defaulted friend cannot be static. The type is already internal.
    // NOLINTNEXTLINE(llvm-prefer-static-over-anonymous-namespace)
    friend auto operator==(const FileDigestStamp &, const FileDigestStamp &) -> bool = default;
};

struct CachedDigest
{
    FileDigestStamp stamp;
    Sha256Digest digest{};
};

} // namespace

static auto ReadStamp(const std::filesystem::path &path) -> std::optional<FileDigestStamp>
{
    struct stat status{};
    if (::stat(path.c_str(), &status) != 0 || status.st_size < 0)
    {
        return std::nullopt;
    }
    return FileDigestStamp{.device = static_cast<std::uint64_t>(status.st_dev),
                           .inode = static_cast<std::uint64_t>(status.st_ino),
                           .size = static_cast<std::uint64_t>(status.st_size),
                           .modified_seconds = static_cast<std::int64_t>(status.st_mtim.tv_sec),
                           .modified_nanoseconds = static_cast<std::int64_t>(status.st_mtim.tv_nsec),
                           .changed_seconds = static_cast<std::int64_t>(status.st_ctim.tv_sec),
                           .changed_nanoseconds = static_cast<std::int64_t>(status.st_ctim.tv_nsec)};
}

template <typename T> static auto ConsumeNumber(std::string_view &text, T &value) -> bool
{
    const char *const begin = std::to_address(text.begin());
    const char *const end = std::to_address(text.end());
    const std::from_chars_result result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr == begin)
    {
        return false;
    }
    text.remove_prefix(static_cast<std::size_t>(result.ptr - begin));
    return true;
}

static auto ConsumeSpace(std::string_view &text) -> bool
{
    if (text.empty() || text.front() != ' ')
    {
        return false;
    }
    text.remove_prefix(1);
    return true;
}

static auto ParseStamp(std::string_view text, FileDigestStamp &stamp) -> bool
{
    return ConsumeNumber(text, stamp.device) && ConsumeSpace(text) && ConsumeNumber(text, stamp.inode) &&
           ConsumeSpace(text) && ConsumeNumber(text, stamp.size) && ConsumeSpace(text) &&
           ConsumeNumber(text, stamp.modified_seconds) && ConsumeSpace(text) &&
           ConsumeNumber(text, stamp.modified_nanoseconds) && ConsumeSpace(text) &&
           ConsumeNumber(text, stamp.changed_seconds) && ConsumeSpace(text) &&
           ConsumeNumber(text, stamp.changed_nanoseconds) && text.empty();
}

static auto HexValue(char digit) -> int
{
    if (digit >= '0' && digit <= '9')
    {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f')
    {
        return digit - 'a' + 10;
    }
    return -1;
}

static auto ParseHexDigest(std::string_view hex) -> std::optional<Sha256Digest>
{
    if (hex.size() != Sha256Digest{}.size() * 2)
    {
        return std::nullopt;
    }
    Sha256Digest digest{};
    const auto out = std::span{digest};
    for (std::size_t index = 0; index < digest.size(); ++index)
    {
        const int high = HexValue(hex[index * 2]);
        const int low = HexValue(hex[(index * 2) + 1]);
        if (high < 0 || low < 0)
        {
            return std::nullopt;
        }
        out[index] = static_cast<std::uint8_t>((static_cast<unsigned>(high) << 4U) | static_cast<unsigned>(low));
    }
    return digest;
}

static auto ReadCachedDigest(const std::filesystem::path &cache) -> std::optional<CachedDigest>
{
    std::ifstream input(cache);
    if (!input)
    {
        return std::nullopt;
    }
    std::string version;
    std::string stamp_line;
    std::string hex_line;
    if (!std::getline(input, version) || version != "1" || !std::getline(input, stamp_line) ||
        !std::getline(input, hex_line))
    {
        return std::nullopt;
    }
    CachedDigest cached;
    const auto digest = ParseHexDigest(hex_line);
    if (!ParseStamp(stamp_line, cached.stamp) || !digest)
    {
        return std::nullopt;
    }
    cached.digest = *digest;
    return cached;
}

static auto OwnedAndPrivate(const struct stat &status) -> bool
{
    constexpr unsigned shared_write = static_cast<unsigned>(S_IWGRP) | static_cast<unsigned>(S_IWOTH);
    return status.st_uid == ::geteuid() && (status.st_mode & shared_write) == 0U;
}

// A missing directory is fine: the writer creates it. An existing directory or
// cache file that another user owns, or that group or others can write, is not
// a place to trust or store a digest. A symlink is not a regular cache file.
static auto DigestStoreTrusted(const std::filesystem::path &cache) -> bool
{
    struct stat parent_status{};
    if (::lstat(cache.parent_path().c_str(), &parent_status) != 0)
    {
        return errno == ENOENT;
    }
    if (!S_ISDIR(parent_status.st_mode) || !OwnedAndPrivate(parent_status))
    {
        return false;
    }
    struct stat file_status{};
    if (::lstat(cache.c_str(), &file_status) != 0)
    {
        return errno == ENOENT;
    }
    return S_ISREG(file_status.st_mode) && OwnedAndPrivate(file_status);
}

static void WriteCachedDigest(const std::filesystem::path &cache, const FileDigestStamp &stamp,
                              const Sha256Digest &digest)
{
    std::error_code error;
    std::filesystem::create_directories(cache.parent_path(), error);
    if (error || !DigestStoreTrusted(cache))
    {
        return;
    }
    const auto temporary = std::filesystem::path{cache.string() + "." + std::to_string(::getpid()) + ".tmp"};
    // Exclusive create so a pre-existing symlink at this name is not followed.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg, hicpp-vararg)
    const int file_descriptor = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file_descriptor < 0)
    {
        return;
    }
    const std::string body = "1\n" + std::to_string(stamp.device) + ' ' + std::to_string(stamp.inode) + ' ' +
                             std::to_string(stamp.size) + ' ' + std::to_string(stamp.modified_seconds) + ' ' +
                             std::to_string(stamp.modified_nanoseconds) + ' ' + std::to_string(stamp.changed_seconds) +
                             ' ' + std::to_string(stamp.changed_nanoseconds) + '\n' + HexSha256(digest) + '\n';
    const auto wrote = ::write(file_descriptor, body.data(), body.size());
    const int closed = ::close(file_descriptor);
    if (closed != 0 || wrote < 0 || static_cast<std::size_t>(wrote) != body.size())
    {
        static_cast<void>(::unlink(temporary.c_str()));
        return;
    }
    std::filesystem::rename(temporary, cache, error);
    if (error)
    {
        static_cast<void>(::unlink(temporary.c_str()));
    }
}

auto ComputeSha256(std::span<const std::byte> bytes) -> Sha256Digest
{
    Sha256 hash;
    hash.Update(bytes);
    return hash.Finish();
}

auto ComputeSha256(std::span<const std::span<const std::byte>> parts) -> Sha256Digest
{
    Sha256 hash;
    for (const std::span<const std::byte> part : parts)
    {
        hash.Update(part);
    }
    return hash.Finish();
}

auto Sha256File(const std::filesystem::path &path) -> std::expected<Sha256Digest, HashError>
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return std::unexpected(HashError::OpenFailure);
    }
    Sha256 hash;
    std::array<char, 65'536> buffer{};
    while (input)
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = static_cast<std::size_t>(input.gcount());
        hash.Update(std::as_bytes(std::span{buffer}.first(count)));
    }
    if (input.bad() || !input.eof())
    {
        return std::unexpected(HashError::ReadFailure);
    }
    return hash.Finish();
}

auto Sha256FileCached(const std::filesystem::path &path, const std::optional<std::filesystem::path> &cache)
    -> std::expected<Sha256Digest, HashError>
{
    if (!cache || cache->empty() || !DigestStoreTrusted(*cache))
    {
        return Sha256File(path);
    }
    const std::optional<FileDigestStamp> stamp = ReadStamp(path);
    if (!stamp)
    {
        return std::unexpected(HashError::OpenFailure);
    }
    if (const std::optional<CachedDigest> cached = ReadCachedDigest(*cache);
        cached && cached->stamp == *stamp && ReadStamp(path) == stamp)
    {
        return cached->digest;
    }
    const auto digest = Sha256File(path);
    if (!digest)
    {
        return digest;
    }
    if (ReadStamp(path) != stamp)
    {
        return std::unexpected(HashError::ReadFailure);
    }
    WriteCachedDigest(*cache, *stamp, *digest);
    return digest;
}

auto HexSha256(const Sha256Digest &digest) -> std::string
{
    constexpr std::string_view digits = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2);
    for (const std::uint8_t byte : digest)
    {
        result.push_back(digits[byte >> 4U]);
        result.push_back(digits[byte & 0x0fU]);
    }
    return result;
}

} // namespace nesso::core
