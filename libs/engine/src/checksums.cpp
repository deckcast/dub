// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/checksums.hpp"

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/cd/crc.hpp>

#include <cctype>
#include <cstdio>
#include <fstream>
#include <optional>

namespace dc::dub {

namespace {

/// Gives a value as hexadecimal digits with a width.
std::string hex_of(u64 value, int digits, bool upper = false) {
    std::string s(static_cast<usize>(digits), '0');
    const char* alphabet = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    for (int i = digits - 1; i >= 0; --i) {
        s[static_cast<usize>(i)] = alphabet[value & 0xFU];
        value >>= 4U;
    }
    return s;
}

/// The state of each selected digest.
struct Digests {
    std::optional<Crc16> crc16;
    std::optional<cd::Crc32> crc32;
    std::optional<Crc64> crc64;
    std::optional<cd::Md5> md5;
    std::optional<Sha1> sha1;
    std::optional<Sha256> sha256;
    std::optional<Sha512> sha512;
    std::optional<Sha3_256> sha3;
    std::optional<Blake2b> blake2b;
    std::optional<Blake3> blake3;

    /// Makes the digests of the set.
    explicit Digests(const ChecksumKinds& k) {
        if (k.has(ChecksumKind::crc16)) {
            crc16.emplace();
        }
        if (k.has(ChecksumKind::crc32)) {
            crc32.emplace();
        }
        if (k.has(ChecksumKind::crc64)) {
            crc64.emplace();
        }
        if (k.has(ChecksumKind::md5)) {
            md5.emplace();
        }
        if (k.has(ChecksumKind::sha1)) {
            sha1.emplace();
        }
        if (k.has(ChecksumKind::sha256)) {
            sha256.emplace();
        }
        if (k.has(ChecksumKind::sha512)) {
            sha512.emplace();
        }
        if (k.has(ChecksumKind::sha3_256)) {
            sha3.emplace();
        }
        if (k.has(ChecksumKind::blake2b)) {
            blake2b.emplace();
        }
        if (k.has(ChecksumKind::blake3)) {
            blake3.emplace();
        }
    }

    /// Gives the bytes to each digest.
    void update(std::span<const u8> part) noexcept {
        if (crc16) {
            crc16->update(part);
        }
        if (crc32) {
            crc32->update(part);
        }
        if (crc64) {
            crc64->update(part);
        }
        if (md5) {
            md5->update(part);
        }
        if (sha1) {
            sha1->update(part);
        }
        if (sha256) {
            sha256->update(part);
        }
        if (sha512) {
            sha512->update(part);
        }
        if (sha3) {
            sha3->update(part);
        }
        if (blake2b) {
            blake2b->update(part);
        }
        if (blake3) {
            blake3->update(part);
        }
    }

    /// Ends each digest and puts its hexadecimal digits in the result.
    void finish(FileDigests& d) {
        auto put = [&d](ChecksumKind k, std::string s) { d.hex[static_cast<usize>(k)] = std::move(s); };
        if (crc16) {
            put(ChecksumKind::crc16, hex_of(crc16->value(), 4));
        }
        if (crc32) {
            put(ChecksumKind::crc32, hex_of(crc32->value(), 8));
        }
        if (crc64) {
            put(ChecksumKind::crc64, hex_of(crc64->value(), 16));
        }
        if (md5) {
            put(ChecksumKind::md5, md5->finish_hex());
        }
        if (sha1) {
            put(ChecksumKind::sha1, to_hex(sha1->finish()));
        }
        if (sha256) {
            put(ChecksumKind::sha256, to_hex(sha256->finish()));
        }
        if (sha512) {
            put(ChecksumKind::sha512, to_hex(sha512->finish()));
        }
        if (sha3) {
            put(ChecksumKind::sha3_256, to_hex(sha3->finish()));
        }
        if (blake2b) {
            put(ChecksumKind::blake2b, to_hex(blake2b->finish()));
        }
        if (blake3) {
            put(ChecksumKind::blake3, to_hex(blake3->finish()));
        }
    }
};

}  // namespace

/// Gives the command-line name.
const char* checksum_key(ChecksumKind kind) noexcept {
    switch (kind) {
        case ChecksumKind::crc16: return "crc16";
        case ChecksumKind::crc32: return "crc32";
        case ChecksumKind::crc64: return "crc64";
        case ChecksumKind::md5: return "md5";
        case ChecksumKind::sha1: return "sha1";
        case ChecksumKind::sha256: return "sha256";
        case ChecksumKind::sha512: return "sha512";
        case ChecksumKind::sha3_256: return "sha3-256";
        case ChecksumKind::blake2b: return "blake2b";
        case ChecksumKind::blake3: return "blake3";
    }
    return "sha256";
}

/// Gives the window name.
const char* checksum_name(ChecksumKind kind) noexcept {
    switch (kind) {
        case ChecksumKind::crc16: return "CRC-16";
        case ChecksumKind::crc32: return "CRC-32";
        case ChecksumKind::crc64: return "CRC-64";
        case ChecksumKind::md5: return "MD5";
        case ChecksumKind::sha1: return "SHA-1";
        case ChecksumKind::sha256: return "SHA-256";
        case ChecksumKind::sha512: return "SHA-512";
        case ChecksumKind::sha3_256: return "SHA3-256";
        case ChecksumKind::blake2b: return "BLAKE2b";
        case ChecksumKind::blake3: return "BLAKE3";
    }
    return "SHA-256";
}

/// Gives the file extension.
const char* checksum_extension(ChecksumKind kind) noexcept {
    switch (kind) {
        case ChecksumKind::crc16: return ".crc16";
        case ChecksumKind::crc32: return ".sfv";
        case ChecksumKind::crc64: return ".crc64";
        case ChecksumKind::md5: return ".md5";
        case ChecksumKind::sha1: return ".sha1";
        case ChecksumKind::sha256: return ".sha256";
        case ChecksumKind::sha512: return ".sha512";
        case ChecksumKind::sha3_256: return ".sha3-256";
        case ChecksumKind::blake2b: return ".b2";
        case ChecksumKind::blake3: return ".b3";
    }
    return ".sha256";
}

/// Compares the key, in lower case, with each name. "sha3" and "b3" style short names are also taken.
Result<ChecksumKind> parse_checksum(std::string_view key) {
    std::string k(key);
    for (auto& c : k) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    for (const auto kind : kChecksumKinds) {
        if (k == checksum_key(kind)) {
            return kind;
        }
    }
    if (k == "sha3" || k == "sha3_256") {
        return ChecksumKind::sha3_256;
    }
    if (k == "b2" || k == "blake2") {
        return ChecksumKind::blake2b;
    }
    if (k == "b3") {
        return ChecksumKind::blake3;
    }
    if (k == "sfv") {
        return ChecksumKind::crc32;
    }
    return Error{ErrorCode::invalid_argument,
                 "Unknown checksum: " + std::string(key) +
                     " (use crc16, crc32, crc64, md5, sha1, sha256, sha512, sha3-256, blake2b, blake3 or all)"};
}

/// Splits the list at the commas.
Result<ChecksumKinds> parse_checksum_list(std::string_view list) {
    ChecksumKinds kinds;
    if (list == "all") {
        return ChecksumKinds::all();
    }
    usize at = 0;
    while (at <= list.size()) {
        const auto comma = list.find(',', at);
        const auto item = list.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
        if (!item.empty()) {
            auto kind = parse_checksum(item);
            if (!kind.ok()) {
                return kind.error();
            }
            kinds.set(kind.value());
        }
        if (comma == std::string_view::npos) {
            break;
        }
        at = comma + 1;
    }
    if (!kinds.any()) {
        return Error{ErrorCode::invalid_argument, "Give one or more checksums"};
    }
    return kinds;
}

/// Reads the file in parts of 1 MiB and gives each part to the selected digests.
Result<FileDigests> digest_file(const std::filesystem::path& file, const ChecksumKinds& kinds,
                                const std::function<void(u64)>& progress, const std::atomic<bool>* cancel) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return Error{ErrorCode::not_found, "Cannot open " + path_to_utf8(file)};
    }
    Digests digests(kinds);
    std::vector<u8> buffer(usize{1} << 20U);
    u64 done = 0;
    while (in) {
        if (cancel != nullptr && cancel->load()) {
            return Error{ErrorCode::conflict, "The checksum was cancelled"};
        }
        in.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const auto n = static_cast<usize>(in.gcount());
        if (n == 0) {
            break;
        }
        digests.update(std::span<const u8>(buffer.data(), n));
        done += n;
        if (progress) {
            progress(done);
        }
    }
    if (in.bad()) {
        return Error{ErrorCode::io, "Cannot read " + path_to_utf8(file)};
    }
    FileDigests d;
    d.file = file;
    digests.finish(d);
    return d;
}

/// Writes the SFV layout for CRC-32 and the md5sum layout for the others.
std::string checksum_file_text(ChecksumKind kind, const std::vector<FileDigests>& digests) {
    std::string text;
    if (kind == ChecksumKind::crc32) {
        text += "; Generated by DeckCast Dub\n";
        for (const auto& d : digests) {
            std::string crc = d.of(kind);
            for (auto& c : crc) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            text += path_to_utf8(d.file.filename()) + " " + crc + "\n";
        }
        return text;
    }
    for (const auto& d : digests) {
        text += d.of(kind) + "  " + path_to_utf8(d.file.filename()) + "\n";
    }
    return text;
}

/// Writes one file for each kind of the set, in the order of kChecksumKinds.
Result<std::vector<std::filesystem::path>> write_checksum_files(const std::filesystem::path& main,
                                                                const ChecksumKinds& kinds,
                                                                const std::vector<FileDigests>& digests) {
    std::vector<std::filesystem::path> files;
    for (const auto kind : kChecksumKinds) {
        if (!kinds.has(kind)) {
            continue;
        }
        auto path = main;
        path += checksum_extension(kind);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << checksum_file_text(kind, digests);
        if (!out) {
            return Error{ErrorCode::io, "Cannot write " + path_to_utf8(path)};
        }
        files.push_back(path);
    }
    return files;
}

}  // namespace dc::dub
