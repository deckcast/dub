// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/partition_plan.hpp>
#include <deckcast/dub/time_format.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace dc::dub {

namespace {

/// The bytes of one read and one write of copy_sectors().
constexpr u64 kCopyChunkBytes = u64{4} << 20;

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
PartitionOp PartitionOp::move(u32 number, u64 first, u64 sectors) {
    PartitionOp op;
    op.kind = PartitionOpKind::move;
    op.number = number;
    op.first = first;
    op.sectors = sectors;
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

/// Looks for the last format of the partition after the last operation that made the partition again.
const fs::FormatOptions* PartitionPlan::pending_format(u32 number) const noexcept {
    const fs::FormatOptions* found = nullptr;
    for (const auto& op : ops_) {
        if (op.kind == PartitionOpKind::new_table ||
            (op.number == number && (op.kind == PartitionOpKind::create || op.kind == PartitionOpKind::remove))) {
            found = nullptr;
        } else if (op.kind == PartitionOpKind::format && op.number == number) {
            found = &op.format;
        }
    }
    return found;
}

/// Looks for an operation that gives the partition other data than the drive has there now.
bool PartitionPlan::keeps_data(u32 number) const noexcept {
    if (!disk_ || disk_->find(number) == nullptr) {
        return false;
    }
    return std::none_of(ops_.begin(), ops_.end(), [number](const PartitionOp& op) {
        return op.kind == PartitionOpKind::new_table ||
               (op.number == number && op.kind != PartitionOpKind::change && op.kind != PartitionOpKind::move);
    });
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
            if (now.first != old->first) {
                const u64 sectors = std::min(now.sectors, old->sectors);
                if (auto copied = copy_sectors(editor.drive(), old->first, now.first, sectors, part); !copied.ok()) {
                    return copied;
                }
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
    if (!layout) {
        return fail(ErrorCode::conflict, "The drive has no partition table. Create a partition table first.");
    }
    auto& table = *layout;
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
                op.text = (e.first != before.first ? "Move " : "Resize ") + partition_text(op.number) + ": sector " +
                          std::to_string(e.first) + ", " + entry_size(table, e);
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
        case PartitionOpKind::new_table:
        case PartitionOpKind::create: break;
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

}  // namespace dc::dub
