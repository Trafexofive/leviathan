#pragma once
// The chat as a picture, for Settings: a short made-up exchange drawn by the
// code that draws the real one, with the settings as they stand. So every row
// under Chat shows what it does the moment you change it.

#include <algorithm>
#include <memory>

#include "src/ui/chat/chat_view.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/ui/settings/view.hpp"

namespace leviathan::ui::scenes {

class ChatSample {
   public:
    static constexpr int kMinW = 36, kMinH = 14;

    // Returns the rows it used, 0 when there is no room.
    int draw(inkcell::Surface& s, inkcell::Rect r, const ShellModel& m) {
        r.h = std::min(r.h, 34);
        if (r.w < kMinW || r.h < kMinH) return 0;
        if (!own_) fill();
        ShellModel& o = *own_;
        o.showThoughts = m.showThoughts, o.showRaw = m.showRaw, o.truncateBodies = m.truncateBodies;
        o.actionBodyMode = m.actionBodyMode, o.resultBodyMode = m.resultBodyMode;
        o.markdownBackend = m.markdownBackend, o.streamingMode = m.streamingMode;
        o.markProjFull();
        o.rebuildViews();

        chat::ChatSurfaceModel vm;
        vm.agentName = o.agentName;
        vm.showThoughts = o.showThoughts, vm.showRaw = o.showRaw;
        vm.actionBody = o.actionBodyMode, vm.resultBody = o.resultBodyMode;
        vm.markdownBackend = o.markdownBackend;
        vm.bodyMode = m.chatBodyMode;
        vm.fieldEnabled = false;
        vm.transcriptSource = &o.transcriptView.lines;
        vm.transcriptVersion = ++version_;
        vm.timelineRows = &o.rootRows;
        vm.facts = &facts_;
        vm.nowMs = static_cast<uint64_t>(motion::now());
        auto foot = settings::sampleFooter();
        foot.nowMs = vm.nowMs;
        foot.line = m.footerStyle == 0, foot.details = m.footerDetails;
        foot.footerDensity = m.footerDensity, foot.pane = m.chatFooterPane, foot.bodyMode = m.chatBodyMode;
        vm.running = true;

        inkcell::Surface own({r.w, r.h});
        chat::drawChatSurface(own, chat::chatContentFrame(own.bounds()), vm, &foot);
        s.blit(own, {r.x, r.y});
        theme::lift(s, r, 1.f, .05f);
        if (motion::level() > 0) motion::keepAlive(120);
        return r.h;
    }

   private:
    void fill() {
        own_ = std::make_unique<ShellModel>();
        own_->agentName = "default";
        auto add = [&](TimelineKind k, const std::string& body) -> TimelineRow& {
            TimelineRow row;
            row.kind = k;
            row.body = body;
            own_->rootRows.push_back(std::move(row));
            return own_->rootRows.back();
        };
        add(TimelineKind::User, "why does the build take so long?");
        add(TimelineKind::Thought, "Time the steps first, then look at the slowest one.");
        for (const bool result : {false, true}) {
            auto& t = add(result ? TimelineKind::Result : TimelineKind::Action,
                          result ? "1840ms · 96B\nparse      0.2 s\ncompile   41.0 s\nlink       1.1 s\ntests      3.0 s\ninstall    0.1 s\nclean      0.0 s\ndocs       0.3 s\npackage    0.2 s\nsign       0.1 s\nupload     0.0 s\nnotes      0.0 s\nmirror     0.4 s\nindex      0.1 s\nannounce   0.0 s\ntotal     46.0 s"
                                 : "{\"command\":\"make timed\",\"timeout_ms\":60000}");
            t.actionType = "tool", t.actionName = "exec", t.actionId = "t1";
        }
        add(TimelineKind::Response, "It's the **compile** step, 41 of 45 seconds.\n\n- `main.cpp` pulls in every header\n- nothing is cached between runs\n\n```sh\nmake -j8 CXX=\"ccache g++\"\n```").engine = "nvidia/a-model";
        facts_ = {{"default", {{"State", "running"}, {"Step", "3 of 40"}, {"Session", "sample"}}, -1.f, {}},
                  {"Context", {{"In it", "about 41k of 128k tokens"}, {"Compaction", "from 90k tokens"}}, .32f, {.7f}}};
    }

    std::unique_ptr<ShellModel> own_;
    std::vector<chat::FactGroup> facts_;
    uint64_t version_ = 0;
};

}  // namespace leviathan::ui::scenes
