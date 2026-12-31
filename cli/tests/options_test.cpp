// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "options.hpp"

namespace dc::dub::cli {
namespace {

/// Checks the commands and the default command.
TEST(CliOptions, Commands) {
    EXPECT_EQ(parse_options({}).value().command, Command::help);
    EXPECT_EQ(parse_options({"info"}).value().command, Command::info);
    EXPECT_EQ(parse_options({"drives"}).value().command, Command::list_drives);
    EXPECT_EQ(parse_options({"offset", "--drive", "/dev/sr1"}).value().command, Command::offset);
    EXPECT_EQ(parse_options({"--out", "x"}).value().command, Command::rip);
    EXPECT_EQ(parse_options({"rip", "--version"}).value().command, Command::version);
    EXPECT_EQ(parse_options({"licenses"}).value().command, Command::licenses);
    EXPECT_EQ(parse_options({"licences"}).value().command, Command::licenses);
    EXPECT_EQ(parse_options({"--licenses"}).value().command, Command::licenses);
    EXPECT_EQ(parse_options({"burn"}).error().code, ErrorCode::invalid_argument);
}

/// Checks that each rip option sets its setting.
TEST(CliOptions, RipSettings) {
    auto o = parse_options({"rip",
                            "--drive",
                            "/dev/sr1",
                            "--out",
                            "/music",
                            "--format",
                            "wav",
                            "--gaps",
                            "next",
                            "--offset",
                            "-24",
                            "--tracks",
                            "1,3-5",
                            "--min-reads",
                            "3",
                            "--max-reads",
                            "20",
                            "--no-c2",
                            "--release",
                            "2",
                            "--no-musicbrainz",
                            "--database",
                            "/music/studio.sqlite",
                            "--keep-wav",
                            "--overwrite",
                            "--speed",
                            "1764",
                            "--pattern",
                            "{album}/{track:2}"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& v = o.value();
    EXPECT_EQ(v.drive, "/dev/sr1");
    EXPECT_EQ(v.settings.output_dir, "/music");
    EXPECT_FALSE(v.settings.codec.has_value());
    EXPECT_EQ(v.settings.gap_mode, GapMode::append_to_next);
    EXPECT_EQ(v.settings.rip.read_offset, -24);
    EXPECT_TRUE(v.offset_given);
    EXPECT_EQ(v.settings.tracks, (std::vector<int>{1, 3, 4, 5}));
    EXPECT_EQ(v.settings.rip.min_reads, 3);
    EXPECT_EQ(v.settings.rip.max_reads, 20);
    EXPECT_FALSE(v.settings.rip.use_c2);
    EXPECT_EQ(v.release, 1);
    EXPECT_FALSE(v.musicbrainz);
    EXPECT_EQ(v.database, "/music/studio.sqlite");
    EXPECT_TRUE(v.settings.keep_wav);
    EXPECT_TRUE(v.settings.overwrite);
    EXPECT_EQ(v.read_speed, 1764);
    EXPECT_EQ(v.settings.name_pattern, "{album}/{track:2}");
}

/// Checks the codecs and the defaults.
TEST(CliOptions, FormatsAndDefaults) {
    auto o = parse_options({"rip"});
    ASSERT_TRUE(o.ok());
    EXPECT_EQ(o.value().settings.codec, media::Codec::flac);
    EXPECT_EQ(o.value().settings.gap_mode, GapMode::append_to_previous);
    EXPECT_FALSE(o.value().database.has_value());
    EXPECT_EQ(parse_options({"rip", "--library"}).value().database, kSharedLibrary);
    EXPECT_EQ(parse_options({"--format", "mp3", "--bitrate", "320"}).value().settings.bit_rate, 320000);
    EXPECT_EQ(parse_options({"--format", "ogg"}).value().settings.codec, media::Codec::vorbis);
}

/// Checks the options of CTDB, CD+G and disc images.
TEST(CliOptions, ImageCdgAndCtdb) {
    auto o = parse_options({"rip"});
    ASSERT_TRUE(o.ok());
    EXPECT_TRUE(o.value().ctdb);
    EXPECT_FALSE(o.value().image);
    EXPECT_TRUE(o.value().image_sub);
    EXPECT_TRUE(o.value().settings.write_cdg);
    EXPECT_FALSE(o.value().settings.hdcd_decode);
    EXPECT_FALSE(o.value().settings.test_and_copy);
    EXPECT_TRUE(o.value().ctdb_repair);
    EXPECT_FALSE(o.value().ctdb_submit);
    EXPECT_FALSE(o.value().offset_given);
    EXPECT_TRUE(o.value().offset_list);
    o = parse_options({"rip", "--no-ctdb", "--no-cdg", "--image", "--no-sub", "--no-ctdb-repair", "--ctdb-submit",
                       "--no-offset-list", "--hdcd-decode", "--test-and-copy"});
    ASSERT_TRUE(o.ok());
    EXPECT_FALSE(o.value().ctdb);
    EXPECT_FALSE(o.value().ctdb_repair);
    EXPECT_TRUE(o.value().ctdb_submit);
    EXPECT_FALSE(o.value().offset_list);
    EXPECT_TRUE(o.value().image);
    EXPECT_FALSE(o.value().image_sub);
    EXPECT_FALSE(o.value().settings.write_cdg);
    EXPECT_TRUE(o.value().settings.hdcd_decode);
    EXPECT_TRUE(o.value().settings.test_and_copy);
    EXPECT_NE(usage().find("--hdcd-decode"), std::string::npos);
    EXPECT_NE(usage().find("--test-and-copy"), std::string::npos);
    EXPECT_NE(usage().find("--image"), std::string::npos);
}

/// Checks that bad values give a message that names the option.
TEST(CliOptions, BadValues) {
    EXPECT_NE(parse_options({"--offset", "x"}).error().message.find("--offset"), std::string::npos);
    EXPECT_NE(parse_options({"--offset", "9000"}).error().message.find("--offset"), std::string::npos);
    EXPECT_NE(parse_options({"--tracks", "5-3"}).error().message.find("5-3"), std::string::npos);
    EXPECT_NE(parse_options({"--format", "wma"}).error().message.find("wma"), std::string::npos);
    EXPECT_NE(parse_options({"--drive"}).error().message.find("--drive"), std::string::npos);
    EXPECT_NE(parse_options({"--gaps", "x"}).error().message.find("gap"), std::string::npos);
    EXPECT_FALSE(parse_options({"--min-reads", "5", "--max-reads", "3"}).ok());
    EXPECT_FALSE(parse_options({"--bogus"}).ok());
}

/// Checks the sacd command: the image, the format, the area, the rate, and the options that it shares with a rip.
TEST(Options, SacdCommand) {
    auto o = parse_options({"sacd", "disc.iso"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::sacd);
    EXPECT_EQ(o.value().sacd_image, std::filesystem::path("disc.iso"));
    EXPECT_EQ(o.value().sacd.output, SacdOutput::dsf);
    EXPECT_FALSE(o.value().sacd.multichannel);
    o = parse_options({"sacd", "disc.iso", "--format", "flac", "--rate", "176400", "--multichannel", "--out", "x",
                       "--tracks", "2-3", "--level", "8", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().sacd.output, SacdOutput::flac);
    EXPECT_EQ(o.value().sacd.pcm_rate, 176400U);
    EXPECT_TRUE(o.value().sacd.multichannel);
    EXPECT_EQ(o.value().sacd.output_dir, std::filesystem::path("x"));
    EXPECT_EQ(o.value().sacd.tracks, (std::vector<int>{2, 3}));
    EXPECT_EQ(o.value().sacd.compression_level, 8);
    EXPECT_TRUE(o.value().sacd.overwrite);
    EXPECT_EQ(parse_options({"sacd", "a.iso", "--format", "dsdiff"}).value().sacd.output, SacdOutput::dsdiff);
    EXPECT_FALSE(parse_options({"sacd"}).ok());
    EXPECT_FALSE(parse_options({"sacd", "a.iso", "--format", "mp3"}).ok());
    EXPECT_FALSE(parse_options({"sacd", "a.iso", "--rate", "96000"}).ok());
    EXPECT_NE(usage().find("sacd IMAGE"), std::string::npos);
}

/// Checks the master command: the files, HDCD, the loudness, the pause, DDP and the album text.
TEST(Options, MasterCommand) {
    auto o = parse_options({"master", "a.flac", "b.wav", "--hdcd", "--lufs", "-16", "--pause", "0", "--ddp", "ddp",
                            "--album", "Neon", "--artist", "Vox", "--out", "m", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& m = o.value().master;
    EXPECT_EQ(o.value().command, Command::master);
    ASSERT_EQ(m.inputs.size(), 2U);
    EXPECT_EQ(m.inputs[1], std::filesystem::path("b.wav"));
    EXPECT_EQ(m.encoding, mastering::CdEncoding::hdcd);
    ASSERT_TRUE(m.target_lufs.has_value());
    EXPECT_DOUBLE_EQ(*m.target_lufs, -16.0);
    EXPECT_DOUBLE_EQ(m.pause_s, 0.0);
    EXPECT_EQ(m.ddp_dir, std::filesystem::path("ddp"));
    EXPECT_EQ(m.album_title, "Neon");
    EXPECT_EQ(m.album_artist, "Vox");
    EXPECT_EQ(m.output_dir, std::filesystem::path("m"));
    EXPECT_TRUE(m.overwrite);
    auto keep = parse_options({"master", "a.wav", "--keep-level"});
    ASSERT_TRUE(keep.ok());
    EXPECT_FALSE(keep.value().master.target_lufs.has_value());
    EXPECT_EQ(keep.value().master.encoding, mastering::CdEncoding::dither);
    EXPECT_FALSE(parse_options({"master"}).ok());
    EXPECT_FALSE(parse_options({"master", "a.wav", "--lufs", "0"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--hdcd"}).ok());
    EXPECT_NE(usage().find("master FILE"), std::string::npos);
}

/// Checks the cd-project command: the inputs, the exports, the time format, the disc length and the mastering.
TEST(Options, CdProjectCommand) {
    auto o = parse_options(
        {"cd-project", "a.flac",  "b.wav",  "--ddp",         "ddp",           "--wav",         "out",
         "--name",     "Album",   "--save", "p.dubcd",       "--time-format", "smpte-2997-df", "--cd-minutes",
         "80",         "--pause", "1",      "--master-lufs", "-16",           "--hdcd",        "--no-clip-check"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& c = o.value().cd_project;
    EXPECT_EQ(o.value().command, Command::cd_project);
    ASSERT_EQ(c.inputs.size(), 2U);
    EXPECT_EQ(c.ddp_dir, std::filesystem::path("ddp"));
    EXPECT_EQ(c.wav_dir, std::filesystem::path("out"));
    EXPECT_EQ(c.wav_name, "Album");
    EXPECT_EQ(c.save, std::filesystem::path("p.dubcd"));
    EXPECT_EQ(c.time_format, mastering::TimeFormat::smpte_2997_df);
    EXPECT_EQ(c.cd_minutes, 80);
    EXPECT_EQ(c.pause_s, 1.0);
    EXPECT_EQ(c.master_lufs, -16.0);
    EXPECT_TRUE(c.hdcd);
    EXPECT_FALSE(c.check_clips);
    EXPECT_FALSE(parse_options({"cd-project"}).ok());
    EXPECT_FALSE(parse_options({"cd-project", "a.dubcd", "--time-format", "frames"}).ok());
    EXPECT_FALSE(parse_options({"cd-project", "a.dubcd", "--cd-minutes", "100"}).ok());
    EXPECT_NE(usage().find("cd-project INPUT"), std::string::npos);
}

/// Checks the burn command: the CUE sheet, the copies, the speed, the test write, the write offset and the CD-TEXT.
TEST(Options, BurnCommand) {
    auto o = parse_options({"burn", "album.cue", "--drive", "/dev/sr1", "--copies", "3", "--write-speed", "16",
                            "--test", "--write-offset", "-30", "--no-cd-text", "--eject"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& b = o.value().burn;
    EXPECT_EQ(o.value().command, Command::burn);
    EXPECT_EQ(o.value().burn_cue, std::filesystem::path("album.cue"));
    EXPECT_EQ(o.value().drive, "/dev/sr1");
    EXPECT_EQ(b.copies, 3);
    EXPECT_EQ(b.write_kbps, 16 * 176);
    EXPECT_TRUE(b.test_write);
    EXPECT_EQ(b.write_offset, -30);
    EXPECT_FALSE(b.plan.cd_text);
    EXPECT_TRUE(b.eject_when_done);
    auto plain = parse_options({"burn", "album.cue"});
    ASSERT_TRUE(plain.ok());
    EXPECT_EQ(plain.value().burn.write_kbps, 0xFFFF);
    EXPECT_EQ(plain.value().burn.copies, 1);
    EXPECT_FALSE(parse_options({"burn"}).ok());
    EXPECT_FALSE(parse_options({"burn", "a.cue", "--copies", "0"}).ok());
    EXPECT_FALSE(parse_options({"burn", "a.cue", "--write-offset", "6000"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--copies", "2"}).ok());
    EXPECT_NE(usage().find("burn CUE"), std::string::npos);
}

/// Checks the copy command: the target drive, the folder, the image, and the options of burn and rip.
TEST(Options, CopyCommand) {
    auto o = parse_options({"copy",   "--drive",        "/dev/sr0", "--target", "/dev/sr1",      "--temp",
                            "tmp",    "--keep-image",   "--copies", "2",        "--write-speed", "8",
                            "--test", "--write-offset", "6",        "--offset", "667",           "--min-reads",
                            "3",      "--no-cd-text"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& c = o.value().copy;
    EXPECT_EQ(o.value().command, Command::copy);
    EXPECT_EQ(o.value().copy_target, "/dev/sr1");
    EXPECT_EQ(c.temp_dir, std::filesystem::path("tmp"));
    EXPECT_TRUE(c.keep_image);
    EXPECT_EQ(c.copies, 2);
    EXPECT_EQ(c.write_kbps, 8 * 176);
    EXPECT_TRUE(c.test_write);
    EXPECT_EQ(c.write_offset, 6);
    EXPECT_EQ(c.rip.read_offset, 667);
    EXPECT_EQ(c.rip.min_reads, 3);
    EXPECT_FALSE(c.cd_text);
    auto plain = parse_options({"copy"});
    ASSERT_TRUE(plain.ok());
    EXPECT_FALSE(plain.value().copy.temp_dir.empty());
    EXPECT_TRUE(plain.value().copy_target.empty());
    EXPECT_FALSE(parse_options({"rip", "--target", "x"}).ok());
    EXPECT_NE(usage().find("copy  "), std::string::npos);
}

/// Checks the verify command and the --verify options of burn and copy.
TEST(Options, Verify) {
    auto v = parse_options({"verify", "album.cue", "--drive", "/dev/sr0", "--offset", "6"});
    ASSERT_TRUE(v.ok()) << v.error().message;
    EXPECT_EQ(v.value().command, Command::verify);
    EXPECT_EQ(v.value().burn_cue, std::filesystem::path("album.cue"));
    EXPECT_EQ(v.value().burn.verify_with.read_offset, 6);
    EXPECT_FALSE(parse_options({"verify"}).ok());
    EXPECT_FALSE(parse_options({"verify", "a.cue", "--verify"}).ok());

    auto burn = parse_options({"burn", "a.cue", "--verify", "--offset", "6", "--verify-offset", "-30"});
    ASSERT_TRUE(burn.ok()) << burn.error().message;
    EXPECT_TRUE(burn.value().burn.plan.cdg_files);
    auto no_cdg = parse_options({"burn", "a.cue", "--no-cdg"});
    ASSERT_TRUE(no_cdg.ok());
    EXPECT_FALSE(no_cdg.value().burn.plan.cdg_files);
    EXPECT_TRUE(burn.value().burn.verify);
    EXPECT_EQ(burn.value().burn.verify_with.read_offset, -30);
    EXPECT_TRUE(burn.value().verify_offset_given);

    auto copy = parse_options({"copy", "--verify"});
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    EXPECT_TRUE(copy.value().copy.verify);
    EXPECT_EQ(copy.value().copy.verify_with.read_offset, 0);
    EXPECT_FALSE(copy.value().verify_offset_given);
    EXPECT_FALSE(parse_options({"rip", "--verify"}).ok());
    EXPECT_NE(usage().find("verify CUE"), std::string::npos);
}

/// Checks the media and erase commands.
TEST(Options, MediaAndErase) {
    auto media = parse_options({"media", "--drive", "/dev/sr0"});
    ASSERT_TRUE(media.ok());
    EXPECT_EQ(media.value().command, Command::media);
    auto erase = parse_options({"erase", "--full", "--yes"});
    ASSERT_TRUE(erase.ok());
    EXPECT_EQ(erase.value().command, Command::erase);
    EXPECT_TRUE(erase.value().erase_full);
    EXPECT_TRUE(erase.value().yes);
    auto quick = parse_options({"erase"});
    ASSERT_TRUE(quick.ok());
    EXPECT_FALSE(quick.value().erase_full);
    EXPECT_FALSE(quick.value().yes);
    EXPECT_FALSE(parse_options({"media", "--full"}).ok());
    EXPECT_NE(usage().find("erase "), std::string::npos);
}

/// Checks the photocd command: the input, the format, the size, the colour, the orientation and the pictures.
TEST(Options, PhotoCdCommand) {
    auto o = parse_options({"photocd", "disc.cue"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::photocd);
    EXPECT_EQ(o.value().photo_cd_input, std::filesystem::path("disc.cue"));
    EXPECT_EQ(o.value().photo_cd.format, PictureFormat::png);
    EXPECT_EQ(o.value().photo_cd.level, fs::PcdLevel::base);
    EXPECT_EQ(o.value().photo_cd.color, fs::PcdColor::kodak);
    EXPECT_TRUE(o.value().photo_cd.upright);
    o = parse_options({"photocd", "IMG0001.PCD", "--format", "tiff", "--size", "16base", "--color", "srgb", "--stored",
                       "--tracks", "1,3", "--out", "p", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& p = o.value().photo_cd;
    EXPECT_EQ(p.format, PictureFormat::tiff);
    EXPECT_EQ(p.level, fs::PcdLevel::sixteen_base);
    EXPECT_EQ(p.color, fs::PcdColor::srgb);
    EXPECT_FALSE(p.upright);
    EXPECT_EQ(p.pictures, (std::vector<int>{1, 3}));
    EXPECT_EQ(p.output_dir, std::filesystem::path("p"));
    EXPECT_TRUE(p.overwrite);
    EXPECT_FALSE(parse_options({"photocd"}).ok());
    EXPECT_FALSE(parse_options({"photocd", "a.bin", "--size", "64base"}).ok());
    EXPECT_FALSE(parse_options({"photocd", "a.bin", "--format", "jpeg"}).ok());
    EXPECT_FALSE(parse_options({"photocd", "a.bin", "--color", "adobe"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--stored"}).ok());
    EXPECT_NE(usage().find("photocd IMAGE"), std::string::npos);
}

/// Checks the photocd-make command: the pictures, the size, the colour, the name, the serial and the
/// CD-i viewer.
TEST(Options, PhotoCdMakeCommand) {
    auto o = parse_options({"photocd-make", "a.jpg", "pictures", "--out", "discs"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::photocd_make);
    ASSERT_EQ(o.value().photo_cd_sources.size(), 2U);
    EXPECT_EQ(o.value().photo_cd_sources[1], std::filesystem::path("pictures"));
    EXPECT_EQ(o.value().photo_cd_make.level, fs::PcdLevel::sixteen_base);
    EXPECT_EQ(o.value().photo_cd_make.output, std::filesystem::path("discs") / "PHOTO_CD.BIN");
    EXPECT_TRUE(o.value().photo_cd_make.cdi_viewer);
    EXPECT_EQ(o.value().photo_cd_make.cdi_hold_seconds, 8);
    o = parse_options({"photocd-make", "a.png", "--cdi-hold", "0", "--no-cdi"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_FALSE(o.value().photo_cd_make.cdi_viewer);
    EXPECT_EQ(o.value().photo_cd_make.cdi_hold_seconds, 0);
    EXPECT_FALSE(parse_options({"photocd-make", "a.png", "--cdi-hold", "3601"}).ok());
    EXPECT_FALSE(parse_options({"photocd", "a.bin", "--no-cdi"}).ok());
    o = parse_options({"photocd-make", "a.png", "--size", "base", "--color", "srgb", "--name", "TRIP.BIN", "--serial",
                       "TRIP00000001", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& m = o.value().photo_cd_make;
    EXPECT_EQ(m.level, fs::PcdLevel::base);
    EXPECT_EQ(m.color, fs::PcdColor::srgb);
    EXPECT_EQ(m.output, std::filesystem::path(".") / "TRIP.BIN");
    EXPECT_EQ(m.serial, "TRIP00000001");
    EXPECT_TRUE(m.overwrite);
    EXPECT_FALSE(parse_options({"photocd-make"}).ok());
    EXPECT_FALSE(parse_options({"photocd-make", "a.png", "--size", "base16"}).ok());
    EXPECT_FALSE(parse_options({"photocd-make", "a.png", "--serial", "1234567890123"}).ok());
    EXPECT_FALSE(parse_options({"photocd-make", "a.png", "--name", "x/y.bin"}).ok());
    EXPECT_FALSE(parse_options({"photocd", "a.bin", "--serial", "X"}).ok());
    EXPECT_NE(usage().find("photocd-make PICTURE"), std::string::npos);
}

/// Checks the build command: the sources, the label, the name, the file systems, the UDF revision, the level and the
/// MP3 preset.
TEST(Options, Build) {
    auto o = parse_options({"build", "Holiday", "notes.txt", "--out", "images", "--label", "Trip", "--name", "trip.iso",
                            "--fs", "iso+joliet+udf", "--udf", "2.50", "--iso-level", "2", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::build);
    EXPECT_EQ(o.value().data_build.sources.size(), 2U);
    EXPECT_EQ(o.value().data_build.label, "Trip");
    EXPECT_EQ(o.value().data_build.output, std::filesystem::path("images") / "trip.iso");
    EXPECT_EQ(o.value().data_build.systems, FileSystems::iso9660_joliet_udf);
    EXPECT_EQ(o.value().data_build.udf, fs::UdfRevision::r2_50);
    EXPECT_EQ(o.value().data_build.iso_level, 2);
    EXPECT_TRUE(o.value().data_build.overwrite);

    o = parse_options({"build", "Holiday"});
    ASSERT_TRUE(o.ok());
    EXPECT_EQ(o.value().data_build.systems, FileSystems::iso9660_udf);
    EXPECT_EQ(o.value().data_build.udf, fs::UdfRevision::r1_02);
    EXPECT_FALSE(parse_options({"build"}).ok());
    EXPECT_FALSE(parse_options({"build", "x", "--fs", "hfs"}).ok());
    EXPECT_FALSE(parse_options({"build", "x", "--udf", "3.0"}).ok());
    EXPECT_FALSE(parse_options({"build", "x", "--iso-level", "4"}).ok());

    // The MP3 preset, and an option after it that changes it.
    o = parse_options({"build", "Music", "--preset", "mp3", "--iso-level", "2"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().data_build.systems, FileSystems::iso9660_joliet);
    EXPECT_EQ(o.value().data_build.iso_level, 2);
    EXPECT_TRUE(o.value().data_build.number_files);
    EXPECT_TRUE(o.value().data_build.check_mp3);
    EXPECT_FALSE(parse_options({"build", "x", "--preset", "flac"}).ok());
    EXPECT_NE(usage().find("--preset mp3"), std::string::npos);

    o = parse_options({"build", "x", "--boot", "isolinux.bin", "--boot-efi", "efi.img", "--boot-segment", "1000",
                       "--boot-sectors", "8", "--boot-id", "Dub", "--boot-info-table"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    ASSERT_EQ(o.value().data_build.boot.size(), 2U);
    EXPECT_EQ(o.value().data_build.boot[0].file, std::filesystem::path("isolinux.bin"));
    EXPECT_EQ(o.value().data_build.boot[0].load_segment, 0x1000);
    EXPECT_EQ(o.value().data_build.boot[0].sectors, 8);
    EXPECT_TRUE(o.value().data_build.boot[0].info_table);
    EXPECT_EQ(o.value().data_build.boot[1].platform, fs::BootPlatform::efi);
    EXPECT_FALSE(parse_options({"build", "x", "--boot-segment", "G0"}).ok());
    EXPECT_FALSE(parse_options({"build", "x", "--boot-emulation", "zip"}).ok());

    o = parse_options({"build", "x", "--boot-efi", "efi.img", "--hybrid", "--hybrid-code", "isohdpfx.bin"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().data_build.hybrid);
    EXPECT_EQ(o.value().data_build.hybrid_code, std::filesystem::path("isohdpfx.bin"));
    EXPECT_FALSE(parse_options({"build", "x", "--hybrid-code"}).ok());

    o = parse_options({"build", "x", "--fs", "iso+joliet", "--append", "--drive", "/dev/sr1", "--keep-open",
                       "--write-speed", "8", "--verify", "--write-mode", "tao"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().data_append);
    EXPECT_TRUE(o.value().keep_open);
    EXPECT_TRUE(o.value().burn.verify);
    EXPECT_EQ(o.value().burn.write_kbps, 8 * 176);
    EXPECT_EQ(o.value().data_mode, cd::DataWriteMode::track_at_once);
    EXPECT_EQ(o.value().drive, "/dev/sr1");
    EXPECT_FALSE(parse_options({"build", "x", "--keep-open"}).ok());

    o = parse_options(
        {"build", "x", "--publisher", "DeckCast", "--copyright-file", "COPYING.TXT", "--expires", "2040-01-02 03:04"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().data_build.header.publisher, "DeckCast");
    EXPECT_EQ(o.value().data_build.header.copyright_file, "COPYING.TXT");
    EXPECT_EQ(o.value().data_build.header.expires.minute, 4);
    EXPECT_FALSE(parse_options({"build", "x", "--created", "yesterday"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--publisher", "x"}).ok());
}

}  // namespace
/// Reads the options of a data burn: --keep-open, each --write-mode and --layer-break, and refuses bad values.
TEST(Options, DataBurn) {
    auto o = parse_options({"burn", "backup.iso", "--keep-open", "--write-mode", "incremental", "--copies", "2"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::burn);
    EXPECT_EQ(o.value().burn_cue, "backup.iso");
    EXPECT_TRUE(o.value().keep_open);
    EXPECT_EQ(o.value().data_mode, dc::cd::DataWriteMode::incremental);
    EXPECT_EQ(o.value().burn.copies, 2);
    EXPECT_EQ(parse_options({"burn", "a.iso", "--write-mode", "dao"}).value().data_mode,
              dc::cd::DataWriteMode::at_once);
    EXPECT_EQ(parse_options({"burn", "a.iso", "--write-mode", "tao"}).value().data_mode,
              dc::cd::DataWriteMode::track_at_once);
    EXPECT_FALSE(parse_options({"burn", "a.iso", "--write-mode", "sao"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--keep-open"}).ok());
    EXPECT_EQ(o.value().layer_break, 0);
    EXPECT_EQ(parse_options({"burn", "a.iso", "--layer-break", "2086912"}).value().layer_break, 2086912);
    EXPECT_EQ(parse_options({"burn", "a.iso", "--layer-break", "half"}).value().layer_break, kBalancedLayerBreak);
    EXPECT_FALSE(parse_options({"burn", "a.iso", "--layer-break", "1000"}).ok());
    EXPECT_FALSE(parse_options({"burn", "a.iso", "--layer-break", "0"}).ok());
    EXPECT_FALSE(parse_options({"build", "x", "--append", "--layer-break", "16"}).ok());
}

/// Reads the drive command: the default tool, a tool with a value, --yes, and refuses an unknown tool, a missing
/// value and a value out of range.
TEST(Options, Drive) {
    auto o = parse_options({"drive"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::drive);
    EXPECT_EQ(o.value().drive_tool.tool, DriveTool::info);
    o = parse_options({"drive", "set-region", "2", "--drive", "/dev/sr1"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().drive_tool.tool, DriveTool::set_region);
    EXPECT_EQ(o.value().drive_tool.value, 2);
    EXPECT_EQ(o.value().drive, "/dev/sr1");
    o = parse_options({"drive", "close-disc", "--yes"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().drive_tool.tool, DriveTool::close_disc);
    EXPECT_TRUE(o.value().yes);
    EXPECT_EQ(parse_options({"drive", "sector", "16"}).value().drive_tool.value, 16);
    EXPECT_FALSE(parse_options({"drive", "explode"}).ok());
    EXPECT_FALSE(parse_options({"drive", "sector"}).ok());
    EXPECT_FALSE(parse_options({"drive", "set-region", "9"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--yes"}).ok());
}

/// Reads the usb command: the list, an image with two drives and --no-verify, and refuses an image without
/// drives and drives without an image.
TEST(Options, Usb) {
    auto o = parse_options({"usb"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::usb);
    EXPECT_TRUE(o.value().usb_image.empty());
    o = parse_options({"usb", "rescue.img", "--to", "/dev/sdb", "--to", "/dev/sdc", "--no-verify", "--yes"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().usb_image, "rescue.img");
    EXPECT_EQ(o.value().usb_targets, (std::vector<std::string>{"/dev/sdb", "/dev/sdc"}));
    EXPECT_FALSE(o.value().usb_verify);
    EXPECT_TRUE(o.value().yes);
    EXPECT_FALSE(o.value().usb_mode.has_value());
    o = parse_options({"usb", "live.iso", "--to", "/dev/sdb", "--mode", "uefi"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().usb_mode, UsbWriteMode::uefi);
    EXPECT_FALSE(o.value().usb_ntfs);
    o = parse_options({"usb", "win.iso", "--to", "/dev/sdb", "--mode", "uefi", "--ntfs"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().usb_ntfs);
    EXPECT_FALSE(o.value().usb_split_wim);
    o = parse_options({"usb", "win.iso", "--to", "/dev/sdb", "--split-wim"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().usb_split_wim);
    EXPECT_FALSE(parse_options({"usb", "live.iso", "--to", "/dev/sdb", "--mode", "bios"}).ok());
    o = parse_options({"usb", "stick.vhdx", "--from", "/dev/sdc"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().usb_from, "/dev/sdc");
    EXPECT_FALSE(o.value().usb_format.has_value());
    o = parse_options({"usb", "stick.img", "--from", "/dev/sdc", "--format", "qcow2", "--no-verify"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().usb_format, DriveImageFormat::qcow2);
    EXPECT_FALSE(o.value().usb_verify);
    EXPECT_FALSE(parse_options({"usb", "--from", "/dev/sdc"}).ok());
    EXPECT_FALSE(parse_options({"usb", "a.img", "--from", "/dev/sdc", "--to", "/dev/sdb"}).ok());
    EXPECT_FALSE(parse_options({"usb", "a.img", "--to", "/dev/sdb", "--format", "vhd"}).ok());
    EXPECT_FALSE(parse_options({"usb", "a.img", "--from", "/dev/sdc", "--format", "iso"}).ok());
    EXPECT_FALSE(parse_options({"usb", "rescue.img"}).ok());
    EXPECT_FALSE(parse_options({"usb", "--to", "/dev/sdb"}).ok());
    EXPECT_FALSE(parse_options({"burn", "a.iso", "--to", "/dev/sdb"}).ok());
}

/// Reads the scan command and its folder.
TEST(Options, Scan) {
    auto o = parse_options({"scan", "My Movie"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::scan);
    EXPECT_EQ(o.value().scan_folder, "My Movie");
    EXPECT_FALSE(parse_options({"scan"}).ok());
    EXPECT_FALSE(parse_options({"scan", "--quiet"}).ok());
}

/// Reads the convert command: the input, the output, the format from the extension or --format, and the checksums.
TEST(Options, Convert) {
    auto o = parse_options({"convert", "game.cue", "game.nrg", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::convert);
    EXPECT_EQ(o.value().convert.input, "game.cue");
    EXPECT_EQ(o.value().convert.output, "game.nrg");
    EXPECT_EQ(o.value().convert.format, ImageOutput::nero);
    EXPECT_TRUE(o.value().convert.overwrite);
    EXPECT_FALSE(o.value().convert.checksums.any());
    o = parse_options({"convert", "a.iso", "b.cue", "--checksum", "crc32,blake3", "--md5"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().convert.checksums.has(ChecksumKind::crc32));
    EXPECT_TRUE(o.value().convert.checksums.has(ChecksumKind::blake3));
    EXPECT_TRUE(o.value().convert.checksums.has(ChecksumKind::md5));
    EXPECT_FALSE(o.value().convert.checksums.has(ChecksumKind::sha1));
    EXPECT_FALSE(parse_options({"convert", "a.iso", "b.cue", "--checksum", "crc8"}).ok());
    o = parse_options({"convert", "game.mds", "out.img", "--format", "ccd", "--sha1", "--md5"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().convert.format, ImageOutput::clonecd);
    EXPECT_TRUE(o.value().convert.checksums.has(ChecksumKind::md5));
    EXPECT_TRUE(o.value().convert.checksums.has(ChecksumKind::sha1));
    EXPECT_FALSE(o.value().convert.checksums.has(ChecksumKind::sha256));
    o = parse_options({"convert", "a.dmg", "b.dmg", "--password", "old", "--new-password", "new", "--aes", "128"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().convert.password, "old");
    EXPECT_EQ(o.value().convert.output_password, "new");
    EXPECT_EQ(o.value().convert.output_key_bits, 128U);
    EXPECT_FALSE(parse_options({"convert", "a.iso", "b.dmg", "--aes", "192"}).ok());
    EXPECT_FALSE(parse_options({"convert", "a.iso", "b.dmg", "--new-password", ""}).ok());
    o = parse_options({"files", "a.dmg", "--password", "pw"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().browse.password, "pw");
    o = parse_options({"convert", "a.iso", "b.DMG", "--checksums"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().convert.format, ImageOutput::dmg);
    EXPECT_EQ(o.value().convert.checksums.mask, ChecksumKinds::all().mask);
    EXPECT_FALSE(parse_options({"convert", "a.iso"}).ok());
    EXPECT_FALSE(parse_options({"convert", "a.iso", "b.txt"}).ok());
    EXPECT_FALSE(parse_options({"convert", "a.iso", "b.img", "--format", "vcd"}).ok());
}

/// Checks the files and extract commands: the image, the paths, --session, --iso, --partition, --recursive and the
/// refusals.
TEST(Options, FilesAndExtract) {
    auto o = parse_options({"files", "disc.cue"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::files);
    EXPECT_EQ(o.value().browse_image, "disc.cue");
    EXPECT_TRUE(o.value().browse_paths.empty());
    EXPECT_FALSE(o.value().browse.session.has_value());
    o = parse_options({"files", "disc.iso", "/PHOTOS", "-r", "--session", "2", "--iso"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    ASSERT_EQ(o.value().browse_paths.size(), 1U);
    EXPECT_EQ(o.value().browse_paths[0], "/PHOTOS");
    EXPECT_TRUE(o.value().browse_recursive);
    EXPECT_EQ(o.value().browse.session, 2);
    EXPECT_TRUE(o.value().browse.prefer_iso);
    EXPECT_FALSE(o.value().browse.prefer_hfs);
    o = parse_options({"files", "mac.iso", "--hfs"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().browse.prefer_hfs);
    EXPECT_FALSE(o.value().browse.partition.has_value());
    EXPECT_FALSE(o.value().browse.volume.has_value());
    o = parse_options({"files", "disc.cue", "--file-system", "2"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().browse.volume, 2);
    EXPECT_FALSE(parse_options({"files", "disc.cue", "--file-system", "0"}).ok());
    EXPECT_FALSE(parse_options({"convert", "disc.cue", "out.iso", "--file-system", "1"}).ok());
    o = parse_options({"extract", "disk.E01", "--partition", "3"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().browse.partition, 3);
    EXPECT_FALSE(parse_options({"files", "disk.vhd", "--partition", "0"}).ok());
    EXPECT_FALSE(parse_options({"convert", "disk.vhd", "out.iso", "--partition", "1"}).ok());
    o = parse_options({"extract", "disc.nrg", "/a.txt", "/Docs", "--out", "here"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::extract);
    EXPECT_EQ(o.value().browse_paths.size(), 2U);
    EXPECT_TRUE(o.value().out_given);
    EXPECT_FALSE(parse_options({"files"}).ok());
    EXPECT_FALSE(parse_options({"extract", "--out", "x"}).ok());
    EXPECT_FALSE(parse_options({"files", "a.iso", "/x", "/y"}).ok());
    EXPECT_FALSE(parse_options({"files", "a.iso", "--session", "0"}).ok());
    EXPECT_FALSE(parse_options({"extract", "a.iso", "-r"}).ok());
    o = parse_options({"extract", "--disc", "/DOCS", "--drive", "/dev/sr1", "--session", "1"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().browse_disc);
    EXPECT_TRUE(o.value().browse_image.empty());
    ASSERT_EQ(o.value().browse_paths.size(), 1U);
    EXPECT_EQ(o.value().browse_paths[0], "/DOCS");
    EXPECT_EQ(o.value().drive, "/dev/sr1");
    EXPECT_EQ(o.value().browse.session, 1);
    EXPECT_FALSE(parse_options({"files", "a.iso"}).value().browse_disc);
}

/// Checks the read command: the output, the format from the extension, the retries and the refusals.
TEST(Options, Read) {
    auto o = parse_options(
        {"read", "disc.ccd", "--drive", "/dev/sr1", "--retries", "5", "--hw-retries", "20", "--sha256", "--no-sub"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::read);
    EXPECT_EQ(o.value().convert.output, "disc.ccd");
    EXPECT_EQ(o.value().convert.format, ImageOutput::clonecd);
    EXPECT_EQ(o.value().drive, "/dev/sr1");
    EXPECT_EQ(o.value().read_retries, 5);
    ASSERT_TRUE(o.value().hardware_retries.has_value());
    EXPECT_EQ(*o.value().hardware_retries, 20);
    EXPECT_TRUE(o.value().convert.checksums.has(ChecksumKind::sha256));
    EXPECT_FALSE(o.value().image_sub);
    o = parse_options({"read", "movie.img", "--format", "iso"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().convert.format, ImageOutput::iso);
    EXPECT_EQ(o.value().read_retries, 3);
    EXPECT_FALSE(o.value().hardware_retries.has_value());
    EXPECT_FALSE(parse_options({"read"}).ok());
    EXPECT_FALSE(parse_options({"read", "a.txt"}).ok());
    EXPECT_FALSE(parse_options({"read", "a.iso", "--hw-retries", "300"}).ok());
    EXPECT_FALSE(parse_options({"convert", "a.iso", "b.cue", "--retries", "2"}).ok());
}

/// Checks the convert-audio command: the input files, the format, the rate, the bits, the dither, the DSD rate, the
/// folder and the refusals.
TEST(Options, ConvertAudio) {
    auto o = parse_options({"convert-audio", "a.flac", "b.dsf", "--format", "aiff", "--rate", "48000", "--bits", "16",
                            "--dither", "shaped", "--out", "done", "--overwrite", "--no-tags"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    const auto& s = o.value().audio_convert;
    EXPECT_EQ(o.value().command, Command::convert_audio);
    ASSERT_EQ(s.inputs.size(), 2U);
    EXPECT_EQ(s.inputs[1], "b.dsf");
    EXPECT_EQ(s.format, AudioOutput::aiff);
    EXPECT_EQ(s.sample_rate, 48000U);
    EXPECT_EQ(s.bits, 16);
    EXPECT_EQ(s.dither, AudioDither::shaped);
    EXPECT_EQ(s.output_dir, "done");
    EXPECT_TRUE(s.overwrite);
    EXPECT_FALSE(s.keep_tags);
    o = parse_options({"convert-audio", "a.wav", "--format", "dsdiff", "--dsd-rate", "128"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().audio_convert.format, AudioOutput::dsdiff);
    EXPECT_EQ(o.value().audio_convert.dsd_rate, 5'644'800U);
    EXPECT_TRUE(o.value().audio_convert.output_dir.empty());
    EXPECT_FALSE(parse_options({"convert-audio"}).ok());
    EXPECT_FALSE(parse_options({"convert-audio", "a.wav", "--bits", "20"}).ok());
    EXPECT_FALSE(parse_options({"convert-audio", "a.wav", "--dsd-rate", "100"}).ok());
    EXPECT_FALSE(parse_options({"convert-audio", "a.wav", "--format", "wma"}).ok());
}

/// Checks the checksum command: the items, the kinds, the default kind, --output, --check and the refusals.
TEST(Options, Checksum) {
    auto o = parse_options({"checksum", "a.iso", "folder", "--checksum", "md5,blake3", "--output", "list", "b.bin"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::checksum);
    ASSERT_EQ(o.value().checksum_items.size(), 3U);
    EXPECT_EQ(o.value().checksum_items[2], "b.bin");
    EXPECT_TRUE(o.value().checksum_kinds.has(ChecksumKind::md5));
    EXPECT_TRUE(o.value().checksum_kinds.has(ChecksumKind::blake3));
    EXPECT_FALSE(o.value().checksum_kinds.has(ChecksumKind::sha256));
    EXPECT_EQ(o.value().checksum_output, "list");
    EXPECT_FALSE(o.value().checksum_check);
    o = parse_options({"checksum", "--check", "a.sha256", "b.sfv"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_TRUE(o.value().checksum_check);
    EXPECT_EQ(o.value().checksum_items.size(), 2U);
    o = parse_options({"checksum", "a.iso"});
    ASSERT_TRUE(o.ok());
    EXPECT_TRUE(o.value().checksum_kinds.has(ChecksumKind::sha256));
    EXPECT_FALSE(parse_options({"checksum"}).ok());
    EXPECT_FALSE(parse_options({"checksum", "--check"}).ok());
    EXPECT_FALSE(parse_options({"checksum", "--check", "a.md5", "--checksum", "md5"}).ok());
    EXPECT_FALSE(parse_options({"checksum", "a", "--checksum", "crc8"}).ok());
}

/// Checks the menus command: the action, the default action, --program and a bad action.
TEST(Options, Menus) {
    auto o = parse_options({"menus"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::menus);
    EXPECT_EQ(o.value().system_action, "status");
    o = parse_options({"menus", "install", "--program", "/opt/dub/deckcast-dub"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().system_action, "install");
    EXPECT_EQ(o.value().window_program, "/opt/dub/deckcast-dub");
    EXPECT_FALSE(parse_options({"menus", "add"}).ok());
}

/// Checks the file-types command, which has the same actions and option as menus.
TEST(Options, FileTypes) {
    auto o = parse_options({"file-types"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::file_types);
    EXPECT_EQ(o.value().system_action, "status");
    o = parse_options({"file-types", "install", "--program", "/opt/dub/deckcast-dub"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().system_action, "install");
    EXPECT_EQ(o.value().window_program, "/opt/dub/deckcast-dub");
    EXPECT_FALSE(parse_options({"file-types", "add"}).ok());
}

/// Checks the forensic-mode command: the default action, on, off and a bad action.
TEST(Options, ForensicMode) {
    auto o = parse_options({"forensic-mode"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::forensic_mode);
    EXPECT_EQ(o.value().forensic_action, "status");
    o = parse_options({"forensic-mode", "on"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().forensic_action, "on");
    o = parse_options({"forensic-mode", "off"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().forensic_action, "off");
    EXPECT_FALSE(parse_options({"forensic-mode", "hold"}).ok());
}

/// Reads the forensic and forensic-verify commands and their options, and refuses bad values.
TEST(Options, ForensicImages) {
    auto o = parse_options({"forensic", "disc.cue", "case/disc.Ex01", "--compression", "best", "--segment", "650",
                            "--case", "2026-77", "--evidence", "1", "--examiner", "Sam", "--description", "CD",
                            "--notes", "Seized", "--quiet"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::forensic);
    EXPECT_EQ(o.value().forensic_source, "disc.cue");
    EXPECT_EQ(o.value().forensic_output, "case/disc.Ex01");
    EXPECT_FALSE(o.value().forensic_format_given);
    EXPECT_EQ(o.value().forensic.compression, fs::EwfCompression::best);
    EXPECT_EQ(o.value().forensic.segment_bytes, 650ULL << 20U);
    EXPECT_EQ(o.value().forensic.info.case_number, "2026-77");
    EXPECT_EQ(o.value().forensic.info.evidence_number, "1");
    EXPECT_EQ(o.value().forensic.info.examiner, "Sam");
    EXPECT_EQ(o.value().forensic.info.description, "CD");
    EXPECT_EQ(o.value().forensic.info.notes, "Seized");
    EXPECT_TRUE(o.value().quiet);

    auto l = parse_options({"forensic", "folder", "out", "--format", "L01"});
    ASSERT_TRUE(l.ok()) << l.error().message;
    EXPECT_TRUE(l.value().forensic_format_given);
    EXPECT_EQ(l.value().forensic.format, ForensicFormat::l01);

    auto v = parse_options({"forensic-verify", "case/disc.E01"});
    ASSERT_TRUE(v.ok()) << v.error().message;
    EXPECT_EQ(v.value().command, Command::forensic_verify);
    EXPECT_EQ(v.value().forensic_output, "case/disc.E01");

    EXPECT_FALSE(parse_options({"forensic", "only-one"}).ok());
    EXPECT_FALSE(parse_options({"forensic-verify"}).ok());
    EXPECT_FALSE(parse_options({"forensic", "a", "b", "--format", "vmdk"}).ok());
    EXPECT_FALSE(parse_options({"forensic", "a", "b", "--compression", "max"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--examiner", "Sam"}).ok());
}

/// Reads the samples command with its files, and refuses it without a file.
TEST(Options, ParsesSamples) {
    auto o = parse_options({"samples", "Kit.exb", "one.ebl", "--out", "wav", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::samples);
    EXPECT_EQ(o.value().sample_files.size(), 2U);
    EXPECT_TRUE(o.value().out_given);
    EXPECT_TRUE(o.value().settings.overwrite);
    EXPECT_FALSE(parse_options({"samples"}).ok());
}

/// Reads files --list with its file, and refuses --list without a file.
TEST(Options, ParsesFilesList) {
    auto o = parse_options({"files", "disk.ima", "/DOCS", "--list", "list.html", "--overwrite"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::files);
    EXPECT_EQ(o.value().browse_list, std::filesystem::path("list.html"));
    EXPECT_EQ(o.value().browse_paths.front(), "/DOCS");
    EXPECT_TRUE(o.value().settings.overwrite);
    EXPECT_FALSE(parse_options({"files", "disk.ima", "--list"}).ok());
}

/// Reads the floppy command, its actions, their arguments and options, and refuses bad counts.
TEST(Options, ParsesFloppy) {
    auto n = parse_options({"floppy", "new", "disk.imz", "--format", "720 KB", "--label", "SOUNDS"});
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value().command, Command::floppy);
    EXPECT_EQ(n.value().floppy_action, "new");
    EXPECT_EQ(n.value().floppy_image, "disk.imz");
    EXPECT_EQ(n.value().floppy_format, "720 KB");
    EXPECT_EQ(n.value().floppy_label, "SOUNDS");

    auto a = parse_options({"floppy", "add", "disk.ima", "kit", "readme.txt", "--to", "/Samples", "--replace"});
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_EQ(a.value().floppy_args, (std::vector<std::string>{"kit", "readme.txt"}));
    EXPECT_EQ(a.value().floppy_to, "/Samples");
    EXPECT_TRUE(a.value().floppy_replace);

    auto r = parse_options({"floppy", "rename", "disk.ima", "/a.txt", "b.txt"});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().floppy_args.size(), 2U);
    auto x = parse_options({"floppy", "extract", "disk.ima", "--out", "out"});
    ASSERT_TRUE(x.ok()) << x.error().message;
    EXPECT_TRUE(x.value().floppy_args.empty());
    EXPECT_TRUE(parse_options({"floppy", "formats"}).ok());
    auto m =
        parse_options({"floppy", "make", "disk.adf", "src", "README", "--system", "amiga", "--format", "880k-ofs"});
    ASSERT_TRUE(m.ok()) << m.error().message;
    EXPECT_EQ(m.value().floppy_action, "make");
    EXPECT_EQ(m.value().floppy_system, "amiga");
    EXPECT_EQ(m.value().floppy_args, (std::vector<std::string>{"src", "README"}));
    EXPECT_TRUE(m.value().floppy_format_given);
    EXPECT_TRUE(parse_options({"floppy", "make", "empty.d64", "--system", "c64"}).ok());
    EXPECT_TRUE(parse_options({"floppy", "systems"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "make"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "make", "disk.adf", "--system"}).ok());

    EXPECT_FALSE(parse_options({"floppy"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "format", "disk.ima"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "add", "disk.ima"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "rename", "disk.ima", "a"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "list"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "new", "disk.ima", "extra"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--replace"}).ok());
}

/// Reads the actions of the dvd command, their arguments and the options of a new project.
TEST(Options, ParsesTheDvdCommand) {
    auto o = parse_options(
        {"dvd", "new", "trip.dubdvd", "--standard", "pal", "--aspect", "16:9", "--disc", "dvd9", "--name", "Trip"});
    ASSERT_TRUE(o.ok());
    EXPECT_EQ(o.value().command, Command::dvd);
    EXPECT_EQ(o.value().dvd_action, "new");
    EXPECT_EQ(o.value().dvd_project, std::filesystem::path("trip.dubdvd"));
    EXPECT_EQ(o.value().dvd_standard, "pal");
    EXPECT_EQ(o.value().dvd_aspect, "16:9");
    EXPECT_EQ(o.value().dvd_disc, "dvd9");
    EXPECT_EQ(o.value().dvd_name, "Trip");

    auto chapter = parse_options({"dvd", "add-chapter", "trip.dubdvd", "Beach", "1:30"});
    ASSERT_TRUE(chapter.ok());
    EXPECT_EQ(chapter.value().dvd_args, (std::vector<std::string>{"Beach", "1:30"}));
    auto slides = parse_options({"dvd", "add-slideshow", "trip.dubdvd", "a.jpg", "b.jpg"});
    ASSERT_TRUE(slides.ok());
    EXPECT_EQ(slides.value().dvd_args.size(), 2U);
    EXPECT_TRUE(parse_options({"dvd", "check", "trip.dubdvd"}).ok());
    EXPECT_TRUE(parse_options({"dvd", "scenes", "trip.dubdvd", "3"}).ok());
    auto encode = parse_options({"dvd", "encode", "trip.dubdvd", "out", "--video-kbps", "5000", "--audio-kbps", "224"});
    ASSERT_TRUE(encode.ok());
    EXPECT_EQ(encode.value().dvd_args, (std::vector<std::string>{"out"}));
    EXPECT_EQ(encode.value().dvd_video_kbps, 5000U);
    EXPECT_EQ(encode.value().dvd_audio_kbps, 224U);
    EXPECT_EQ(parse_options({"dvd", "encode", "trip.dubdvd", "out"}).value().dvd_video_kbps, 0U);
    EXPECT_FALSE(parse_options({"dvd", "encode", "trip.dubdvd"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "encode", "trip.dubdvd", "out", "--video-kbps", "12000"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "encode", "trip.dubdvd", "out", "--audio-kbps", "fast"}).ok());
    auto author = parse_options({"dvd", "author", "trip.dubdvd", "disc", "--keep-streams", "--video-kbps", "4000"});
    ASSERT_TRUE(author.ok());
    EXPECT_EQ(author.value().dvd_action, "author");
    EXPECT_EQ(author.value().dvd_args, (std::vector<std::string>{"disc"}));
    EXPECT_TRUE(author.value().dvd_keep_streams);
    EXPECT_EQ(author.value().dvd_video_kbps, 4000U);
    EXPECT_FALSE(parse_options({"dvd", "author", "trip.dubdvd", "disc"}).value().dvd_keep_streams);
    EXPECT_FALSE(parse_options({"dvd", "author", "trip.dubdvd"}).ok());
    auto image = parse_options({"dvd", "image", "trip.dubdvd", "disc", "trip.iso"});
    ASSERT_TRUE(image.ok());
    EXPECT_EQ(image.value().dvd_args, (std::vector<std::string>{"disc", "trip.iso"}));
    EXPECT_FALSE(parse_options({"dvd", "image", "trip.dubdvd", "disc"}).ok());
    auto script = parse_options({"dvd", "script", "trip.dubdvd", "Pick", "pick.txt"});
    ASSERT_TRUE(script.ok());
    EXPECT_EQ(script.value().dvd_args, (std::vector<std::string>{"Pick", "pick.txt"}));
    EXPECT_TRUE(parse_options({"dvd", "script", "trip.dubdvd", "Pick"}).ok());
    EXPECT_EQ(parse_options({"dvd", "script", "trip.dubdvd", "Pick", "-"}).value().dvd_args.size(), 2U);
    EXPECT_FALSE(parse_options({"dvd", "script", "trip.dubdvd"}).ok());
    EXPECT_TRUE(parse_options({"dvd", "start-script", "trip.dubdvd", "1", "none"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "start-script", "trip.dubdvd", "1"}).ok());
    auto button = parse_options({"dvd", "add-button", "trip.dubdvd", "1", "script", "9", "--name", "Random"});
    ASSERT_TRUE(button.ok());
    EXPECT_EQ(button.value().dvd_args, (std::vector<std::string>{"1", "script", "9"}));
    EXPECT_EQ(button.value().dvd_name, "Random");
    EXPECT_FALSE(parse_options({"dvd", "add-button", "trip.dubdvd", "1"}).ok());
    auto menu = parse_options(
        {"dvd", "menu", "trip.dubdvd", "1", "--background", "sea.mp4", "--music", "none", "--length", "auto"});
    ASSERT_TRUE(menu.ok());
    EXPECT_EQ(menu.value().dvd_background, "sea.mp4");
    EXPECT_EQ(menu.value().dvd_music, "none");
    EXPECT_EQ(menu.value().dvd_length, "auto");
    EXPECT_FALSE(parse_options({"dvd", "menu", "trip.dubdvd"}).ok());
    auto import = parse_options({"dvd", "import", "copy.dubdvd", "/media/DVD/VIDEO_TS"});
    ASSERT_TRUE(import.ok());
    EXPECT_EQ(import.value().dvd_action, "import");
    EXPECT_EQ(import.value().dvd_args, (std::vector<std::string>{"/media/DVD/VIDEO_TS"}));
    EXPECT_FALSE(parse_options({"dvd", "import", "copy.dubdvd"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "info", "trip.dubdvd", "--music", "a.mp3"}).ok());

    EXPECT_FALSE(parse_options({"dvd"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "burn", "trip.dubdvd"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "info"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "info", "trip.dubdvd", "extra"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "add-title", "trip.dubdvd"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "add-chapter", "trip.dubdvd", "1"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "add-slideshow", "trip.dubdvd"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "new", "trip.dubdvd", "--standard", "secam"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "new", "trip.dubdvd", "--aspect", "21:9"}).ok());
    EXPECT_FALSE(parse_options({"dvd", "new", "trip.dubdvd", "--disc", "bd25"}).ok());
}

/// Reads the drive actions of the floppy command and their options.
TEST(Options, ParsesFloppyDrive) {
    auto r = parse_options({"floppy", "read", "disk.msa", "--port", "COM5", "--unit", "1", "--bus", "shugart",
                            "--double-step", "--retries", "5", "--revs", "3"});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().floppy_action, "read");
    EXPECT_EQ(r.value().floppy_image, "disk.msa");
    EXPECT_EQ(r.value().floppy_port, "COM5");
    EXPECT_EQ(r.value().floppy_unit, 1U);
    EXPECT_TRUE(r.value().floppy_shugart);
    EXPECT_TRUE(r.value().floppy_double_step);
    EXPECT_EQ(r.value().floppy_retries, 5);
    EXPECT_EQ(r.value().floppy_revs, 3U);
    EXPECT_FALSE(r.value().floppy_format_given);

    auto w = parse_options({"floppy", "write", "track00.0.raw", "--no-verify", "--format", "720 KB"});
    ASSERT_TRUE(w.ok()) << w.error().message;
    EXPECT_FALSE(w.value().floppy_verify);
    EXPECT_TRUE(w.value().floppy_format_given);
    EXPECT_EQ(w.value().floppy_retries, -1);
    EXPECT_TRUE(parse_options({"floppy", "adapters"}).ok());
    auto d = parse_options({"floppy", "read", "disk.img", "--device", "/dev/sdc", "--stop-on-error"});
    ASSERT_TRUE(d.ok()) << d.error().message;
    EXPECT_EQ(d.value().floppy_device, "/dev/sdc");
    EXPECT_TRUE(d.value().floppy_stop_on_error);

    EXPECT_FALSE(parse_options({"floppy", "read"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "read", "a.ima", "b.ima"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "read", "a.ima", "--bus", "apple"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "read", "a.ima", "--unit", "4"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "read", "a.ima", "--retries", "x"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "adapters", "extra"}).ok());
}

/// Reads the batch action of the floppy command and its options.
TEST(Options, ParsesFloppyBatch) {
    auto r = parse_options({"floppy", "batch", "disks/disk###.img", "--device", "/dev/fd0", "--first", "7", "--count",
                            "20", "--overwrite"});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().floppy_action, "batch");
    EXPECT_EQ(r.value().floppy_image, "disks/disk###.img");
    EXPECT_EQ(r.value().floppy_first, 7U);
    EXPECT_EQ(r.value().floppy_count, 20U);
    EXPECT_TRUE(r.value().settings.overwrite);
    auto d = parse_options({"floppy", "batch", "{label}.img"});
    ASSERT_TRUE(d.ok()) << d.error().message;
    EXPECT_EQ(d.value().floppy_first, 1U);
    EXPECT_EQ(d.value().floppy_count, 0U);

    EXPECT_FALSE(parse_options({"floppy", "batch"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "batch", "a.img", "b.img"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "batch", "a.img", "--first", "x"}).ok());
    EXPECT_FALSE(parse_options({"floppy", "batch", "a.img", "--count", "123456"}).ok());
}

/// Reads the volume command: the action, the target, the arguments, --to, --replace, --partition and --yes.
TEST(Options, ParsesVolume) {
    auto r = parse_options(
        {"volume", "add", "/dev/sdb", "song.flac", "Album", "--to", "/Music", "--replace", "--partition", "2"});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().command, Command::volume);
    EXPECT_EQ(r.value().volume_action, "add");
    EXPECT_EQ(r.value().volume_target, "/dev/sdb");
    EXPECT_EQ(r.value().volume_args, (std::vector<std::string>{"song.flac", "Album"}));
    EXPECT_EQ(r.value().volume_to, "/Music");
    EXPECT_TRUE(r.value().volume_replace);
    EXPECT_EQ(r.value().browse.partition, 2);
    auto d = parse_options({"volume", "delete", "disk.img", "/a.txt", "--yes", "--chkdsk"});
    ASSERT_TRUE(d.ok());
    EXPECT_TRUE(d.value().yes);
    EXPECT_TRUE(d.value().volume_chkdsk);
    EXPECT_FALSE(r.value().volume_chkdsk);
    EXPECT_EQ(d.value().volume_to, "/");
    EXPECT_TRUE(parse_options({"volume", "rename", "disk.img", "/a.txt", "b.txt"}).ok());
    EXPECT_FALSE(parse_options({"volume", "rename", "disk.img", "/a.txt"}).ok());
    EXPECT_FALSE(parse_options({"volume", "mkdir", "disk.img"}).ok());
    EXPECT_FALSE(parse_options({"volume", "copy", "disk.img", "x"}).ok());
    EXPECT_FALSE(parse_options({"volume", "add"}).ok());
}

/// Reads the wipe command: paths, --deleted or --free-space (one of them), the mode, the partition and --yes.
TEST(Options, ParsesWipe) {
    auto r =
        parse_options({"wipe", "/dev/sdb", "/secret.txt", "/Private", "--mode", "3pass", "--partition", "2", "--yes"});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().command, Command::wipe);
    EXPECT_EQ(r.value().wipe_target, "/dev/sdb");
    EXPECT_EQ(r.value().wipe_paths, (std::vector<std::string>{"/secret.txt", "/Private"}));
    EXPECT_EQ(r.value().wipe_mode, "3pass");
    EXPECT_EQ(r.value().browse.partition, 2);
    EXPECT_TRUE(r.value().yes);

    auto d = parse_options({"wipe", "disk.img", "--deleted"});
    ASSERT_TRUE(d.ok()) << d.error().message;
    EXPECT_TRUE(d.value().wipe_deleted);
    EXPECT_EQ(d.value().wipe_mode, "zeros");
    EXPECT_TRUE(parse_options({"wipe", "disk.img", "--free-space", "--mode", "random"}).value().wipe_free_space);

    EXPECT_FALSE(parse_options({"wipe"}).ok());
    EXPECT_FALSE(parse_options({"wipe", "disk.img"}).ok());
    EXPECT_FALSE(parse_options({"wipe", "disk.img", "/a", "--deleted"}).ok());
    EXPECT_FALSE(parse_options({"wipe", "disk.img", "--deleted", "--free-space"}).ok());
    EXPECT_FALSE(parse_options({"wipe", "disk.img", "/a", "--mode", "quick"}).ok());
    EXPECT_FALSE(parse_options({"wipe", "disk.img", "/a", "--mode", "fast"}).ok());
}

/// Reads the actions of the partition command, their arguments and their options.
TEST(Options, ParsesPartition) {
    auto r = parse_options({"partition", "report", "/dev/sdb", "--deep", "--json"});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().command, Command::partition);
    EXPECT_EQ(r.value().partition_action, "report");
    EXPECT_EQ(r.value().partition_target, "/dev/sdb");
    EXPECT_TRUE(r.value().partition_deep);
    EXPECT_TRUE(r.value().partition_json);

    auto n = parse_options({"partition", "new", "disk.img", "gpt", "--create", "64M"});
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value().partition_args, (std::vector<std::string>{"gpt"}));
    EXPECT_EQ(n.value().partition_create, "64M");

    auto a = parse_options({"partition", "add", "disk.img", "fat32", "512M", "--logical", "--yes"});
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_EQ(a.value().partition_args, (std::vector<std::string>{"fat32", "512M"}));
    EXPECT_TRUE(a.value().partition_logical);
    EXPECT_TRUE(a.value().yes);

    auto f = parse_options({"partition", "format", "disk.img", "2", "exfat", "--label", "STICK"});
    ASSERT_TRUE(f.ok()) << f.error().message;
    EXPECT_EQ(f.value().partition_label, "STICK");
    EXPECT_TRUE(parse_options({"partition", "kinds"}).ok());
    EXPECT_TRUE(parse_options({"partition", "add", "disk.img", "efi"}).ok());
    EXPECT_TRUE(parse_options({"partition", "new", "disk.img", "amiga"}).ok());
    EXPECT_TRUE(parse_options({"partition", "move", "disk.img", "1", "4M"}).ok());
    EXPECT_TRUE(parse_options({"partition", "name", "disk.img", "1", "music"}).ok());
    EXPECT_TRUE(parse_options({"partition", "boot", "disk.img", "1", "on"}).ok());
    EXPECT_FALSE(parse_options({"partition", "move", "disk.img", "1"}).ok());
    EXPECT_TRUE(parse_options({"partition", "copy", "disk.img", "1"}).ok());
    EXPECT_TRUE(parse_options({"partition", "erase", "disk.img", "all", "3pass"}).ok());
    EXPECT_FALSE(parse_options({"partition", "erase", "disk.img"}).ok());

    EXPECT_FALSE(parse_options({"partition"}).ok());
    EXPECT_FALSE(parse_options({"partition", "wipe", "disk.img"}).ok());
    EXPECT_FALSE(parse_options({"partition", "show"}).ok());
    EXPECT_FALSE(parse_options({"partition", "show", "disk.img", "extra"}).ok());
    EXPECT_FALSE(parse_options({"partition", "add", "disk.img"}).ok());
    EXPECT_FALSE(parse_options({"partition", "resize", "disk.img", "1"}).ok());
    EXPECT_FALSE(parse_options({"partition", "format", "disk.img", "1"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--deep"}).ok());
    auto grow = parse_options({"partition", "grow", "/dev/sdb", "2"});
    ASSERT_TRUE(grow.ok()) << grow.error().message;
    EXPECT_EQ(grow.value().partition_action, "grow");
    EXPECT_EQ(grow.value().partition_args.size(), 1U);
    auto shrink = parse_options({"partition", "shrink", "disk.img", "1", "8G", "--yes"});
    ASSERT_TRUE(shrink.ok()) << shrink.error().message;
    EXPECT_EQ(shrink.value().partition_args.size(), 2U);
    EXPECT_FALSE(parse_options({"partition", "shrink", "disk.img"}).ok());
    EXPECT_FALSE(parse_options({"partition", "grow", "disk.img", "1", "2G", "3"}).ok());
    auto mbr = parse_options({"partition", "mbr", "disk.img", "--json"});
    ASSERT_TRUE(mbr.ok()) << mbr.error().message;
    EXPECT_EQ(mbr.value().partition_action, "mbr");
    EXPECT_TRUE(mbr.value().partition_json);
    EXPECT_FALSE(parse_options({"partition", "mbr", "disk.img", "1"}).ok());
    auto check = parse_options({"partition", "check", "disk.img", "2", "--json"});
    ASSERT_TRUE(check.ok()) << check.error().message;
    EXPECT_EQ(check.value().partition_args, (std::vector<std::string>{"2"}));
    EXPECT_TRUE(check.value().partition_json);
    EXPECT_TRUE(parse_options({"partition", "repair", "disk.img", "1", "--yes"}).ok());
    EXPECT_FALSE(parse_options({"partition", "repair", "disk.img"}).ok());
}

/// Reads the keys of --keys, adds the keys of a second file, and refuses a file without a key and other commands.
TEST(Options, KeyFiles) {
    const auto folder = std::filesystem::path(testing::TempDir());
    const auto file = folder / "dub_options_keys.txt";
    const auto empty = folder / "dub_options_no_keys.txt";
    std::ofstream(file) << "# test\nname = 000102030405060708090a0b0c0d0e0f\n";
    std::ofstream(empty) << "no key\n";
    auto o = parse_options({"files", "a.iso", "--keys", dc::path_to_utf8(file), "--keys", dc::path_to_utf8(file)});
    ASSERT_TRUE(o.ok()) << o.error().message;
    ASSERT_EQ(o.value().browse.keys.size(), 2U);
    EXPECT_EQ(o.value().browse.keys[0][15], 0x0F);
    EXPECT_TRUE(parse_options({"extract", "a.iso", "--keys", dc::path_to_utf8(file)}).ok());
    EXPECT_FALSE(parse_options({"files", "a.iso", "--keys", dc::path_to_utf8(empty)}).ok());
    EXPECT_FALSE(parse_options({"files", "a.iso", "--keys"}).ok());
    EXPECT_FALSE(parse_options({"rip", "--keys", dc::path_to_utf8(file)}).ok());
    std::filesystem::remove(file);
    std::filesystem::remove(empty);
}

}  // namespace dc::dub::cli
