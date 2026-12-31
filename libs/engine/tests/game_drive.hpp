// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// An emulated TSSTcorp drive with the Kreon firmware and an Xbox disc, for the tests of the read and of Explore.

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/mmc.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::dub::test {

/// The disc and the state of the emulated drive. The test keeps it, because the browser takes the drive.
struct GameDriveState {
    std::vector<u8> image;  ///< The sectors of the disc.
    s32 blank{0};           ///< The number of protected sectors at the end of the disc. A read of them fails.
    bool kreon{true};       ///< The drive has the Kreon firmware.
    u16 profile{cd::profile::dvd_rom};  ///< The profile of the disc.
    int lock{0};                        ///< The lock state of the firmware.

    /// Gives the number of sectors of the disc.
    [[nodiscard]] s32 sectors() const noexcept { return static_cast<s32>(image.size() / 2048); }
};

/// Shows 16 sectors in the locked state and the whole disc in the unlocked state.
class GameDrive final : public cd::ScsiTransport {
public:
    /// Makes a drive with a state.
    explicit GameDrive(GameDriveState& state) : state_(state) {}

    /// Answers the commands that the readers send. Other commands are refused.
    Result<cd::ScsiStatus> execute(const cd::Cdb& cdb, std::span<u8> data, cd::DataDirection /*direction*/,
                                   std::chrono::milliseconds /*timeout*/) override {
        const auto& b = cdb.bytes;
        const s32 size = state_.lock == 2 || !state_.kreon ? state_.sectors() : 16;
        std::fill(data.begin(), data.end(), u8{0});
        switch (b[0]) {
            case 0x12: {
                constexpr std::string_view name = "TSSTcorpDVD-ROM SH-D163A";
                std::copy(name.begin(), name.end(), data.begin() + 8);
                return cd::ScsiStatus{};
            }
            case 0x25: endian::put_be32(data.data(), static_cast<u32>(size - 1)); return cd::ScsiStatus{};
            case 0x46:
                data[6] = static_cast<u8>(state_.profile >> 8U);
                data[7] = static_cast<u8>(state_.profile);
                return cd::ScsiStatus{};
            case 0x28:
                return read(static_cast<s32>(endian::be32(b.data() + 2)), endian::be16(b.data() + 7), size, data);
            case 0xAD:
                if (b[11] == 0xC0 && state_.lock == 2) {
                    put_security(data);
                    return cd::ScsiStatus{};
                }
                return refused(5, 0x24);
            case 0xFF:
                if (!state_.kreon) {
                    return refused(5, 0x20);
                }
                if (b[3] == 0x10) {
                    constexpr std::array<u8, 6> features{0xA5, 0x5A, 0x5A, 0xA5, 0x02, 0x01};
                    std::copy(features.begin(), features.end(), data.begin());
                } else {
                    state_.lock = b[4];
                }
                return cd::ScsiStatus{};
            default: return refused(5, 0x20);
        }
    }

private:
    /// Gives a refused command.
    static cd::ScsiStatus refused(int key, int asc) {
        cd::ScsiStatus status;
        status.status = 2;
        status.sense = {key, asc, 0};
        return status;
    }

    /// Reads sectors of the image. A protected sector is a medium error.
    cd::ScsiStatus read(s32 lba, s32 count, s32 size, std::span<u8> data) const {
        if (lba + count > size) {
            return refused(5, 0x21);
        }
        if (lba + count > state_.sectors() - state_.blank) {
            return refused(3, 0x11);
        }
        std::copy_n(state_.image.begin() + ssize{lba} * 2048, ssize{count} * 2048, data.begin());
        return {};
    }

    /// Writes the security sector of an Xbox disc with one range at the end of the disc.
    void put_security(std::span<u8> data) const {
        /// Writes a number of 24 bits.
        const auto put = [data](usize at, s32 value) {
            data[at] = static_cast<u8>(value >> 16);
            data[at + 1] = static_cast<u8>(value >> 8);
            data[at + 2] = static_cast<u8>(value);
        };
        put(13, 0x2033AF);
        if (state_.blank > 0) {
            put(0x661 + 3, 0x30000 + state_.sectors() - state_.blank);
            put(0x661 + 6, 0x30000 + state_.sectors() - 1);
        }
    }

    GameDriveState& state_;
};

/// Makes a drive with the state.
inline std::unique_ptr<cd::Drive> make_game_drive(GameDriveState& state) {
    return std::make_unique<cd::Drive>(std::make_unique<GameDrive>(state));
}

}  // namespace dc::dub::test
