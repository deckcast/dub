// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/checksum_files.hpp>

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// A name of a checksum file that has no extension of its kind, for example "SHA256SUMS".
struct NamedList {
    std::string_view name;  ///< The name in lower case, or an extension with its dot.
    ChecksumKind kind;      ///< The kind.
};

/// The names and the extra extensions of checksum files, in lower case.
constexpr std::array<NamedList, 14> kNamedLists{{
    {"md5sums", ChecksumKind::md5},
    {"sha1sums", ChecksumKind::sha1},
    {"sha224sums", ChecksumKind::sha224},
    {"sha256sums", ChecksumKind::sha256},
    {"sha384sums", ChecksumKind::sha384},
    {"sha512sums", ChecksumKind::sha512},
    {"b2sums", ChecksumKind::blake2b},
    {"b3sums", ChecksumKind::blake3},
    {".md5sum", ChecksumKind::md5},
    {".sha1sum", ChecksumKind::sha1},
    {".sha256sum", ChecksumKind::sha256},
    {".sha512sum", ChecksumKind::sha512},
    {".blake3", ChecksumKind::blake3},
    {".xxh64", ChecksumKind::xxh3_64},
}};

/// A BSD tag ("SHA256 (name) = digest") and its kind.
struct Tag {
    std::string_view tag;  ///< The tag, as the tools write it.
    ChecksumKind kind;     ///< The kind.
};

/// The BSD tags that the module reads.
constexpr std::array<Tag, 18> kTags{{
    {"MD5", ChecksumKind::md5},
    {"SHA1", ChecksumKind::sha1},
    {"SHA224", ChecksumKind::sha224},
    {"SHA256", ChecksumKind::sha256},
    {"SHA384", ChecksumKind::sha384},
    {"SHA512", ChecksumKind::sha512},
    {"SHA512/256", ChecksumKind::sha512_256},
    {"SHA3-256", ChecksumKind::sha3_256},
    {"SHA3-512", ChecksumKind::sha3_512},
    {"BLAKE2b", ChecksumKind::blake2b},
    {"BLAKE2b-512", ChecksumKind::blake2b},
    {"BLAKE2s", ChecksumKind::blake2s},
    {"BLAKE2s-256", ChecksumKind::blake2s},
    {"BLAKE3", ChecksumKind::blake3},
    {"XXH3", ChecksumKind::xxh3_64},
    {"XXH128", ChecksumKind::xxh3_128},
    {"CRC32B", ChecksumKind::crc32},
    {"ED2K", ChecksumKind::ed2k},
}};

/// Gives a text in lower case.
std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

/// Gives the number of hexadecimal digits of each kind, from the digests of no bytes.
const std::array<usize, kChecksumKinds.size()>& digest_lengths() {
    static const std::array<usize, kChecksumKinds.size()> lengths = [] {
        auto set = ChecksumSet(ChecksumKinds::all());
        const auto hex = set.finish();
        std::array<usize, kChecksumKinds.size()> out{};
        for (usize i = 0; i < hex.size(); ++i) {
            out[i] = hex[i].size();
        }
        return out;
    }();
    return lengths;
}

/// Gives the number of hexadecimal digits of a kind.
usize digest_length(ChecksumKind kind) {
    return digest_lengths()[static_cast<usize>(kind)];
}

/// Tells if a text is only hexadecimal digits, and not empty.
bool is_hex(std::string_view text) noexcept {
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

/// Gives the kind of a digest from its length, for a file with no kind: CRC-32, MD5, SHA-1, SHA-256 or SHA-512.
std::optional<ChecksumKind> kind_of_length(usize length) noexcept {
    switch (length) {
        case 8: return ChecksumKind::crc32;
        case 32: return ChecksumKind::md5;
        case 40: return ChecksumKind::sha1;
        case 64: return ChecksumKind::sha256;
        case 128: return ChecksumKind::sha512;
        default: return std::nullopt;
    }
}

/// Undoes the escapes of md5sum: a backslash and "\\", "n" or "r".
std::string unescape(std::string_view name) {
    std::string out;
    for (usize i = 0; i < name.size(); ++i) {
        if (name[i] == '\\' && i + 1 < name.size()) {
            const char next = name[++i];
            out += next == 'n' ? '\n' : next == 'r' ? '\r' : next;
        } else {
            out += name[i];
        }
    }
    return out;
}

/// Gives the error of a line that cannot be read.
Error bad_line(usize number, std::string_view why) {
    return Error{ErrorCode::invalid_argument, "Line " + std::to_string(number) + ": " + std::string(why)};
}

/// Reads a BSD line "TAG (name) = digest". Gives no value when the line has another layout.
std::optional<ChecksumEntry> parse_tag_line(std::string_view line) {
    const auto open = line.find(" (");
    const auto close = line.rfind(") = ");
    if (open == std::string_view::npos || close == std::string_view::npos || close < open + 2) {
        return std::nullopt;
    }
    const auto tag = line.substr(0, open);
    const auto it = std::find_if(kTags.begin(), kTags.end(), [tag](const Tag& t) { return t.tag == tag; });
    if (it == kTags.end()) {
        return std::nullopt;
    }
    ChecksumEntry e;
    e.kind = it->kind;
    e.name = std::string(line.substr(open + 2, close - open - 2));
    e.expected = lower(line.substr(close + 4));
    return e;
}

/// Reads an SFV line "name CRC". Gives no value when the last word is not 8 hexadecimal digits.
std::optional<ChecksumEntry> parse_sfv_line(std::string_view line) {
    const auto space = line.find_last_of(" \t");
    if (space == std::string_view::npos || space == 0) {
        return std::nullopt;
    }
    const auto crc = line.substr(space + 1);
    if (crc.size() != 8 || !is_hex(crc)) {
        return std::nullopt;
    }
    auto name = line.substr(0, space);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
        name.remove_suffix(1);
    }
    ChecksumEntry e;
    e.kind = ChecksumKind::crc32;
    e.name = std::string(name);
    e.expected = lower(crc);
    return e;
}

/// Reads a line "digest  name" or "digest *name". The kind comes from "XXH3_", else from the fallback, else from
/// the length. Gives no value when the line has another layout.
std::optional<ChecksumEntry> parse_sum_line(std::string_view line, std::optional<ChecksumKind> fallback) {
    const auto space = line.find(' ');
    if (space == std::string_view::npos || space + 1 >= line.size() ||
        (line[space + 1] != ' ' && line[space + 1] != '*')) {
        return std::nullopt;
    }
    auto digest = line.substr(0, space);
    std::optional<ChecksumKind> kind = fallback;
    if (digest.substr(0, 5) == "XXH3_") {
        digest.remove_prefix(5);
        kind = ChecksumKind::xxh3_64;
    }
    if (!is_hex(digest)) {
        return std::nullopt;
    }
    if (!kind) {
        kind = kind_of_length(digest.size());
    }
    if (!kind) {
        return std::nullopt;
    }
    ChecksumEntry e;
    e.kind = *kind;
    e.name = std::string(line.substr(space + 2));
    e.expected = lower(digest);
    return e;
}

/// Gives the absolute, normal form of a path.
std::filesystem::path normal(const std::filesystem::path& p) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(p, ec);
    return (ec ? p : abs).lexically_normal();
}

/// Gives the parent of a normal path without a last "/".
std::filesystem::path parent_of(const std::filesystem::path& p) {
    auto q = p;
    if (!q.has_filename()) {
        q = q.parent_path();
    }
    return q.parent_path();
}

/// Gives the deepest folder that has both folders.
std::filesystem::path common_folder(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::filesystem::path out;
    auto ia = a.begin();
    auto ib = b.begin();
    for (; ia != a.end() && ib != b.end() && *ia == *ib; ++ia, ++ib) {
        if (!ia->empty()) {
            out /= *ia;
        }
    }
    return out;
}

/// Gives the name of a file relative to the base folder, with "/". A file on another root keeps its full path.
std::string relative_name(const std::filesystem::path& file, const std::filesystem::path& base) {
    const auto rel = file.lexically_relative(base);
    std::string name = path_to_utf8(rel.empty() ? file : rel);
#ifdef _WIN32
    std::replace(name.begin(), name.end(), '\\', '/');
#endif
    return name;
}

/// Gives the size of a file, or 0.
u64 size_of(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    return ec ? 0 : static_cast<u64>(size);
}

/// Adds the files of a folder and of its subfolders, in name order, without checksum files and links.
void add_folder(const std::filesystem::path& folder, std::vector<std::filesystem::path>& out) {
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_symlink(ec)) {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (it->is_regular_file(ec) && !is_checksum_file_name(it->path())) {
            found.push_back(it->path().lexically_normal());
        }
    }
    std::sort(found.begin(), found.end(),
              [](const auto& a, const auto& b) { return a.generic_string() < b.generic_string(); });
    out.insert(out.end(), found.begin(), found.end());
}

}  // namespace

/// Adds the sizes of the files.
u64 ChecksumPlan::total_bytes() const noexcept {
    u64 total = 0;
    for (const auto& f : files) {
        total += f.size;
    }
    return total;
}

/// Compares the extension, then the whole name, in lower case.
std::optional<ChecksumKind> checksum_kind_of_file(const std::filesystem::path& file) {
    const auto name = lower(path_to_utf8(file.filename()));
    const auto ext = lower(path_to_utf8(file.extension()));
    for (const auto kind : kChecksumKinds) {
        if (ext == checksum_extension(kind)) {
            return kind;
        }
    }
    for (const auto& n : kNamedLists) {
        if (name == n.name || ext == n.name) {
            return n.kind;
        }
    }
    return std::nullopt;
}

/// Tells if the name gives a kind.
bool is_checksum_file_name(const std::filesystem::path& file) {
    return checksum_kind_of_file(file).has_value();
}

/// Finds the base folder, the main path and the files of the items.
Result<ChecksumPlan> plan_checksums(const std::vector<std::filesystem::path>& items,
                                    const std::filesystem::path& output) {
    if (items.empty()) {
        return Error{ErrorCode::invalid_argument, "Give a file or a folder"};
    }
    ChecksumPlan plan;
    std::vector<std::filesystem::path> files;
    std::filesystem::path base;
    bool first = true;
    for (const auto& item : items) {
        const auto p = normal(item);
        std::error_code ec;
        const auto status = std::filesystem::status(p, ec);
        if (ec || !std::filesystem::exists(status)) {
            return Error{ErrorCode::not_found, "Cannot find " + path_to_utf8(item)};
        }
        const bool folder = std::filesystem::is_directory(status);
        if (folder) {
            add_folder(p, files);
        } else {
            files.push_back(p);
        }
        const auto here = items.size() == 1 && folder ? p : parent_of(p);
        base = first ? here : common_folder(base, here);
        first = false;
    }
    // Keep the first of each file.
    std::vector<std::filesystem::path> unique;
    for (auto& f : files) {
        if (std::find(unique.begin(), unique.end(), f) == unique.end()) {
            unique.push_back(std::move(f));
        }
    }
    if (unique.empty()) {
        return Error{ErrorCode::invalid_argument, "The folder has no files to digest"};
    }
    if (!output.empty()) {
        plan.main = normal(output);
        plan.base = plan.main.parent_path();
    } else if (items.size() == 1 && std::filesystem::is_directory(normal(items.front()))) {
        plan.base = base;
        const auto folder_name = (base.has_filename() ? base : base.parent_path()).filename();
        plan.main = base / (folder_name.empty() ? std::filesystem::path("checksums") : folder_name);
    } else if (items.size() == 1) {
        plan.base = base;
        plan.main = unique.front();
    } else {
        plan.base = base;
        plan.main = base / "checksums";
    }
    for (auto& f : unique) {
        ChecksumInput in;
        in.name = relative_name(f, plan.base);
        in.size = size_of(f);
        in.file = std::move(f);
        plan.files.push_back(std::move(in));
    }
    return plan;
}

/// Digests the files one by one with digest_file(), then writes the checksum files.
Result<ChecksumRun> make_checksums(const ChecksumPlan& plan, const ChecksumKinds& kinds,
                                   const std::function<void(const ChecksumProgress&)>& progress,
                                   const std::atomic<bool>* cancel) {
    if (!kinds.any()) {
        return Error{ErrorCode::invalid_argument, "Select a checksum"};
    }
    ChecksumRun run;
    ChecksumProgress state;
    state.files = plan.files.size();
    state.total = plan.total_bytes();
    for (usize i = 0; i < plan.files.size(); ++i) {
        const auto& in = plan.files[i];
        state.file = i;
        const u64 before = state.done;
        auto digests = digest_file(
            in.file, kinds,
            [&](u64 bytes) {
                state.done = before + bytes;
                if (progress) {
                    progress(state);
                }
            },
            cancel);
        if (!digests.ok()) {
            return digests.error();
        }
        state.done = before + in.size;
        auto d = std::move(digests).value();
        d.name = in.name;
        run.digests.push_back(std::move(d));
    }
    if (progress) {
        state.file = plan.files.size();
        progress(state);
    }
    auto written = write_checksum_files(plan.main, kinds, run.digests);
    if (!written.ok()) {
        return written.error();
    }
    run.written = std::move(written).value();
    return run;
}

/// Reads each line with the BSD, the SFV or the md5sum layout.
Result<std::vector<ChecksumEntry>> parse_checksum_text(std::string_view text, std::optional<ChecksumKind> fallback) {
    std::vector<ChecksumEntry> entries;
    usize number = 0;
    usize at = 0;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") {
        at = 3;
    }
    while (at < text.size()) {
        auto end = text.find('\n', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        auto line = text.substr(at, end - at);
        at = end + 1;
        ++number;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        if (line.empty() || line.front() == ';' || line.front() == '#') {
            continue;
        }
        const bool escaped = line.front() == '\\';
        if (escaped) {
            line.remove_prefix(1);
        }
        std::optional<ChecksumEntry> e = parse_tag_line(line);
        if (!e && fallback == ChecksumKind::crc32) {
            e = parse_sfv_line(line);
        }
        if (!e) {
            e = parse_sum_line(line, fallback == ChecksumKind::crc32 ? std::nullopt : fallback);
        }
        if (!e && !fallback) {
            e = parse_sfv_line(line);
        }
        if (!e) {
            return bad_line(number, "the line is not a checksum line");
        }
        if (!is_hex(e->expected) || e->expected.size() != digest_length(e->kind)) {
            return bad_line(number, std::string("the digest is not a ") + checksum_name(e->kind) + " digest");
        }
        if (escaped) {
            e->name = unescape(e->name);
        }
        if (e->name.empty()) {
            return bad_line(number, "the line has no file name");
        }
        entries.push_back(std::move(*e));
    }
    return entries;
}

/// Reads the whole file, then its lines.
Result<std::vector<ChecksumEntry>> read_checksum_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return Error{ErrorCode::not_found, "Cannot open " + path_to_utf8(file)};
    }
    std::ostringstream text;
    text << in.rdbuf();
    auto entries = parse_checksum_text(text.str(), checksum_kind_of_file(file));
    if (!entries.ok()) {
        return Error{entries.error().code, path_to_utf8(file.filename()) + ": " + entries.error().message};
    }
    return entries;
}

/// Gives the upper-case words of the status.
const char* entry_status_text(EntryStatus status) noexcept {
    switch (status) {
        case EntryStatus::ok: return "OK";
        case EntryStatus::mismatch: return "FAILED";
        case EntryStatus::missing: return "MISSING";
        case EntryStatus::unreadable: return "UNREADABLE";
    }
    return "";
}

/// Counts the entries with the status.
usize ChecksumCheck::count(EntryStatus status) const noexcept {
    return static_cast<usize>(
        std::count_if(entries.begin(), entries.end(), [status](const CheckedEntry& e) { return e.status == status; }));
}

/// Finds the file of each line, digests each file one time with all the kinds that its lines need, and compares.
Result<ChecksumCheck> check_checksum_file(const std::filesystem::path& list,
                                          const std::function<void(const ChecksumProgress&)>& progress,
                                          const std::atomic<bool>* cancel) {
    auto entries = read_checksum_file(list);
    if (!entries.ok()) {
        return entries.error();
    }
    ChecksumCheck check;
    check.list = list;
    const auto folder = normal(list).parent_path();
    // The files, in the order of their first line, with the kinds that their lines need.
    std::vector<std::filesystem::path> order;
    std::map<std::filesystem::path, ChecksumKinds> kinds;
    for (auto& e : entries.value()) {
        CheckedEntry c;
        c.file = (folder / path_from_utf8(e.name)).lexically_normal();
        std::error_code ec;
        if (!std::filesystem::exists(c.file, ec) && e.name.find('\\') != std::string::npos) {
            std::string slashed = e.name;
            std::replace(slashed.begin(), slashed.end(), '\\', '/');
            c.file = (folder / path_from_utf8(slashed)).lexically_normal();
        }
        if (kinds.find(c.file) == kinds.end()) {
            order.push_back(c.file);
        }
        kinds[c.file].set(e.kind);
        c.entry = std::move(e);
        check.entries.push_back(std::move(c));
    }
    ChecksumProgress state;
    state.files = order.size();
    for (const auto& f : order) {
        state.total += size_of(f);
    }
    std::map<std::filesystem::path, Result<FileDigests>> results;
    std::vector<std::filesystem::path> missing;
    for (usize i = 0; i < order.size(); ++i) {
        const auto& f = order[i];
        state.file = i;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(f, ec)) {
            missing.push_back(f);
            results.emplace(f, Error{ErrorCode::not_found, "Cannot find " + path_to_utf8(f)});
            continue;
        }
        const u64 before = state.done;
        auto d = digest_file(
            f, kinds[f],
            [&](u64 bytes) {
                state.done = before + bytes;
                if (progress) {
                    progress(state);
                }
            },
            cancel);
        if (!d.ok() && d.error().code == ErrorCode::conflict) {
            return d.error();
        }
        state.done = before + size_of(f);
        results.emplace(f, std::move(d));
    }
    if (progress) {
        state.file = order.size();
        progress(state);
    }
    for (auto& c : check.entries) {
        const auto& r = results.at(c.file);
        if (!r.ok()) {
            const bool gone = std::find(missing.begin(), missing.end(), c.file) != missing.end();
            c.status = gone ? EntryStatus::missing : EntryStatus::unreadable;
            continue;
        }
        c.actual = r.value().of(c.entry.kind);
        c.status = c.actual == c.entry.expected ? EntryStatus::ok : EntryStatus::mismatch;
    }
    return check;
}

}  // namespace dc::dub
