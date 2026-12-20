// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Sector maps of floppy, CD and DVD images: one model for the "Sector map" window of Dub.
///
/// Each sector of a map has a SectorClass: what the sector holds (the boot sector, a FAT, a file, audio, Mode 1
/// data, ...) or how well it was read (good, bad data CRC, not found, EDC error, ...). SectorMap is the base class:
/// it keeps the title and the count of sectors of each class. It has two shapes:
///
/// - SurfaceMap: the tracks of a floppy disk. Each track side has spots with an angle from the index pulse, as flux
///   tools show a disk: one ring for each cylinder, one disk for each head. A flux image gives the read state of each
///   sector and the flux histogram of each side (surface_from_flux()); a sector image gives the use of each sector by
///   its FAT volume (map_floppy_usage()).
/// - LinearMap: the sectors of a disc in the order of their addresses, with a band for each track
///   (map_disc_image()). A CD image with raw sectors gets an EDC check of each data sector.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/dpm.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/flux_map.hpp>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::dub {

/// What one sector of a map holds, or how well it was read.
enum class SectorClass : u8 {
    // The reads of a flux image.
    good,         ///< Read with a good ID and good data.
    bad_data,     ///< The ID was good, the data CRC was bad in each read.
    bad_header,   ///< An ID with a bad CRC.
    missing,      ///< No read found the sector.
    unformatted,  ///< A track side without sector IDs.
    // The FAT volume of a floppy image.
    boot,         ///< The boot sector and the other reserved sectors.
    fat,          ///< A copy of the file allocation table.
    root_folder,  ///< The fixed root folder of FAT12 and FAT16.
    folder,       ///< A cluster of a folder.
    file,         ///< A cluster of a file.
    free,         ///< A free cluster.
    lost,         ///< A cluster that the FAT marks as used, but no file or folder holds (or a bad cluster).
    // The sectors of a disc image.
    audio,        ///< CD-DA audio.
    mode1,        ///< CD-ROM Mode 1 data, or the 2048-byte data of a DVD.
    mode2_form1,  ///< CD-ROM XA Mode 2 Form 1 data.
    mode2_form2,  ///< CD-ROM XA Mode 2 Form 2 data (video, ADPCM audio).
    pregap,       ///< The pregap (index 0) of a track.
    gap,          ///< An address that the image does not hold: between sessions, or a pregap that is not stored.
    empty,        ///< A data sector whose user data is all zeros.
    unreadable,   ///< A raw data sector without the sync pattern: a sector that the drive could not read.
    edc_error,    ///< A raw data sector whose EDC does not match its data.
    // The file system of a disc image (the file layer of a LinearMap).
    system_area,     ///< The 16 sectors of the system area before the ISO 9660 volume descriptors.
    volume_records,  ///< The volume descriptors, the path tables and the other records before the first folder.
    unused,          ///< A data sector that no file or folder of the file system holds.
};

/// The count of sector classes.
inline constexpr usize kSectorClassCount = static_cast<usize>(SectorClass::unused) + 1;

/// The count of sectors of each class, by the value of the class.
using SectorClassCounts = std::array<u64, kSectorClassCount>;

/// Gives the name of a class for the legend, for example "Bad data CRC" or "Mode 2 Form 2".
[[nodiscard]] const char* to_string(SectorClass c) noexcept;

/// Gives the rank of a class: when one cell of a map holds sectors of more than one class, the class with the
/// highest rank shows. Errors rank highest, then data, then empty and gaps.
[[nodiscard]] u8 sector_class_rank(SectorClass c) noexcept;

/// The base class of a sector map: the title and the count of sectors of each class.
class SectorMap {
public:
    /// The shapes of a map.
    enum class Shape : u8 {
        surface,  ///< A SurfaceMap: tracks of a floppy disk.
        linear,   ///< A LinearMap: sectors in the order of their addresses.
    };

    /// Destroys the map.
    virtual ~SectorMap() = default;
    /// Copies a map.
    SectorMap(const SectorMap&) = default;
    /// Copies a map.
    SectorMap& operator=(const SectorMap&) = default;
    /// Moves a map.
    SectorMap(SectorMap&&) noexcept = default;
    /// Moves a map.
    SectorMap& operator=(SectorMap&&) noexcept = default;

    /// Gives the shape of the map.
    [[nodiscard]] virtual Shape shape() const noexcept = 0;

    /// Gives the title, for example "Read quality" or "Disk use".
    [[nodiscard]] const std::string& title() const noexcept { return title_; }
    /// Sets the title.
    void set_title(std::string title) { title_ = std::move(title); }
    /// Gives a line about the source, for example "SCP image, 80 cylinders, 2 heads, 18 sectors, 300 rpm".
    [[nodiscard]] const std::string& summary() const noexcept { return summary_; }
    /// Sets the line about the source.
    void set_summary(std::string summary) { summary_ = std::move(summary); }
    /// Gives the count of sectors of each class.
    [[nodiscard]] const SectorClassCounts& counts() const noexcept { return counts_; }
    /// Gives the count of sectors of one class.
    [[nodiscard]] u64 count(SectorClass c) const noexcept { return counts_[static_cast<usize>(c)]; }
    /// Gives the count of all sectors.
    [[nodiscard]] u64 total() const noexcept;

protected:
    /// Makes an empty map with a title.
    explicit SectorMap(std::string title) : title_(std::move(title)) {}
    /// Adds sectors of a class to the counts.
    void add_count(SectorClass c, u64 n = 1) noexcept { counts_[static_cast<usize>(c)] += n; }

private:
    std::string title_;
    std::string summary_;
    SectorClassCounts counts_{};
};

/// One sector on a track side.
struct SurfaceSpot {
    u32 sector{0};                        ///< The sector number.
    f32 angle{0};                         ///< The start, from the index pulse: 0 to 1 is one rotation.
    f32 span{0};                          ///< The part of the rotation that the sector uses.
    SectorClass kind{SectorClass::good};  ///< What the sector holds, or how well it was read.
    bool placed{true};                    ///< False when the angle is an estimate (a sector that was not found).
    u16 reads{0};                         ///< The reads of the sector (flux images only).
    u16 good_reads{0};                    ///< The reads with good data (flux images only).
    u64 block{~u64{0}};                   ///< The sector in the order of the image, or ~0 when it has no place there.
};

/// One track side of a surface map.
struct SurfaceTrack {
    u32 cylinder{0};                 ///< The cylinder.
    u32 head{0};                     ///< The head.
    f32 rpm{0};                      ///< The rotation speed from the index pulses, or 0 when it is not known.
    bool has_histogram{false};       ///< True when the histogram holds the flux of the side.
    fs::FluxHistogram histogram{};   ///< The flux intervals by length (flux images only).
    std::vector<SurfaceSpot> spots;  ///< The sectors, in the order of their angles.
};

/// The map of the track sides of a floppy disk.
class SurfaceMap final : public SectorMap {
public:
    /// Makes an empty map of a disk with cylinders and heads.
    SurfaceMap(std::string title, u32 cylinders, u32 heads);

    /// Gives Shape::surface.
    [[nodiscard]] Shape shape() const noexcept override { return Shape::surface; }
    /// Gives the cylinders: the rings of the map.
    [[nodiscard]] u32 cylinders() const noexcept { return cylinders_; }
    /// Gives the heads: the disks of the map.
    [[nodiscard]] u32 heads() const noexcept { return heads_; }
    /// Gives the track sides, in the order that they were added.
    [[nodiscard]] const std::vector<SurfaceTrack>& tracks() const noexcept { return tracks_; }
    /// Gives the track side of a cylinder and a head, or nullptr.
    [[nodiscard]] const SurfaceTrack* track(u32 cylinder, u32 head) const noexcept;
    /// Gives the width of a bit cell of the flux in microseconds, or 0 when the map does not come from flux.
    [[nodiscard]] f32 cell_us() const noexcept { return cell_us_; }
    /// Sets the width of a bit cell of the flux.
    void set_cell_us(f32 cell_us) noexcept { cell_us_ = cell_us; }
    /// Adds a track side and counts its spots. A cylinder or a head past the size of the map makes the map larger.
    void add_track(SurfaceTrack track);

private:
    u32 cylinders_;
    u32 heads_;
    f32 cell_us_{0};
    std::vector<SurfaceTrack> tracks_;
    std::vector<u32> index_;  ///< The index in tracks_ + 1 of each cylinder × heads + head, or 0.
};

/// A range of a linear map with a name, for example a track of a disc.
struct MapBand {
    u64 first{0};       ///< The first block of the map.
    u64 count{0};       ///< The blocks.
    std::string label;  ///< The name, for example "Track 2, Mode 1".
};

/// An index of a track of a CD (index 0 is the pregap, index 1 the start of the track).
struct MapIndex {
    u64 first{0};   ///< The first block of the index.
    u32 track{0};   ///< The track number.
    u32 number{0};  ///< The index number.
};

/// A file or a folder of the file system of a disc, and the blocks of one of its extents.
struct MapFile {
    std::string path;    ///< The path from the root, for example "/VIDEO_TS/VTS_01_1.VOB".
    u64 first{0};        ///< The first block of the extent (from block 0 of the map).
    u64 count{0};        ///< The blocks of the extent.
    bool folder{false};  ///< True for a folder.
};

/// The map of the sectors of a disc in the order of their addresses.
class LinearMap final : public SectorMap {
public:
    /// Makes an empty map whose block 0 has an address (an LBA) and blocks of a size in bytes.
    LinearMap(std::string title, s64 first_address, u32 block_bytes);

    /// Gives Shape::linear.
    [[nodiscard]] Shape shape() const noexcept override { return Shape::linear; }
    /// Gives the address of block 0.
    [[nodiscard]] s64 first_address() const noexcept { return first_address_; }
    /// Gives the bytes of a block of the source: 2352 for a CD image with raw sectors, else 2048.
    [[nodiscard]] u32 block_bytes() const noexcept { return block_bytes_; }
    /// Gives the class of each block.
    [[nodiscard]] const std::vector<SectorClass>& blocks() const noexcept { return blocks_; }
    /// Gives the count of blocks.
    [[nodiscard]] u64 size() const noexcept { return blocks_.size(); }
    /// Gives the bands, in order.
    [[nodiscard]] const std::vector<MapBand>& bands() const noexcept { return bands_; }
    /// Gives the band that holds a block, or nullptr.
    [[nodiscard]] const MapBand* band_at(u64 block) const noexcept;
    /// Adds blocks of one class at the end.
    void append(SectorClass c, u64 count = 1);
    /// Adds the classes of blocks at the end.
    void append(std::span<const SectorClass> classes);
    /// Adds a band. Bands must be added in order.
    void add_band(MapBand band) { bands_.push_back(std::move(band)); }
    /// Adds a track index. Indexes must be added in order.
    void add_index(MapIndex index) { indexes_.push_back(index); }
    /// Gives the track indexes, in order.
    [[nodiscard]] const std::vector<MapIndex>& indexes() const noexcept { return indexes_; }
    /// Gives the index that holds a block (the last index at or before it), or nullptr.
    [[nodiscard]] const MapIndex* index_at(u64 block) const noexcept;
    /// Gives the class of the highest rank in a range of blocks (see sector_class_rank()), or gap for an empty range.
    [[nodiscard]] SectorClass worst(u64 first, u64 count) const noexcept;

    /// Tells that the blocks are on the spiral of an optical disc, from the center to the edge, and gives the disc:
    /// its name (for example "CD, 80 min") and its sectors from block 0 to the outer edge.
    void set_disc(std::string media, u64 capacity) {
        disc_media_ = std::move(media);
        disc_capacity_ = capacity;
    }
    /// Gives the name of the disc, or an empty text when the map is not of an optical disc.
    [[nodiscard]] const std::string& disc_media() const noexcept { return disc_media_; }
    /// Gives the sectors of the disc from block 0 to the outer edge (at least size()), or 0 when the map is not of an
    /// optical disc.
    [[nodiscard]] u64 disc_capacity() const noexcept { return disc_capacity_; }
    /// Sets the measured angles of the sectors of the disc (DPM, see fs::DiscImage::dpm()). Its sectors are
    /// addresses: block 0 is first_address().
    void set_dpm(formats::DpmData dpm) { dpm_ = std::make_shared<const formats::DpmData>(std::move(dpm)); }
    /// Gives the measured angles of the sectors, or nullptr.
    [[nodiscard]] const std::shared_ptr<const formats::DpmData>& dpm() const noexcept { return dpm_; }
    /// Tells if the map has measured angles.
    [[nodiscard]] bool has_dpm() const noexcept { return dpm_ != nullptr && !dpm_->empty(); }

    /// Sets the file layer: the use of each block by the file system (as many classes as blocks), the extents of the
    /// files and folders, and the name of the file system, for example "ISO 9660 (Joliet)". It counts the classes and
    /// sorts the extents.
    void set_files(std::vector<SectorClass> usage, std::vector<MapFile> files, std::string file_system);
    /// Tells if the map has a file layer.
    [[nodiscard]] bool has_files() const noexcept { return !usage_.empty(); }
    /// Gives the use of each block by the file system, or an empty list.
    [[nodiscard]] const std::vector<SectorClass>& usage() const noexcept { return usage_; }
    /// Gives the counts of the classes of the file layer.
    [[nodiscard]] const SectorClassCounts& usage_counts() const noexcept { return usage_counts_; }
    /// Gives the extents of the files and folders, in the order of their first block.
    [[nodiscard]] const std::vector<MapFile>& files() const noexcept { return files_; }
    /// Gives the name of the file system of the file layer, or an empty text.
    [[nodiscard]] const std::string& file_system() const noexcept { return file_system_; }
    /// Gives the file or folder whose extent holds a block, or nullptr.
    [[nodiscard]] const MapFile* file_at(u64 block) const noexcept;
    /// Gives the class of the highest rank of the file layer in a range of blocks, or gap for an empty range.
    [[nodiscard]] SectorClass worst_use(u64 first, u64 count) const noexcept;

private:
    s64 first_address_;
    u32 block_bytes_;
    u64 disc_capacity_{0};
    std::string disc_media_;
    std::shared_ptr<const formats::DpmData> dpm_;
    std::vector<SectorClass> usage_;
    SectorClassCounts usage_counts_{};
    std::vector<MapFile> files_;
    u64 longest_file_{0};  ///< The most blocks of one extent: file_at() looks back this far.
    std::string file_system_;
    std::vector<SectorClass> blocks_;
    std::vector<MapBand> bands_;
    std::vector<MapIndex> indexes_;
};

/// Makes the read map of a flux image from the map of its read: one spot for each sector with its read state, and
/// the flux histogram of each side.
[[nodiscard]] SurfaceMap surface_from_flux(const fs::FluxMap& flux);

/// Makes the use map of a floppy image with a FAT volume: the boot sector, the FATs, the root folder, and the
/// clusters of folders and files, free and lost clusters. The geometry comes from the BIOS parameter block, else from
/// the floppy format of the image size. The spots of a track are in the order of their numbers, one sector pitch
/// apart. It fails with parse when the image has no FAT volume.
[[nodiscard]] Result<SurfaceMap> map_floppy_usage(std::span<const u8> image);

/// Gives the class of a raw 2352-byte sector of a track of a mode. stored_raw tells that the image keeps the raw
/// sector, so that the sync and the EDC can be checked; else only the user data is checked for zeros.
[[nodiscard]] SectorClass classify_raw_sector(std::span<const u8, fs::kRawSectorBytes> sector, fs::TrackMode mode,
                                              bool stored_raw) noexcept;

/// An optical disc of a standard size.
struct DiscSize {
    const char* media;  ///< The name, for example "CD, 80 min" or "DVD, single layer".
    u64 capacity;       ///< The sectors of the data area.
};

/// Gives the smallest standard disc that holds a count of sectors: a CD when cd is true or the sectors fit on an
/// 80-minute CD, else a DVD or a BD. When no standard disc holds them, it gives the count itself.
[[nodiscard]] DiscSize disc_size_for(u64 sectors, bool cd) noexcept;

/// The progress of map_disc_image(): the part done, from 0 to 1.
using MapProgress = std::function<void(f64 done)>;

/// Adds the file layer to the map of a disc image: for the first data track of each session, it opens UDF (at sector
/// 0) or ISO 9660, and marks the system area, the volume records, the folders, the files and the data sectors that no
/// file holds. A session without a file system that Dub reads stays without files. It fails with not_found when no
/// session has one, and with conflict on a cancel.
[[nodiscard]] Result<void> map_disc_files(fs::DiscImage& image, LinearMap& map,
                                          const std::atomic<bool>* cancel = nullptr);

/// Reads each sector of a disc image and makes its linear map, with a band for each track, then adds the file layer
/// when the image has a file system (map_disc_files()). A read that fails marks its sectors unreadable. A cancel stops
/// it with conflict. Run it on a worker thread.
[[nodiscard]] Result<LinearMap> map_disc_image(fs::DiscImage& image, const MapProgress& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
