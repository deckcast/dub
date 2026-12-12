// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dub/cdi_project.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <fstream>
#include <set>
#include <sstream>

namespace dc::dub {
namespace {

using nlohmann::json;

/// The JSON format version that this code writes.
constexpr int kFormatVersion = 1;

/// The JSON names of the picture codings.
constexpr std::array<const char*, 3> kCodings{"dyuv", "clut7", "rl7"};
/// The JSON names of the transitions.
constexpr std::array<const char*, 7> kTransitions{"cut",     "dissolve",  "wipe_left", "wipe_right",
                                                  "wipe_up", "wipe_down", "mosaic"};
/// The JSON names of the actions.
constexpr std::array<const char*, 5> kActions{"none", "go_to", "next", "previous", "quit"};
/// The JSON names of the audio levels.
constexpr std::array<const char*, 3> kLevels{"a", "b", "c"};

/// Gives the JSON name of an enum value.
template <class E, usize N>
const char* name_of(E value, const std::array<const char*, N>& names) {
    const auto i = static_cast<usize>(value);
    return i < N ? names[i] : names[0];
}

/// Reads an enum value from its JSON name. An unknown name gives the first value.
template <class E, usize N>
E value_of(const json& j, const char* key, const std::array<const char*, N>& names, E fallback) {
    if (!j.contains(key) || !j[key].is_string()) {
        return fallback;
    }
    const auto text = j[key].get<std::string>();
    for (usize i = 0; i < N; ++i) {
        if (text == names[i]) {
            return static_cast<E>(i);
        }
    }
    return fallback;
}

/// Reads a value of a key, or keeps the fallback when the key is missing or has another type.
template <class T>
T get_or(const json& j, const char* key, T fallback) {
    if (!j.contains(key)) {
        return fallback;
    }
    try {
        return j[key].get<T>();
    } catch (const json::exception&) {
        return fallback;
    }
}

/// Writes an action.
json action_to_json(const CdiAction& a) {
    json j{{"kind", name_of(a.kind, kActions)}};
    if (!a.target.empty()) {
        j["target"] = a.target;
    }
    return j;
}

/// Reads an action.
CdiAction action_from_json(const json& j) {
    CdiAction a;
    if (!j.is_object()) {
        return a;
    }
    a.kind = value_of(j, "kind", kActions, CdiActionKind::none);
    a.target = get_or<std::string>(j, "target", "");
    return a;
}

/// Tells whether an action needs a target that exists.
bool bad_target(const CdiProject& p, const CdiAction& a) {
    return a.kind == CdiActionKind::go_to && find_cdi_scene(p, a.target) < 0;
}

}  // namespace

/// Checks the length and the characters of the id.
bool valid_cdi_scene_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 16) {
        return false;
    }
    for (const char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

/// Searches the scenes in list order.
s64 find_cdi_scene(const CdiProject& project, std::string_view id) noexcept {
    for (usize i = 0; i < project.scenes.size(); ++i) {
        if (project.scenes[i].id == id) {
            return static_cast<s64>(i);
        }
    }
    return -1;
}

/// Checks the project fields, then each scene and its hotspots.
std::vector<CdiProjectIssue> validate_cdi_project(const CdiProject& project) {
    std::vector<CdiProjectIssue> out;
    if (project.title.empty() || project.title.size() > 32) {
        out.push_back({"", "The title must have 1 to 32 characters."});
    }
    if (project.scenes.empty()) {
        out.push_back({"", "The project has no scenes."});
    } else if (find_cdi_scene(project, project.first_scene) < 0) {
        out.push_back({"", "The first scene does not exist."});
    }
    if (project.scenes.size() > 999) {
        out.push_back({"", "A project can have at most 999 scenes."});
    }
    const auto w = static_cast<s32>(cdi_screen_width(project.screen));
    const auto h = static_cast<s32>(cdi_screen_height(project.screen));
    std::set<std::string> ids;
    for (const auto& s : project.scenes) {
        if (!valid_cdi_scene_id(s.id)) {
            out.push_back({s.id, "The scene id must have 1 to 16 of a-z, 0-9 and _."});
        } else if (!ids.insert(s.id).second) {
            out.push_back({s.id, "Two scenes have this id."});
        }
        if (s.picture.empty()) {
            out.push_back({s.id, "The scene has no picture."});
        }
        if (!s.overlay.empty() && s.overlay_coding == CdiPictureCoding::dyuv) {
            out.push_back({s.id, "Plane B cannot show a DYUV overlay. Use CLUT7 or RL7."});
        }
        if (bad_target(project, s.on_end)) {
            out.push_back({s.id, "The end action goes to a scene that does not exist."});
        }
        if (s.hold_ms == 0 && s.audio.empty() && s.hotspots.empty() && s.on_end.kind != CdiActionKind::none) {
            out.push_back({s.id, "The scene has no time, no audio and no hotspots, so it ends at once."});
        }
        for (const auto& hs : s.hotspots) {
            const auto& r = hs.area;
            if (r.width <= 0 || r.height <= 0 || r.x < 0 || r.y < 0 || r.x + r.width > w || r.y + r.height > h) {
                out.push_back({s.id, "The hotspot \"" + hs.name + "\" is not inside the screen."});
            }
            if (bad_target(project, hs.action)) {
                out.push_back({s.id, "The hotspot \"" + hs.name + "\" goes to a scene that does not exist."});
            }
        }
    }
    return out;
}

/// Writes the format name and version, the project fields and the scenes.
std::string cdi_project_to_json(const CdiProject& project) {
    json scenes = json::array();
    for (const auto& s : project.scenes) {
        json hotspots = json::array();
        for (const auto& hs : s.hotspots) {
            hotspots.push_back({{"name", hs.name},
                                {"area", {hs.area.x, hs.area.y, hs.area.width, hs.area.height}},
                                {"action", action_to_json(hs.action)}});
        }
        json j{{"id", s.id},
               {"name", s.name},
               {"picture", s.picture},
               {"coding", name_of(s.coding, kCodings)},
               {"hold_ms", s.hold_ms},
               {"on_end", action_to_json(s.on_end)},
               {"transition", name_of(s.transition, kTransitions)},
               {"transition_ms", s.transition_ms},
               {"hotspots", hotspots}};
        if (!s.overlay.empty()) {
            j["overlay"] = s.overlay;
            j["overlay_coding"] = name_of(s.overlay_coding, kCodings);
        }
        if (!s.audio.empty()) {
            j["audio"] = s.audio;
            j["audio_level"] = name_of(s.audio_format.level, kLevels);
            j["audio_stereo"] = s.audio_format.stereo;
            j["audio_emphasis"] = s.audio_format.emphasis;
        }
        scenes.push_back(j);
    }
    const json root{{"format", "deckcast-dub-cdi"},
                    {"version", kFormatVersion},
                    {"title", project.title},
                    {"publisher", project.publisher},
                    {"preparer", project.preparer},
                    {"screen", project.screen == CdiScreen::pal ? "pal" : "ntsc"},
                    {"first_scene", project.first_scene},
                    {"scenes", scenes}};
    return root.dump(2) + "\n";
}

/// Parses the text, checks the format name and version, then reads the fields.
Result<CdiProject> cdi_project_from_json(std::string_view text) {
    json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return fail(ErrorCode::parse, "The CD-i project file is not valid JSON.");
    }
    if (get_or<std::string>(root, "format", "") != "deckcast-dub-cdi") {
        return fail(ErrorCode::parse, "The file is not a Dub CD-i project.");
    }
    if (get_or<int>(root, "version", 0) > kFormatVersion) {
        return fail(ErrorCode::unsupported, "The CD-i project was saved by a newer version of Dub.");
    }
    CdiProject p;
    p.title = get_or<std::string>(root, "title", "");
    p.publisher = get_or<std::string>(root, "publisher", "");
    p.preparer = get_or<std::string>(root, "preparer", "");
    p.screen = get_or<std::string>(root, "screen", "pal") == "ntsc" ? CdiScreen::ntsc : CdiScreen::pal;
    p.first_scene = get_or<std::string>(root, "first_scene", "");
    if (root.contains("scenes") && root["scenes"].is_array()) {
        for (const auto& j : root["scenes"]) {
            if (!j.is_object()) {
                continue;
            }
            CdiScene s;
            s.id = get_or<std::string>(j, "id", "");
            s.name = get_or<std::string>(j, "name", "");
            s.picture = get_or<std::string>(j, "picture", "");
            s.coding = value_of(j, "coding", kCodings, CdiPictureCoding::dyuv);
            s.overlay = get_or<std::string>(j, "overlay", "");
            s.overlay_coding = value_of(j, "overlay_coding", kCodings, CdiPictureCoding::rl7);
            s.audio = get_or<std::string>(j, "audio", "");
            s.audio_format.level = value_of(j, "audio_level", kLevels, formats::CdiAudioLevel::c);
            s.audio_format.stereo = get_or<bool>(j, "audio_stereo", false);
            s.audio_format.emphasis = get_or<bool>(j, "audio_emphasis", false);
            s.hold_ms = get_or<u32>(j, "hold_ms", 0);
            s.on_end = action_from_json(j.value("on_end", json::object()));
            s.transition = value_of(j, "transition", kTransitions, CdiTransition::cut);
            s.transition_ms = get_or<u32>(j, "transition_ms", 0);
            if (j.contains("hotspots") && j["hotspots"].is_array()) {
                for (const auto& h : j["hotspots"]) {
                    if (!h.is_object()) {
                        continue;
                    }
                    CdiHotspot hs;
                    hs.name = get_or<std::string>(h, "name", "");
                    const auto area = get_or<std::vector<s32>>(h, "area", {});
                    if (area.size() == 4) {
                        hs.area = {area[0], area[1], area[2], area[3]};
                    }
                    hs.action = action_from_json(h.value("action", json::object()));
                    s.hotspots.push_back(std::move(hs));
                }
            }
            p.scenes.push_back(std::move(s));
        }
    }
    return p;
}

/// Writes the JSON text to the file.
Result<void> save_cdi_project(const CdiProject& project, const std::filesystem::path& file) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write the CD-i project file.");
    }
    out << cdi_project_to_json(project);
    if (!out.flush()) {
        return fail(ErrorCode::io, "Cannot write the CD-i project file.");
    }
    return {};
}

/// Reads the file and parses its JSON text.
Result<CdiProject> load_cdi_project(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open the CD-i project file.");
    }
    std::ostringstream text;
    text << in.rdbuf();
    return cdi_project_from_json(text.str());
}

}  // namespace dc::dub
