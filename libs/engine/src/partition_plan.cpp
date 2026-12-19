// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/partition_plan.hpp>
#include <deckcast/dub/time_format.hpp>
#include <deckcast/fs/volume_resize.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <map>
#include <random>
#include <span>
#include <utility>
#include <vector>

namespace dc::dub {

namespace {

/// The bytes of one read and one write of copy_sectors() and erase_sectors().
constexpr u64 kCopyChunkBytes = u64{4} << 20;

/// The bytes at the start and at the end of a range that a signatures erase writes over.
constexpr u64 kSignatureBytes = u64{1} << 20;

/// The xoshiro256** generator of the random bytes of a secure erase: fast, with no pattern that a tool can undo.
class Xoshiro256 {
public:
    /// Seeds the state with std::random_device through splitmix64, so that no state is all zeros.
    Xoshiro256() {
        std::random_device device;
        u64 seed = (u64{device()} << 32) ^ device();
        for (auto& word : state_) {
            seed += 0x9E3779B97F4A7C15ULL;
            u64 z = seed;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
            word = z ^ (z >> 31);
        }
    }

    /// Gives the next 64 random bits.
    u64 next() noexcept {
        const u64 result = rotl(state_[1] * 5, 7) * 9;
        const u64 t = state_[1] << 17;
        state_[2] ^= state_[0];
        state_[3] ^= state_[1];
        state_[1] ^= state_[2];
        state_[0] ^= state_[3];
        state_[2] ^= t;
        state_[3] = rotl(state_[3], 45);
        return result;
    }

    /// Fills bytes with random bits, eight at a time.
    void fill(std::span<u8> out) noexcept {
        usize i = 0;
        for (; i + 8 <= out.size(); i += 8) {
            const u64 v = next();
            std::memcpy(out.data() + i, &v, 8);
        }
        if (i < out.size()) {
            const u64 v = next();
            std::memcpy(out.data() + i, &v, out.size() - i);
        }
    }

private:
    /// Rotates the bits of a word to the left.
    static constexpr u64 rotl(u64 x, int k) noexcept { return (x << k) | (x >> (64 - k)); }

    std::array<u64, 4> state_{};
};

/// One pass of erase_sectors(): what it writes, or a check that the sectors are zeros.
enum class ErasePass : u8 { zeros, random, check };

/// The names of the erase modes, in the order of EraseMode.
constexpr std::array<const char*, 4> kEraseNames{"quick", "zeros", "random", "3pass"};

/// What a partition of the preview has as data, from PartitionPlan::data_state().
struct DataState {
    enum class Kind : u8 { drive, none, formatted, erased } kind{Kind::drive};  ///< The kind of data.
    u32 source{0};                                                              ///< drive: the partition of the drive.
    const fs::FormatOptions* format{nullptr};                                   ///< formatted: the file system.
};

/// Follows the operations and gives the data of a partition after them.
DataState data_state(const std::optional<fs::PartitionLayout>& disk, const std::vector<PartitionOp>& ops, u32 number) {
    std::map<u32, DataState> states;
    if (disk) {
        for (const auto& e : disk->entries()) {
            states[e.number] = DataState{DataState::Kind::drive, e.number, nullptr};
        }
    }
    for (const auto& op : ops) {
        switch (op.kind) {
            case PartitionOpKind::new_table: states.clear(); break;
            case PartitionOpKind::create:
            case PartitionOpKind::remove: states[op.number] = DataState{DataState::Kind::none, 0, nullptr}; break;
            case PartitionOpKind::format:
                states[op.number] = DataState{DataState::Kind::formatted, 0, &op.format};
                break;
            case PartitionOpKind::copy: {
                const auto found = states.find(op.source);
                states[op.number] =
                    found != states.end() ? found->second : DataState{DataState::Kind::none, 0, nullptr};
                break;
            }
            case PartitionOpKind::erase:
                if (op.number == 0) {
                    for (auto& [n, state] : states) {
                        state = DataState{DataState::Kind::erased, 0, nullptr};
                    }
                } else {
                    states[op.number] = DataState{DataState::Kind::erased, 0, nullptr};
                }
                break;
            case PartitionOpKind::move:
            case PartitionOpKind::change: break;
        }
    }
    const auto found = states.find(number);
    return found != states.end() ? found->second : DataState{DataState::Kind::none, 0, nullptr};
}

/// Gives "partition N".
std::string partition_text(u32 number) {
    return "partition " + std::to_string(number);
}

/// Gives the size of an entry for people, for example "512.0 MiB".
std::string entry_size(const fs::PartitionLayout& layout, const fs::LayoutEntry& entry) {
    return format_size(entry.sectors * layout.sector_bytes());
}

/// Finds a partition of a table, or fails with not_found.
Result<const fs::LayoutEntry*> find_entry(const fs::PartitionLayout& layout, u32 number) {
    const auto* entry = layout.find(number);
    if (entry == nullptr) {
        return fail(ErrorCode::not_found, "There is no partition " + std::to_string(number));
    }
    return entry;
}

/// Moves a partition and changes its size on a copy of a table. It tries the move first and then the size (the
/// order for a move to a lower sector, or a partition that grows), then the other order (a move to a higher sector
/// that the old size blocks). It keeps the copy that worked.
Result<void> move_and_resize(fs::PartitionLayout& layout, u32 number, u64 first, u64 sectors) {
    Result<void> first_error;
    for (const bool move_first : {true, false}) {
        auto copy = layout;
        Result<void> done = move_first ? copy.move(number, first) : copy.resize(number, sectors);
        if (done.ok()) {
            done = move_first ? copy.resize(number, sectors) : copy.move(number, first);
        }
        if (done.ok()) {
            layout = std::move(copy);
            return {};
        }
        if (move_first) {
            first_error = std::move(done);
        }
    }
    return first_error;
}

}  // namespace

/// Gives the name from the table of names.
const char* to_string(EraseMode mode) noexcept {
    return kEraseNames[static_cast<usize>(mode)];
}

/// Looks for the name in lower case, with the other names of quick and 3pass.
Result<EraseMode> parse_erase_mode(std::string_view name) {
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (lower == "signatures") {
        return EraseMode::signatures;
    }
    if (lower == "three-pass") {
        return EraseMode::three_pass;
    }
    for (usize i = 0; i < kEraseNames.size(); ++i) {
        if (lower == kEraseNames[i]) {
            return static_cast<EraseMode>(i);
        }
    }
    return fail(ErrorCode::invalid_argument,
                "Not an erase mode: " + std::string(name) + " (quick, zeros, random or 3pass)");
}

/// Fills the scheme of a new_table operation.
PartitionOp PartitionOp::new_table(fs::PartitionScheme scheme) {
    PartitionOp op;
    op.kind = PartitionOpKind::new_table;
    op.scheme = scheme;
    return op;
}

/// Fills the entry of a create operation.
PartitionOp PartitionOp::create(const fs::LayoutEntry& entry) {
    PartitionOp op;
    op.kind = PartitionOpKind::create;
    op.entry = entry;
    return op;
}

/// Fills the number of a remove operation.
PartitionOp PartitionOp::remove(u32 number) {
    PartitionOp op;
    op.kind = PartitionOpKind::remove;
    op.number = number;
    return op;
}

/// Fills the number and the new place of a move operation.
PartitionOp PartitionOp::move(u32 number, u64 first, u64 sectors, bool fit_volume) {
    PartitionOp op;
    op.kind = PartitionOpKind::move;
    op.number = number;
    op.first = first;
    op.sectors = sectors;
    op.fit_volume = fit_volume;
    return op;
}

/// Fills the number and the fields of a change operation.
PartitionOp PartitionOp::change(u32 number, const fs::LayoutEntry& fields) {
    PartitionOp op;
    op.kind = PartitionOpKind::change;
    op.number = number;
    op.entry = fields;
    return op;
}

/// Fills the number and the options of a format operation.
PartitionOp PartitionOp::format_as(u32 number, const fs::FormatOptions& options) {
    PartitionOp op;
    op.kind = PartitionOpKind::format;
    op.number = number;
    op.format = options;
    return op;
}

/// Fills the source and the place of a copy operation.
PartitionOp PartitionOp::copy(u32 source, u64 first, u64 sectors) {
    PartitionOp op;
    op.kind = PartitionOpKind::copy;
    op.source = source;
    op.first = first;
    op.sectors = sectors;
    return op;
}

/// Fills the number and the mode of an erase operation.
PartitionOp PartitionOp::erase(u32 number, EraseMode mode) {
    PartitionOp op;
    op.kind = PartitionOpKind::erase;
    op.number = number;
    op.erase_mode = mode;
    return op;
}

/// Keeps the table of the drive as the first preview.
PartitionPlan::PartitionPlan(std::optional<fs::PartitionLayout> disk, u64 disk_bytes, u32 sector_bytes)
    : disk_(std::move(disk)), preview_(disk_), disk_bytes_(disk_bytes), sector_bytes_(sector_bytes) {}

/// Does the operation on a copy of the preview, keeps the copy only when the operation worked, and keeps the old
/// preview for undo().
Result<u32> PartitionPlan::push(PartitionOp op) {
    auto next = preview_;
    auto number = step(next, op);
    if (!number.ok()) {
        return number;
    }
    history_.push_back(std::move(preview_));
    preview_ = std::move(next);
    ops_.push_back(std::move(op));
    return number;
}

/// Drops the last operation and takes back the preview from before it, with no new work on the table.
bool PartitionPlan::undo() {
    if (ops_.empty()) {
        return false;
    }
    ops_.pop_back();
    preview_ = std::move(history_.back());
    history_.pop_back();
    return true;
}

/// Drops the operations and shows the table of the drive.
void PartitionPlan::clear() {
    ops_.clear();
    history_.clear();
    preview_ = disk_;
}

/// Gives the file system of a formatted state.
const fs::FormatOptions* PartitionPlan::pending_format(u32 number) const noexcept {
    const auto state = data_state(disk_, ops_, number);
    return state.kind == DataState::Kind::formatted ? state.format : nullptr;
}

/// Tells if the data is the data of the drive partition with the same number.
bool PartitionPlan::keeps_data(u32 number) const noexcept {
    const auto state = data_state(disk_, ops_, number);
    return state.kind == DataState::Kind::drive && state.source == number;
}

/// Gives the partition of the drive of a state with data of the drive.
u32 PartitionPlan::data_source(u32 number) const noexcept {
    const auto state = data_state(disk_, ops_, number);
    return state.kind == DataState::Kind::drive ? state.source : 0;
}

/// Tells if the state is erased.
bool PartitionPlan::erased(u32 number) const noexcept {
    return data_state(disk_, ops_, number).kind == DataState::Kind::erased;
}

/// Shrinks the file system before the copy (at the old place), or grows it after the copy (at the new place), so
/// that it is never larger than its partition. The copy moves the sectors that both sizes have. Each step gets a
/// part of the progress.
Result<void> PartitionPlan::move_data(fs::RawDrive& drive, const PartitionOp& op, const fs::LayoutEntry& old,
                                      const fs::LayoutEntry& now, const std::function<void(f64)>& progress,
                                      const std::atomic<bool>* cancel) {
    const u64 sector = drive.sector_size();
    const bool moves = now.first != old.first;
    const bool fit = op.fit_volume && now.sectors != old.sectors && fs::can_resize_volume(drive, old.first * sector);
    const f64 steps = (moves ? 1.0 : 0.0) + (fit ? 1.0 : 0.0);
    f64 step_at = 0.0;
    /// Gives the progress of one step as a part of the progress of the move.
    const auto part = [&progress, &step_at, steps](f64 f) {
        if (progress && steps > 0.0) {
            progress((step_at + f) / steps);
        }
    };
    const auto resize = [&](u64 at, u64 from, u64 to) -> Result<void> {
        auto r = fs::resize_volume(drive, at * sector, from * sector, to * sector, part, cancel);
        step_at += 1.0;
        return r.ok() ? Result<void>{} : Result<void>(r.error());
    };
    if (fit && now.sectors < old.sectors) {
        if (auto r = resize(old.first, old.sectors, now.sectors); !r.ok()) {
            return r;
        }
    }
    if (moves) {
        const u64 sectors = std::min(now.sectors, old.sectors);
        if (auto copied = copy_sectors(drive, old.first, now.first, sectors, part); !copied.ok()) {
            return copied;
        }
        step_at += 1.0;
        if (auto moved = fs::relocate_volume(drive, now.first, sectors); !moved.ok()) {
            return moved.error();
        }
    }
    if (fit && now.sectors > old.sectors) {
        return resize(now.first, old.sectors, now.sectors);
    }
    return {};
}

/// Does each operation on a copy of the table of the drive, with the copy of a move and the file system of a
/// format on the drive, then writes the table.
Result<void> PartitionPlan::apply(PartitionEditor& editor, const std::function<void(f64)>& progress,
                                  const std::atomic<bool>* cancel) const {
    if (ops_.empty()) {
        return {};
    }
    auto layout = disk_;
    const auto count = static_cast<f64>(ops_.size() + 1);
    for (usize i = 0; i < ops_.size(); ++i) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "Cancelled. The partition table was not written.");
        }
        /// Gives the progress of the operation as a part of the progress of the plan.
        const std::function<void(f64)> part = [&progress, i, count](f64 f) {
            if (progress) {
                progress((static_cast<f64>(i) + f) / count);
            }
        };
        auto op = ops_[i];
        if (op.kind == PartitionOpKind::erase && op.number == 0) {
            auto done = step(layout, op);
            if (!done.ok()) {
                return done.error();
            }
            const u64 sector = std::max<u64>(editor.drive().sector_size(), 1);
            if (auto erased =
                    erase_sectors(editor.drive(), 0, editor.drive().size() / sector, op.erase_mode, part, cancel);
                !erased.ok()) {
                return erased;
            }
            part(1.0);
            continue;
        }
        std::optional<fs::LayoutEntry> old;
        if (op.kind == PartitionOpKind::move && layout) {
            if (const auto* e = layout->find(op.number)) {
                old = *e;
            }
        }
        if (auto done = step(layout, op); !done.ok()) {
            return done.error();
        }
        if (op.kind == PartitionOpKind::move && old) {
            const auto& now = *layout->find(op.number);
            if (auto moved = move_data(editor.drive(), op, *old, now, part, cancel); !moved.ok()) {
                return moved;
            }
        } else if (op.kind == PartitionOpKind::copy) {
            const auto& from = *layout->find(op.source);
            const auto& to = *layout->find(op.number);
            if (auto copied = copy_sectors(editor.drive(), from.first, to.first, from.sectors, part); !copied.ok()) {
                return copied;
            }
            if (auto moved = fs::relocate_volume(editor.drive(), to.first, from.sectors); !moved.ok()) {
                return moved.error();
            }
        } else if (op.kind == PartitionOpKind::erase) {
            const auto& e = *layout->find(op.number);
            if (auto erased = erase_sectors(editor.drive(), e.first, e.sectors, op.erase_mode, part, cancel);
                !erased.ok()) {
                return erased;
            }
        } else if (op.kind == PartitionOpKind::format) {
            auto formatted = fs::format_partition(editor.drive(), *layout, op.number, op.format, part, cancel);
            if (!formatted.ok()) {
                return formatted.error();
            }
        }
        part(1.0);
    }
    if (!layout) {
        return {};
    }
    if (auto written = editor.write(*layout); !written.ok()) {
        return written;
    }
    if (progress) {
        progress(1.0);
    }
    return {};
}

/// Does the operation with dc::fs::PartitionLayout and writes its text with the number and the type that the table
/// gives.
Result<u32> PartitionPlan::step(std::optional<fs::PartitionLayout>& layout, PartitionOp& op) const {
    if (op.kind == PartitionOpKind::new_table) {
        auto made = fs::PartitionLayout::make(op.scheme, disk_bytes_, sector_bytes_);
        if (!made.ok()) {
            return made.error();
        }
        layout = std::move(made).value();
        op.text = std::string("Create a new ") + partition_scheme_name(op.scheme) + " partition table";
        return u32{0};
    }
    if (op.kind == PartitionOpKind::erase && op.number == 0) {
        layout.reset();
        op.text = op.erase_mode == EraseMode::signatures
                      ? std::string("Erase the drive (the first and the last MiB: the table and the signatures)")
                      : std::string("Secure erase the whole drive (") + to_string(op.erase_mode) + ")";
        return u32{0};
    }
    if (!layout) {
        return fail(ErrorCode::conflict, "The drive has no partition table. Create a partition table first.");
    }
    auto& table = *layout;
    if (op.kind == PartitionOpKind::copy) {
        auto from = find_entry(table, op.source);
        if (!from.ok()) {
            return from.error();
        }
        const fs::LayoutEntry& src = *from.value();
        if (op.sectors != 0 && op.sectors < src.sectors) {
            return fail(ErrorCode::invalid_argument, "A copy cannot be smaller than the partition that it copies");
        }
        fs::LayoutEntry entry = src;
        entry.number = 0;
        entry.first = op.first;
        entry.sectors = op.sectors != 0 ? op.sectors : src.sectors;
        entry.bootable = false;
        entry.guid = {};
        auto number = table.add(entry);
        if (!number.ok()) {
            return number;
        }
        op.number = number.value();
        const auto& e = *table.find(op.number);
        op.text = "Copy " + partition_text(op.source) + " to " + partition_text(op.number) + ": sector " +
                  std::to_string(e.first) + ", " + entry_size(table, e);
        return op.number;
    }
    if (op.kind == PartitionOpKind::create) {
        auto number = table.add(op.entry);
        if (!number.ok()) {
            return number;
        }
        op.number = number.value();
        const auto& e = *table.find(op.number);
        op.text = "Create " + partition_text(op.number) + ": " + table.type_text(e) + ", " + entry_size(table, e) +
                  (e.logical ? ", logical" : "");
        return op.number;
    }
    auto found = find_entry(table, op.number);
    if (!found.ok()) {
        return found.error();
    }
    const fs::LayoutEntry before = *found.value();
    Result<void> done;
    switch (op.kind) {
        case PartitionOpKind::remove:
            done = table.remove(op.number);
            op.text = "Delete " + partition_text(op.number) + " (" + entry_size(table, before) + ")";
            break;
        case PartitionOpKind::move:
            done = move_and_resize(table, op.number, op.first, op.sectors);
            if (done.ok()) {
                const auto& e = *table.find(op.number);
                const bool fit = op.fit_volume && e.sectors != before.sectors;
                op.text =
                    (e.first != before.first ? "Move " : "Resize ") + partition_text(op.number) +
                    (fit ? std::string(e.sectors > before.sectors ? " and grow" : " and shrink") + " its file system"
                         : std::string()) +
                    ": sector " + std::to_string(e.first) + ", " + entry_size(table, e);
            }
            break;
        case PartitionOpKind::change:
            done = table.update(op.number, op.entry);
            if (done.ok()) {
                const auto& e = *table.find(op.number);
                op.text = "Change " + partition_text(op.number) + ": " + table.type_text(e) +
                          (e.bootable ? ", bootable" : "") + (e.name.empty() ? "" : ", \"" + e.name + "\"");
            }
            break;
        case PartitionOpKind::format:
            done = table.update(op.number, fs::with_volume_type(before, op.format.kind));
            op.text = "Format " + partition_text(op.number) + " as " + fs::to_string(op.format.kind) +
                      (op.format.label.empty() ? "" : " \"" + op.format.label + "\"");
            break;
        case PartitionOpKind::erase:
            op.text = op.erase_mode == EraseMode::signatures
                          ? "Erase " + partition_text(op.number) + " (the first and the last MiB)"
                          : "Secure erase " + partition_text(op.number) + " (" + to_string(op.erase_mode) + ", " +
                                entry_size(table, before) + ")";
            break;
        case PartitionOpKind::new_table:
        case PartitionOpKind::create:
        case PartitionOpKind::copy: break;
    }
    if (!done.ok()) {
        return done.error();
    }
    return op.number;
}

/// Copies whole chunks through one buffer, from the start when the data moves down and from the end when it moves
/// up, so that no chunk is read after a write over it.
Result<void> copy_sectors(fs::RawDrive& drive, u64 from, u64 to, u64 sectors,
                          const std::function<void(f64)>& progress) {
    const u64 sector = drive.sector_size();
    if (sector == 0 || from == to || sectors == 0) {
        return {};
    }
    const u64 chunk = std::max<u64>(1, kCopyChunkBytes / sector);
    std::vector<u8> buffer(static_cast<usize>(std::min(chunk, sectors) * sector));
    const bool up = to > from;
    for (u64 done = 0; done < sectors;) {
        const u64 count = std::min(chunk, sectors - done);
        const u64 offset = up ? sectors - done - count : done;
        const std::span<u8> part(buffer.data(), static_cast<usize>(count * sector));
        if (auto read = drive.read((from + offset) * sector, part); !read.ok()) {
            return read;
        }
        if (auto written = drive.write((to + offset) * sector, part); !written.ok()) {
            return written;
        }
        done += count;
        if (progress) {
            progress(static_cast<f64>(done) / static_cast<f64>(sectors));
        }
    }
    return drive.flush();
}

namespace {

/// Writes zeros or random bytes over a range, or checks that it is zeros (with memcmp() against a buffer of zeros,
/// the fastest compare), in chunks. The progress gives the part of
/// the range that is done.
Result<void> erase_pass(fs::RawDrive& drive, u64 first, u64 sectors, ErasePass pass, std::vector<u8>& buffer,
                        const std::vector<u8>& zeros, Xoshiro256& random, const std::function<void(u64)>& done_sectors,
                        const std::atomic<bool>* cancel) {
    const u64 sector = drive.sector_size();
    const u64 chunk = buffer.size() / sector;
    if (pass == ErasePass::zeros) {
        std::fill(buffer.begin(), buffer.end(), u8{0});
    }
    for (u64 done = 0; done < sectors;) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The erase was cancelled");
        }
        const u64 count = std::min(chunk, sectors - done);
        const std::span<u8> part(buffer.data(), static_cast<usize>(count * sector));
        const u64 offset = (first + done) * sector;
        if (pass == ErasePass::check) {
            if (auto read = drive.read(offset, part); !read.ok()) {
                return read;
            }
            if (std::memcmp(part.data(), zeros.data(), part.size()) != 0) {
                return fail(ErrorCode::io, "The drive does not keep the zeros at sector " +
                                               std::to_string(first + done) + ". The erase is not complete.");
            }
        } else {
            if (pass == ErasePass::random) {
                random.fill(part);
            }
            if (auto written = drive.write(offset, part); !written.ok()) {
                return written;
            }
        }
        done += count;
        done_sectors(count);
    }
    return {};
}

/// Gives the passes of a mode. A signatures erase writes zeros once, without a check.
std::vector<ErasePass> erase_passes(EraseMode mode) {
    switch (mode) {
        case EraseMode::signatures: return {ErasePass::zeros};
        case EraseMode::zeros: return {ErasePass::zeros, ErasePass::check};
        case EraseMode::random: return {ErasePass::random};
        case EraseMode::three_pass: return {ErasePass::random, ErasePass::random, ErasePass::zeros, ErasePass::check};
    }
    return {ErasePass::zeros};
}

}  // namespace

/// Runs each pass of the mode over all ranges with one buffer, and flushes the drive after each pass that writes.
Result<void> erase_sector_ranges(fs::RawDrive& drive, const std::vector<SectorRange>& ranges, EraseMode mode,
                                 const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const u64 sector = drive.sector_size();
    u64 longest = 0;
    u64 sectors = 0;
    for (const auto& r : ranges) {
        longest = std::max(longest, r.sectors);
        sectors += r.sectors;
    }
    if (sector == 0 || sectors == 0) {
        return {};
    }
    const std::vector<ErasePass> passes = erase_passes(mode);
    const u64 total = sectors * passes.size();
    const u64 chunk = std::max<u64>(1, kCopyChunkBytes / sector);
    std::vector<u8> buffer(static_cast<usize>(std::min(chunk, longest) * sector));
    const bool checks = std::find(passes.begin(), passes.end(), ErasePass::check) != passes.end();
    const std::vector<u8> zeros(checks ? buffer.size() : 0, u8{0});
    Xoshiro256 random;
    u64 finished = 0;
    /// Adds sectors to the count of done sectors and gives the progress.
    const std::function<void(u64)> done_sectors = [&](u64 count) {
        finished += count;
        if (progress) {
            progress(static_cast<f64>(finished) / static_cast<f64>(total));
        }
    };
    for (const ErasePass pass : passes) {
        for (const auto& r : ranges) {
            if (auto done = erase_pass(drive, r.first, r.sectors, pass, buffer, zeros, random, done_sectors, cancel);
                !done.ok()) {
                return done;
            }
        }
        if (pass != ErasePass::check) {
            if (auto flushed = drive.flush(); !flushed.ok()) {
                return flushed;
            }
        }
    }
    return {};
}

/// Erases the whole range, or for a signatures erase only its first and its last MiB.
Result<void> erase_sectors(fs::RawDrive& drive, u64 first, u64 sectors, EraseMode mode,
                           const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const u64 sector = drive.sector_size();
    if (sector == 0 || sectors == 0) {
        return {};
    }
    std::vector<SectorRange> ranges{{first, sectors}};
    if (mode == EraseMode::signatures) {
        const u64 edge = std::min(sectors, std::max<u64>(kSignatureBytes / sector, 1));
        ranges = {{first, edge}};
        if (sectors > edge) {
            const u64 tail = std::min(edge, sectors - edge);
            ranges.push_back({first + sectors - tail, tail});
        }
    }
    return erase_sector_ranges(drive, ranges, mode, progress, cancel);
}

}  // namespace dc::dub
