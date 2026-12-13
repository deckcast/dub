// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/data_session.hpp"

#include <deckcast/dub/media_state.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The most sectors of one READ (10) command.
constexpr u32 kReadSectors = 32;

/// Counts the files of a volume.
u64 count_files(fs::IsoVolume& volume) {
    u64 files = 0;
    auto walked = volume.walk([&files](const std::string& /*path*/, const fs::Entry& entry) {
        files += entry.folder ? 0 : 1;
        return true;
    });
    return walked.ok() ? files : 0;
}

/// Reads the target and opens the volume of the last session on the source.
Result<SessionTarget> open_target(cd::Drive& drive, std::unique_ptr<DriveBlockSource>& source,
                                  std::optional<fs::IsoVolume>& volume) {
    auto state = read_media_state(drive);
    if (!state.ok()) {
        return state.error();
    }
    const MediaState& s = state.value();
    if (s.status == cd::DiscStatus::empty) {
        return Error{ErrorCode::invalid_argument, "The disc is blank. Write the first session as a normal data disc."};
    }
    if (s.status != cd::DiscStatus::incomplete) {
        return Error{ErrorCode::invalid_argument,
                     "The disc is closed. Only an appendable disc can take a new session."};
    }
    auto info = drive.read_session_info();
    if (!info.ok()) {
        return info.error();
    }
    if (!info.value().data) {
        return Error{ErrorCode::unsupported, "The last session of the disc has no data track."};
    }
    SessionTarget target;
    target.sessions = info.value().last_session;
    target.last_session = info.value().start;
    target.next_writable = s.used;
    target.free = s.free;
    source = std::make_unique<DriveBlockSource>(drive, static_cast<u64>(std::max(s.used, 0)));
    fs::IsoOptions options;
    options.session_start = static_cast<u64>(std::max(target.last_session, 0));
    options.prefer_joliet = true;
    if (!fs::has_iso9660(*source, options.session_start)) {
        return Error{ErrorCode::unsupported, "The last session of the disc has no ISO 9660 volume."};
    }
    auto opened = fs::open_iso9660(*source, options);
    if (!opened.ok()) {
        return opened.error();
    }
    volume.emplace(std::move(opened).value());
    target.label = volume->info().label;
    target.files = count_files(*volume);
    return target;
}

/// Plans the image with the volume, and checks the space.
Result<DataBuildReport> plan_with(DataBuildSettings& build, fs::IsoVolume& volume, const SessionTarget& target) {
    build.previous = &volume;
    build.session_start = static_cast<u64>(target.next_writable);
    auto plan = plan_data_image(build);
    if (!plan.ok()) {
        return plan.error();
    }
    if (target.free > 0 && plan.value().sectors > static_cast<u64>(target.free)) {
        return Error{ErrorCode::invalid_argument, "The new session needs " + std::to_string(plan.value().sectors) +
                                                      " sectors, but the disc has " + std::to_string(target.free) +
                                                      " free."};
    }
    return plan;
}

}  // namespace

/// Reads the sectors in parts that the drive takes.
Result<void> DriveBlockSource::read(u64 first, u32 count, std::span<u8> out) {
    if (first + count > blocks_) {
        return Error{ErrorCode::invalid_argument, "The read is past the written area of the disc."};
    }
    if (out.size() < static_cast<usize>(count) * 2048) {
        return Error{ErrorCode::invalid_argument, "The buffer is too small for the sectors."};
    }
    for (u32 done = 0; done < count;) {
        const u32 n = std::min(kReadSectors, count - done);
        auto ok = drive_.read_data(static_cast<s32>(first + done), static_cast<u16>(n),
                                   out.subspan(static_cast<usize>(done) * 2048, static_cast<usize>(n) * 2048));
        if (!ok.ok()) {
            return ok;
        }
        done += n;
    }
    return {};
}

/// Opens the last session and gives its facts.
Result<SessionTarget> read_session_target(cd::Drive& drive) {
    std::unique_ptr<DriveBlockSource> source;
    std::optional<fs::IsoVolume> volume;
    return open_target(drive, source, volume);
}

/// Opens the last session, then plans the image with it.
Result<SessionAppend> plan_data_session(cd::Drive& drive, const DataBuildSettings& build) {
    std::unique_ptr<DriveBlockSource> source;
    std::optional<fs::IsoVolume> volume;
    auto target = open_target(drive, source, volume);
    if (!target.ok()) {
        return target.error();
    }
    DataBuildSettings settings = build;
    auto plan = plan_with(settings, *volume, target.value());
    if (!plan.ok()) {
        return plan.error();
    }
    SessionAppend out;
    out.target = std::move(target).value();
    out.build = std::move(plan).value();
    return out;
}

/// Builds the image of the new session, then writes it at the next writable sector.
Result<SessionAppend> append_data_session(cd::Drive& drive, DataBuildSettings build, DataBurnSettings burn,
                                          const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    std::unique_ptr<DriveBlockSource> source;
    std::optional<fs::IsoVolume> volume;
    auto target = open_target(drive, source, volume);
    if (!target.ok()) {
        return target.error();
    }
    if (auto plan = plan_with(build, *volume, target.value()); !plan.ok()) {
        return plan.error();
    }
    const auto part = [&progress](f64 from, f64 size) {
        return [&progress, from, size](f64 p) {
            if (progress) {
                progress(from + p * size);
            }
        };
    };
    auto built = build_data_image(build, part(0.0, 0.3), cancel);
    if (!built.ok()) {
        return built.error();
    }
    burn.copies = 1;
    burn.verify = burn.verify && !burn.test_write;
    auto written = burn_data_image(drive, built.value().image, burn, part(0.3, 0.7), {}, cancel);
    if (!written.ok()) {
        return written.error();
    }
    SessionAppend out;
    out.target = std::move(target).value();
    out.build = std::move(built).value();
    out.burn = std::move(written).value();
    if (!out.burn.discs.empty() && out.burn.discs.front().start != out.target.next_writable) {
        return Error{ErrorCode::io, "The drive wrote the session at sector " +
                                        std::to_string(out.burn.discs.front().start) + ", not at sector " +
                                        std::to_string(out.target.next_writable) +
                                        ". The new volume does not point to its files."};
    }
    return out;
}

}  // namespace dc::dub
