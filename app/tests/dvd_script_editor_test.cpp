// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/dvd/script_text.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "dvd_script_editor.hpp"

namespace dc::dub::app {
namespace {

/// A project with one title and one empty script, and an editor that puts each change into the project.
struct EditorFixture {
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    dvd::Project project = dvd::new_project("Disc", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    u64 script{0};
    int changes{0};
    DvdScriptEditor* editor{nullptr};

    /// Adds the title and the script, and shows the script in a new editor.
    EditorFixture() {
        dvd::Title title;
        title.name = "Film";
        title.id = 50;
        project.titles.push_back(title);
        script = dvd::add_script(project, "Pick");
        editor = &root.set_content(std::make_unique<DvdScriptEditor>(root));
        /// Puts the commands into the project and shows them again, as the page does.
        editor->on_change([this](u64 id, const std::vector<dvd::ScriptCommand>& commands) {
            project.find_script(id)->commands = commands;
            ++changes;
            editor->show_script(project, id);
        });
        editor->show_script(project, script);
        root.layout({900, 700});
    }

    /// Gives the commands of the script in the project as text.
    std::string text() const { return dvd::script_to_text(*project.find_script(script)); }
};

/// Adds, changes, moves and deletes command blocks, and each change reaches the project.
TEST(DvdScriptEditor, EditsBlocks) {
    EditorFixture f;
    EXPECT_FALSE(f.editor->text_mode());
    EXPECT_TRUE(f.editor->block_rows().empty());

    f.editor->add_assign();
    ASSERT_EQ(f.project.find_script(f.script)->commands.size(), 1u);
    EXPECT_EQ(f.editor->selected(), 0u);
    f.editor->set_assign(2, dvd::AssignOp::random, "3");
    EXPECT_EQ(f.editor->block_rows().front(), "Set r2 to a random number from 1 to 3");

    f.editor->add_jump();
    EXPECT_EQ(f.editor->selected(), 1u);
    const auto names = f.editor->link_names();
    usize film = names.size();
    for (usize i = 0; i < names.size(); ++i) {
        if (names[i] == "Title: Film") {
            film = i;
        }
    }
    ASSERT_LT(film, names.size());
    f.editor->set_jump(true, "r2", dvd::CompareOp::equal, "1", film);
    EXPECT_EQ(f.editor->block_rows()[1], "If r2 == 1, go to Title: Film");

    // A bad value and a value as the left side of a condition change nothing.
    const int before = f.changes;
    f.editor->set_jump(true, "5", dvd::CompareOp::equal, "1", film);
    f.editor->select_command(0);
    f.editor->set_assign(2, dvd::AssignOp::set, "x");
    EXPECT_EQ(f.changes, before);

    f.editor->move_command(1);
    EXPECT_EQ(f.editor->selected(), 1u);
    EXPECT_TRUE(std::holds_alternative<dvd::JumpCommand>(f.project.find_script(f.script)->commands.front()));
    f.editor->delete_command();
    EXPECT_EQ(f.editor->selected(), 0u);
    ASSERT_EQ(f.project.find_script(f.script)->commands.size(), 1u);
    EXPECT_EQ(f.editor->block_rows().front(), "If r2 == 1, go to Title: Film");
}

/// A text that parses changes the script; a bad line shows its error and changes nothing.
TEST(DvdScriptEditor, EditsText) {
    EditorFixture f;
    f.editor->set_text_mode(true);
    EXPECT_TRUE(f.editor->text_mode());

    f.editor->set_text("r0 = 4\nr1 += r0\nif r1 >= 4 go title 50\n");
    EXPECT_TRUE(f.editor->error().empty());
    EXPECT_EQ(f.text(), "r0 = 4\nr1 += r0\nif r1 >= 4 go title 50\n");
    EXPECT_EQ(f.editor->block_rows().size(), 3u);

    const int before = f.changes;
    f.editor->set_text("r0 = 4\nr1 +=\n");
    EXPECT_FALSE(f.editor->error().empty());
    EXPECT_EQ(f.changes, before);
    EXPECT_EQ(f.project.find_script(f.script)->commands.size(), 3u);

    // A comment does not change the commands, so the project does not change.
    f.editor->set_text("# Pick a title\nr0 = 4\nr1 += r0\nif r1 >= 4 go title 50\n");
    EXPECT_TRUE(f.editor->error().empty());
    EXPECT_EQ(f.changes, before);

    // The blocks show the same commands.
    f.editor->set_text_mode(false);
    EXPECT_EQ(f.editor->block_rows()[1], "Add r0 to r1");
}

/// No script: the edit actions do nothing.
TEST(DvdScriptEditor, DoesNothingWithoutAScript) {
    EditorFixture f;
    f.editor->show_script(f.project, 0);
    f.editor->add_assign();
    f.editor->add_jump();
    f.editor->delete_command();
    EXPECT_TRUE(f.editor->commands().empty());
    EXPECT_EQ(f.changes, 0);
}

}  // namespace
}  // namespace dc::dub::app
