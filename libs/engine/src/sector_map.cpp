// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/sector_map.hpp>

#include <deckcast/dub/disc_user_source.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/udf_reader.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <string>

namespace dc::dub {
namespace {

/// The rank of each class, by the value of the class: errors first, then data, then the rest.
constexpr std::array<u8, kSectorClassCount> kRanks{
    50,  // good
    90,  // bad_data
    92,  // bad_header
    94,  // missing
    10,  // unformatted
    40,  // boot
    38,  // fat
    36,  // root_folder
    34,  // folder
    32,  // file
    12,  // free
    60,  // lost
    30,  // audio
    30,  // mode1
    30,  // mode2_form1
    30,  // mode2_form2
    20,  // pregap
    5,   // gap
    15,  // empty
    96,  // unreadable
    98,  // edc_error
    40,  // system_area
    38,  // volume_records
    12,  // unused
};

/// The 12 bytes of the sync pattern of a data sector.
constexpr std::array<u8, 12> kSync{0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

/// The sectors that map_disc_image() reads at a time.
constexpr u32 kChunkSectors = 64;

/// Gives a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Gives a little-endian 32-bit value.
u32 le32(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Tells if all bytes are zero: eight bytes at a time.
bool all_zero(std::span<const u8> bytes) noexcept {
    usize i = 0;
    u64 acc = 0;
    for (; i + 8 <= bytes.size(); i += 8) {
        u64 v = 0;
        std::memcpy(&v, bytes.data() + i, 8);
        acc |= v;
    }
    for (; i < bytes.size(); ++i) {
        acc |= bytes[i];
    }
    return acc == 0;
}

/// Gives the class of the user data of a sector of a data mode: empty when it is all zeros.
SectorClass data_or_empty(std::span<const u8> user, SectorClass data) noexcept {
    return all_zero(user) ? SectorClass::empty : data;
}

/// Gives the class of each read state of a flux map.
SectorClass class_of(fs::FluxSectorState state) noexcept {
    switch (state) {
        case fs::FluxSectorState::good: return SectorClass::good;
        case fs::FluxSectorState::bad_data: return SectorClass::bad_data;
        case fs::FluxSectorState::bad_header: return SectorClass::bad_header;
        case fs::FluxSectorState::missing: return SectorClass::missing;
    }
    return SectorClass::missing;
}

/// The geometry of a floppy image: from the BIOS parameter block when it is sane, else from the format table.
struct FloppyGeometry {
    u32 cylinders{0};  ///< The cylinders.
    u32 heads{0};      ///< The heads.
    u32 sectors{0};    ///< The sectors of a track side.
};

/// Reads the sectors per track and the heads of the boot sector; falls back to the floppy format of the size.
FloppyGeometry floppy_geometry(std::span<const u8> image, u32 sector_bytes) {
    FloppyGeometry g;
    const u64 total = image.size() / sector_bytes;
    if (image.size() >= 512) {
        const u32 spt = le16(image.data() + 24);
        const u32 heads = le16(image.data() + 26);
        if (spt >= 1 && spt <= 63 && heads >= 1 && heads <= 2 && total % (u64{spt} * heads) == 0) {
            g.sectors = spt;
            g.heads = heads;
            g.cylinders = static_cast<u32>(total / (u64{spt} * heads));
            return g;
        }
    }
    if (const auto* format = fs::find_floppy_format(u64{image.size()}); format != nullptr) {
        g.cylinders = format->cylinders;
        g.heads = format->heads;
        g.sectors = format->sectors_per_track;
        return g;
    }
    // Not a known format: one track side with all sectors.
    g.cylinders = 1;
    g.heads = 1;
    g.sectors = static_cast<u32>(std::max<u64>(total, 1));
    return g;
}

/// Marks the clusters of a byte range of the volume with a class.
void mark_clusters(std::vector<SectorClass>& clusters, u64 data_offset, u32 cluster_bytes, const fs::Extent& extent,
                   SectorClass c) {
    if (extent.block < data_offset || cluster_bytes == 0) {
        return;
    }
    const u64 first = (extent.block - data_offset) / cluster_bytes;
    const u64 count = (extent.length + cluster_bytes - 1) / cluster_bytes;
    for (u64 i = first; i < first + count && i < clusters.size(); ++i) {
        clusters[i] = c;
    }
}

/// Walks the folders of a FAT volume from a folder and marks the clusters of each folder and file. seen stops a
/// loop of folders on a broken volume.
Result<void> mark_folder(fs::FatVolume& volume, const fs::Entry& folder, std::vector<SectorClass>& clusters,
                         u64 data_offset, std::set<u64>& seen, u32 depth) {
    if (depth > 64) {
        return {};
    }
    auto entries = volume.list(folder);
    if (!entries.ok()) {
        return entries.error();
    }
    const u32 cluster_bytes = volume.info().cluster_bytes;
    for (const auto& e : entries.value()) {
        if (e.id != 0 && !seen.insert(e.id).second) {
            continue;
        }
        auto places = volume.extents(e);
        if (!places.ok()) {
            continue;  // A broken chain: its clusters stay lost.
        }
        for (const auto& x : places.value()) {
            mark_clusters(clusters, data_offset, cluster_bytes, x, e.folder ? SectorClass::folder : SectorClass::file);
        }
        if (e.folder) {
            if (auto r = mark_folder(volume, e, clusters, data_offset, seen, depth + 1); !r.ok()) {
                return r;
            }
        }
    }
    return {};
}

}  // namespace

/// Gives the legend name of each class.
const char* to_string(SectorClass c) noexcept {
    switch (c) {
        case SectorClass::good: return "Good";
        case SectorClass::bad_data: return "Bad data CRC";
        case SectorClass::bad_header: return "Bad ID CRC";
        case SectorClass::missing: return "Not found";
        case SectorClass::unformatted: return "Unformatted";
        case SectorClass::boot: return "Boot sector";
        case SectorClass::fat: return "FAT";
        case SectorClass::root_folder: return "Root folder";
        case SectorClass::folder: return "Folder";
        case SectorClass::file: return "File";
        case SectorClass::free: return "Free";
        case SectorClass::lost: return "Used, in no file";
        case SectorClass::audio: return "Audio";
        case SectorClass::mode1: return "Mode 1 data";
        case SectorClass::mode2_form1: return "Mode 2 Form 1";
        case SectorClass::mode2_form2: return "Mode 2 Form 2";
        case SectorClass::pregap: return "Pregap";
        case SectorClass::gap: return "Not in the image";
        case SectorClass::empty: return "Empty (zeros)";
        case SectorClass::unreadable: return "Unreadable (no sync)";
        case SectorClass::edc_error: return "EDC error";
        case SectorClass::system_area: return "System area";
        case SectorClass::volume_records: return "Volume records";
        case SectorClass::unused: return "Not in a file";
    }
    return "Unknown";
}

/// Reads the rank table.
u8 sector_class_rank(SectorClass c) noexcept {
    return kRanks[static_cast<usize>(c)];
}

/// Adds the counts of all classes.
u64 SectorMap::total() const noexcept {
    u64 n = 0;
    for (const u64 c : counts_) {
        n += c;
    }
    return n;
}

/// Keeps the size; the index grows with the tracks.
SurfaceMap::SurfaceMap(std::string title, u32 cylinders, u32 heads)
    : SectorMap(std::move(title)), cylinders_(cylinders), heads_(std::max<u32>(heads, 1)) {
    index_.assign(usize{cylinders_} * heads_, 0);
}

/// Looks up the index of the cylinder and the head.
const SurfaceTrack* SurfaceMap::track(u32 cylinder, u32 head) const noexcept {
    if (cylinder >= cylinders_ || head >= heads_) {
        return nullptr;
    }
    const u32 at = index_[usize{cylinder} * heads_ + head];
    return at == 0 ? nullptr : &tracks_[at - 1];
}

/// Grows the size when needed, rebuilds the index for a new head count, and counts the spots.
void SurfaceMap::add_track(SurfaceTrack track) {
    const u32 heads = std::max(heads_, track.head + 1);
    const u32 cylinders = std::max(cylinders_, track.cylinder + 1);
    if (heads != heads_ || cylinders != cylinders_) {
        heads_ = heads;
        cylinders_ = cylinders;
        index_.assign(usize{cylinders_} * heads_, 0);
        for (usize i = 0; i < tracks_.size(); ++i) {
            index_[usize{tracks_[i].cylinder} * heads_ + tracks_[i].head] = static_cast<u32>(i + 1);
        }
    }
    for (const auto& s : track.spots) {
        add_count(s.kind);
    }
    tracks_.push_back(std::move(track));
    index_[usize{tracks_.back().cylinder} * heads_ + tracks_.back().head] = static_cast<u32>(tracks_.size());
}

/// Keeps the address of block 0 and the block size.
LinearMap::LinearMap(std::string title, s64 first_address, u32 block_bytes)
    : SectorMap(std::move(title)), first_address_(first_address), block_bytes_(block_bytes) {}

/// Finds the band with a binary search on the first blocks.
const MapBand* LinearMap::band_at(u64 block) const noexcept {
    const auto it = std::upper_bound(bands_.begin(), bands_.end(), block,
                                     [](u64 b, const MapBand& band) { return b < band.first; });
    if (it == bands_.begin()) {
        return nullptr;
    }
    const MapBand& band = *(it - 1);
    return block < band.first + band.count ? &band : nullptr;
}

/// Adds count copies of the class.
void LinearMap::append(SectorClass c, u64 count) {
    blocks_.insert(blocks_.end(), count, c);
    add_count(c, count);
}

/// Adds each class and counts it.
void LinearMap::append(std::span<const SectorClass> classes) {
    blocks_.insert(blocks_.end(), classes.begin(), classes.end());
    for (const SectorClass c : classes) {
        add_count(c);
    }
}

/// Scans the range with the rank table and stops at the highest rank of all classes.
SectorClass LinearMap::worst(u64 first, u64 count) const noexcept {
    if (first >= blocks_.size() || count == 0) {
        return SectorClass::gap;
    }
    const u64 end = std::min<u64>(first + count, blocks_.size());
    constexpr u8 top = *std::max_element(kRanks.begin(), kRanks.end());
    SectorClass best = blocks_[first];
    u8 rank = kRanks[static_cast<usize>(best)];
    for (u64 i = first + 1; i < end && rank < top; ++i) {
        const SectorClass c = blocks_[i];
        const u8 r = kRanks[static_cast<usize>(c)];
        if (r > rank) {
            rank = r;
            best = c;
        }
    }
    return best;
}

/// Finds the last index that starts at or before the block.
const MapIndex* LinearMap::index_at(u64 block) const noexcept {
    auto it =
        std::upper_bound(indexes_.begin(), indexes_.end(), block, [](u64 b, const MapIndex& x) { return b < x.first; });
    return it == indexes_.begin() ? nullptr : &*(it - 1);
}

/// Keeps the layer, counts its classes, and sorts the extents by their first block.
void LinearMap::set_files(std::vector<SectorClass> usage, std::vector<MapFile> files, std::string file_system) {
    usage_ = std::move(usage);
    usage_counts_ = {};
    for (const SectorClass c : usage_) {
        ++usage_counts_[static_cast<usize>(c)];
    }
    std::sort(files.begin(), files.end(), [](const MapFile& a, const MapFile& b) { return a.first < b.first; });
    files_ = std::move(files);
    longest_file_ = 0;
    for (const auto& f : files_) {
        longest_file_ = std::max(longest_file_, f.count);
    }
    file_system_ = std::move(file_system);
}

/// Finds the last extent that starts at or before the block, then looks back over the extents that could still hold it.
const MapFile* LinearMap::file_at(u64 block) const noexcept {
    auto it =
        std::upper_bound(files_.begin(), files_.end(), block, [](u64 b, const MapFile& f) { return b < f.first; });
    const MapFile* folder = nullptr;
    while (it != files_.begin()) {
        --it;
        if (it->first + longest_file_ <= block) {
            break;
        }
        if (block < it->first + it->count) {
            // A file wins over a folder at the same place.
            if (!it->folder) {
                return &*it;
            }
            folder = folder != nullptr ? folder : &*it;
        }
    }
    return folder;
}

/// Gives the class of the highest rank of the file layer in the range.
SectorClass LinearMap::worst_use(u64 first, u64 count) const noexcept {
    if (first >= usage_.size() || count == 0) {
        return SectorClass::gap;
    }
    const u64 end = std::min<u64>(first + count, usage_.size());
    SectorClass best = usage_[first];
    u8 rank = kRanks[static_cast<usize>(best)];
    for (u64 i = first + 1; i < end; ++i) {
        const u8 r = kRanks[static_cast<usize>(usage_[i])];
        if (r > rank) {
            rank = r;
            best = usage_[i];
        }
    }
    return best;
}

/// Puts each side of the flux map on its cylinder and head, with a spot for each sector.
SurfaceMap surface_from_flux(const fs::FluxMap& flux) {
    u32 cylinders = 0;
    u32 heads = 1;
    for (const auto& side : flux.sides) {
        cylinders = std::max(cylinders, side.cylinder + 1);
        heads = std::max(heads, side.head + 1);
    }
    SurfaceMap map("Read quality", cylinders, heads);
    map.set_cell_us(flux.cell_us);
    f32 rpm = 0;
    for (const auto& side : flux.sides) {
        SurfaceTrack t;
        t.cylinder = side.cylinder;
        t.head = side.head;
        t.rpm = side.rpm;
        t.has_histogram = true;
        t.histogram = side.histogram;
        t.spots.reserve(side.sectors.size());
        for (const auto& s : side.sectors) {
            SurfaceSpot spot;
            spot.sector = s.sector;
            spot.angle = s.angle;
            spot.span = s.span;
            spot.kind = class_of(s.state);
            spot.placed = s.placed;
            spot.reads = s.reads;
            spot.good_reads = s.good_reads;
            t.spots.push_back(spot);
        }
        if (side.unformatted) {
            t.spots.clear();
        }
        rpm = std::max(rpm, side.rpm);
        map.add_track(std::move(t));
    }
    std::string summary = std::string(flux.amiga ? "Amiga MFM" : "ISO/IBM MFM") + ", " + std::to_string(cylinders) +
                          " cylinders, " + std::to_string(heads) + (heads == 1 ? " head, " : " heads, ") +
                          std::to_string(flux.sectors_per_side) + " sectors, " +
                          std::to_string(static_cast<u32>(1000.0f / flux.cell_us + 0.5f) / 2) + " kbit/s";
    if (rpm > 0) {
        summary += ", " + std::to_string(static_cast<u32>(rpm + 0.5f)) + " rpm";
    }
    map.set_summary(std::move(summary));
    return map;
}

/// Opens the FAT volume, marks each cluster, then gives each sector of each track side the class of its region.
Result<SurfaceMap> map_floppy_usage(std::span<const u8> image) {
    fs::MemorySource source(std::vector<u8>(image.begin(), image.end()), 512);
    auto opened = fs::open_fat(source);
    if (!opened.ok()) {
        return opened.error();
    }
    auto& volume = opened.value();
    const fs::FatInfo& info = volume.info();
    const u32 sector_bytes = info.sector_bytes;
    const u32 cluster_sectors = std::max<u32>(info.cluster_bytes / sector_bytes, 1);
    const u64 fat_end = u64{info.reserved_sectors} + u64{info.fats} * info.fat_sectors;
    const u64 data_start = fat_end + info.root_sectors;
    const u64 data_offset = data_start * sector_bytes;

    // Each cluster starts as lost; the free list and the walk of the folders give the others their class.
    std::vector<SectorClass> clusters(info.clusters, SectorClass::lost);
    if (auto free = volume.free_space(); free.ok()) {
        for (const auto& x : free.value()) {
            mark_clusters(clusters, data_offset, info.cluster_bytes, x, SectorClass::free);
        }
    }
    std::set<u64> seen;
    if (auto root = volume.extents(volume.root()); root.ok()) {
        for (const auto& x : root.value()) {
            mark_clusters(clusters, data_offset, info.cluster_bytes, x, SectorClass::folder);
        }
    }
    if (auto r = mark_folder(volume, volume.root(), clusters, data_offset, seen, 0); !r.ok()) {
        return r.error();
    }

    const FloppyGeometry g = floppy_geometry(image, sector_bytes);
    SurfaceMap map("Disk use", g.cylinders, g.heads);
    const u64 total = image.size() / sector_bytes;
    const f32 pitch = 1.0f / static_cast<f32>(g.sectors);
    for (u32 c = 0; c < g.cylinders; ++c) {
        for (u32 h = 0; h < g.heads; ++h) {
            SurfaceTrack t;
            t.cylinder = c;
            t.head = h;
            t.spots.reserve(g.sectors);
            for (u32 s = 0; s < g.sectors; ++s) {
                const u64 lba = (u64{c} * g.heads + h) * g.sectors + s;
                if (lba >= total) {
                    break;
                }
                SurfaceSpot spot;
                spot.sector = s + 1;
                spot.angle = static_cast<f32>(s) * pitch;
                spot.span = pitch;
                spot.block = lba;
                if (lba < info.reserved_sectors) {
                    spot.kind = SectorClass::boot;
                } else if (lba < fat_end) {
                    spot.kind = SectorClass::fat;
                } else if (lba < data_start) {
                    spot.kind = SectorClass::root_folder;
                } else {
                    const u64 cluster = (lba - data_start) / cluster_sectors;
                    spot.kind = cluster < clusters.size() ? clusters[cluster] : SectorClass::free;
                }
                t.spots.push_back(spot);
            }
            map.add_track(std::move(t));
        }
    }
    map.set_summary(std::string(fs::to_string(info.type)) + ", " + std::to_string(g.cylinders) + " cylinders, " +
                    std::to_string(g.heads) + (g.heads == 1 ? " head, " : " heads, ") + std::to_string(g.sectors) +
                    " sectors of " + std::to_string(sector_bytes) + " bytes, clusters of " +
                    std::to_string(info.cluster_bytes) + " bytes");
    return map;
}

/// Checks the sync, the mode, the EDC and the user data of a data sector; audio needs no check.
SectorClass classify_raw_sector(std::span<const u8, fs::kRawSectorBytes> s, fs::TrackMode mode,
                                bool stored_raw) noexcept {
    if (mode == fs::TrackMode::audio) {
        return SectorClass::audio;
    }
    if (stored_raw && std::memcmp(s.data(), kSync.data(), kSync.size()) != 0) {
        return SectorClass::unreadable;
    }
    switch (s[15]) {
        case 1: {
            if (stored_raw && le32(s.data() + 2064) != fs::cd_edc(s.first(2064))) {
                return SectorClass::edc_error;
            }
            return data_or_empty(s.subspan(16, 2048), SectorClass::mode1);
        }
        case 2: {
            if ((s[18] & fs::kXaForm2) != 0) {
                const u32 stored = le32(s.data() + 2348);
                if (stored_raw && stored != 0 && stored != fs::cd_edc(s.subspan(16, 2332))) {
                    return SectorClass::edc_error;
                }
                return data_or_empty(s.subspan(24, 2324), SectorClass::mode2_form2);
            }
            if (stored_raw && le32(s.data() + 2072) != fs::cd_edc(s.subspan(16, 2056))) {
                return SectorClass::edc_error;
            }
            return data_or_empty(s.subspan(24, 2048), SectorClass::mode2_form1);
        }
        default:
            // Mode 0 (a zero sector), or a header that is not a data mode.
            return all_zero(s.subspan(16)) ? SectorClass::empty : SectorClass::unreadable;
    }
}

/// Walks the addresses from the first pregap to the lead-out of the last session. Pregaps that the files hold are
namespace {

/// The most extents that the file layer keeps, against a damaged or hostile file system.
constexpr usize kMaxMapFiles = 500'000;

/// Marks the extents of a volume in the file layer, from a walk of its folders. ISO 9660 and UDF give absolute sector
/// numbers (the volume reads through a DiscUserSource), so a block is the sector minus the first address of the map.
Result<void> mark_volume(fs::Volume& volume, const LinearMap& map, std::vector<SectorClass>& usage,
                         std::vector<MapFile>& files, const std::atomic<bool>* cancel) {
    const s64 base = map.first_address();
    // Marks the blocks of the extents of one entry, and keeps them for file_at().
    const auto mark = [&](const std::string& path, const fs::Entry& e, SectorClass kind) {
        for (const auto& x : e.extents) {
            if (x.block == fs::kUnrecordedBlock || x.length == 0) {
                continue;
            }
            const s64 first = static_cast<s64>(x.block) - base;
            const u64 count = (x.length + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
            if (first < 0 || static_cast<u64>(first) >= usage.size()) {
                continue;
            }
            const u64 end = std::min<u64>(static_cast<u64>(first) + count, usage.size());
            std::fill(usage.begin() + first, usage.begin() + static_cast<std::ptrdiff_t>(end), kind);
            if (files.size() < kMaxMapFiles) {
                files.push_back(
                    {path.empty() ? "/" : path, static_cast<u64>(first), end - static_cast<u64>(first), e.folder});
            }
        }
    };
    mark("/", volume.root(), SectorClass::root_folder);
    bool stopped = false;
    auto walked = volume.walk([&](const std::string& path, const fs::Entry& e) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
            stopped = true;
            return false;
        }
        mark(path, e, e.folder ? SectorClass::folder : SectorClass::file);
        return true;
    });
    if (stopped) {
        return fail(ErrorCode::conflict, "Cancelled");
    }
    return walked;
}

}  // namespace

/// Starts each data sector as unused and each other sector as its class, then opens the file system of each session.
Result<void> map_disc_files(fs::DiscImage& image, LinearMap& map, const std::atomic<bool>* cancel) {
    const fs::DiscLayout& layout = image.layout();
    const s64 base = map.first_address();
    std::vector<SectorClass> usage(map.blocks());
    for (auto& c : usage) {
        if (c == SectorClass::mode1 || c == SectorClass::mode2_form1 || c == SectorClass::mode2_form2 ||
            c == SectorClass::empty || c == SectorClass::unreadable || c == SectorClass::edc_error) {
            c = SectorClass::unused;
        }
    }
    const auto end = static_cast<u64>(std::max<s64>(base + static_cast<s64>(map.size()), 0));
    DiscUserSource source(image, end);
    std::vector<MapFile> files;
    std::string names;
    std::set<int> sessions;
    for (const auto& track : layout.tracks) {
        if (track.mode == fs::TrackMode::audio || !sessions.insert(track.session).second || track.start < 0) {
            continue;
        }
        const auto start = static_cast<u64>(track.start);
        const usize before = files.size();
        std::string name;
        Result<void> marked;
        if (start == 0 && fs::has_udf(source)) {
            auto udf = fs::open_udf(source);
            if (udf.ok()) {
                name = "UDF";
                marked = mark_volume(udf.value(), map, usage, files, cancel);
            }
        }
        if (name.empty()) {
            fs::IsoOptions options;
            options.session_start = start;
            auto iso = fs::open_iso9660(source, options);
            if (!iso.ok()) {
                continue;
            }
            const auto& info = iso.value().info();
            name = info.rock_ridge ? "ISO 9660 (Rock Ridge)" : info.joliet ? "ISO 9660 (Joliet)" : "ISO 9660";
            marked = mark_volume(iso.value(), map, usage, files, cancel);
        }
        if (!marked.ok() && marked.error().code == ErrorCode::conflict) {
            return marked;
        }
        // The system area, then the volume records up to the first extent of this session.
        const s64 first = static_cast<s64>(start) - base;
        u64 lowest = usage.size();
        for (usize i = before; i < files.size(); ++i) {
            lowest = std::min(lowest, files[i].first);
        }
        for (s64 b = std::max<s64>(first, 0); b < static_cast<s64>(usage.size()) && static_cast<u64>(b) < lowest; ++b) {
            if (usage[static_cast<usize>(b)] != SectorClass::unused) {
                continue;
            }
            usage[static_cast<usize>(b)] = b < first + 16 ? SectorClass::system_area : SectorClass::volume_records;
        }
        names += (names.empty() ? "" : ", ") + name;
    }
    if (names.empty()) {
        return fail(ErrorCode::not_found, "The image has no file system that the map reads");
    }
    map.set_files(std::move(usage), std::move(files), std::move(names));
    return {};
}

/// Walks the standard sizes from the smallest. A CD stops at 99 minutes, the most that a CD drive can address.
DiscSize disc_size_for(u64 sectors, bool cd) noexcept {
    static constexpr std::array<DiscSize, 3> kCds{{
        {"CD, 74 min", 333000},
        {"CD, 80 min", 360000},
        {"CD, 99 min", 445500},
    }};
    static constexpr std::array<DiscSize, 5> kOthers{{
        {"DVD, single layer", 2295104},
        {"DVD, dual layer", 4171712},
        {"BD, single layer", 12219392},
        {"BD, dual layer", 24438784},
        {"BD XL, triple layer", 48878592},
    }};
    for (const auto& d : kCds) {
        if (sectors <= d.capacity) {
            return d;
        }
    }
    if (!cd) {
        for (const auto& d : kOthers) {
            if (sectors <= d.capacity) {
                return d;
            }
        }
    }
    return {cd ? "CD" : "Disc", sectors};
}

/// read like the rest of their track; addresses of no track are gaps.
Result<LinearMap> map_disc_image(fs::DiscImage& image, const MapProgress& progress, const std::atomic<bool>* cancel) {
    const fs::DiscLayout& layout = image.layout();
    if (layout.tracks.empty()) {
        return fail(ErrorCode::not_found, "The image has no tracks");
    }
    const s32 first = std::min<s32>(0, layout.tracks.front().pregap);
    const s32 end = std::max(layout.end(), layout.tracks.back().end);
    bool all_raw = true;
    for (const auto& x : image.extents()) {
        all_raw = all_raw && x.sector_bytes == fs::kRawSectorBytes;
    }
    LinearMap map("Sectors", first, all_raw ? fs::kRawSectorBytes : fs::kUserSectorBytes);

    // Tells if the extents hold a sector, and if they keep it raw.
    const auto stored = [&image](s32 lba, bool& raw) {
        for (const auto& x : image.extents()) {
            if (lba >= x.first && lba < x.first + static_cast<s64>(x.count)) {
                raw = x.sector_bytes == fs::kRawSectorBytes;
                return true;
            }
        }
        return false;
    };

    std::vector<u8> buffer(usize{kChunkSectors} * fs::kRawSectorBytes);
    std::vector<SectorClass> classes;
    classes.reserve(kChunkSectors);
    const f64 span = static_cast<f64>(end - first);
    s32 at = first;
    for (const auto& track : layout.tracks) {
        if (track.pregap > at) {
            map.append(SectorClass::gap, static_cast<u64>(track.pregap - at));
            at = track.pregap;
        }
        const u64 band_first = static_cast<u64>(at - first);
        // The indexes of the track: 0 (the pregap) when there is one, 1, then 2 and up.
        const auto track_number = static_cast<u32>(std::max(track.number, 0));
        if (track.pregap < track.start) {
            map.add_index({static_cast<u64>(track.pregap - first), track_number, 0});
        }
        map.add_index({static_cast<u64>(track.start - first), track_number, 1});
        for (usize i = 0; i < track.indexes.size(); ++i) {
            map.add_index({static_cast<u64>(track.indexes[i] - first), track_number, static_cast<u32>(i + 2)});
        }
        while (at < track.end) {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The sector map was stopped");
            }
            bool raw = false;
            const bool held = stored(at, raw);
            if (!held) {
                // Not in the files: one sector at a time until the files hold the sectors again.
                map.append(at < track.start ? SectorClass::pregap : SectorClass::gap);
                ++at;
                continue;
            }
            const u32 count = static_cast<u32>(std::min<s64>(kChunkSectors, track.end - at));
            const std::span<u8> out(buffer.data(), usize{count} * fs::kRawSectorBytes);
            classes.clear();
            if (auto r = image.read_raw(at, count, out); !r.ok()) {
                classes.assign(count, SectorClass::unreadable);
            } else {
                for (u32 i = 0; i < count; ++i) {
                    const s32 lba = at + static_cast<s32>(i);
                    bool sector_raw = raw;
                    if (!stored(lba, sector_raw)) {
                        classes.push_back(SectorClass::gap);
                        continue;
                    }
                    const auto sector = std::span<const u8, fs::kRawSectorBytes>(
                        buffer.data() + usize{i} * fs::kRawSectorBytes, fs::kRawSectorBytes);
                    const SectorClass c = classify_raw_sector(sector, track.mode, sector_raw);
                    classes.push_back(lba < track.start && c != SectorClass::edc_error && c != SectorClass::unreadable
                                          ? SectorClass::pregap
                                          : c);
                }
            }
            map.append(classes);
            at += static_cast<s32>(count);
            if (progress) {
                progress(static_cast<f64>(at - first) / span);
            }
        }
        map.add_band({band_first, static_cast<u64>(at - first) - band_first,
                      "Track " + std::to_string(track.number) + ", " + fs::to_string(track.mode) +
                          (layout.sessions.size() > 1 ? ", session " + std::to_string(track.session) : "")});
    }
    if (at < end) {
        map.append(SectorClass::gap, static_cast<u64>(end - at));
    }
    bool cd = all_raw;
    for (const auto& t : layout.tracks) {
        cd = cd || t.mode != fs::TrackMode::mode1;
    }
    if (auto files = map_disc_files(image, map, cancel); !files.ok() && files.error().code == ErrorCode::conflict) {
        return files.error();
    }
    const DiscSize disc = disc_size_for(map.size(), cd);
    map.set_disc(disc.media, std::max<u64>(disc.capacity, map.size()));
    if (!image.dpm().empty()) {
        map.set_dpm(image.dpm());
    }
    map.set_summary(std::to_string(layout.tracks.size()) + (layout.tracks.size() == 1 ? " track, " : " tracks, ") +
                    std::to_string(layout.sessions.size()) +
                    (layout.sessions.size() == 1 ? " session, " : " sessions, ") + std::to_string(end - first) +
                    " sectors" + (all_raw ? ", raw sectors (EDC checked)" : ", user data only (no EDC check)") +
                    (map.has_dpm() ? ", measured angles (DPM)" : ""));
    return map;
}

}  // namespace dc::dub
