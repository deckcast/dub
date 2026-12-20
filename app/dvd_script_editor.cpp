// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvd_script_editor.hpp"

#include "page.hpp"

#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/script_text.hpp>

#include <algorithm>
#include <optional>

namespace dc::dub::app {
namespace {

/// The texts of the assign operations, in the order of dvd::AssignOp.
const std::vector<std::string>& op_names() {
    static const std::vector<std::string> names{"=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "= random"};
    return names;
}

/// The texts of the compare operations, in the order of dvd::CompareOp.
const std::vector<std::string>& compare_names() {
    static const std::vector<std::string> names{"==", "!=", ">=", ">", "<=", "<", "&"};
    return names;
}

/// Gives the names of the script registers r0 to r13.
std::vector<std::string> register_names() {
    std::vector<std::string> names;
    for (u8 r = 0; r < dvd::kScriptRegisters; ++r) {
        names.push_back("r" + std::to_string(r));
    }
    return names;
}

/// Reads a value ("5", "r1" or "s8") with the parser of the text view, or gives nothing.
std::optional<dvd::Operand> operand_of(const std::string& text) {
    auto parsed = dvd::parse_script("r0 = " + text);
    if (!parsed.ok() || parsed.value().size() != 1) {
        return std::nullopt;
    }
    return std::get<dvd::AssignCommand>(parsed.value().front()).value;
}

/// Writes a value as the text view does.
std::string operand_text(const dvd::Operand& o) {
    const char* prefix = o.kind == dvd::OperandKind::reg ? "r" : o.kind == dvd::OperandKind::system ? "s" : "";
    return prefix + std::to_string(o.value);
}

/// The columns of the block list.
std::vector<ui::Column> block_columns() {
    return {table_column("#", 36, 0, true), table_column("Command", 300, 1)};
}

}  // namespace

/// Makes the title row, the blocks (list, buttons and fields) and the text view.
DvdScriptEditor::DvdScriptEditor(ui::Root& root)
    : ui::Stack(ui::Axis::vertical, 8.0f), root_(root), model_(std::make_shared<ui::StringTableModel>()) {
    auto& header = emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    title_ = &header.emplace<ui::Label>("", ui::TextRole::heading);
    title_->set_flex(1);
    mode_ = &header.emplace<ui::SegmentedControl>(std::vector<std::string>{"Blocks", "Text"}, 0);
    mode_->on_change([this](int index) { set_text_mode(index == 1); });

    blocks_ = &emplace<ui::Stack>(ui::Axis::vertical, 8.0f);
    blocks_->set_flex(1);
    table_ = &blocks_->emplace<ui::Table>(block_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->on_selection_change([this] {
        const auto rows = table_->selected_rows();
        if (!rows.empty() && !filling_) {
            select_command(rows.front());
        }
    });
    auto& buttons = blocks_->emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    buttons.emplace<ui::Button>("Add set").on_click([this] { add_assign(); });
    buttons.emplace<ui::Button>("Add jump").on_click([this] { add_jump(); });
    buttons.emplace<ui::Button>("Delete").on_click([this] { delete_command(); });
    buttons.emplace<ui::Button>("Up").on_click([this] { move_command(-1); });
    buttons.emplace<ui::Button>("Down").on_click([this] { move_command(1); });

    assign_row_ = &blocks_->emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    reg_ = &assign_row_->emplace<ui::Dropdown>(register_names());
    op_ = &assign_row_->emplace<ui::Dropdown>(op_names());
    value_ = &assign_row_->emplace<ui::TextField>("", "5, r1 or s8");
    value_->set_flex(1);
    reg_->on_change([this](usize) { apply_fields(); });
    op_->on_change([this](usize) { apply_fields(); });
    value_->on_change([this](const std::string&) { apply_fields(); });

    jump_row_ = &blocks_->emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    when_ = &jump_row_->emplace<ui::Dropdown>(std::vector<std::string>{"Always", "If"});
    left_ = &jump_row_->emplace<ui::TextField>("", "r0");
    left_->set_fixed_size({60.0f, 0.0f});
    compare_ = &jump_row_->emplace<ui::Dropdown>(compare_names());
    right_ = &jump_row_->emplace<ui::TextField>("", "1");
    right_->set_fixed_size({60.0f, 0.0f});
    jump_row_->emplace<ui::Label>("go to", ui::TextRole::body);
    link_ = &jump_row_->emplace<ui::Dropdown>(std::vector<std::string>{"None"});
    link_->set_flex(1);
    when_->on_change([this](usize) { apply_fields(); });
    left_->on_change([this](const std::string&) { apply_fields(); });
    compare_->on_change([this](usize) { apply_fields(); });
    right_->on_change([this](const std::string&) { apply_fields(); });
    link_->on_change([this](usize) { apply_fields(); });

    text_ = &emplace<ui::TextArea>("", "r0 = 1\nif r0 == 1 go title 3");
    text_->set_rows(12);
    text_->set_flex(1);
    text_->on_change([this](const std::string& text) { set_text(text); });
    error_label_ = &emplace<ui::Label>("", ui::TextRole::caption);
    set_text_mode(false);
}

/// Copies the commands of the script and shows them.
void DvdScriptEditor::show_script(const dvd::Project& project, u64 script) {
    project_ = &project;
    const auto* sc = project.find_script(script);
    const bool same = sc != nullptr && script == script_ && sc->commands == commands_;
    script_ = sc != nullptr ? script : 0;
    commands_ = sc != nullptr ? sc->commands : std::vector<dvd::ScriptCommand>{};
    if (!same) {
        selected_ = commands_.empty() ? 0 : std::min(selected_, commands_.size() - 1);
        error_.clear();
    }
    title_->set_text(sc != nullptr ? "Script: " + sc->name : "No script");
    refresh(same);
}

/// Shows one view and hides the other.
void DvdScriptEditor::set_text_mode(bool text) {
    text_mode_ = text;
    filling_ = true;
    mode_->set_selected(text ? 1 : 0);
    filling_ = false;
    blocks_->set_visible(!text);
    text_->set_visible(text);
    error_label_->set_visible(text);
    root_.context().invalidate();
}

/// Parses the text; a good text replaces the commands.
void DvdScriptEditor::set_text(const std::string& text) {
    if (filling_) {
        return;
    }
    if (text_->text() != text) {
        filling_ = true;
        text_->set_text(text);
        filling_ = false;
    }
    auto parsed = dvd::parse_script(text);
    if (!parsed.ok()) {
        error_ = parsed.error().message;
        error_label_->set_text(error_);
        return;
    }
    error_.clear();
    error_label_->set_text("");
    if (parsed.value() != commands_) {
        commands_ = std::move(parsed.value());
        selected_ = commands_.empty() ? 0 : std::min(selected_, commands_.size() - 1);
        commit();
    }
}

/// Inserts after the selection.
void DvdScriptEditor::add_assign() {
    if (script_ == 0) {
        return;
    }
    const usize at = commands_.empty() ? 0 : selected_ + 1;
    commands_.insert(commands_.begin() + static_cast<std::ptrdiff_t>(at), dvd::AssignCommand{});
    selected_ = at;
    commit();
}

/// Inserts after the selection.
void DvdScriptEditor::add_jump() {
    if (script_ == 0) {
        return;
    }
    const usize at = commands_.empty() ? 0 : selected_ + 1;
    commands_.insert(commands_.begin() + static_cast<std::ptrdiff_t>(at),
                     dvd::JumpCommand{{dvd::LinkKind::stop, 0, 0, 0}, std::nullopt});
    selected_ = at;
    commit();
}

/// Erases the selection and keeps a selection near it.
void DvdScriptEditor::delete_command() {
    if (selected_ >= commands_.size()) {
        return;
    }
    commands_.erase(commands_.begin() + static_cast<std::ptrdiff_t>(selected_));
    if (selected_ > 0 && selected_ >= commands_.size()) {
        --selected_;
    }
    commit();
}

/// Swaps the selection with its neighbour.
void DvdScriptEditor::move_command(int step) {
    if (selected_ >= commands_.size()) {
        return;
    }
    const auto to = static_cast<std::ptrdiff_t>(selected_) + step;
    if (to < 0 || static_cast<usize>(to) >= commands_.size()) {
        return;
    }
    std::swap(commands_[selected_], commands_[static_cast<usize>(to)]);
    selected_ = static_cast<usize>(to);
    commit();
}

/// Keeps the index and fills the fields.
void DvdScriptEditor::select_command(usize index) {
    if (index >= commands_.size()) {
        return;
    }
    selected_ = index;
    if (!table_->is_selected(index)) {
        filling_ = true;
        table_->preselect(index);
        filling_ = false;
    }
    update_fields();
}

/// Replaces the selected assignment.
void DvdScriptEditor::set_assign(u8 reg, dvd::AssignOp op, const std::string& value) {
    if (selected_ >= commands_.size() || !std::holds_alternative<dvd::AssignCommand>(commands_[selected_])) {
        return;
    }
    const auto v = operand_of(value);
    if (!v || reg >= dvd::kScriptRegisters) {
        return;
    }
    const dvd::ScriptCommand next = dvd::AssignCommand{reg, op, *v};
    if (next != commands_[selected_]) {
        commands_[selected_] = next;
        commit();
    }
}

/// Replaces the selected jump.
void DvdScriptEditor::set_jump(bool when, const std::string& left, dvd::CompareOp compare, const std::string& right,
                               usize link) {
    if (selected_ >= commands_.size() || project_ == nullptr ||
        !std::holds_alternative<dvd::JumpCommand>(commands_[selected_])) {
        return;
    }
    const auto& old = std::get<dvd::JumpCommand>(commands_[selected_]);
    const auto choices = dub::dvd_link_choices(*project_, true);
    dvd::JumpCommand next{link < choices.size() ? choices[link].link : old.link, std::nullopt};
    if (when) {
        const auto l = operand_of(left);
        const auto r = operand_of(right);
        if (!l || !r || l->kind == dvd::OperandKind::value) {
            return;
        }
        next.when = dvd::Condition{*l, compare, *r};
    }
    if (dvd::ScriptCommand(next) != commands_[selected_]) {
        commands_[selected_] = next;
        commit();
    }
}

/// Describes each command with the names of the parts.
std::vector<std::string> DvdScriptEditor::block_rows() const {
    std::vector<std::string> rows;
    for (const auto& c : commands_) {
        rows.push_back(project_ != nullptr ? dub::describe_dvd_command(*project_, c) : dvd::command_to_text(c));
    }
    return rows;
}

/// Gives the names of the link choices of a script.
std::vector<std::string> DvdScriptEditor::link_names() const {
    std::vector<std::string> names;
    if (project_ != nullptr) {
        for (const auto& c : dub::dvd_link_choices(*project_, true)) {
            names.push_back(c.name);
        }
    }
    return names;
}

/// Sends the commands, then shows them; the page puts them into the project and calls show_script() again.
void DvdScriptEditor::commit() {
    refresh(text_mode_);
    if (on_change_ && script_ != 0) {
        on_change_(script_, commands_);
    }
}

/// Fills the rows and the fields, and the text unless the user types it.
void DvdScriptEditor::refresh(bool keep_text) {
    filling_ = true;
    std::vector<std::vector<std::string>> rows;
    const auto sentences = block_rows();
    for (usize i = 0; i < sentences.size(); ++i) {
        rows.push_back({std::to_string(i + 1), sentences[i]});
    }
    model_->set_rows(std::move(rows));
    table_->rows_changed(root_.context());
    if (selected_ < commands_.size()) {
        table_->preselect(selected_);
    }
    // A text that the user types keeps its spaces and comments, and a bad line stays until it is fixed.
    const auto current = dvd::parse_script(text_->text());
    if (!keep_text || (current.ok() && current.value() != commands_)) {
        text_->set_text(dvd::script_to_text(dvd::Script{script_, {}, commands_}));
    }
    filling_ = false;
    update_fields();
    root_.context().invalidate();
}

/// Shows the assignment fields or the jump fields with the values of the selection.
void DvdScriptEditor::update_fields() {
    const bool has = selected_ < commands_.size();
    const auto* a = has ? std::get_if<dvd::AssignCommand>(&commands_[selected_]) : nullptr;
    const auto* j = has ? std::get_if<dvd::JumpCommand>(&commands_[selected_]) : nullptr;
    assign_row_->set_visible(a != nullptr);
    jump_row_->set_visible(j != nullptr);
    filling_ = true;
    if (a != nullptr) {
        reg_->set_selected(a->reg);
        op_->set_selected(static_cast<usize>(a->op));
        if (operand_of(value_->text()) != a->value) {
            value_->set_text(operand_text(a->value));
        }
    }
    if (j != nullptr && project_ != nullptr) {
        when_->set_selected(j->when ? 1 : 0);
        left_->set_enabled(j->when.has_value());
        compare_->set_enabled(j->when.has_value());
        right_->set_enabled(j->when.has_value());
        if (j->when) {
            if (operand_of(left_->text()) != j->when->left) {
                left_->set_text(operand_text(j->when->left));
            }
            compare_->set_selected(static_cast<usize>(j->when->compare));
            if (operand_of(right_->text()) != j->when->right) {
                right_->set_text(operand_text(j->when->right));
            }
        }
        const auto choices = dub::dvd_link_choices(*project_, true);
        auto names = link_names();
        auto it = std::find_if(choices.begin(), choices.end(), [j](const dub::DvdLinkChoice& c) {
            /// Compares the link of one choice.
            return c.link == j->link;
        });
        usize index = static_cast<usize>(it - choices.begin());
        if (it == choices.end()) {
            names.push_back(dub::dvd_link_name(*project_, j->link));  // A page or a chapter link from the text view.
        }
        link_->set_options(std::move(names));
        link_->set_selected(index);
    }
    filling_ = false;
}

/// Reads the fields of the shown kind into the selection.
void DvdScriptEditor::apply_fields() {
    if (filling_ || selected_ >= commands_.size()) {
        return;
    }
    if (std::holds_alternative<dvd::AssignCommand>(commands_[selected_])) {
        set_assign(static_cast<u8>(reg_->selected()), static_cast<dvd::AssignOp>(op_->selected()), value_->text());
        return;
    }
    const bool when = when_->selected() == 1;
    const auto& old = std::get<dvd::JumpCommand>(commands_[selected_]);
    if (when && !old.when && left_->text().empty()) {
        filling_ = true;
        left_->set_text("r0");
        right_->set_text("1");
        filling_ = false;
    }
    set_jump(when, left_->text(), static_cast<dvd::CompareOp>(compare_->selected()), right_->text(), link_->selected());
}

}  // namespace dc::dub::app
