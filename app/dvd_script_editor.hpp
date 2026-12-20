// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The script editor of Create › DVD-Video menus (roadmap milestone 7, step 8). It shows one script of a project in
/// two views. Blocks (the default) lists the commands as sentences, with buttons that add, delete and move commands,
/// and a row of fields that changes the selected command: the register, the operation and the value of an
/// assignment, or the condition and the link of a jump. Text shows the text view of core (deckcast/dvd/
/// script_text.hpp) in a text area; a text that parses changes the script, and a bad line shows its error. The
/// editor keeps a copy of the commands and gives each change to the page, which puts it into the project.

#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/ui/ui.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dc::dub::app {

/// The script editor: command blocks and the text view.
class DvdScriptEditor : public ui::Stack {
public:
    /// Gets the id of the script and its new commands after each change.
    using ChangeFn = std::function<void(u64 script, const std::vector<dvd::ScriptCommand>& commands)>;

    /// Builds the widgets. The root must live longer than the editor.
    explicit DvdScriptEditor(ui::Root& root);

    /// Shows a script of the project (0: none). The project must live until the next call. The text view keeps the
    /// text that the user types while it gives the same commands.
    void show_script(const dvd::Project& project, u64 script);
    /// Sets the function that gets the changes.
    void on_change(ChangeFn fn) { on_change_ = std::move(fn); }

    /// Shows the text view (true) or the blocks (false).
    void set_text_mode(bool text);
    /// Tells if the text view shows.
    [[nodiscard]] bool text_mode() const noexcept { return text_mode_; }
    /// Puts text into the text view, as typing does: a text that parses changes the script.
    void set_text(const std::string& text);
    /// Gives the error of the text view, or an empty text.
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    /// Adds an assignment "r0 = 0" after the selected command, and selects it.
    void add_assign();
    /// Adds a jump "go Stop" after the selected command, and selects it.
    void add_jump();
    /// Deletes the selected command.
    void delete_command();
    /// Moves the selected command up (-1) or down (+1).
    void move_command(int step);
    /// Selects a command (as a click on its row does).
    void select_command(usize index);
    /// Gives the selected command, or the count of commands when none is selected.
    [[nodiscard]] usize selected() const noexcept { return selected_; }
    /// Changes the selected assignment: the register (0 to 13), the operation and the value ("5", "r1" or "s8").
    /// It does nothing when the value is not valid or the command is a jump.
    void set_assign(u8 reg, dvd::AssignOp op, const std::string& value);
    /// Changes the selected jump: the condition (when is false: always), its parts and the link (an index of the
    /// link choices). It does nothing when a value is not valid or the command is an assignment.
    void set_jump(bool when, const std::string& left, dvd::CompareOp compare, const std::string& right, usize link);
    /// Gives the commands.
    [[nodiscard]] const std::vector<dvd::ScriptCommand>& commands() const noexcept { return commands_; }
    /// Gives the sentences of the block rows.
    [[nodiscard]] std::vector<std::string> block_rows() const;
    /// Gives the names of the links that a jump can choose.
    [[nodiscard]] std::vector<std::string> link_names() const;

private:
    /// Gives the commands to the page and shows them again.
    void commit();
    /// Fills the block rows, the fields of the selected command and the text.
    void refresh(bool keep_text);
    /// Puts the selected command into the fields and shows the fields of its kind.
    void update_fields();
    /// Reads the fields into the selected command.
    void apply_fields();

    ui::Root& root_;
    const dvd::Project* project_{nullptr};
    u64 script_{0};
    std::vector<dvd::ScriptCommand> commands_;
    usize selected_{0};
    bool text_mode_{false};
    bool filling_{false};  ///< The editor fills the fields: their change functions do nothing.
    std::string error_;
    ChangeFn on_change_;
    std::shared_ptr<ui::StringTableModel> model_;

    ui::Label* title_{nullptr};
    ui::SegmentedControl* mode_{nullptr};
    ui::Stack* blocks_{nullptr};
    ui::Table* table_{nullptr};
    ui::Stack* assign_row_{nullptr};
    ui::Dropdown* reg_{nullptr};
    ui::Dropdown* op_{nullptr};
    ui::TextField* value_{nullptr};
    ui::Stack* jump_row_{nullptr};
    ui::Dropdown* when_{nullptr};
    ui::TextField* left_{nullptr};
    ui::Dropdown* compare_{nullptr};
    ui::TextField* right_{nullptr};
    ui::Dropdown* link_{nullptr};
    ui::TextArea* text_{nullptr};
    ui::Label* error_label_{nullptr};
};

}  // namespace dc::dub::app
