// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/dat_verify.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

namespace dc::dub {

namespace {

/// The raw bytes of a CD sector.
constexpr u32 kRaw = 2352;

/// The sectors that digest_tracks() reads at one time: about 1 MiB.
constexpr u32 kSectorsPerRead = 446;

/// Gives a text in lower case (ASCII only).
std::string lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

/// Tells if a text ends with a suffix, without case.
bool ends_with_nocase(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && lower(s.substr(s.size() - suffix.size())) == suffix;
}

/// Replaces the five XML entities and the numeric character references of the ASCII range.
std::string xml_unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (usize i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out += s[i];
            continue;
        }
        const auto semi = s.find(';', i);
        if (semi == std::string_view::npos || semi - i > 10) {
            out += s[i];
            continue;
        }
        const auto entity = s.substr(i + 1, semi - i - 1);
        if (entity == "amp") {
            out += '&';
        } else if (entity == "lt") {
            out += '<';
        } else if (entity == "gt") {
            out += '>';
        } else if (entity == "quot") {
            out += '"';
        } else if (entity == "apos") {
            out += '\'';
        } else if (entity.size() > 1 && entity[0] == '#') {
            const bool hex = entity[1] == 'x' || entity[1] == 'X';
            const auto digits = std::string(entity.substr(hex ? 2 : 1));
            const unsigned long code = std::strtoul(digits.c_str(), nullptr, hex ? 16 : 10);
            if (code < 0x80) {
                out += static_cast<char>(code);
            } else if (code < 0x800) {
                out += static_cast<char>(0xC0 | (code >> 6));
                out += static_cast<char>(0x80 | (code & 0x3F));
            } else if (code < 0x10000) {
                out += static_cast<char>(0xE0 | (code >> 12));
                out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (code & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (code >> 18));
                out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (code & 0x3F));
            }
        } else {
            out += s[i];
            continue;
        }
        i = semi;
    }
    return out;
}

/// The attributes of one XML start tag.
using Attributes = std::map<std::string, std::string>;

/// Reads the attributes of a start tag from the text after its name to its end ("/>" or ">").
Attributes read_attributes(std::string_view tag) {
    Attributes a;
    usize i = 0;
    while (i < tag.size()) {
        while (i < tag.size() && std::isspace(static_cast<unsigned char>(tag[i])) != 0) {
            ++i;
        }
        const usize name_at = i;
        while (i < tag.size() && tag[i] != '=' && tag[i] != '>' && tag[i] != '/' &&
               std::isspace(static_cast<unsigned char>(tag[i])) == 0) {
            ++i;
        }
        const auto name = tag.substr(name_at, i - name_at);
        while (i < tag.size() && std::isspace(static_cast<unsigned char>(tag[i])) != 0) {
            ++i;
        }
        if (name.empty() || i >= tag.size() || tag[i] != '=') {
            ++i;
            continue;
        }
        ++i;
        while (i < tag.size() && std::isspace(static_cast<unsigned char>(tag[i])) != 0) {
            ++i;
        }
        if (i >= tag.size() || (tag[i] != '"' && tag[i] != '\'')) {
            continue;
        }
        const char quote = tag[i++];
        const auto end = tag.find(quote, i);
        if (end == std::string_view::npos) {
            break;
        }
        a[lower(name)] = xml_unescape(tag.substr(i, end - i));
        i = end + 1;
    }
    return a;
}

/// Gives the value of an attribute, or an empty text.
std::string attribute(const Attributes& a, const char* name) {
    const auto it = a.find(name);
    return it == a.end() ? std::string{} : it->second;
}

/// Gives the text of the first element with a name inside a range of XML, or an empty text.
std::string element_text(std::string_view xml, std::string_view name) {
    const auto open = xml.find("<" + std::string(name) + ">");
    if (open == std::string_view::npos) {
        return {};
    }
    const auto from = open + name.size() + 2;
    const auto close = xml.find("</" + std::string(name) + ">", from);
    return close == std::string_view::npos ? std::string{} : xml_unescape(xml.substr(from, close - from));
}

/// Makes a file of a DAT from its values: lower-case checksums and the size.
DatRom make_rom(std::string name, const std::string& size, const std::string& crc, const std::string& md5,
                const std::string& sha1, const std::string& sha256) {
    DatRom r;
    r.name = std::move(name);
    r.size = size.empty() ? 0 : std::strtoull(size.c_str(), nullptr, 10);
    r.crc32 = lower(crc);
    r.md5 = lower(md5);
    r.sha1 = lower(sha1);
    r.sha256 = lower(sha256);
    return r;
}

/// Reads a Logiqx XML DAT: the header, then each "game" or "machine" element with its "rom" elements.
Dat parse_xml_dat(std::string_view text) {
    Dat dat;
    const auto header_at = text.find("<header");
    if (header_at != std::string_view::npos) {
        const auto header_end = text.find("</header>", header_at);
        const auto header = text.substr(header_at, header_end == std::string_view::npos ? 0 : header_end - header_at);
        dat.name = element_text(header, "name");
        dat.description = element_text(header, "description");
    }
    usize at = 0;
    while (true) {
        auto game_at = text.find("<game", at);
        const auto machine_at = text.find("<machine", at);
        std::string_view close = "</game>";
        usize name_len = 5;
        if (machine_at != std::string_view::npos && (game_at == std::string_view::npos || machine_at < game_at)) {
            game_at = machine_at;
            close = "</machine>";
            name_len = 8;
        }
        if (game_at == std::string_view::npos) {
            break;
        }
        const char after = game_at + name_len < text.size() ? text[game_at + name_len] : '>';
        if (std::isspace(static_cast<unsigned char>(after)) == 0 && after != '>') {
            at = game_at + name_len;  // For example "<gamename>": not a game element.
            continue;
        }
        const auto tag_end = text.find('>', game_at);
        if (tag_end == std::string_view::npos) {
            break;
        }
        DatGame game;
        const auto attrs = read_attributes(text.substr(game_at + name_len, tag_end - game_at - name_len));
        game.name = attribute(attrs, "name");
        const bool empty_element = text[tag_end - 1] == '/';
        auto game_end = empty_element ? tag_end : text.find(close, tag_end);
        if (game_end == std::string_view::npos) {
            game_end = text.size();
        }
        const auto body = text.substr(tag_end + 1, game_end > tag_end ? game_end - tag_end - 1 : 0);
        game.description = element_text(body, "description");
        usize r = 0;
        while ((r = body.find("<rom", r)) != std::string_view::npos) {
            const auto r_end = body.find('>', r);
            if (r_end == std::string_view::npos) {
                break;
            }
            const auto ra = read_attributes(body.substr(r + 4, r_end - r - 4));
            game.roms.push_back(make_rom(attribute(ra, "name"), attribute(ra, "size"), attribute(ra, "crc"),
                                         attribute(ra, "md5"), attribute(ra, "sha1"), attribute(ra, "sha256")));
            r = r_end;
        }
        dat.games.push_back(std::move(game));
        at = game_end;
    }
    return dat;
}

/// Splits clrmamepro text into tokens: words, quoted texts and the brackets.
std::vector<std::string> cmp_tokens(std::string_view text) {
    std::vector<std::string> tokens;
    usize i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            ++i;
        } else if (c == '(' || c == ')') {
            tokens.emplace_back(1, c);
            ++i;
        } else if (c == '"') {
            const auto end = text.find('"', i + 1);
            const auto stop = end == std::string_view::npos ? text.size() : end;
            tokens.emplace_back(text.substr(i + 1, stop - i - 1));
            i = stop + 1;
        } else {
            const usize from = i;
            while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) == 0 && text[i] != '(' &&
                   text[i] != ')') {
                ++i;
            }
            tokens.emplace_back(text.substr(from, i - from));
        }
    }
    return tokens;
}

/// Reads the clrmamepro text form: "clrmamepro ( name ... )", then "game ( name ... rom ( name ... ) )" blocks.
Dat parse_cmp_dat(std::string_view text) {
    Dat dat;
    const auto t = cmp_tokens(text);
    usize i = 0;
    /// Reads the key and value pairs of a block from the token after its "(" to its ")".
    const auto read_block = [&t](usize& at, const std::function<void(const std::string&, usize&)>& on_key) {
        while (at < t.size() && t[at] != ")") {
            const std::string key = lower(t[at]);
            ++at;
            on_key(key, at);
        }
        ++at;
    };
    /// Skips one value: a word or a block.
    const auto skip_value = [&t](usize& at) {
        if (at < t.size() && t[at] == "(") {
            int depth = 0;
            do {
                depth += t[at] == "(" ? 1 : t[at] == ")" ? -1 : 0;
                ++at;
            } while (at < t.size() && depth > 0);
        } else if (at < t.size()) {
            ++at;
        }
    };
    while (i < t.size()) {
        const auto key = lower(t[i]);
        ++i;
        if (i >= t.size() || t[i] != "(") {
            continue;
        }
        ++i;
        if (key == "clrmamepro") {
            read_block(i, [&](const std::string& k, usize& at) {
                if ((k == "name" || k == "description") && at < t.size() && t[at] != "(") {
                    (k == "name" ? dat.name : dat.description) = t[at];
                }
                skip_value(at);
            });
        } else if (key == "game" || key == "machine" || key == "resource") {
            DatGame game;
            read_block(i, [&](const std::string& k, usize& at) {
                if (k == "rom" && at < t.size() && t[at] == "(") {
                    ++at;
                    std::map<std::string, std::string> v;
                    read_block(at, [&](const std::string& rk, usize& rat) {
                        if (rat < t.size() && t[rat] != "(") {
                            v[rk] = t[rat];
                        }
                        skip_value(rat);
                    });
                    game.roms.push_back(make_rom(v["name"], v["size"], v["crc"], v["md5"], v["sha1"], v["sha256"]));
                    return;
                }
                if ((k == "name" || k == "description") && at < t.size() && t[at] != "(") {
                    (k == "name" ? game.name : game.description) = t[at];
                }
                skip_value(at);
            });
            dat.games.push_back(std::move(game));
        } else {
            --i;
            skip_value(i);
        }
    }
    return dat;
}

/// Reads count raw sectors of a track into the digests.
Result<void> hash_sectors(fs::DiscImage& image, s32 first, u32 count, ChecksumSet& set, std::vector<u8>& buffer,
                          const std::function<void(u32)>& done, const std::atomic<bool>* cancel) {
    for (u32 at = 0; at < count;) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The checksum was cancelled");
        }
        const u32 n = std::min(kSectorsPerRead, count - at);
        const auto out = std::span<u8>(buffer).first(usize{n} * kRaw);
        if (auto r = image.read_raw(first + static_cast<s32>(at), n, out); !r) {
            return r;
        }
        set.update(out);
        at += n;
        done(n);
    }
    return {};
}

/// Gives two digits of a track number.
std::string two_digits(int n) {
    char text[8];
    std::snprintf(text, sizeof text, "%02d", n);
    return text;
}

}  // namespace

/// Counts the files that are not index files.
usize DatGame::data_files() const noexcept {
    return static_cast<usize>(std::count_if(roms.begin(), roms.end(), [](const DatRom& r) {
        return !ends_with_nocase(r.name, ".cue") && !ends_with_nocase(r.name, ".gdi") &&
               !ends_with_nocase(r.name, ".ccd") && !ends_with_nocase(r.name, ".mds") &&
               !ends_with_nocase(r.name, ".sub");
    }));
}

/// Takes the XML form when the text has a "datafile" element, else the clrmamepro form.
Result<Dat> parse_dat(std::string_view text) {
    Dat dat;
    if (text.find("<datafile") != std::string_view::npos || text.find("<mame") != std::string_view::npos) {
        dat = parse_xml_dat(text);
    } else if (lower(text.substr(0, std::min<usize>(text.size(), 4096))).find("clrmamepro") != std::string::npos ||
               text.find("game (") != std::string_view::npos) {
        dat = parse_cmp_dat(text);
    } else {
        return fail(ErrorCode::parse, "This is not a DAT file (Logiqx XML or clrmamepro)");
    }
    if (dat.games.empty()) {
        return fail(ErrorCode::parse, "The DAT file has no games");
    }
    return dat;
}

/// Reads the whole file, then parses it.
Result<Dat> read_dat(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    auto dat = parse_dat(text.str());
    if (!dat.ok()) {
        return fail(dat.error().code, path_to_utf8(file) + ": " + dat.error().message);
    }
    dat.value().file = file;
    return dat;
}

/// Reads each file, and the .dat and .xml files of each folder in name order.
Result<std::vector<Dat>> read_dats(const std::vector<std::filesystem::path>& paths) {
    std::vector<Dat> dats;
    for (const auto& p : paths) {
        std::error_code ec;
        if (!std::filesystem::is_directory(p, ec)) {
            auto dat = read_dat(p);
            if (!dat.ok()) {
                return dat.error();
            }
            dats.push_back(std::move(dat.value()));
            continue;
        }
        std::vector<std::filesystem::path> files;
        for (std::filesystem::recursive_directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) {
            const auto ext = lower(path_to_utf8(it->path().extension()));
            if (it->is_regular_file(ec) && (ext == ".dat" || ext == ".xml")) {
                files.push_back(it->path());
            }
        }
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            auto dat = read_dat(f);
            if (!dat.ok()) {
                return dat.error();
            }
            dats.push_back(std::move(dat.value()));
        }
    }
    return dats;
}

/// CRC-32, MD5, SHA-1 and SHA-256.
ChecksumKinds dat_checksums() noexcept {
    return ChecksumKinds{}
        .with(ChecksumKind::crc32)
        .with(ChecksumKind::md5)
        .with(ChecksumKind::sha1)
        .with(ChecksumKind::sha256);
}

/// Reads each track from its index 0 (not before sector 0) to its end.
Result<std::vector<ItemDigests>> digest_tracks(fs::DiscImage& image, const ChecksumKinds& kinds,
                                               const std::function<void(f64)>& progress,
                                               const std::atomic<bool>* cancel) {
    const auto& tracks = image.layout().tracks;
    u64 total = 0;
    for (const auto& t : tracks) {
        total += static_cast<u64>(t.end - std::max<s32>(t.pregap, 0));
    }
    std::vector<ItemDigests> items;
    std::vector<u8> buffer(usize{kSectorsPerRead} * kRaw);
    u64 done = 0;
    for (const auto& t : tracks) {
        ItemDigests item;
        item.track = t.number;
        item.label = "Track " + two_digits(t.number);
        item.mode = t.mode;
        item.first = std::max<s32>(t.pregap, 0);
        item.sectors = static_cast<u32>(std::max<s32>(t.end - item.first, 0));
        item.bytes = u64{item.sectors} * kRaw;
        ChecksumSet set(kinds);
        auto r = hash_sectors(
            image, item.first, item.sectors, set, buffer,
            [&](u32 n) {
                done += n;
                if (progress && total > 0) {
                    progress(static_cast<f64>(done) / static_cast<f64>(total));
                }
            },
            cancel);
        if (!r) {
            return r.error();
        }
        item.hex = set.finish();
        items.push_back(std::move(item));
    }
    return items;
}

/// Puts each file of each DAT in the maps.
DatIndex::DatIndex(std::vector<Dat> dats) : dats_(std::move(dats)) {
    for (usize d = 0; d < dats_.size(); ++d) {
        for (usize g = 0; g < dats_[d].games.size(); ++g) {
            const auto& roms = dats_[d].games[g].roms;
            for (usize r = 0; r < roms.size(); ++r) {
                const DatMatch m{d, g, r};
                if (!roms[r].sha1.empty()) {
                    by_sha1_.emplace(roms[r].sha1, m);
                } else if (!roms[r].crc32.empty()) {
                    by_crc_.emplace(std::to_string(roms[r].size) + ":" + roms[r].crc32, m);
                }
            }
        }
    }
}

/// Adds the games of each DAT.
usize DatIndex::games() const noexcept {
    usize n = 0;
    for (const auto& d : dats_) {
        n += d.games.size();
    }
    return n;
}

/// Looks up the SHA-1, and the size with the CRC-32, then checks the other checksums.
std::vector<DatMatch> DatIndex::find(const ItemDigests& item) const {
    std::vector<DatMatch> out;
    const auto agrees = [&item](const DatRom& r) {
        const auto same = [](const std::string& a, const std::string& b) { return a.empty() || b.empty() || a == b; };
        return (r.size == 0 || r.size == item.bytes) && same(r.crc32, item.of(ChecksumKind::crc32)) &&
               same(r.md5, item.of(ChecksumKind::md5)) && same(r.sha1, item.of(ChecksumKind::sha1)) &&
               same(r.sha256, item.of(ChecksumKind::sha256));
    };
    if (const auto& sha1 = item.of(ChecksumKind::sha1); !sha1.empty()) {
        const auto [from, to] = by_sha1_.equal_range(sha1);
        for (auto it = from; it != to; ++it) {
            if (agrees(rom(it->second))) {
                out.push_back(it->second);
            }
        }
    }
    if (const auto& crc = item.of(ChecksumKind::crc32); !crc.empty()) {
        const auto [from, to] = by_crc_.equal_range(std::to_string(item.bytes) + ":" + crc);
        for (auto it = from; it != to; ++it) {
            if (agrees(rom(it->second))) {
                out.push_back(it->second);
            }
        }
    }
    return out;
}

/// Gives the name of the status.
const char* to_string(DatVerdict::Status status) noexcept {
    switch (status) {
        case DatVerdict::Status::verified: return "Verified";
        case DatVerdict::Status::partial: return "Partial match";
        case DatVerdict::Status::unknown: return "Not in the DAT files";
    }
    return "Not in the DAT files";
}

/// Counts the items of each game that has a match, and takes the game with the most.
DatVerdict verify_items(const DatIndex& index, const std::vector<ItemDigests>& items) {
    DatVerdict v;
    v.item_roms.resize(items.size());
    std::vector<std::vector<DatMatch>> matches(items.size());
    std::map<std::pair<usize, usize>, usize> counts;
    for (usize i = 0; i < items.size(); ++i) {
        matches[i] = index.find(items[i]);
        std::set<std::pair<usize, usize>> games;
        for (const auto& m : matches[i]) {
            games.insert({m.dat, m.game});
        }
        for (const auto& g : games) {
            ++counts[g];
        }
    }
    if (counts.empty()) {
        return v;
    }
    const auto best = std::max_element(counts.begin(), counts.end(),
                                       [](const auto& a, const auto& b) { return a.second < b.second; });
    const auto [dat, game_index] = best->first;
    const auto& game = index.dats()[dat].games[game_index];
    v.game = game.name;
    v.dat = index.dats()[dat].name;
    v.matched = best->second;
    v.expected = game.data_files();
    std::set<usize> used;
    for (usize i = 0; i < items.size(); ++i) {
        for (const auto& m : matches[i]) {
            if (m.dat == dat && m.game == game_index && used.insert(m.rom).second) {
                v.item_roms[i] = game.roms[m.rom].name;
                break;
            }
        }
    }
    v.status = v.matched == items.size() && v.matched == v.expected ? DatVerdict::Status::verified
                                                                    : DatVerdict::Status::partial;
    return v;
}

/// Hashes the file of an ISO image, and the tracks of the other images.
Result<DiscCheck> check_disc_image(const std::filesystem::path& image, const ChecksumKinds& kinds,
                                   const DatIndex& index, const std::function<void(f64)>& progress,
                                   const std::atomic<bool>* cancel, std::string_view password) {
    ChecksumKinds all = kinds;
    all.mask |= dat_checksums().mask;
    DiscCheck check;
    const auto format = fs::detect_image_format(image);
    if (format == fs::ImageFormat::iso || format == fs::ImageFormat::toast || format == fs::ImageFormat::cdr) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(image, ec);
        auto d = digest_file(
            image, all,
            [&](u64 done) {
                if (progress && !ec && size > 0) {
                    progress(static_cast<f64>(done) / static_cast<f64>(size));
                }
            },
            cancel);
        if (!d.ok()) {
            return d.error();
        }
        ItemDigests item;
        item.label = path_to_utf8(image.filename());
        item.bytes = ec ? 0 : size;
        item.sectors = static_cast<u32>(item.bytes / 2048);
        item.hex = d.value().hex;
        check.items.push_back(std::move(item));
    } else {
        auto opened = fs::open_disc_image(image, {std::string(password)});
        if (!opened.ok()) {
            return opened.error();
        }
        auto tracks = digest_tracks(*opened.value(), all, progress, cancel);
        if (!tracks.ok()) {
            return tracks.error();
        }
        check.items = std::move(tracks.value());
    }
    check.verdict = verify_items(index, check.items);
    return check;
}

}  // namespace dc::dub
