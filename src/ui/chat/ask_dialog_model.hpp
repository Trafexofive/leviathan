// src/ui/chat/ask_dialog_model.hpp — ask_tool card state and keys (no drawing)
#pragma once

#include <json/json.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

#include "inkcell/key.hpp"
#include "inkcell/widgets/textinput/textarea.hpp"
#include "src/tools/ask_protocol.hpp"
#include "src/ui/components/help_sheet.hpp"

namespace leviathan::ui::chat {

using DialogOption = tools::AskOption;
using DialogCard = tools::AskCard;

// What the operator has done on one card. Each card keeps its own, so going
// back shows the answer as it was left.
struct AskDraft {
    inkcell::widgets::TextAreaState text;  // typed kinds, and "something else"
    int cursor = 0;                        // option index; options.size() = the typed row
    std::set<int> checked;                 // multi_choice
    std::vector<int> order;                // ranker: option indexes in rank order
    bool grabbed = false;                  // ranker: arrows move the option, not the cursor
    int confirm = -1;                      // confirm: -1 none, 0 no, 1 yes
    std::string filter;                    // long option lists
    bool filtering = false;
};

struct DialogState {
    std::string chainTitle = "Agent asks";
    std::string message;
    std::vector<DialogCard> cards;
    std::vector<AskDraft> drafts;
    size_t index = 0;
    Json::Value results = Json::objectValue;
    std::string error;
    bool cancelled = false;
    bool completed = false;
    bool timed_out = false;
    uint64_t ask = 0;            // the bridge's id for this question
    bool touched = false;        // the operator has pressed something
    bool confirmCancel = false;  // Esc pressed once with an answer at stake
    bool help = false;           // "?" shows the keys
    int contextScroll = 0;       // the message above the question
    // Written by the last draw, read by the next key.
    mutable int contextMax = 0;
    mutable int contextPage = 1;
    mutable int inputWidth = 40;
    struct Hit {
        int y, x0, x1;
        int option;  // option index, or for a confirm 1 yes and 0 no
    };
    mutable std::vector<Hit> hits;

    bool done() const { return completed || cancelled; }
    const DialogCard* current() const { return index < cards.size() ? &cards[index] : nullptr; }
    AskDraft& draft() {
        if (drafts.size() < cards.size()) drafts.resize(cards.size());
        return drafts[std::min(index, drafts.size() - 1)];
    }
    const AskDraft& draft() const {
        static const AskDraft none;
        return index < drafts.size() ? drafts[index] : none;
    }
    bool currentInteractive() const { return current() && !current()->isNote(); }
    int questionCount() const {
        return static_cast<int>(std::count_if(cards.begin(), cards.end(),
                                              [](const DialogCard& c) { return !c.isNote(); }));
    }
    int questionNumber() const {
        int n = 0;
        for (size_t i = 0; i <= index && i < cards.size(); ++i) n += cards[i].isNote() ? 0 : 1;
        return n;
    }
    // Notes belong to the question after them, or to the last one.
    std::vector<size_t> notesHere() const {
        std::vector<size_t> out;
        size_t a = index;
        while (a > 0 && cards[a - 1].isNote()) --a;
        for (size_t i = a; i < index; ++i) out.push_back(i);
        size_t b = index + 1;
        while (b < cards.size() && cards[b].isNote()) ++b;
        if (b == cards.size())
            for (size_t i = index + 1; i < b; ++i) out.push_back(i);
        return out;
    }
    // Options the filter leaves, as indexes; options.size() stands for the
    // row where the operator types an answer of their own.
    std::vector<int> visibleOptions() const {
        std::vector<int> out;
        const DialogCard* c = current();
        if (!c) return out;
        const AskDraft& d = draft();
        if (c->type == "ranker") return d.order;
        const std::string want = tools::askLower(d.filter);
        for (size_t i = 0; i < c->options.size(); ++i)
            if (want.empty() ||
                tools::askLower(c->options[i].label + " " + c->options[i].description)
                        .find(want) != std::string::npos)
                out.push_back(static_cast<int>(i));
        if (c->allowOther && c->type != "ranker")
            out.push_back(static_cast<int>(c->options.size()));
        return out;
    }
    bool onOtherRow() const {
        const DialogCard* c = current();
        return c && c->hasOptions() && c->allowOther &&
               draft().cursor == static_cast<int>(c->options.size());
    }
    bool typing() const {
        const DialogCard* c = current();
        return c && (c->isTyped() || onOtherRow() || draft().filtering);
    }
};

inline void seedAskDraft(const DialogCard& c, AskDraft& d) {
    Json::Value v = c.defaultValue;
    std::string ignored;
    if (c.type == "choice" && !v.isNull()) {
        const int i = c.findOption(tools::askText(v));
        if (i >= 0 && !c.options[static_cast<size_t>(i)].disabled) d.cursor = i;
    } else if (c.type == "multi_choice" && !v.isNull()) {
        if (tools::askAnswerFromText(c, c.defaultText(), v, ignored) || v.isArray())
            for (const auto& x : v) {
                const int i = c.findOption(tools::askText(x));
                if (i >= 0 && !c.options[static_cast<size_t>(i)].disabled) d.checked.insert(i);
            }
    } else if (c.type == "ranker") {
        std::set<int> used;
        for (const auto& x : v.isArray() ? v : Json::Value(Json::arrayValue)) {
            const int i = c.findOption(tools::askText(x));
            if (i >= 0 && used.insert(i).second) d.order.push_back(i);
        }
        for (int i = 0; i < static_cast<int>(c.options.size()); ++i)
            if (!used.count(i) && !c.options[static_cast<size_t>(i)].disabled) d.order.push_back(i);
        d.cursor = d.order.empty() ? 0 : d.order.front();
    } else if (c.type == "confirm") {
        bool b = false;
        if (!v.isNull() && tools::askBool(v, b)) d.confirm = b ? 1 : 0;
    } else if (c.type == "textarea" || c.type == "key_value") {
        // Long or structured defaults are there to be edited. A one-line
        // default stays a ghost: Enter takes it, typing replaces it.
        d.text.value = c.defaultText();
        d.text.cursor = static_cast<int>(d.text.value.size());
    }
    if (c.type == "choice" || c.type == "multi_choice")
        while (d.cursor < static_cast<int>(c.options.size()) &&
               c.options[static_cast<size_t>(d.cursor)].disabled)
            ++d.cursor;
}

inline DialogState parseDialogState(const Json::Value& rawParams) {
    const Json::Value params = tools::normalizeAskParams(rawParams);
    DialogState state;
    state.chainTitle = tools::askText(params["title"]);
    state.message = tools::askText(params["message"]);
    if (params["_ask"].isUInt64()) state.ask = params["_ask"].asUInt64();
    if (!tools::parseAskCards(params, state.cards, state.error)) {
        // Dispatch checks cards before it opens one, so only a caller that
        // skips it lands here. Close the card rather than show a broken one.
        state.cards.clear();
        state.cancelled = true;
        return state;
    }
    state.drafts.resize(state.cards.size());
    for (size_t i = 0; i < state.cards.size(); ++i)
        seedAskDraft(state.cards[i], state.drafts[i]);
    return state;
}

// Move past notes. A question set that is all notes has nothing to answer.
inline void completeNonInteractiveCards(DialogState& state) {
    while (!state.done() && state.index < state.cards.size() && !state.currentInteractive())
        ++state.index;
    if (!state.cancelled && state.index >= state.cards.size()) state.completed = true;
}

inline void advanceDialog(DialogState& state, const Json::Value& value) {
    if (const DialogCard* card = state.current())
        if (!card->isNote()) state.results[card->id] = value;
    ++state.index;
    state.error.clear();
    state.confirmCancel = false;
    state.contextScroll = 0;
    completeNonInteractiveCards(state);
}

inline bool previousCard(DialogState& state) {
    size_t i = state.index;
    while (i > 0) {
        if (state.cards[--i].isNote()) continue;
        state.index = i;
        state.error.clear();
        state.confirmCancel = false;
        state.contextScroll = 0;
        return true;
    }
    return false;
}

// Answer the current card with one line of text.
inline bool handleDialogLine(DialogState& state, const std::string& line) {
    completeNonInteractiveCards(state);
    if (state.done()) return true;
    Json::Value v;
    if (!tools::askAnswerFromText(*state.current(), line, v, state.error)) return false;
    advanceDialog(state, v);
    return true;
}

// Enter: take what the card shows now.
inline bool submitAskCard(DialogState& state) {
    const DialogCard* c = state.current();
    if (!c) return false;
    AskDraft& d = state.draft();
    Json::Value v;
    if (c->isTyped()) {
        if (c->type == "key_value" && d.text.value.empty() && !c->required)
            v = Json::Value(Json::objectValue);
        else if (!tools::askAnswerFromText(*c, d.text.value, v, state.error))
            return false;
    } else if (c->type == "confirm") {
        if (d.confirm < 0) {
            state.error = "Press y or n.";
            return false;
        }
        v = d.confirm == 1;
    } else {
        const int typed = static_cast<int>(c->options.size());
        if (c->type == "choice") {
            if (d.cursor == typed) {
                if (tools::askTrim(d.text.value).empty()) {
                    state.error = "Type your answer, or move up to pick one.";
                    return false;
                }
                v = d.text.value;
            } else {
                const auto seen = state.visibleOptions();
                if (std::find(seen.begin(), seen.end(), d.cursor) == seen.end()) {
                    state.error = "Nothing matches " + d.filter + ".";
                    return false;
                }
                v = c->options[static_cast<size_t>(d.cursor)].value;
            }
        } else if (c->type == "multi_choice") {
            v = Json::Value(Json::arrayValue);
            for (int i : d.checked) v.append(c->options[static_cast<size_t>(i)].value);
            if (c->allowOther && !tools::askTrim(d.text.value).empty()) v.append(d.text.value);
        } else {
            v = Json::Value(Json::arrayValue);
            for (int i : d.order) v.append(c->options[static_cast<size_t>(i)].value);
        }
        if (!tools::checkAskAnswer(*c, v, state.error)) {
            if (c->type == "multi_choice") state.error += " Space picks.";
            return false;
        }
    }
    d.grabbed = d.filtering = false;
    advanceDialog(state, v);
    return true;
}

enum class AskKey { Ignored, Handled, Cancelled, Completed };

inline void moveAskCursor(DialogState& state, int dir, bool toEnd = false) {
    const DialogCard* c = state.current();
    AskDraft& d = state.draft();
    auto seen = state.visibleOptions();
    if (!c || seen.empty()) return;
    auto at = std::find(seen.begin(), seen.end(), d.cursor);
    int i = at == seen.end() ? (dir > 0 ? -1 : static_cast<int>(seen.size()))
                             : static_cast<int>(at - seen.begin());
    if (c->type == "ranker" && d.grabbed) {
        const int j = i + dir;
        if (j < 0 || j >= static_cast<int>(d.order.size())) return;
        std::swap(d.order[static_cast<size_t>(i)], d.order[static_cast<size_t>(j)]);
        return;
    }
    const int n = static_cast<int>(seen.size());
    auto usable = [&](int k) {
        const int o = seen[static_cast<size_t>(k)];
        return o >= static_cast<int>(c->options.size()) || !c->options[static_cast<size_t>(o)].disabled;
    };
    if (toEnd) i = dir > 0 ? n : -1, dir = -dir;
    for (int k = i + dir; k >= 0 && k < n; k += dir)
        if (usable(k)) {
            d.cursor = seen[static_cast<size_t>(k)];
            return;
        }
}

// Everything a key does to the card. The scene only wires the outcome.
inline AskKey handleAskCardKey(DialogState& state, const inkcell::KeyEvent& ev) {
    using inkcell::KeyCode;
    const DialogCard* c = state.current();
    if (!c || state.done()) return AskKey::Ignored;
    if (ev.code == KeyCode::FocusIn || ev.code == KeyCode::FocusOut || ev.code == KeyCode::Mouse)
        return AskKey::Ignored;
    AskDraft& d = state.draft();
    if (state.help) {
        const auto did = components::helpKey(ev);
        if (did != components::HelpKey::Scrolled) state.help = false;
        if (did != components::HelpKey::CloseAndAct) return AskKey::Handled;
    } else if (ev.code == KeyCode::Character && ev.ch == '?' && !ev.ctrl() && !d.filtering &&
               ((c->hasOptions() && !state.onOtherRow()) || c->type == "confirm" || d.text.value.empty())) {
        state.help = true;
        components::helpState() = {};
        return AskKey::Handled;
    }
    const bool was = state.confirmCancel;
    state.confirmCancel = false;
    const bool plain = ev.code == KeyCode::Character && !ev.ctrl() && !ev.alt();
    const char ch = plain ? ev.ch : 0;

    if (ev.code == KeyCode::CtrlC) {
        state.cancelled = true;
        return AskKey::Cancelled;
    }
    if (ev.code == KeyCode::Escape) {
        if (d.filtering || !d.filter.empty()) {
            d.filtering = false;
            d.filter.clear();
            return AskKey::Handled;
        }
        if (d.grabbed) {
            d.grabbed = false;
            return AskKey::Handled;
        }
        // One Esc is enough when nothing would be lost.
        const bool atStake = !state.results.empty() || !d.checked.empty() ||
                             (!d.text.value.empty() && d.text.value != c->defaultText());
        if (atStake && !was) {
            state.confirmCancel = true;
            return AskKey::Handled;
        }
        state.cancelled = true;
        return AskKey::Cancelled;
    }
    state.touched = true;
    if (ev.code != KeyCode::Enter) state.error.clear();
    if (ev.code == KeyCode::PageUp || ev.code == KeyCode::PageDown) {
        const int by = std::max(1, state.contextPage - 1);
        state.contextScroll += ev.code == KeyCode::PageUp ? -by : by;
        state.contextScroll = std::max(0, std::min(state.contextScroll, state.contextMax));
        return AskKey::Handled;
    }
    if (ev.code == KeyCode::BackTab) {
        previousCard(state);
        return AskKey::Handled;
    }
    auto submit = [&] {
        submitAskCard(state);
        return state.completed ? AskKey::Completed : AskKey::Handled;
    };

    if (d.filtering) {
        if (ev.code == KeyCode::Backspace) {
            while (!d.filter.empty() && (d.filter.back() & 0xC0) == 0x80) d.filter.pop_back();
            if (!d.filter.empty()) d.filter.pop_back();
            else d.filtering = false;
        } else if (plain && !(c->type == "multi_choice" && ch == ' ')) {
            d.filter += ev.utf8();
        } else if (ev.code == KeyCode::Enter && c->type == "multi_choice") {
            d.filtering = false;
            return AskKey::Handled;
        }
        const auto seen = state.visibleOptions();
        if (!seen.empty() && std::find(seen.begin(), seen.end(), d.cursor) == seen.end()) {
            d.cursor = -1;
            moveAskCursor(state, 1);
        }
        if (plain && ch != ' ') return AskKey::Handled;
        if (ev.code == KeyCode::Backspace) return AskKey::Handled;
    }

    if (c->type == "confirm") {
        if (ch == 'y' || ch == 'Y' || ch == 'n' || ch == 'N') {
            d.confirm = (ch == 'y' || ch == 'Y') ? 1 : 0;
            return submit();
        }
        if (ev.code == KeyCode::ArrowLeft || ev.code == KeyCode::ArrowUp) d.confirm = 1;
        else if (ev.code == KeyCode::ArrowRight || ev.code == KeyCode::ArrowDown) d.confirm = 0;
        else if (ev.code == KeyCode::Tab) d.confirm = d.confirm == 1 ? 0 : 1;
        else if (ev.code == KeyCode::Enter) return submit();
        return AskKey::Handled;
    }

    if (c->hasOptions() && !state.onOtherRow()) {
        if (ev.code == KeyCode::Enter && d.grabbed) {
            d.grabbed = false;
            return AskKey::Handled;
        }
        if (ev.code == KeyCode::Enter) return submit();
        const bool nav = !d.filtering;
        // Shift with an arrow moves a ranked option without grabbing it first.
        if (c->type == "ranker" && !d.grabbed &&
            (((ev.code == KeyCode::ArrowUp || ev.code == KeyCode::ArrowDown) && ev.shift()) ||
             ch == 'K' || ch == 'J')) {
            d.grabbed = true;
            moveAskCursor(state, ev.code == KeyCode::ArrowUp || ch == 'K' ? -1 : 1);
            d.grabbed = false;
            return AskKey::Handled;
        }
        if (ev.code == KeyCode::ArrowUp || (nav && ch == 'k')) moveAskCursor(state, -1);
        else if (ev.code == KeyCode::ArrowDown || ev.code == KeyCode::Tab || (nav && ch == 'j'))
            moveAskCursor(state, 1);
        else if (ev.code == KeyCode::Home || (nav && ch == 'g')) moveAskCursor(state, -1, true);
        else if (ev.code == KeyCode::End || (nav && ch == 'G')) moveAskCursor(state, 1, true);
        else if (ch == ' ' && c->type == "ranker") d.grabbed = !d.grabbed;
        else if (ch == ' ' && c->type == "multi_choice") {
            if (d.cursor >= 0 && !d.checked.erase(d.cursor)) {
                if (c->maxSelect > 0 && static_cast<int>(d.checked.size()) >= c->maxSelect)
                    state.error = "That's " + std::to_string(c->maxSelect) +
                                  " already, the most you can pick.";
                else d.checked.insert(d.cursor);
            }
        } else if (nav && ch == '/' && c->type != "ranker") d.filtering = true;
        else if (nav && ch >= '1' && ch <= '9' && c->type != "ranker") {
            const int i = ch - '1';
            if (i < static_cast<int>(c->options.size()) &&
                !c->options[static_cast<size_t>(i)].disabled) d.cursor = i;
        }
        return AskKey::Handled;
    }

    // Typing: a text kind, or the "something else" row.
    d.text.wrap_width = std::max(1, state.inputWidth);
    const bool multi = c->isMultiline();
    if (ev.code == KeyCode::Enter && !(multi && (ev.shift() || ev.ctrl()))) return submit();
    if (multi && ((ev.code == KeyCode::Enter) ||
                  (ev.code == KeyCode::Character && ev.ctrl() && ev.ch == 'j'))) {
        d.text.insert('\n');
        return AskKey::Handled;
    }
    if (ev.code == KeyCode::Character && ev.ctrl() && ev.ch == 'u') {
        d.text.erase_line_before();
        return AskKey::Handled;
    }
    if (ev.code == KeyCode::Tab) {
        // Take the ghost default into the field to edit it.
        if ((c->type == "text" || c->type == "number") && d.text.value.empty()) {
            d.text.value = c->defaultText();
            d.text.cursor = static_cast<int>(d.text.value.size());
        }
        return AskKey::Handled;
    }
    if (ev.code == KeyCode::ArrowUp || ev.code == KeyCode::ArrowDown) {
        const int dir = ev.code == KeyCode::ArrowUp ? -1 : 1;
        if (state.onOtherRow()) moveAskCursor(state, dir);
        else if (c->type == "number") {
            double n = c->hasNumberMin ? c->numberMin : 0;
            const std::string from = d.text.value.empty() ? c->defaultText() : d.text.value;
            const bool had = tools::askNumber(Json::Value(from), n);
            n += had ? -dir * c->step * (ev.shift() ? 10 : 1) : 0;
            if (c->hasNumberMin) n = std::max(n, c->numberMin);
            if (c->hasNumberMax) n = std::min(n, c->numberMax);
            d.text.value = tools::askText(Json::Value(n));
            d.text.cursor = static_cast<int>(d.text.value.size());
        } else if (dir < 0) d.text.move_up_wrapped();
        else d.text.move_down_wrapped();
        return AskKey::Handled;
    }
    inkcell::KeyEvent in = ev;
    if (!multi && in.code == KeyCode::Paste) {
        in.text = tools::askTrim(in.text);
        for (char& x : in.text)
            if (x == '\n' || x == '\r' || x == '\t') x = ' ';
    }
    d.text.handle_key(in);
    return AskKey::Handled;
}

// A click picks what it lands on; a click on what is already picked is Enter.
// So one stray click never answers a question.
inline AskKey handleAskCardMouse(DialogState& state, const inkcell::KeyEvent& ev) {
    using inkcell::KeyCode;
    const DialogCard* c = state.current();
    if (!c || state.done()) return AskKey::Ignored;
    auto key = [&](KeyCode code, char ch = 0) {
        inkcell::KeyEvent k;
        k.code = code;
        k.ch = ch;
        if (ch) k.text = std::string(1, ch);
        return handleAskCardKey(state, k);
    };
    if (ev.mouse_button == inkcell::MouseButton::WheelUp || ev.mouse_button == inkcell::MouseButton::WheelDown) {
        const bool up = ev.mouse_button == inkcell::MouseButton::WheelUp;
        if (c->hasOptions() && state.contextMax == 0) {
            moveAskCursor(state, up ? -1 : 1);
            return AskKey::Handled;
        }
        state.contextScroll = std::max(0, std::min(state.contextScroll + (up ? -3 : 3), state.contextMax));
        return AskKey::Handled;
    }
    if (!ev.mouse_press || ev.mouse_button != inkcell::MouseButton::Left) return AskKey::Handled;
    state.help = false;
    for (const auto& h : state.hits) {
        if (ev.mouse_y != h.y || ev.mouse_x < h.x0 || ev.mouse_x >= h.x1) continue;
        AskDraft& d = state.draft();
        state.touched = true;
        state.confirmCancel = false;
        if (c->type == "confirm") {
            if (d.confirm == h.option) return key(KeyCode::Enter);
            d.confirm = h.option;
            return AskKey::Handled;
        }
        const bool again = d.cursor == h.option;
        if (d.grabbed) return key(KeyCode::Character, ' ');
        if (h.option < static_cast<int>(c->options.size()) &&
            c->options[static_cast<size_t>(h.option)].disabled) return AskKey::Handled;
        d.cursor = h.option;
        if (c->type == "multi_choice" && !state.onOtherRow()) return key(KeyCode::Character, ' ');
        if (c->type == "ranker") return again ? key(KeyCode::Character, ' ') : AskKey::Handled;
        return again && !state.onOtherRow() ? key(KeyCode::Enter) : AskKey::Handled;
    }
    return AskKey::Handled;
}

}  // namespace leviathan::ui::chat
