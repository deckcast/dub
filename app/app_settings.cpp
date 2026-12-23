// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "app_settings.hpp"

#include <deckcast/base/folders.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/user_dirs.hpp>

#include <cstdlib>
#include <cstring>
#include <string>
#include <system_error>

namespace dc::dub::app {

/// Puts the settings file into the settings folder of Dub.
std::filesystem::path settings_file() {
    return config_dir() / "settings.json";
}

/// Uses the Music folder in the home folder, or the home folder when there is none.
std::filesystem::path default_music_dir() {
    const auto home = home_folder();
    std::error_code ec;
    if (std::filesystem::is_directory(home / "Music", ec)) {
        return home / "Music";
    }
    return home.empty() ? std::filesystem::current_path(ec) : home;
}

/// Reads each value, with the default for a missing or bad value.
AppSettings load_settings(const std::filesystem::path& file) {
    AppSettings s;
    s.output_dir = default_music_dir();
    auto loaded = Settings::load(file);
    if (!loaded.ok()) {
        return s;
    }
    const auto& v = loaded.value();
    const auto dir = v.get_string("output_dir", "");
    if (!dir.empty()) {
        s.output_dir = path_from_utf8(dir);
    }
    const auto format = v.get_int("format", 0);
    if (format >= 0 && format <= static_cast<s64>(OutputFormat::opus)) {
        s.format = static_cast<OutputFormat>(format);
    }
    if (const auto mode = parse_gap_mode(v.get_string("gap_mode", "previous"))) {
        s.gap_mode = *mode;
    }
    const auto offset = v.get_int("read_offset", 0);
    if (offset >= -5880 && offset <= 5880) {
        s.read_offset = static_cast<int>(offset);
    }
    // Older settings files have no "read_offset_set". An offset that is not 0 came from the user.
    s.read_offset_set = v.get_bool("read_offset_set", s.read_offset != 0);
    s.online = v.get_bool("online", true);
    s.add_to_library = v.get_bool("add_to_library", true);
    s.disc_image = v.get_bool("disc_image", false);
    const auto image_format = v.get_int("image_format", 0);
    s.image_format = image_format >= 0 && image_format <= 8 ? static_cast<int>(image_format) : 0;
    s.measure_dpm = v.get_bool("measure_dpm", false);
    s.hdcd_decode = v.get_bool("hdcd_decode", false);
    s.test_and_copy = v.get_bool("test_and_copy", false);
    s.ctdb_repair = v.get_bool("ctdb_repair", true);
    s.ctdb_submit = v.get_bool("ctdb_submit", false);
    const auto sacd_output = v.get_int("sacd_output", 0);
    if (sacd_output >= 0 && sacd_output <= 2) {
        s.sacd_output = static_cast<int>(sacd_output);
    }
    s.sacd_multichannel = v.get_bool("sacd_multichannel", false);
    s.sacd_pcm_rate = v.get_int("sacd_pcm_rate", 88200) == 176400 ? 176400U : 88200U;
    const auto pcd_format = v.get_int("photo_cd_format", 0);
    s.photo_cd_format = pcd_format == 1 ? 1 : 0;
    const auto pcd_level = v.get_int("photo_cd_level", 2);
    s.photo_cd_level = pcd_level >= 0 && pcd_level <= 4 ? static_cast<int>(pcd_level) : 2;
    s.photo_cd_color = v.get_int("photo_cd_color", 0) == 1 ? 1 : 0;
    s.photo_cd_upright = v.get_bool("photo_cd_upright", true);
    const auto make_level = v.get_int("photo_cd_make_level", 2);
    s.photo_cd_make_level = make_level >= 0 && make_level <= 2 ? static_cast<int>(make_level) : 2;
    s.photo_cd_make_color = v.get_int("photo_cd_make_color", 0) == 1 ? 1 : 0;
    const auto make_cdi = v.get_int("photo_cd_make_cdi", 3);
    s.photo_cd_make_cdi = make_cdi >= 0 && make_cdi <= 4 ? static_cast<int>(make_cdi) : 3;
    const auto data_systems = v.get_int("data_systems", 3);
    s.data_systems = data_systems >= 0 && data_systems <= 4 ? static_cast<int>(data_systems) : 3;
    const auto data_udf = v.get_int("data_udf", 0);
    s.data_udf = data_udf >= 0 && data_udf <= 5 ? static_cast<int>(data_udf) : 0;
    s.data_mp3 = v.get_bool("data_mp3", false);
    const auto data_media = v.get_int("data_media", 1);
    s.data_media = data_media >= 0 && data_media <= 5 ? static_cast<int>(data_media) : 1;
    const auto burn_speed = v.get_int("burn_speed", 0);
    s.burn_speed = burn_speed >= 0 && burn_speed <= 8 ? static_cast<int>(burn_speed) : 0;
    const auto write_offset = v.get_int("burn_write_offset", 0);
    s.burn_write_offset = write_offset >= -5880 && write_offset <= 5880 ? static_cast<int>(write_offset) : 0;
    s.burn_cd_text = v.get_bool("burn_cd_text", true);
    s.burn_verify = v.get_bool("burn_verify", false);
    s.usb_verify = v.get_bool("usb_verify", true);
    s.forensic_mode = v.get_bool("forensic_mode", false);
    s.ask_admin_at_start = v.get_bool("ask_admin_at_start", true);
    s.mount_block_restore = v.get_string("mount_block_restore", "");
    const auto when_done = v.get_int("burn_when_done", 0);
    s.burn_when_done = when_done >= 0 && when_done <= 2 ? static_cast<int>(when_done) : 0;
    const auto convert_format = v.get_int("convert_image_format", 0);
    s.convert_image_format = convert_format >= 0 && convert_format <= 8 ? static_cast<int>(convert_format) : 0;
    const auto checksums = v.get_int("convert_checksums", 32);
    s.convert_dat_paths = v.get_string("convert_dat_paths", "");
    const auto kinds = v.get_int("checksum_kinds", 32);
    s.checksum_kinds = kinds > 0 && kinds < (1 << 20) ? static_cast<u32>(kinds) : 32U;
    s.convert_checksums = checksums >= 0 && checksums < (1 << 20) ? static_cast<u32>(checksums) : 32U;
    const auto audio_format = v.get_int("convert_audio_format", 0);
    s.convert_audio_format = audio_format >= 0 && audio_format <= 9 ? static_cast<int>(audio_format) : 0;
    const auto audio_rate = v.get_int("convert_audio_rate", 0);
    s.convert_audio_rate = audio_rate >= 8000 && audio_rate <= 768000 ? static_cast<u32>(audio_rate) : 0U;
    const auto audio_bits = v.get_int("convert_audio_bits", 0);
    s.convert_audio_bits = audio_bits == 16 || audio_bits == 24 || audio_bits == 32 ? static_cast<int>(audio_bits) : 0;
    const auto audio_dither = v.get_int("convert_audio_dither", 1);
    s.convert_audio_dither = audio_dither >= 0 && audio_dither <= 2 ? static_cast<int>(audio_dither) : 1;
    const auto dsd_rate = v.get_int("convert_audio_dsd_rate", 2822400);
    s.convert_audio_dsd_rate = dsd_rate == 5644800 || dsd_rate == 11289600 ? static_cast<u32>(dsd_rate) : 2822400U;
    s.convert_audio_tags = v.get_bool("convert_audio_tags", true);
    s.convert_audio_dir = path_from_utf8(v.get_string("convert_audio_dir", ""));
    s.show_start_page = v.get_bool("show_start_page", true);
    s.last_page = v.get_string("last_page", "copy-disc");
    return s;
}

/// Writes each value.
void save_settings(const AppSettings& settings, const std::filesystem::path& file) {
    Settings v;
    v.set("output_dir", path_to_utf8(settings.output_dir));
    v.set("format", static_cast<int>(settings.format));
    switch (settings.gap_mode) {
        case GapMode::append_to_previous: v.set("gap_mode", "previous"); break;
        case GapMode::leave_out: v.set("gap_mode", "leave-out"); break;
        case GapMode::append_to_next: v.set("gap_mode", "next"); break;
    }
    v.set("read_offset", settings.read_offset);
    v.set("read_offset_set", settings.read_offset_set);
    v.set("online", settings.online);
    v.set("add_to_library", settings.add_to_library);
    v.set("disc_image", settings.disc_image);
    v.set("image_format", settings.image_format);
    v.set("measure_dpm", settings.measure_dpm);
    v.set("hdcd_decode", settings.hdcd_decode);
    v.set("test_and_copy", settings.test_and_copy);
    v.set("ctdb_repair", settings.ctdb_repair);
    v.set("ctdb_submit", settings.ctdb_submit);
    v.set("sacd_output", settings.sacd_output);
    v.set("sacd_multichannel", settings.sacd_multichannel);
    v.set("sacd_pcm_rate", static_cast<int>(settings.sacd_pcm_rate));
    v.set("photo_cd_format", settings.photo_cd_format);
    v.set("photo_cd_level", settings.photo_cd_level);
    v.set("photo_cd_color", settings.photo_cd_color);
    v.set("photo_cd_upright", settings.photo_cd_upright);
    v.set("photo_cd_make_level", settings.photo_cd_make_level);
    v.set("photo_cd_make_color", settings.photo_cd_make_color);
    v.set("photo_cd_make_cdi", settings.photo_cd_make_cdi);
    v.set("data_systems", settings.data_systems);
    v.set("data_udf", settings.data_udf);
    v.set("data_mp3", settings.data_mp3);
    v.set("data_media", settings.data_media);
    v.set("burn_speed", settings.burn_speed);
    v.set("burn_write_offset", settings.burn_write_offset);
    v.set("burn_cd_text", settings.burn_cd_text);
    v.set("burn_verify", settings.burn_verify);
    v.set("usb_verify", settings.usb_verify);
    v.set("forensic_mode", settings.forensic_mode);
    v.set("ask_admin_at_start", settings.ask_admin_at_start);
    v.set("mount_block_restore", settings.mount_block_restore);
    v.set("burn_when_done", settings.burn_when_done);
    v.set("convert_image_format", settings.convert_image_format);
    v.set("convert_checksums", static_cast<int>(settings.convert_checksums));
    v.set("convert_dat_paths", settings.convert_dat_paths);
    v.set("checksum_kinds", static_cast<int>(settings.checksum_kinds));
    v.set("convert_audio_format", settings.convert_audio_format);
    v.set("convert_audio_rate", static_cast<int>(settings.convert_audio_rate));
    v.set("convert_audio_bits", settings.convert_audio_bits);
    v.set("convert_audio_dither", settings.convert_audio_dither);
    v.set("convert_audio_dsd_rate", static_cast<int>(settings.convert_audio_dsd_rate));
    v.set("convert_audio_tags", settings.convert_audio_tags);
    v.set("convert_audio_dir", path_to_utf8(settings.convert_audio_dir));
    v.set("show_start_page", settings.show_start_page);
    v.set("last_page", settings.last_page);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    (void)v.save(file);
}

}  // namespace dc::dub::app
