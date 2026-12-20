// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/sector_map.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <fstream>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "convert_image_page.hpp"
#include "counting_painter.hpp"
#include "floppy_page.hpp"
#include "post_queue.hpp"
#include "sector_map_dialog.hpp"
#include "sector_map_view.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

/// Gives a map of 2 cylinders and 2 heads with 4 sectors on each side: sector 3 of cylinder 1, head 0 has bad data.
/// Each side has a flux histogram with a peak at 4 µs.
SurfaceMap small_surface() {
    SurfaceMap map("Read quality", 2, 2);
    for (u32 c = 0; c < 2; ++c) {
        for (u32 h = 0; h < 2; ++h) {
            SurfaceTrack t;
            t.cylinder = c;
            t.head = h;
            t.rpm = 300.0f;
            t.has_histogram = true;
            t.histogram[40] = 1000;
            t.histogram[60] = 500;
            for (u32 s = 0; s < 4; ++s) {
                SurfaceSpot spot;
                spot.sector = s + 1;
                spot.angle = static_cast<f32>(s) * 0.25f;
                spot.span = 0.2f;
                spot.kind = c == 1 && h == 0 && s == 2 ? SectorClass::bad_data : SectorClass::good;
                spot.reads = 2;
                spot.good_reads = spot.kind == SectorClass::good ? 2 : 0;
                t.spots.push_back(spot);
            }
            map.add_track(std::move(t));
        }
    }
    return map;
}

/// Gives the point of a cylinder and a turn on the disk of a head of a view.
ui::Point point_on(const SurfaceMapView& view, u32 head, u32 cylinder, u32 cylinders, f32 turn) {
    const auto [center, radius] = view.disk_of(head);
    const f32 hub = radius * SurfaceMapView::hub_part;
    const f32 ring = (radius - hub) / static_cast<f32>(cylinders);
    const f32 r = radius - ring * (static_cast<f32>(cylinder) + 0.5f);
    const f32 a = turn * 2.0f * std::numbers::pi_v<f32> - std::numbers::pi_v<f32> / 2.0f;
    return {center.x + r * std::cos(a), center.y + r * std::sin(a)};
}

/// Gives a key-down event.
ui::KeyEvent key(ui::Key k) {
    ui::KeyEvent e;
    e.type = ui::KeyType::down;
    e.key = k;
    return e;
}

/// Finds the rings and the sectors under points, describes them, selects with a click and the arrow keys, and
/// paints one arc for each sector.
TEST(SectorMapView, ShowsADiskSurface) {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    const SurfaceMap map = small_surface();
    auto& view = root.set_content(std::make_unique<SurfaceMapView>(map));
    std::string told;
    view.on_describe([&told](const std::string& text) { told = text; });
    root.layout({900, 700});
    EXPECT_EQ(view.item_count(), 4U);

    // The bad sector: cylinder 1 (the inner ring), head 0, at a turn of 0.55.
    const ui::Point bad = point_on(view, 0, 1, 2, 0.55f);
    EXPECT_EQ(view.item_at(bad), 2U);  // cylinder × heads + head
    EXPECT_EQ(view.describe_point(bad), "Cylinder 1, head 0, sector 3: Bad data CRC, 0 of 2 reads good, at 180\u00B0");
    // A gap between sectors names the track side.
    const ui::Point gap = point_on(view, 1, 0, 2, 0.22f);
    EXPECT_EQ(view.item_at(gap), 1U);
    EXPECT_NE(view.describe_point(gap).find("gap at 79\u00B0"), std::string::npos) << view.describe_point(gap);
    // The hub and the space outside the disks have no item.
    EXPECT_EQ(view.item_at(view.disk_of(0).first), SectorMapView::npos);
    EXPECT_EQ(view.item_at({1, 1}), SectorMapView::npos);
    EXPECT_TRUE(view.describe_point({1, 1}).empty());

    // A move tells the text; a click selects the track side.
    ui::PointerEvent move;
    move.type = ui::PointerType::move;
    move.position = bad;
    root.dispatch(move);
    EXPECT_NE(told.find("sector 3"), std::string::npos);
    ui::PointerEvent down;
    down.type = ui::PointerType::down;
    down.button = ui::PointerButton::left;
    down.position = bad;
    root.dispatch(down);
    EXPECT_EQ(view.selected(), 2U);
    EXPECT_EQ(view.accessible_value(), "Cylinder 1, head 0: 4 sectors, 3 Good, 1 Bad data CRC, 300 rpm");

    // Left goes to the cylinder before; down goes to the other head.
    root.dispatch(key(ui::Key::left));
    EXPECT_EQ(view.selected(), 0U);
    root.dispatch(key(ui::Key::down));
    EXPECT_EQ(view.selected(), 1U);
    EXPECT_EQ(told, "Cylinder 0, head 1: 4 sectors, 4 Good, 300 rpm");
    root.dispatch(key(ui::Key::end));
    EXPECT_EQ(view.selected(), 3U);

    CountingPainter painter;
    root.paint(painter);
    EXPECT_EQ(painter.arcs, 16U);
    EXPECT_GE(painter.texts, 2U + 2U);  // The head labels and the legend.
}

/// Puts more sectors into each cell of a large map, gives each cell the class of the highest rank, marks the tracks
/// and describes a cell with the classes in it.
TEST(SectorMapView, ShowsADiscGrid) {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    LinearMap map("Sectors", 0, 2352);
    map.append(SectorClass::mode1, 50000);
    map.append(SectorClass::edc_error);
    map.append(SectorClass::mode1, 9999);
    map.append(SectorClass::audio, 40000);
    map.add_band({0, 60000, "Track 1, Mode 1"});
    map.add_band({60000, 40000, "Track 2, Audio"});
    auto& view = root.set_content(std::make_unique<LinearMapView>(map));
    root.layout({800, 700});
    EXPECT_EQ(view.columns(), 100U);
    // 100 columns × 44 rows hold 4400 cells: 23 sectors in each cell.
    EXPECT_EQ(view.sectors_per_cell(), 23U);
    EXPECT_EQ(view.item_count(), (100000U + 22U) / 23U);
    const usize bad_cell = 50000 / 23;
    EXPECT_EQ(view.cells()[bad_cell], SectorClass::edc_error);
    EXPECT_EQ(view.cells()[bad_cell - 1], SectorClass::mode1);
    EXPECT_EQ(view.describe_item(bad_cell),
              "LBA 49979 to 50001 (Track 1, Mode 1): EDC error (22 Mode 1 data, 1 EDC error)");
    EXPECT_EQ(view.describe_item(view.item_count() - 1).substr(0, 9), "LBA 99981");
    root.set_focus(&view, true);
    root.dispatch(key(ui::Key::right));
    EXPECT_EQ(view.selected(), 0U);
    root.dispatch(key(ui::Key::down));
    EXPECT_EQ(view.selected(), 100U);
    root.dispatch(key(ui::Key::up));
    root.dispatch(key(ui::Key::left));
    EXPECT_EQ(view.selected(), 0U);

    CountingPainter painter;
    root.paint(painter);
    EXPECT_GT(painter.calls, view.item_count());

    // A small map has one sector in each cell.
    LinearMap tiny("Sectors", -150, 2048);
    tiny.append(SectorClass::pregap, 150);
    auto& small = root.set_content(std::make_unique<LinearMapView>(tiny));
    root.layout({800, 700});
    EXPECT_EQ(small.sectors_per_cell(), 1U);
    EXPECT_EQ(small.describe_item(0), "LBA -150: Pregap");
}

/// Shows two maps in the dialog, switches between them, and shows the histogram of the selected side of the flux map
/// only.
TEST(SectorMapView, ShowsMapsInADialog) {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    auto flux = std::make_shared<const SurfaceMap>(small_surface());
    auto disc = std::make_shared<LinearMap>("Sectors", 0, 2048);
    disc->append(SectorClass::mode1, 100);
    EXPECT_EQ(show_sector_map_dialog(root.context(), "Sector map: none", {}), nullptr);
    auto* panel = show_sector_map_dialog(root.context(), "Sector map: test", {flux, disc});
    ASSERT_NE(panel, nullptr);
    ASSERT_EQ(root.popup_count(), 1U);
    root.layout({1000, 900});
    EXPECT_EQ(panel->view_count(), 2U);
    EXPECT_TRUE(panel->view(0).visible());
    EXPECT_FALSE(panel->view(1).visible());
    EXPECT_TRUE(panel->histogram().visible());
    EXPECT_EQ(panel->histogram().accessible_value(), "");
    EXPECT_NE(panel->detail().find("Point at a sector"), std::string::npos);

    // A click on a ring shows its histogram.
    auto& surface = static_cast<SurfaceMapView&>(panel->view(0));
    ui::PointerEvent down;
    down.type = ui::PointerType::down;
    down.button = ui::PointerButton::left;
    down.position = point_on(surface, 1, 1, 2, 0.1f);
    root.dispatch(down);
    EXPECT_EQ(surface.selected(), 3U);
    EXPECT_NE(panel->histogram().accessible_value().find("cylinder 1, head 1"), std::string::npos);
    EXPECT_NE(panel->detail().find("Cylinder 1, head 1, sector 1"), std::string::npos) << panel->detail();

    CountingPainter painter;
    root.paint(painter);
    EXPECT_GT(painter.arcs, 0U);

    panel->show_view(1);
    EXPECT_FALSE(panel->view(0).visible());
    EXPECT_TRUE(panel->view(1).visible());
    EXPECT_FALSE(panel->histogram().visible());
    EXPECT_NE(panel->detail().find("Point at a cell"), std::string::npos);
}

/// Makes the map of a disc with a data track, an audio track, one bad sector and a file layer.
std::shared_ptr<LinearMap> disc_map() {
    auto map = std::make_shared<LinearMap>("Sectors", 0, 2352);
    map->append(SectorClass::mode1, 20000);
    map->append(SectorClass::edc_error);
    map->append(SectorClass::mode1, 9999);
    map->append(SectorClass::audio, 70000);
    map->add_band({0, 30000, "Track 1, Mode 1"});
    map->add_band({30000, 70000, "Track 2, Audio"});
    map->add_index({0, 1, 1});
    map->add_index({30000, 2, 0});
    map->add_index({30150, 2, 1});
    map->add_index({60000, 2, 2});
    map->set_disc("CD, 74 min", 333000);
    std::vector<SectorClass> usage(map->blocks());
    std::fill(usage.begin(), usage.begin() + 16, SectorClass::system_area);
    std::fill(usage.begin() + 16, usage.begin() + 30000, SectorClass::unused);
    std::fill(usage.begin() + 100, usage.begin() + 5100, SectorClass::file);
    map->set_files(std::move(usage), {{"/BIG.DAT", 100, 5000, false}}, "ISO 9660");
    return map;
}

/// Lays the sectors on the spiral to scale, finds the cell under a point, moves along the spiral and between the
/// rings, and colors the cells by the tracks and the files.
TEST(SectorMapView, ShowsARoundDisc) {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    const auto map = disc_map();
    auto& view = root.set_content(std::make_unique<DiscMapView>(*map));
    root.layout({800, 900});
    ASSERT_GT(view.rings(), 10U);
    ASSERT_GT(view.item_count(), 100U);
    // To scale: the data starts at 25 mm, and 100 000 sectors of a 74-minute CD end near 38 mm of the 60 mm radius.
    const auto [center, radius] = view.disc();
    const f32 px_mm = radius / DiscMapView::disc_mm;
    EXPECT_NEAR(view.spiral().radius(0), 25.0, 0.05);
    EXPECT_NEAR(view.spiral().radius(332999), 58.0, 0.05);
    const ui::Point first = view.block_point(0);
    EXPECT_NEAR(std::hypot(first.x - center.x, first.y - center.y), 25.0f * px_mm, 1.5f);
    const ui::Point last = view.cell_point(view.item_count() - 1);
    const f32 r_last = std::hypot(last.x - center.x, last.y - center.y);
    EXPECT_NEAR(r_last / px_mm, 38.0f, 1.5f);
    EXPECT_GT(view.raster().blocks.size(), 0U);
    for (const usize cell : {usize{0}, view.item_count() / 3, view.item_count() - 1}) {
        EXPECT_EQ(view.item_at(view.cell_point(cell)), cell);
    }
    EXPECT_EQ(view.item_at(center), SectorMapView::npos);
    EXPECT_EQ(view.item_at({center.x, center.y - radius * 0.95f}), SectorMapView::npos);  // Past the last sector.
    // The bad sector is an error cell.
    const usize bad = 20000 / view.sectors_per_cell();
    EXPECT_EQ(view.cells()[bad], SectorClass::edc_error);
    EXPECT_TRUE(view.cell_error(bad));
    EXPECT_NE(view.describe_item(bad).find("EDC error"), std::string::npos);
    // Index 1 and index 2 of track 2 get index marks; the other indexes start a track and have its mark.
    EXPECT_EQ(view.index_marks(), (std::vector<u64>{30150, 60000}));
    EXPECT_NE(view.describe_item(60000 / view.sectors_per_cell() + 1).find("(Track 2, Audio, index 2)"),
              std::string::npos)
        << view.describe_item(60000 / view.sectors_per_cell() + 1);

    root.set_focus(&view, true);
    view.select(view.item_count() / 2);
    const usize middle = view.selected();
    root.dispatch(key(ui::Key::right));
    EXPECT_EQ(view.selected(), middle + 1);
    root.dispatch(key(ui::Key::up));  // One ring out: more sectors along the spiral.
    EXPECT_GT(view.selected(), middle + 1);
    root.dispatch(key(ui::Key::down));
    EXPECT_NEAR(static_cast<f64>(view.selected()), static_cast<f64>(middle + 1), 2.0);

    ASSERT_EQ(view.layers().size(), 3U);
    EXPECT_EQ(view.layers()[2], "Files (ISO 9660)");
    view.set_layer(1);
    root.layout({800, 900});
    EXPECT_EQ(view.cell_layer(), CellMapView::Layer::tracks);
    EXPECT_EQ(view.cell_color(0), CellMapView::track_color(0));
    EXPECT_EQ(view.cell_color(view.item_count() - 1), CellMapView::track_color(1));
    EXPECT_FALSE(view.cell_error(bad));
    view.set_layer(2);
    root.layout({800, 900});
    const usize file_cell = 2000 / view.sectors_per_cell();
    EXPECT_EQ(view.cells()[file_cell], SectorClass::file);
    EXPECT_NE(view.describe_item(file_cell).find("file /BIG.DAT"), std::string::npos) << view.describe_item(file_cell);
    EXPECT_EQ(view.cells()[view.item_count() - 1], SectorClass::audio);

    CountingPainter painter;
    root.paint(painter);
    EXPECT_GT(painter.arcs, 10U);  // At least one arc for each ring that holds sectors.
}

/// Gives a disc map two views, the disc and the grid, with a "Color by" list that colors both.
TEST(SectorMapView, ShowsADiscAndAGridInADialog) {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    auto* panel = show_sector_map_dialog(root.context(), "Sector map: disc", {disc_map()});
    ASSERT_NE(panel, nullptr);
    root.layout({1000, 900});
    ASSERT_EQ(panel->view_count(), 2U);
    EXPECT_NE(dynamic_cast<DiscMapView*>(&panel->view(0)), nullptr);
    EXPECT_NE(dynamic_cast<LinearMapView*>(&panel->view(1)), nullptr);
    EXPECT_TRUE(panel->layers_shown());
    EXPECT_NE(panel->detail().find("center to the edge"), std::string::npos);
    panel->show_layer(1);
    EXPECT_EQ(panel->view(0).layer(), 1U);
    EXPECT_EQ(panel->view(1).layer(), 1U);
    panel->show_view(1);
    EXPECT_NE(panel->detail().find("Point at a cell"), std::string::npos);

    // A flux map has no layers.
    auto* flux = show_sector_map_dialog(root.context(), "Sector map: flux",
                                        {std::make_shared<const SurfaceMap>(small_surface())});
    root.layout({1000, 900});
    EXPECT_FALSE(flux->layers_shown());
}

/// Gives a disc map with measured angles an "Angle" list: measured angles by default, the estimate on request, and
/// the hint and the label say which one shows.
TEST(SectorMapView, ShowsMeasuredAngles) {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    auto map = disc_map();
    formats::DpmData dpm{0, 100, {}};
    for (u32 i = 1; i < 1000; ++i) {
        dpm.entries.push_back(i * 2900);  // About 8.8 sectors for each turn.
    }
    map->set_dpm(dpm);
    auto* panel = show_sector_map_dialog(root.context(), "Sector map: disc", {map});
    ASSERT_NE(panel, nullptr);
    root.layout({1000, 900});
    auto& disc = dynamic_cast<DiscMapView&>(panel->view(0));
    EXPECT_TRUE(panel->choice_shown(SectorMapView::Setting::angle));
    EXPECT_EQ(disc.choices(SectorMapView::Setting::angle), (std::vector<std::string>{"Measured (DPM)", "Estimated"}));
    EXPECT_TRUE(disc.spiral().measured());
    EXPECT_EQ(disc.choice(SectorMapView::Setting::angle), 0U);
    EXPECT_NE(panel->detail().find("measured from the drive"), std::string::npos) << panel->detail();
    EXPECT_NEAR(disc.spiral().turn(150), 2900.0 * 1.5 / 256.0 - std::floor(2900.0 * 1.5 / 256.0), 1e-9);
    // The layers and the angle are separate settings.
    panel->show_layer(1);
    EXPECT_EQ(disc.layer(), 1U);
    EXPECT_TRUE(disc.spiral().measured());

    panel->show_choice(SectorMapView::Setting::angle, 1);
    root.layout({1000, 900});
    EXPECT_FALSE(disc.spiral().measured());
    EXPECT_GT(disc.raster().blocks.size(), 0U);
    EXPECT_NE(panel->detail().find("estimate"), std::string::npos);
    EXPECT_EQ(disc.layer(), 1U);

    // The grid has no angle; a map without DPM data has no angle list.
    panel->show_view(1);
    EXPECT_FALSE(panel->choice_shown(SectorMapView::Setting::angle));
    auto* plain = show_sector_map_dialog(root.context(), "Sector map: plain", {disc_map()});
    root.layout({1000, 900});
    EXPECT_FALSE(plain->choice_shown(SectorMapView::Setting::angle));
    EXPECT_TRUE(plain->layers_shown());
}

/// The window parts that the pages need.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    test::PostQueue posts;
    AppSettings settings;
};

/// Gives the read map and the use map of an SCP image, and only the use map of a new image.
TEST(SectorMapView, FloppyPageGivesTheMaps) {
    Fixture f;
    FloppyPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_TRUE(page.sector_maps().empty());
    page.show_sector_map();
    EXPECT_NE(page.notice_text().find("No sector map"), std::string::npos);

    auto image = FloppyImage::create("720 KB").value();
    const auto file = f.dir.path() / "disk.scp";
    ASSERT_TRUE(image.save(file).ok());
    page.open_image(file);
    ASSERT_TRUE(page.image().has_value()) << page.notice_text();
    const auto maps = page.sector_maps();
    ASSERT_EQ(maps.size(), 2U);
    EXPECT_EQ(maps[0]->title(), "Read quality");
    EXPECT_EQ(maps[0]->count(SectorClass::good), 1440U);
    EXPECT_EQ(maps[1]->title(), "Disk use");
    EXPECT_EQ(maps[1]->total(), 1440U);
    page.show_sector_map();
    EXPECT_EQ(f.root.popup_count(), 1U);

    page.new_image(0, "");
    EXPECT_EQ(page.sector_maps().size(), 1U);
}

/// Reads each sector of a BIN and CUE image on the worker thread and shows the map.
TEST(SectorMapView, ConvertImagePageMapsADisc) {
    Fixture f;
    ConvertImagePage page(f.root, f.shell, f.posts.poster(), f.settings);
    std::vector<u8> bin(usize{2352} * 30, 0x21);
    std::ofstream(f.dir.path() / "disc.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
    std::ofstream(f.dir.path() / "disc.cue", std::ios::binary)
        << "FILE \"disc.bin\" BINARY\r\n  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n";
    page.start_sector_map();  // No image: nothing happens.
    EXPECT_EQ(page.last_sector_map(), nullptr);
    page.open_image(f.dir.path() / "disc.cue");
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_EQ(page.state(), ConvertImagePage::State::ready) << page.notice_text();
    page.start_sector_map();
    EXPECT_EQ(page.state(), ConvertImagePage::State::mapping);
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_EQ(page.state(), ConvertImagePage::State::ready);
    ASSERT_NE(page.last_sector_map(), nullptr) << page.notice_text();
    EXPECT_EQ(page.last_sector_map()->count(SectorClass::audio), 30U);
    EXPECT_EQ(f.root.popup_count(), 1U);
}

}  // namespace
}  // namespace dc::dub::app
