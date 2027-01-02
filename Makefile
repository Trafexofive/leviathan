# agent-lib-LEVIATHAN — Build System
# Lean, modular C++17 agent runtime with native DeepSeek inference.

# --- Cosmetics ---
RED     := \033[0;31m
GREEN   := \033[0;32m
YELLOW  := \033[1;33m
BLUE    := \033[0;34m
CYAN    := \033[0;36m
NC      := \033[0m

# --- Configuration & Environment ---
ENV_FILE     := infra/env/.env
ENV_TEMPLATE := infra/env/.env.template
-include $(ENV_FILE)
export

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2 -g -fPIC -MMD -MP
BUILD_STAMP := $(shell git -C $(CURDIR) rev-parse --short HEAD 2>/dev/null)
ifeq ($(BUILD_STAMP),)
BUILD_STAMP := nogit
endif
# Generated header dependency: incremental builds rebuild only includes when
# HEAD actually changes, so `leviathan version` never reports a stale commit.
BUILD_STAMP_HDR := build/build_stamp.hpp
$(shell mkdir -p build; printf '#pragma once\n#define LEVIATHAN_BUILD_STAMP "%s"\n' "$(BUILD_STAMP)" > $(BUILD_STAMP_HDR).tmp; cmp -s $(BUILD_STAMP_HDR).tmp $(BUILD_STAMP_HDR) 2>/dev/null || mv $(BUILD_STAMP_HDR).tmp $(BUILD_STAMP_HDR); rm -f $(BUILD_STAMP_HDR).tmp)
LDFLAGS  ?= -lcurl -ljsoncpp -lpthread -lreadline -lmd4c

SRC_DIR   := src
BUILD_DIR := build

# inkcell sibling dependency (new TUI path). Override INKCELL_ROOT if installed elsewhere.
INKCELL_ROOT ?= ../inkcell
INKCELL_LIB  := $(INKCELL_ROOT)/build/libinkcell.a
# No inkcell checkout: build everything but the terminal interface (run -p
# --ephemeral, list, sessions, serve). `make clean` when this changes.
ifeq ($(wildcard $(INKCELL_ROOT)/Makefile),)
NO_TUI := 1
INKCELL_LIB :=
CXXFLAGS += -DLEVIATHAN_NO_TUI
$(info inkcell not found at $(INKCELL_ROOT): building without the terminal interface)
endif

# Include paths
INC_DIRS  := . vendor $(SRC_DIR) $(shell find $(SRC_DIR) -type d) /usr/include/jsoncpp $(INKCELL_ROOT)/include $(INKCELL_ROOT)/modules/core $(INKCELL_ROOT)/modules/render $(INKCELL_ROOT)/modules/input $(INKCELL_ROOT)/modules/runtime $(INKCELL_ROOT)/modules/ui $(INKCELL_ROOT)/modules/canvas $(INKCELL_ROOT)/modules/widgets
CXXFLAGS  += $(foreach dir,$(INC_DIRS),-I$(dir))

# Source files (exclude test files)
SRCS := $(shell find $(SRC_DIR) -name '*.cpp' ! -path '*/testing/*' ! -name 'call_tool.cpp')
OBJS := $(SRCS:%.cpp=$(BUILD_DIR)/%.o)
# Test objects need transitive header deps too — include their .d files so a
# core header change (types.hpp, workflow.hpp, ...) recompiles them. Without
# this, a stale test .o linked against a fresh agent.o is an ABI mismatch
# (silent stack/heap corruption).
TEST_SRCS := $(shell find $(SRC_DIR)/testing -name '*.cpp')
DEPS := $(OBJS:.o=.d) $(TEST_SRCS:$(SRC_DIR)/%.cpp=$(BUILD_DIR)/%.d) $(BUILD_DIR)/main.d $(BUILD_DIR)/server_main.d

# Targets
BIN_CLI    := leviathan
BIN_SERVER := leviathan-server
LIB_SHARED := libagent-leviathan.so
LIB_STATIC := libagent-leviathan.a

.PHONY: all lib clean run test eval eval-one test-docs install uninstall format lint watch dev all-tests smoke inkcell-lib env-check env-create help

help:
	@echo -e "$(BLUE)=========================================================================$(NC)"
	@echo -e " $(CYAN)LEVIATHAN LEVIATHAN — Production Agent Runtime & inkcell Glass$(NC)"
	@echo -e "$(BLUE)=========================================================================$(NC)"
	@echo -e "$(YELLOW)Build targets:$(NC)"
	@echo -e "  make -j all       Build leviathan CLI, server, and libraries"
	@echo -e "  make install      Install leviathan to ~/.local/bin"
	@echo -e "  make clean        Clean build directory and target binaries"
	@echo -e ""
	@echo -e "$(YELLOW)Environment & Infra:$(NC)"
	@echo -e "  make env-check    Verify infra/env/.env exists"
	@echo -e "  make env-create   Create infra/env/.env from template"
	@echo -e ""
	@echo -e "$(YELLOW)Testing:$(NC)"
	@echo -e "  make test-parser test-ui-model test-chat-scene"
	@echo -e "  make all-tests    Run all core and integration tests"
	@echo -e ""
	@echo -e "$(YELLOW)Local model:$(NC)"
	@echo -e "  make local-up     Fetch LOCAL_MODEL and serve it on 127.0.0.1:8080"
	@echo -e "  make local-down   Stop it"
	@echo -e "  make race         Compare the two context modes on it (evals/local-race)"
	@echo -e "  make race-clean   Stop everything and drop the race image"
	@echo -e "$(BLUE)=========================================================================$(NC)"

# ── Environment Management ──
env-check:
	@if [ ! -f "$(ENV_FILE)" ]; then \
		echo -e "$(RED)❌ Environment file not found: $(ENV_FILE)$(NC)"; \
		echo -e "$(YELLOW)Run 'make env-create' to initialize from template$(NC)"; \
		exit 1; \
	else \
		echo -e "$(GREEN)✅ Environment file exists: $(ENV_FILE)$(NC)"; \
	fi

env-create:
	@if [ -f "$(ENV_FILE)" ]; then \
		echo -e "$(YELLOW)⚠️  Environment file already exists: $(ENV_FILE)$(NC)"; \
	else \
		mkdir -p $$(dirname "$(ENV_FILE)"); \
		cp "$(ENV_TEMPLATE)" "$(ENV_FILE)"; \
		echo -e "$(GREEN)✅ Created $(ENV_FILE) from template$(NC)"; \
		echo -e "$(YELLOW)⚠️  Remember to add your API keys into $(ENV_FILE)$(NC)"; \
	fi

all: $(BIN_CLI) $(BIN_SERVER) lib

lib: $(LIB_SHARED) $(LIB_STATIC)

# ── CLI binary ──
inkcell-lib:
	$(if $(NO_TUI),@true,$(MAKE) -C $(INKCELL_ROOT) lib)

$(BUILD_DIR)/main.o: main.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BIN_CLI): $(OBJS) $(BUILD_DIR)/main.o | inkcell-lib
	$(CXX) $^ -o $@ $(INKCELL_LIB) $(LDFLAGS)

# ── Server binary ──
$(BUILD_DIR)/server_main.o: server_main.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BIN_SERVER): $(OBJS) $(BUILD_DIR)/server_main.o
	$(CXX) $^ -o $@ $(LDFLAGS)

# ── Library ──
$(LIB_SHARED): $(OBJS)
	$(CXX) -shared -o $@ $^ $(LDFLAGS)

$(LIB_STATIC): $(OBJS)
	ar rcs $@ $^

# ── Object compilation ──
$(BUILD_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# ── Utility ──
clean:
	rm -rf $(BUILD_DIR) $(BIN_CLI) $(BIN_SERVER) $(LIB_SHARED) $(LIB_STATIC) parser-test

-include $(DEPS)

# ── Iteration cap → <harness> tag + [LIMIT] block test ──
ITERCAP_TEST_SRC := src/testing/iteration_cap_test.cpp
ITERCAP_TEST_OBJ := $(BUILD_DIR)/testing/iteration_cap_test.o
ITERCAP_TEST_BIN := $(BUILD_DIR)/iteration-cap-test

$(ITERCAP_TEST_OBJ): $(ITERCAP_TEST_SRC) src/core/agent.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(ITERCAP_TEST_BIN): $(OBJS) $(ITERCAP_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(ITERCAP_TEST_OBJ) -o $@ $(LDFLAGS)

test-iteration-cap: $(ITERCAP_TEST_BIN)
	./$(ITERCAP_TEST_BIN)

# ── Parser unit test ──
PARSER_TEST_SRC := src/testing/parser_test.cpp
PARSER_TEST_OBJ := $(BUILD_DIR)/testing/parser_test.o
PARSER_TEST_BIN := $(BUILD_DIR)/parser-test

$(PARSER_TEST_OBJ): $(PARSER_TEST_SRC) src/protocol/parser.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(PARSER_TEST_BIN): $(OBJS) $(PARSER_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(PARSER_TEST_OBJ) -o $@ $(LDFLAGS)

test-parser: $(PARSER_TEST_BIN)
	./$(PARSER_TEST_BIN)

# ── UI model tests (timeline/adapters; no TUI rendering) ──
UI_MODEL_TEST_SRC := src/testing/ui_model_test.cpp
UI_MODEL_TEST_BIN := $(BUILD_DIR)/ui-model-test

$(UI_MODEL_TEST_BIN): $(OBJS) $(UI_MODEL_TEST_SRC) src/ui/chat/ask_dialog_model.hpp src/ui/chat/chat_blocks.hpp src/ui/chat/chat_command_catalog.hpp src/ui/chat/chat_commands.hpp src/ui/chat/chat_io.hpp src/ui/chat/prompt_history.hpp src/ui/chat/transcript_cache.hpp src/ui/model/dashboard_controller.hpp src/ui/model/dashboard_model.hpp src/ui/model/timeline_model.hpp src/ui/model/app_context.hpp src/ui/model/command_model.hpp src/ui/model/inkcell_app_model.hpp src/ui/model/navigation_model.hpp src/ui/model/adapters/protocol_to_timeline.hpp src/ui/model/adapters/agent_tree.hpp
	$(CXX) $(CXXFLAGS) $(UI_MODEL_TEST_SRC) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) -o $@ $(LDFLAGS)

test-ui-model: $(UI_MODEL_TEST_BIN)
	./$(UI_MODEL_TEST_BIN)

# ── UI view tests (fixture-only Surface rendering) ──
UI_VIEW_TEST_SRC := src/testing/ui_view_test.cpp
UI_VIEW_TEST_BIN := $(BUILD_DIR)/ui-view-test

$(UI_VIEW_TEST_BIN): $(UI_VIEW_TEST_SRC) src/ui/chat/chat_view.hpp src/ui/views/timeline_view.hpp src/ui/model/timeline_model.hpp src/ui/layout/sbtui_layout.hpp src/ui/theme/leviathan_theme.hpp
	$(CXX) $(CXXFLAGS) $(UI_VIEW_TEST_SRC) -o $@ $(LDFLAGS)

test-ui-view: $(UI_VIEW_TEST_BIN)
	./$(UI_VIEW_TEST_BIN)

FOOTER_TEST_SRC := src/testing/footer_test.cpp
FOOTER_TEST_BIN := $(BUILD_DIR)/footer-test
$(FOOTER_TEST_BIN): $(FOOTER_TEST_SRC) src/ui/chat/chat_footer.hpp src/ui/theme/leviathan_theme.hpp
	$(CXX) $(CXXFLAGS) $(FOOTER_TEST_SRC) -o $@ $(LDFLAGS)
test-footer: $(FOOTER_TEST_BIN)
	./$(FOOTER_TEST_BIN)

# Doc integrity: living docs must not reference deleted files or pin test counts.
test-docs:
	./scripts/check_docs.sh
	python3 scripts/catalog.py --check

# Rewrite the tables of manifests/CATALOG.md from the manifests.
.PHONY: catalog
catalog:
	python3 scripts/catalog.py

# Harness evals: real headless turns against a live provider with assertions.
# Assertion-based, cheap enough to run often (see evals/cases.json).
eval-compaction:
	./scripts/eval_compaction.sh

eval: $(BIN_CLI)
	./scripts/eval.sh

eval-one: $(BIN_CLI)
	./scripts/eval.sh $(CASE)

# Compaction invariant gate - context loss must stay truthful and visible.
COMPACT_TEST_BIN := $(BUILD_DIR)/compaction-test
$(COMPACT_TEST_BIN): src/testing/compaction_test.cpp src/economy/compaction.hpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDFLAGS)

test-compaction: $(COMPACT_TEST_BIN)
	./$(COMPACT_TEST_BIN)

# CLI precedence gate (P9) — provider/model resolution order.
CLI_PREC_TEST_BIN := $(BUILD_DIR)/cli-precedence-test
$(CLI_PREC_TEST_BIN): src/testing/cli_precedence_test.cpp src/cli/engine_resolve.hpp src/cli/cli_types.hpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDFLAGS)

test-cli-precedence: $(CLI_PREC_TEST_BIN)
	./$(CLI_PREC_TEST_BIN)

# Pill dock geometry gate — catches highlight/marker misalignment that
# terminal captures cannot show (colour-only differences).
PILL_TEST_BIN := $(BUILD_DIR)/pill-test
$(PILL_TEST_BIN): src/testing/pill_nav_test.cpp src/ui/components/pill_nav.hpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDFLAGS)

test-pill: $(PILL_TEST_BIN)
	./$(PILL_TEST_BIN)

# Hub, dock and Home solvers across the terminal size matrix
HISTORY_LOG_TEST_BIN := $(BUILD_DIR)/history-log-test
$(HISTORY_LOG_TEST_BIN): src/testing/history_log_test.cpp src/core/history_log.hpp src/economy/compaction.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SANITIZE) $< -o $@ $(LDFLAGS)
# The one thread boundary the chat crosses every frame: SANITIZE=-fsanitize=thread checks it.
test-history-log: $(HISTORY_LOG_TEST_BIN)
	@./$(HISTORY_LOG_TEST_BIN)
.PHONY: test-history-log

LAYOUT_TEST_BIN := $(BUILD_DIR)/layout-test
$(LAYOUT_TEST_BIN): src/testing/layout_test.cpp src/ui/layout/hub_layout.hpp src/ui/settings/layout.hpp src/ui/home/home_layout.hpp \
		src/ui/components/dock.hpp src/ui/components/help_sheet.hpp src/ui/gfx/pixel_type.hpp src/ui/theme/ink.hpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDFLAGS)

test-layout: $(LAYOUT_TEST_BIN)
	./$(LAYOUT_TEST_BIN)

REPLY_INK_TEST_BIN := $(BUILD_DIR)/reply-ink-test
$(REPLY_INK_TEST_BIN): src/testing/reply_ink_test.cpp src/ui/chat/reply_ink.hpp src/ui/theme/ink.hpp
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDFLAGS)

test-reply-ink: $(REPLY_INK_TEST_BIN)
	./$(REPLY_INK_TEST_BIN)

# Dev bench — per-frame chat draw + ctx-meter costs (not a gate)
CHAT_BENCH_SRC := src/testing/chat_draw_bench.cpp
CHAT_BENCH_BIN := $(BUILD_DIR)/chat-draw-bench
$(CHAT_BENCH_BIN): $(CHAT_BENCH_SRC) src/ui/chat/chat_view.hpp src/economy/compaction.hpp
	$(CXX) $(CXXFLAGS) $(CHAT_BENCH_SRC) -o $@ $(LDFLAGS)
chat-draw-bench: $(CHAT_BENCH_BIN)
	./$(CHAT_BENCH_BIN)

# ── Chat scene integration tests (ask bridge, slash input, cancellation) ──
CHAT_SCENE_TEST_SRC := src/testing/chat_scene_test.cpp
CHAT_SCENE_TEST_BIN := $(BUILD_DIR)/chat-scene-test

$(CHAT_SCENE_TEST_BIN): $(OBJS) $(CHAT_SCENE_TEST_SRC) src/ui/scenes/agent_scene.hpp src/ui/scenes/main_scene.hpp src/ui/model/dashboard_controller.hpp src/ui/model/dashboard_model.hpp src/ui/chat/ask_dialog_model.hpp src/ui/chat/chat_commands.hpp
	$(CXX) $(CXXFLAGS) $(CHAT_SCENE_TEST_SRC) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) -o $@ $(INKCELL_LIB) $(LDFLAGS)

test-chat-scene: $(CHAT_SCENE_TEST_BIN) | inkcell-lib
	./$(CHAT_SCENE_TEST_BIN)

# ── Parser + streaming reducer performance regression gates ──
PERF_TEST_SRC := src/testing/perf_test.cpp
PERF_TEST_BIN := $(BUILD_DIR)/perf-test

$(PERF_TEST_BIN): $(OBJS) $(PERF_TEST_SRC) src/protocol/parser.hpp src/ui/bridge/agent_bridge.hpp src/ui/model/inkcell_app_model.hpp
	$(CXX) $(CXXFLAGS) $(PERF_TEST_SRC) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) -o $@ $(INKCELL_LIB) $(LDFLAGS)

test-perf: $(PERF_TEST_BIN) | inkcell-lib
	./$(PERF_TEST_BIN)

# ── mini_yaml unit tests ──
YAML_TEST_SRC := src/testing/yaml_test.cpp
YAML_TEST_BIN := $(BUILD_DIR)/yaml-test

$(YAML_TEST_BIN): $(YAML_TEST_SRC) src/manifest/mini_yaml.hpp src/manifest/yaml_json.hpp
	$(CXX) $(CXXFLAGS) $(YAML_TEST_SRC) -o $@ -ljsoncpp

test-yaml: $(YAML_TEST_BIN)
	./$(YAML_TEST_BIN)

# ── Manifest classifier tests (ML01) ──
MCLASS_TEST_SRC := src/testing/manifest_classifier_test.cpp
MCLASS_TEST_BIN := $(BUILD_DIR)/manifest-classifier-test

$(MCLASS_TEST_BIN): $(MCLASS_TEST_SRC) src/manifest/manifest_loader.hpp src/manifest/mini_yaml.hpp
	$(CXX) $(CXXFLAGS) $(MCLASS_TEST_SRC) -o $@ $(LDFLAGS)

test-manifest-classifier: $(MCLASS_TEST_BIN)
	./$(MCLASS_TEST_BIN)

# ── Manifest semantics tests (agent.yml source-of-truth) ──
MSEM_TEST_SRC := src/testing/manifest_semantics_test.cpp
MSEM_TEST_OBJ := $(BUILD_DIR)/testing/manifest_semantics_test.o
MSEM_TEST_BIN := $(BUILD_DIR)/manifest-semantics-test

$(MSEM_TEST_OBJ): $(MSEM_TEST_SRC) src/manifest/manifest_loader.hpp src/core/agent.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(MSEM_TEST_BIN): $(OBJS) $(MSEM_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(MSEM_TEST_OBJ) -o $@ $(LDFLAGS)

test-manifest-semantics: $(MSEM_TEST_BIN)
	./$(MSEM_TEST_BIN)

# ── Recursive autoload tests (MA01) ──
AUTOLOAD_TEST_SRC := src/testing/autoload_test.cpp
AUTOLOAD_TEST_OBJ := $(BUILD_DIR)/testing/autoload_test.o
AUTOLOAD_TEST_BIN := $(BUILD_DIR)/autoload-test

$(AUTOLOAD_TEST_OBJ): $(AUTOLOAD_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(AUTOLOAD_TEST_BIN): $(OBJS) $(AUTOLOAD_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(AUTOLOAD_TEST_OBJ) -o $@ $(LDFLAGS)

test-autoload: $(AUTOLOAD_TEST_BIN)
	./$(AUTOLOAD_TEST_BIN)

# ── Context manager tests (pin / peek / unpin) ──
CTX_TEST_SRC := src/testing/context_test.cpp
CTX_TEST_OBJ := $(BUILD_DIR)/testing/context_test.o
CTX_TEST_BIN := $(BUILD_DIR)/context-test

$(CTX_TEST_OBJ): $(CTX_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(CTX_TEST_BIN): $(OBJS) $(CTX_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(CTX_TEST_OBJ) -o $@ $(LDFLAGS)

test-context: $(CTX_TEST_BIN)
	./$(CTX_TEST_BIN)

# ── Sub-agent delegation tests (fleet list + per-spawn engine override) ──
DELEG_TEST_SRC := src/testing/delegate_test.cpp
DELEG_TEST_OBJ := $(BUILD_DIR)/testing/delegate_test.o
DELEG_TEST_BIN := $(BUILD_DIR)/delegate-test

$(DELEG_TEST_OBJ): $(DELEG_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(DELEG_TEST_BIN): $(OBJS) $(DELEG_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(DELEG_TEST_OBJ) -o $@ $(LDFLAGS)

test-delegate: $(DELEG_TEST_BIN)
	./$(DELEG_TEST_BIN)

# ── Prompt-history per-workspace tests ──
PHIST_TEST_SRC := src/testing/prompt_history_test.cpp
PHIST_TEST_OBJ := $(BUILD_DIR)/testing/prompt_history_test.o
PHIST_TEST_BIN := $(BUILD_DIR)/prompt-history-test

$(PHIST_TEST_OBJ): $(PHIST_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(PHIST_TEST_BIN): $(OBJS) $(PHIST_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(PHIST_TEST_OBJ) -o $@ $(LDFLAGS)

test-prompt-history: $(PHIST_TEST_BIN)
	./$(PHIST_TEST_BIN)

# ── Markdown span backend tests ──
MDSPANS_TEST_SRC := src/testing/markdown_spans_test.cpp
MDSPANS_TEST_OBJ := $(BUILD_DIR)/testing/markdown_spans_test.o
MDSPANS_TEST_BIN := $(BUILD_DIR)/markdown-spans-test

$(MDSPANS_TEST_OBJ): $(MDSPANS_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(MDSPANS_TEST_BIN): $(OBJS) $(MDSPANS_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(MDSPANS_TEST_OBJ) -o $@ $(LDFLAGS)

test-markdown: $(MDSPANS_TEST_BIN)
	./$(MDSPANS_TEST_BIN)


# ── Session round-trip tests (AC14/04/17/18) ──
SESS_TEST_SRC := src/testing/session_test.cpp
SESS_TEST_OBJ := $(BUILD_DIR)/testing/session_test.o
SESS_TEST_BIN := $(BUILD_DIR)/session-test

$(SESS_TEST_OBJ): $(SESS_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(SESS_TEST_BIN): $(OBJS) $(SESS_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(SESS_TEST_OBJ) -o $@ $(LDFLAGS)

test-session: $(SESS_TEST_BIN)
	./$(SESS_TEST_BIN)

# ── Lazy-arm session-id test (vet-fix) ──
LAZY_SESSION_TEST_SRC := src/testing/lazy_session_test.cpp
LAZY_SESSION_TEST_OBJ := $(BUILD_DIR)/testing/lazy_session_test.o
LAZY_SESSION_TEST_BIN := $(BUILD_DIR)/lazy-session-test

$(LAZY_SESSION_TEST_OBJ): $(LAZY_SESSION_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LAZY_SESSION_TEST_BIN): $(OBJS) $(LAZY_SESSION_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(LAZY_SESSION_TEST_OBJ) -o $@ $(LDFLAGS)

test-lazy-session: $(LAZY_SESSION_TEST_BIN)
	./$(LAZY_SESSION_TEST_BIN)

# ── Protocol event diff (RETRY OOB regression) ──
# Header-only under test; no Agent/libcurl objects required.
PROTOCOL_DIFF_TEST_SRC := src/testing/protocol_event_diff_test.cpp
PROTOCOL_DIFF_TEST_OBJ := $(BUILD_DIR)/testing/protocol_event_diff_test.o
PROTOCOL_DIFF_TEST_BIN := $(BUILD_DIR)/protocol-event-diff-test

$(PROTOCOL_DIFF_TEST_OBJ): $(PROTOCOL_DIFF_TEST_SRC) src/ui/model/protocol_event_diff.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(PROTOCOL_DIFF_TEST_BIN): $(PROTOCOL_DIFF_TEST_OBJ)
	$(CXX) $(PROTOCOL_DIFF_TEST_OBJ) -o $@ $(LDFLAGS)

test-protocol-event-diff: $(PROTOCOL_DIFF_TEST_BIN)
	./$(PROTOCOL_DIFF_TEST_BIN)

# ── Session seed + final-response round-trip ──
SESSION_ROUNDTRIP_TEST_SRC := src/testing/session_roundtrip_test.cpp
SESSION_ROUNDTRIP_TEST_OBJ := $(BUILD_DIR)/testing/session_roundtrip_test.o
SESSION_ROUNDTRIP_TEST_BIN := $(BUILD_DIR)/session-roundtrip-test

$(SESSION_ROUNDTRIP_TEST_OBJ): $(SESSION_ROUNDTRIP_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(SESSION_ROUNDTRIP_TEST_BIN): $(OBJS) $(SESSION_ROUNDTRIP_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(SESSION_ROUNDTRIP_TEST_OBJ) -o $@ $(LDFLAGS)

test-session-roundtrip: $(SESSION_ROUNDTRIP_TEST_BIN)
	./$(SESSION_ROUNDTRIP_TEST_BIN)

# ── UI timeline serialize/deserialize (live ↔ resume parity) ──
UI_TIMELINE_TEST_SRC := src/testing/ui_timeline_test.cpp
UI_TIMELINE_TEST_OBJ := $(BUILD_DIR)/testing/ui_timeline_test.o
UI_TIMELINE_TEST_BIN := $(BUILD_DIR)/ui-timeline-test

$(UI_TIMELINE_TEST_OBJ): $(UI_TIMELINE_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(UI_TIMELINE_TEST_BIN): $(OBJS) $(UI_TIMELINE_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(UI_TIMELINE_TEST_OBJ) -o $@ $(LDFLAGS)

test-ui-timeline: $(UI_TIMELINE_TEST_BIN)
	./$(UI_TIMELINE_TEST_BIN)

# ── SessionController foundation (SessionRef, mutex, async timeline, fork) ──
SESSION_CTL_TEST_SRC := src/testing/session_controller_test.cpp
SESSION_CTL_TEST_OBJ := $(BUILD_DIR)/testing/session_controller_test.o
SESSION_CTL_TEST_BIN := $(BUILD_DIR)/session-controller-test

$(SESSION_CTL_TEST_OBJ): $(SESSION_CTL_TEST_SRC) src/session/controller.hpp src/session/manager.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(SESSION_CTL_TEST_BIN): $(OBJS) $(SESSION_CTL_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(SESSION_CTL_TEST_OBJ) -o $@ $(LDFLAGS)

test-session-controller: $(SESSION_CTL_TEST_BIN)
	./$(SESSION_CTL_TEST_BIN)

# ── Run-epoch stream isolation (no stream-into-stale-event) ──
RUN_EPOCH_TEST_SRC := src/testing/run_epoch_test.cpp
RUN_EPOCH_TEST_OBJ := $(BUILD_DIR)/testing/run_epoch_test.o
RUN_EPOCH_TEST_BIN := $(BUILD_DIR)/run-epoch-test

$(RUN_EPOCH_TEST_OBJ): $(RUN_EPOCH_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(RUN_EPOCH_TEST_BIN): $(OBJS) $(RUN_EPOCH_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(RUN_EPOCH_TEST_OBJ) -o $@ $(LDFLAGS)

test-run-epoch: $(RUN_EPOCH_TEST_BIN)
	./$(RUN_EPOCH_TEST_BIN)

# ── Live ↔ resume parity (ui_timeline) ──
LIVE_RESUME_TEST_SRC := src/testing/live_resume_parity_test.cpp
LIVE_RESUME_TEST_OBJ := $(BUILD_DIR)/testing/live_resume_parity_test.o
LIVE_RESUME_TEST_BIN := $(BUILD_DIR)/live-resume-parity-test

$(LIVE_RESUME_TEST_OBJ): $(LIVE_RESUME_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LIVE_RESUME_TEST_BIN): $(OBJS) $(LIVE_RESUME_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(LIVE_RESUME_TEST_OBJ) -o $@ $(LDFLAGS)

test-live-resume-parity: $(LIVE_RESUME_TEST_BIN)
	./$(LIVE_RESUME_TEST_BIN)

# ── Protocol noise filter (orphan closes / result echo) ──
PROTOCOL_NOISE_TEST_SRC := src/testing/protocol_noise_test.cpp
PROTOCOL_NOISE_TEST_OBJ := $(BUILD_DIR)/testing/protocol_noise_test.o
PROTOCOL_NOISE_TEST_BIN := $(BUILD_DIR)/protocol-noise-test

$(PROTOCOL_NOISE_TEST_OBJ): $(PROTOCOL_NOISE_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(PROTOCOL_NOISE_TEST_BIN): $(PROTOCOL_NOISE_TEST_OBJ)
	$(CXX) $(PROTOCOL_NOISE_TEST_OBJ) -o $@ $(LDFLAGS)

test-protocol-noise: $(PROTOCOL_NOISE_TEST_BIN)
	./$(PROTOCOL_NOISE_TEST_BIN)

# ── Session-load backfill test (vet-fix) ──
LOAD_BACKFILL_TEST_SRC := src/testing/load_backfill_test.cpp
LOAD_BACKFILL_TEST_OBJ := $(BUILD_DIR)/testing/load_backfill_test.o
LOAD_BACKFILL_TEST_BIN := $(BUILD_DIR)/load-backfill-test

$(LOAD_BACKFILL_TEST_OBJ): $(LOAD_BACKFILL_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(LOAD_BACKFILL_TEST_BIN): $(OBJS) $(LOAD_BACKFILL_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(LOAD_BACKFILL_TEST_OBJ) -o $@ $(LDFLAGS)

test-load-backfill: $(LOAD_BACKFILL_TEST_BIN)
	./$(LOAD_BACKFILL_TEST_BIN)

# ── Completion policy (bare/non-final recover + promote) ──
COMPLETION_POLICY_TEST_SRC := src/testing/completion_policy_test.cpp
COMPLETION_POLICY_TEST_OBJ := $(BUILD_DIR)/testing/completion_policy_test.o
COMPLETION_POLICY_TEST_BIN := $(BUILD_DIR)/completion-policy-test

$(COMPLETION_POLICY_TEST_OBJ): $(COMPLETION_POLICY_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(COMPLETION_POLICY_TEST_BIN): $(OBJS) $(COMPLETION_POLICY_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(COMPLETION_POLICY_TEST_OBJ) -o $@ $(LDFLAGS)

test-completion-policy: $(COMPLETION_POLICY_TEST_BIN)
	./$(COMPLETION_POLICY_TEST_BIN)

# ── Thought integrity (chunked streaming, adjacent thoughts) ──
THOUGHT_INTEGRITY_TEST_SRC := src/testing/thought_integrity_test.cpp
THOUGHT_INTEGRITY_TEST_OBJ := $(BUILD_DIR)/testing/thought_integrity_test.o
THOUGHT_INTEGRITY_TEST_BIN := $(BUILD_DIR)/thought-integrity-test

$(THOUGHT_INTEGRITY_TEST_OBJ): $(THOUGHT_INTEGRITY_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(THOUGHT_INTEGRITY_TEST_BIN): $(OBJS) $(THOUGHT_INTEGRITY_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(THOUGHT_INTEGRITY_TEST_OBJ) -o $@ $(LDFLAGS)

test-thought-integrity: $(THOUGHT_INTEGRITY_TEST_BIN)
	./$(THOUGHT_INTEGRITY_TEST_BIN)

# ── Generation cut after completed action batch (leftover thinking) ──
GENERATION_CUT_TEST_SRC := src/testing/generation_cut_test.cpp
GENERATION_CUT_TEST_OBJ := $(BUILD_DIR)/testing/generation_cut_test.o
GENERATION_CUT_TEST_BIN := $(BUILD_DIR)/generation-cut-test

$(GENERATION_CUT_TEST_OBJ): $(GENERATION_CUT_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(GENERATION_CUT_TEST_BIN): $(OBJS) $(GENERATION_CUT_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(GENERATION_CUT_TEST_OBJ) -o $@ $(LDFLAGS)

test-generation-cut: $(GENERATION_CUT_TEST_BIN)
	./$(GENERATION_CUT_TEST_BIN)

# ── Manifest catalog / hub discovery ──
MANIFEST_CATALOG_TEST_SRC := src/testing/manifest_catalog_test.cpp
MANIFEST_CATALOG_TEST_BIN := $(BUILD_DIR)/manifest-catalog-test

$(MANIFEST_CATALOG_TEST_BIN): $(OBJS) $(MANIFEST_CATALOG_TEST_SRC) src/manifest/agent_catalog.hpp
	$(CXX) $(CXXFLAGS) $(MANIFEST_CATALOG_TEST_SRC) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) -o $@ $(LDFLAGS)

test-manifest-catalog: $(MANIFEST_CATALOG_TEST_BIN)
	./$(MANIFEST_CATALOG_TEST_BIN)

# ── Sandbox + context_* integration tests (SB02/SB07/BT04) ──
SBOX_TEST_SRC := src/testing/sandbox_context_test.cpp
SBOX_TEST_OBJ := $(BUILD_DIR)/testing/sandbox_context_test.o
SBOX_TEST_BIN := $(BUILD_DIR)/sandbox-context-test

$(SBOX_TEST_OBJ): $(SBOX_TEST_SRC)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(SBOX_TEST_BIN): $(OBJS) $(SBOX_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(SBOX_TEST_OBJ) -o $@ $(LDFLAGS)

test-sandbox-context: $(SBOX_TEST_BIN)
	./$(SBOX_TEST_BIN)

# ── Protocol test runner ──
PROTOCOL_TEST_SRC := src/testing/protocol_test.cpp
PROTOCOL_TEST_OBJ := $(BUILD_DIR)/testing/protocol_test.o
PROTOCOL_TEST_BIN := $(BUILD_DIR)/protocol-test

$(PROTOCOL_TEST_OBJ): $(PROTOCOL_TEST_SRC) src/protocol/parser.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(PROTOCOL_TEST_BIN): $(OBJS) $(PROTOCOL_TEST_OBJ)
	$(CXX) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) $(PROTOCOL_TEST_OBJ) -o $@ $(LDFLAGS)

test-protocol: $(PROTOCOL_TEST_BIN)
	./$(PROTOCOL_TEST_BIN)

test-protocol-list: $(PROTOCOL_TEST_BIN)
	./$(PROTOCOL_TEST_BIN) --list

# ── Workflow engine tests ──
WORKFLOW_ENGINE_TEST_SRC := src/testing/workflow_engine_test.cpp
WORKFLOW_ENGINE_TEST_BIN := $(BUILD_DIR)/workflow-engine-test

WORKFLOW_ENGINE_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(wildcard src/workflows/*.cpp))

$(WORKFLOW_ENGINE_TEST_BIN): $(WORKFLOW_ENGINE_TEST_SRC) $(WORKFLOW_ENGINE_OBJS) $(wildcard src/workflows/*.hpp)
	$(CXX) $(CXXFLAGS) $(WORKFLOW_ENGINE_TEST_SRC) $(WORKFLOW_ENGINE_OBJS) -o $@ $(LDFLAGS)

test-workflows: $(WORKFLOW_ENGINE_TEST_BIN)
	./$(WORKFLOW_ENGINE_TEST_BIN)

# Feed manifest tests
FEED_MANIFEST_TEST_SRC = src/testing/feed_manifest_runner.cpp
FEED_MANIFEST_TEST_BIN = $(BUILD_DIR)/feed-manifest-test

$(FEED_MANIFEST_TEST_BIN): $(OBJS) $(FEED_MANIFEST_TEST_SRC)
	$(CXX) $(CXXFLAGS) $(FEED_MANIFEST_TEST_SRC) $(OBJS) -o $@ $(LDFLAGS)

test-feeds: $(FEED_MANIFEST_TEST_BIN)
	@./$(FEED_MANIFEST_TEST_BIN)

# Docker relic dispatcher tests
DOCKER_RELIC_TEST_SRC = src/testing/docker_relic_runner.cpp
DOCKER_RELIC_TEST_BIN = $(BUILD_DIR)/docker-relic-test

$(DOCKER_RELIC_TEST_BIN): $(DOCKER_RELIC_TEST_SRC) src/testing/docker_relic_test.hpp $(wildcard src/relics/*.hpp src/manifest/*yaml*.hpp) build/src/utils/process.o
	$(CXX) $(CXXFLAGS) $(DOCKER_RELIC_TEST_SRC) build/src/utils/process.o -o $@ $(LDFLAGS)

test-relics: $(DOCKER_RELIC_TEST_BIN)
	@./$(DOCKER_RELIC_TEST_BIN)

# call-tool helper for feed scripts
CALL_TOOL_BIN = $(BUILD_DIR)/call-tool
$(CALL_TOOL_BIN): src/tools/call_tool.cpp $(OBJS)
	$(CXX) $(CXXFLAGS) src/tools/call_tool.cpp $(OBJS) -o $@ $(LDFLAGS)

# ask_tool built-in test
ASK_CARDS_TEST_SRC = src/testing/ask_tool_test.cpp
ASK_CARDS_TEST_BIN = $(BUILD_DIR)/ask-tool-test
$(ASK_CARDS_TEST_BIN): $(ASK_CARDS_TEST_SRC) $(OBJS)
	$(CXX) $(CXXFLAGS) $(ASK_CARDS_TEST_SRC) $(OBJS) -o $@ $(LDFLAGS)
test-ask-cards: $(ASK_CARDS_TEST_BIN)
	@./$(ASK_CARDS_TEST_BIN)

# ask card (keys, layout, queue) and the chat cards of the other builtins
TOOL_CARDS_TEST_BIN := $(BUILD_DIR)/tool-cards-test
$(TOOL_CARDS_TEST_BIN): src/testing/tool_cards_test.cpp src/tools/ask_protocol.hpp src/ui/chat/ask_card.hpp src/ui/chat/ask_dialog_model.hpp src/ui/model/tool_cards.hpp src/ui/model/card_actions.hpp src/ui/chat/card_menu.hpp src/ui/chat/artifact_browser.hpp src/ui/bridge/agent_bridge.hpp
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDFLAGS)
test-tool-cards: $(TOOL_CARDS_TEST_BIN)
	@./$(TOOL_CARDS_TEST_BIN)

# every builtin tool, called with good, near-miss and bad input
BUILTINS_TEST_BIN := $(BUILD_DIR)/builtins-test
$(BUILTINS_TEST_BIN): src/testing/builtins_test.cpp $(OBJS)
	$(CXX) $(CXXFLAGS) $< $(OBJS) -o $@ $(LDFLAGS)
test-builtins: $(BUILTINS_TEST_BIN)
	@./$(BUILTINS_TEST_BIN)

# native squeezer builtin — FAIL if bare name is unknown
SQUEEZER_TEST_SRC = src/testing/squeezer_test.cpp
SQUEEZER_TEST_BIN = $(BUILD_DIR)/squeezer-test
$(SQUEEZER_TEST_BIN): $(SQUEEZER_TEST_SRC) $(OBJS)
	$(CXX) $(CXXFLAGS) $(SQUEEZER_TEST_SRC) $(OBJS) -o $@ $(LDFLAGS)
test-squeezer: $(SQUEEZER_TEST_BIN)
	@./$(SQUEEZER_TEST_BIN)

# native tree builtin — FAIL if bare name is unknown (dump 1787595442342)
TREE_TEST_SRC = src/testing/tree_test.cpp
TREE_TEST_BIN = $(BUILD_DIR)/tree-test
$(TREE_TEST_BIN): $(TREE_TEST_SRC) $(OBJS)
	$(CXX) $(CXXFLAGS) $(TREE_TEST_SRC) $(OBJS) -o $@ $(LDFLAGS)
test-tree: $(TREE_TEST_BIN)
	@./$(TREE_TEST_BIN)

LIST_TEST_SRC = src/testing/list_test.cpp
LIST_TEST_BIN = $(BUILD_DIR)/list-test
$(LIST_TEST_BIN): $(LIST_TEST_SRC) $(OBJS)
	$(CXX) $(CXXFLAGS) $(LIST_TEST_SRC) $(OBJS) -o $@ $(LDFLAGS)
test-list: $(LIST_TEST_BIN)
	@./$(LIST_TEST_BIN)

AUTH_OBJS = $(BUILD_DIR)/src/auth/auth_http.o $(BUILD_DIR)/src/auth/auth_store.o $(BUILD_DIR)/src/auth/auth_login.o

# Provider model metadata tests
PROVIDER_MODEL_INFO_TEST_SRC = src/testing/provider_model_info_test.cpp
PROVIDER_MODEL_INFO_TEST_BIN = $(BUILD_DIR)/provider-model-info-test
$(PROVIDER_MODEL_INFO_TEST_BIN): $(PROVIDER_MODEL_INFO_TEST_SRC) $(BUILD_DIR)/src/providers/generic_openai.o $(AUTH_OBJS)
	$(CXX) $(CXXFLAGS) $(PROVIDER_MODEL_INFO_TEST_SRC) $(BUILD_DIR)/src/providers/generic_openai.o $(AUTH_OBJS) -o $@ $(LDFLAGS)

test-provider-model-info: $(PROVIDER_MODEL_INFO_TEST_BIN)
	@./$(PROVIDER_MODEL_INFO_TEST_BIN)

# Provider wire tests: GenericOpenAIClient vs in-process fake SSE server
PROVIDER_WIRE_TEST_SRC = src/testing/provider_wire_test.cpp
PROVIDER_WIRE_TEST_BIN = $(BUILD_DIR)/provider-wire-test
$(PROVIDER_WIRE_TEST_BIN): $(PROVIDER_WIRE_TEST_SRC) src/testing/fake_http_server.hpp $(BUILD_DIR)/src/providers/generic_openai.o $(AUTH_OBJS) src/providers/generic_openai.hpp src/core/provider.hpp
	$(CXX) $(CXXFLAGS) $(PROVIDER_WIRE_TEST_SRC) $(BUILD_DIR)/src/providers/generic_openai.o $(AUTH_OBJS) -o $@ $(LDFLAGS)

test-provider-wire: $(PROVIDER_WIRE_TEST_BIN)
	@./$(PROVIDER_WIRE_TEST_BIN)

# Signing in, renewing and signing out, against a fake sign-in server
LOGIN_TEST_SRC = src/testing/login_test.cpp
LOGIN_TEST_BIN = $(BUILD_DIR)/login-test
$(LOGIN_TEST_BIN): $(LOGIN_TEST_SRC) src/testing/fake_http_server.hpp $(BUILD_DIR)/src/providers/generic_openai.o $(AUTH_OBJS)
	$(CXX) $(CXXFLAGS) $(LOGIN_TEST_SRC) $(BUILD_DIR)/src/providers/generic_openai.o $(AUTH_OBJS) -o $@ $(LDFLAGS)

test-login: $(LOGIN_TEST_BIN)
	@./$(LOGIN_TEST_BIN)

# ── ScriptedProvider — test-only queue-driven ILlmProvider fake ──────────────
# Enabler for the sub-agent test phase: lets a test script the exact protocol
# responses the parent and child agents emit, so we can drive real
# <action type="agent"> delegation, tool calls, multi-turn flows, and edge
# cases without touching the network. Header-only — no .o to link.
SCRIPTED_PROVIDER_TEST_SRC := src/testing/scripted_provider_test.cpp
SCRIPTED_PROVIDER_TEST_BIN := $(BUILD_DIR)/scripted-provider-test

$(SCRIPTED_PROVIDER_TEST_BIN): $(SCRIPTED_PROVIDER_TEST_SRC) src/testing/scripted_provider.hpp
	$(CXX) $(CXXFLAGS) $(SCRIPTED_PROVIDER_TEST_SRC) -o $@ $(LDFLAGS)

test-scripted-provider: $(SCRIPTED_PROVIDER_TEST_BIN)
	@./$(SCRIPTED_PROVIDER_TEST_BIN)

# ── Live smoke: real-model mid-low live test against opencode-go ───────────
# Runs leviathan against a real LLM on the opencode-go router and asserts
# the rendered chat surface contains the expected response + header. Catches
# what offline tests cannot: real provider HTTP, real streaming, real
# protocol shape. Graceful skip when OPENCODE_API_KEY is unset (live tests
# are opt-in; never breaks keyless/CI runs).
LIVE_SMOKE_BIN ?= $(BIN_CLI)
LIVE_SMOKE_MODEL ?= deepseek-v4-flash
LIVE_SMOKE_TIMEOUT ?= 90

live-smoke: $(LIVE_SMOKE_BIN)
	@bash tests/live_smoke.sh $(LIVE_SMOKE_BIN) $(LIVE_SMOKE_MODEL) $(LIVE_SMOKE_TIMEOUT)

run: $(BIN_CLI)
	./$(BIN_CLI)

run-server: $(BIN_SERVER)
	./$(BIN_SERVER)

test: $(BIN_CLI)
	@echo "=== Smoke test: provider listing ==="
	./$(BIN_CLI) list --providers
	@echo "=== Smoke test: help ==="
	./$(BIN_CLI) --help
	@echo "=== Smoke test: version ==="
	./$(BIN_CLI) version

# ── Prompt tuning ──
SUITE ?= basic-protocol
tune-prompt: $(BIN_CLI)
	@tests/prompt-tests/tune tests/prompt-tests/suites/$(SUITE).yml $(ARGS)

tune-diff:
	@tests/prompt-tests/tune tests/prompt-tests/suites/$(SUITE).yml --diff

tune-cat:
	@tests/prompt-tests/tune tests/prompt-tests/suites/$(SUITE).yml --cat

# ── Sandbox policy tests ──
POLICY_TEST_SRC = tests/policy_test.cpp
POLICY_TEST_BIN = $(BUILD_DIR)/policy-test
# Depends on the sandbox headers it tests (header-only), and links jsoncpp
# via LDFLAGS: without both, a stale binary hid a fresh-build link failure.
$(POLICY_TEST_BIN): $(POLICY_TEST_SRC) $(wildcard src/sandbox/*.hpp)
	$(CXX) $(CXXFLAGS) -Isrc -Isrc/sandbox $(POLICY_TEST_SRC) -o $@ $(LDFLAGS)
test-policy: $(POLICY_TEST_BIN)
	@./$(POLICY_TEST_BIN)

# ── UI architecture gate: src/ui must stay independent of src/tui (removed). ──
.PHONY: ui-arch-smoke
test-ui-architecture: $(BIN_CLI)
	@bash tests/ui_architecture_smoke.sh

# ── Install / Uninstall ──
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin

install: $(BIN_CLI)
	@mkdir -p $(DESTDIR)$(BINDIR)
	install -m 755 $(BIN_CLI) $(DESTDIR)$(BINDIR)/$(BIN_CLI)
	@echo "✓ installed $(BIN_CLI) → $(DESTDIR)$(BINDIR)/$(BIN_CLI)"
	@if [ -f $(BIN_SERVER) ]; then install -m 755 $(BIN_SERVER) $(DESTDIR)$(BINDIR)/$(BIN_SERVER); echo "✓ installed $(BIN_SERVER) → $(DESTDIR)$(BINDIR)/$(BIN_SERVER)"; fi
	@if [ -f share/applications/leviathan.desktop ]; then \
	  mkdir -p $(HOME)/.local/share/applications; \
	  install -m 644 share/applications/leviathan.desktop $(HOME)/.local/share/applications/leviathan.desktop; \
	  echo "✓ desktop entry → ~/.local/share/applications/leviathan.desktop"; \
	fi
	@mkdir -p $(HOME)/.local/share/leviathan; \
	if [ ! -e $(HOME)/.local/share/leviathan/manifests ]; then \
	  ln -sfn "$(CURDIR)/manifests" $(HOME)/.local/share/leviathan/manifests; \
	  echo "✓ manifests linked → $(HOME)/.local/share/leviathan/manifests"; \
	fi

reinstall: install
	@echo "✓ reinstalled"

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(BIN_CLI)
	rm -f $(DESTDIR)$(BINDIR)/$(BIN_SERVER)
	@echo "✓ uninstalled from $(DESTDIR)$(BINDIR)"

# ── Code quality ──
format:
	@which clang-format >/dev/null 2>&1 || { echo "clang-format not found — install with: sudo pacman -S clang"; exit 1; }
	find src main.cpp server_main.cpp -name '*.cpp' -o -name '*.hpp' | xargs clang-format -i -style=file 2>/dev/null
	@echo "✓ formatted"

lint:
	@which clang-tidy >/dev/null 2>&1 || { echo "clang-tidy not found — install with: sudo pacman -S clang"; exit 1; }
	find src -name '*.cpp' ! -path '*/testing/*' | xargs clang-tidy -p build --quiet 2>/dev/null || true
	@echo "✓ lint complete"

# ── Development shortcuts ──
watch:
	@which entr >/dev/null 2>&1 || { echo "entr not found — install with: sudo pacman -S entr"; exit 1; }
	find src main.cpp -name '*.cpp' -o -name '*.hpp' | entr -c make leviathan

smoke: $(BIN_CLI)
	@echo "=== smoke: version ===" && ./$(BIN_CLI) version 2>/dev/null
	@echo "=== smoke: built ===" && ls -lh $(BIN_CLI)

# Offline UI gate for inkcell product surface (no live LLM).
# ── Play: run manifest modules through the real binary with a scripted model ──
# make play                 everything this machine can run
# make play ONLY="relic: git"   cases whose id contains a word
# make play-up / play-down  PostgreSQL and Redis for the database tools
# make play-sessions        sessions in the real TUI, in tmux, with a slow model
# make play-cards           every card of the chat, by key and by mouse; ONLY=--try to use it yourself
# make play-login           /login in the real TUI, against a fake xAI; ONLY=--serve to try it yourself
# make play-relics          start the shipped relics in Docker and use them
.PHONY: play play-sessions play-cards play-login play-up play-down play-relics
play: $(BIN_CLI)
	python3 evals/play/play.py $(ONLY)
play-sessions: $(BIN_CLI)
	python3 evals/play/sessions.py $(ONLY)
play-cards: $(BIN_CLI)
	python3 evals/play/cards.py $(ONLY)
play-login: $(BIN_CLI)
	python3 evals/play/login.py $(ONLY)
play-up:
	docker compose -f evals/play/compose.yml up -d --wait
play-down:
	docker compose -f evals/play/compose.yml down
play-relics: $(BIN_CLI)
	PLAY_DOCKER=1 python3 evals/play/play.py -j 1 relic:

.PHONY: ui-smoke test-session-controller
ui-smoke: test-layout test-history-log test-reply-ink test-chat-scene test-ui-model test-session-controller
	@echo "✓ ui-smoke (layout + chat-scene + ui-model + session-controller) passed"

dev: clean all
	@$(MAKE) -s smoke
	@$(MAKE) -s test-parser
	@$(MAKE) -s test-protocol 2>/dev/null | tail -3
	@echo "✓ dev build complete"

all-tests: test-completion-policy test-yaml test-manifest-classifier test-autoload test-context test-session test-parser test-protocol test-workflows test-feeds test-policy test-provider-wire test-login ui-smoke
	@echo "✓ all tests passed"

# ── Multi-turn compliance + latency benchmark ──
BENCH_ARGS ?=
bench:
	python3 tests/bench.py $(BENCH_ARGS)

bench-smoke:
	python3 tests/bench.py --scenario smoke $(BENCH_ARGS)

bench-baseline:
	python3 tests/bench.py --baseline $(BENCH_ARGS)

bench-list:
	python3 tests/bench.py --list

# ── Local model (llama.cpp in a container) and the context race ──
LOCAL_MODELS_DIR ?= $(HOME)/.cache/leviathan/models
LOCAL_MODEL_REPO ?= unsloth/Qwen3.5-4B-GGUF
LOCAL_MODEL      ?= Qwen3.5-4B-Q4_K_M.gguf
RACE_ARGS        ?=
RACE_USER        := $(shell id -u):$(shell id -g)
RACE_COMMIT      := $(BUILD_STAMP)
LOCAL_COMPOSE    := docker compose -f infra/docker-compose.yml

$(LOCAL_MODELS_DIR)/$(LOCAL_MODEL):
	@mkdir -p $(@D)
	curl -fL -C - --retry 5 -o $@.part https://huggingface.co/$(LOCAL_MODEL_REPO)/resolve/main/$(LOCAL_MODEL)
	mv $@.part $@

local-up: $(LOCAL_MODELS_DIR)/$(LOCAL_MODEL)
	$(LOCAL_COMPOSE) --profile local-inference up -d --wait llamacpp

local-down:
	$(LOCAL_COMPOSE) --profile local-inference --profile race down

# RACE_ARGS="--repeats 1 --tasks bugs" for a short one; see evals/local-race/README.md
race: $(LOCAL_MODELS_DIR)/$(LOCAL_MODEL)
	@mkdir -p runs
	$(LOCAL_COMPOSE) --profile race build race
	$(LOCAL_COMPOSE) --profile race run --rm race run $(RACE_ARGS)

race-clean: local-down
	docker image rm -f leviathan-race
	@echo "Weights stay in $(LOCAL_MODELS_DIR), results in runs/local-race"

.PHONY: local-up local-down race race-clean

# ── Self-evolving agent loop ──
EVOLVE_ARGS ?=
evolve: $(BIN_CLI)
	python3 tests/self-evolve/runner.py $(EVOLVE_ARGS)

evolve-task: $(BIN_CLI)
	python3 tests/self-evolve/runner.py --task-only $(EVOLVE_ARGS)

evolve-cheap: $(BIN_CLI)
	python3 tests/self-evolve/runner.py --model deepseek-chat --provider deepseek $(EVOLVE_ARGS)

# ── Tool scene tests (schema form + keymap render smoke) ──
TOOL_SCENE_TEST_SRC := src/testing/tool_scene_test.cpp
TOOL_SCENE_TEST_BIN := $(BUILD_DIR)/tool-scene-test

$(TOOL_SCENE_TEST_BIN): $(OBJS) $(TOOL_SCENE_TEST_SRC) src/ui/scenes/tool_scene.hpp
	$(CXX) $(CXXFLAGS) $(TOOL_SCENE_TEST_SRC) $(filter-out $(BUILD_DIR)/main.o,$(OBJS)) -o $@ $(INKCELL_LIB) $(LDFLAGS)

test-tool-scene: $(TOOL_SCENE_TEST_BIN) | inkcell-lib
	./$(TOOL_SCENE_TEST_BIN)
