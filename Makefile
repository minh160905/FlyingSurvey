CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic
GCOV ?= gcov
BIN_DIR ?= bin
OBJ_DIR ?= build/obj
REPORTS ?= reports/coverage
COV_BUILD := build/coverage

COMMON := src/common/frame.c src/common/protocol.c
SERVER := $(wildcard src/server/*.c) $(COMMON)
SIMULATOR := $(wildcard src/simulator/*.c) $(COMMON)
CLIENT := $(wildcard src/client/*.c) $(COMMON)
APP_SOURCES := $(sort $(SERVER) $(SIMULATOR) $(CLIENT))
SERVER_OBJECTS := $(addprefix $(OBJ_DIR)/,$(SERVER:.c=.o))
CLIENT_OBJECTS := $(addprefix $(OBJ_DIR)/,$(CLIENT:.c=.o))
SIMULATOR_OBJECTS := $(addprefix $(OBJ_DIR)/,$(SIMULATOR:.c=.o))
CLIENT_LIB_OBJECTS := $(filter-out $(OBJ_DIR)/src/client/main.o,$(CLIENT_OBJECTS))

UNIT_NAMES := frame protocol account_service account_tcp session devices schedule router \
              survey_tcp telemetry sim_agent client_codec client_transport client_app survey_db
UNIT_BINS := $(addprefix $(BIN_DIR)/test_,$(UNIT_NAMES))
INTEGRATION_BINS := $(BIN_DIR)/test_flow $(BIN_DIR)/test_integration_auth $(BIN_DIR)/test_integration_survey
SERVER_LIBS := -lsqlite3 -lcrypto
MATH_LIBS := -lm
THREAD_LIBS := -lpthread

.PHONY: all clean test test-c test-frame test-accounts test-flow smoke \
        test-auth test-survey load-test coverage-build coverage-c
all: $(BIN_DIR)/server $(BIN_DIR)/client $(BIN_DIR)/simulator

$(BIN_DIR)/embed_sql: $(OBJ_DIR)/tools/embed_sql.o
	mkdir -p $(@D)
	$(CC) $(LDFLAGS) $(COVERAGE_FLAGS) -o $@ $<

$(BIN_DIR)/server: $(SERVER_OBJECTS)
$(BIN_DIR)/client: $(CLIENT_OBJECTS)
$(BIN_DIR)/simulator: $(SIMULATOR_OBJECTS)
$(BIN_DIR)/server_short_write: $(filter-out $(OBJ_DIR)/src/server/main.o,$(SERVER_OBJECTS))
$(BIN_DIR)/server_short_write: $(OBJ_DIR)/tests/helpers/server_short_write.o $(OBJ_DIR)/tests/helpers/short_write.o
$(BIN_DIR)/test_flow: $(OBJ_DIR)/tests/integration/test_flow.o
$(BIN_DIR)/test_integration_auth: $(OBJ_DIR)/tests/integration/test_integration_auth.o $(addprefix $(OBJ_DIR)/src/client/,codec.o transport.o) $(addprefix $(OBJ_DIR)/,$(COMMON:.c=.o))
$(BIN_DIR)/test_integration_survey: $(OBJ_DIR)/tests/integration/test_integration_survey.o $(addprefix $(OBJ_DIR)/src/client/,codec.o transport.o) $(addprefix $(OBJ_DIR)/,$(COMMON:.c=.o))
$(BIN_DIR)/load_survey: $(OBJ_DIR)/tests/load/load_survey.o $(addprefix $(OBJ_DIR)/src/client/,codec.o transport.o) $(addprefix $(OBJ_DIR)/,$(COMMON:.c=.o))

$(BIN_DIR)/server $(BIN_DIR)/server_short_write $(BIN_DIR)/test_account_service $(BIN_DIR)/test_account_tcp $(BIN_DIR)/test_survey_tcp: private EXTRA_LIBS := $(SERVER_LIBS)
$(BIN_DIR)/test_survey_db: private EXTRA_LIBS := -lsqlite3
$(BIN_DIR)/test_client_transport $(BIN_DIR)/test_client_app: private EXTRA_LIBS := $(THREAD_LIBS)
$(BIN_DIR)/load_survey: private EXTRA_LIBS := -lsqlite3 $(THREAD_LIBS)

$(BIN_DIR)/server $(BIN_DIR)/client $(BIN_DIR)/simulator $(BIN_DIR)/server_short_write $(INTEGRATION_BINS) $(BIN_DIR)/load_survey $(UNIT_BINS):
	mkdir -p $(@D)
	$(CC) $(LDFLAGS) $(COVERAGE_FLAGS) -o $@ $^ $(EXTRA_LIBS) $(MATH_LIBS) $(LDLIBS)

$(UNIT_BINS): $(BIN_DIR)/%: $(OBJ_DIR)/tests/unit/%.o
$(BIN_DIR)/test_frame: $(OBJ_DIR)/src/common/frame.o
$(BIN_DIR)/test_protocol: $(OBJ_DIR)/src/common/protocol.o
$(BIN_DIR)/test_account_service: $(OBJ_DIR)/src/server/accounts.o
$(BIN_DIR)/test_account_tcp: $(addprefix $(OBJ_DIR)/src/server/,account_tcp.o accounts.o session.o)
$(BIN_DIR)/test_session: $(OBJ_DIR)/src/server/session.o
$(BIN_DIR)/test_devices: $(OBJ_DIR)/src/server/devices.o
$(BIN_DIR)/test_schedule: $(OBJ_DIR)/src/server/schedule.o
$(BIN_DIR)/test_router: $(OBJ_DIR)/src/server/router.o
$(BIN_DIR)/test_survey_tcp: $(filter-out $(OBJ_DIR)/src/server/main.o,$(SERVER_OBJECTS))
$(BIN_DIR)/test_telemetry: $(OBJ_DIR)/src/simulator/telemetry.o $(OBJ_DIR)/src/common/protocol.o
$(BIN_DIR)/test_sim_agent: $(addprefix $(OBJ_DIR)/src/simulator/,agent.o telemetry.o) $(addprefix $(OBJ_DIR)/,$(COMMON:.c=.o))
$(BIN_DIR)/test_client_codec: $(OBJ_DIR)/src/client/codec.o $(OBJ_DIR)/src/common/protocol.o
$(BIN_DIR)/test_client_transport: $(OBJ_DIR)/src/client/transport.o $(addprefix $(OBJ_DIR)/,$(COMMON:.c=.o))
$(BIN_DIR)/test_client_app: $(CLIENT_LIB_OBJECTS)

$(OBJ_DIR)/%.o: %.c Makefile
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(COVERAGE_FLAGS) -MMD -MP -c $< -o $@

$(OBJ_DIR)/tests/helpers/server_short_write.o: src/server/main.c Makefile
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(COVERAGE_FLAGS) -Dsend=test_short_send -MMD -MP -c $< -o $@

$(OBJ_DIR)/src/server/account_tcp.o $(OBJ_DIR)/tests/unit/test_survey_db.o: private override CPPFLAGS += -I$(OBJ_DIR)/db
$(OBJ_DIR)/src/server/account_tcp.o $(OBJ_DIR)/tests/unit/test_survey_db.o: $(OBJ_DIR)/db/schema_sql.h

$(OBJ_DIR)/db/schema_sql.h: db/schema.sql $(BIN_DIR)/embed_sql Makefile
	mkdir -p $(@D)
	./$(BIN_DIR)/embed_sql $< $@.tmp
	mv $@.tmp $@

OBJECT_SOURCES := $(APP_SOURCES) $(wildcard tests/*/*.c)
-include $(addprefix $(OBJ_DIR)/,$(OBJECT_SOURCES:.c=.d)) $(OBJ_DIR)/tests/helpers/server_short_write.d

test-frame: $(BIN_DIR)/test_frame
	./$(BIN_DIR)/test_frame

test-accounts: $(BIN_DIR)/test_account_service
	./$(BIN_DIR)/test_account_service

test-flow: all $(BIN_DIR)/test_flow $(BIN_DIR)/server_short_write
	./$(BIN_DIR)/test_flow ./$(BIN_DIR)/server ./$(BIN_DIR)/simulator
	./$(BIN_DIR)/test_flow ./$(BIN_DIR)/server_short_write ./$(BIN_DIR)/simulator

smoke: all $(BIN_DIR)/test_flow
	./$(BIN_DIR)/test_flow ./$(BIN_DIR)/server ./$(BIN_DIR)/simulator

test-auth: all $(BIN_DIR)/test_integration_auth
	./$(BIN_DIR)/test_integration_auth ./$(BIN_DIR)/server

test-survey: all $(BIN_DIR)/test_integration_survey
	./$(BIN_DIR)/test_integration_survey ./$(BIN_DIR)/server ./$(BIN_DIR)/simulator

load-test: all $(BIN_DIR)/load_survey
	./$(BIN_DIR)/load_survey --server ./$(BIN_DIR)/server --simulators 15 --clients 8 --duration 10

test-c: $(UNIT_BINS) test-flow test-auth test-survey
	@set -e; for binary in $(UNIT_BINS); do CLIENT_BIN=./$(BIN_DIR)/client ./$$binary; done

test: coverage-c

COV_MAKE := $(MAKE) BIN_DIR=$(COV_BUILD) OBJ_DIR=$(COV_BUILD)/obj \
            COVERAGE_FLAGS='-O0 -g --coverage -fprofile-abs-path -fprofile-update=atomic'

coverage-build:
	$(COV_MAKE) all

coverage-c:
	mkdir -p $(REPORTS) $(COV_BUILD)
	find $(COV_BUILD) -name '*.gcda' -type f -delete
	$(COV_MAKE) test-c
	LC_ALL=C $(GCOV) -b -n $(addprefix $(COV_BUILD)/obj/,$(APP_SOURCES:.c=.gcno)) > $(REPORTS)/c.txt.tmp
	mv $(REPORTS)/c.txt.tmp $(REPORTS)/c.txt
	cat $(REPORTS)/c.txt

clean:
	rm -rf $(BIN_DIR) build reports

# Optional GTK client. Keep headless builds independent of GTK.
.PHONY: gui test-gui
gui: $(BIN_DIR)/client-gui

GUI_CORE := $(filter-out $(OBJ_DIR)/src/client/cli.o,$(CLIENT_LIB_OBJECTS))
$(BIN_DIR)/client-gui: $(OBJ_DIR)/src/gui.o $(GUI_CORE)
$(BIN_DIR)/test_gui: $(OBJ_DIR)/tests/integration/test_gui.o $(GUI_CORE)
$(OBJ_DIR)/src/gui.o $(OBJ_DIR)/tests/integration/test_gui.o: private override CPPFLAGS += $(shell pkg-config --cflags gtk+-3.0)
$(BIN_DIR)/client-gui $(BIN_DIR)/test_gui:
	mkdir -p $(@D)
	$(CC) $(LDFLAGS) $(COVERAGE_FLAGS) -o $@ $^ $(shell pkg-config --libs gtk+-3.0) -lm

-include $(OBJ_DIR)/src/gui.d
test-gui: all gui $(BIN_DIR)/test_gui $(BIN_DIR)/seed_demo
	GDK_BACKEND=x11 timeout 90s xvfb-run -a ./$(BIN_DIR)/test_gui ./$(BIN_DIR)/server ./$(BIN_DIR)/simulator ./$(BIN_DIR)/seed_demo ./$(BIN_DIR)/client

.PHONY: demo-data test-all
demo-data: $(BIN_DIR)/seed_demo
	./$(BIN_DIR)/seed_demo demo.db

$(BIN_DIR)/seed_demo: $(OBJ_DIR)/tools/seed_demo.o $(OBJ_DIR)/src/simulator/telemetry.o \
                      $(filter-out $(OBJ_DIR)/src/server/main.o,$(SERVER_OBJECTS))
	mkdir -p $(@D)
	$(CC) $(LDFLAGS) $(COVERAGE_FLAGS) -o $@ $^ $(SERVER_LIBS) $(MATH_LIBS) $(LDLIBS)

-include $(OBJ_DIR)/tools/seed_demo.d

# The test harnesses also compile gui.c and server/main.c. Include their
# profiles, then merge by canonical path, line and branch in the reporter.
ALL_SOURCES := $(sort $(APP_SOURCES) src/gui.c tools/embed_sql.c tools/seed_demo.c)
PROFILE_SOURCES := $(ALL_SOURCES) tests/integration/test_gui.c tests/helpers/server_short_write.c
ALL_NOTES := $(addprefix $(COV_BUILD)/obj/,$(PROFILE_SOURCES:.c=.gcno))

$(COV_BUILD)/coverage_summary: tests/helpers/coverage_summary.c Makefile
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(shell pkg-config --cflags --libs glib-2.0)

test-all: $(COV_BUILD)/coverage_summary
	$(MAKE) test
	$(COV_MAKE) test-gui
	$(COV_MAKE) load-test
	./$(COV_BUILD)/embed_sql db/schema.sql $(COV_BUILD)/obj/db/schema_check.h
	cmp $(COV_BUILD)/obj/db/schema_sql.h $(COV_BUILD)/obj/db/schema_check.h
	@rc=0; GDK_BACKEND=x11 timeout 15s xvfb-run -a ./$(COV_BUILD)/client-gui --port 0 \
		2>$(COV_BUILD)/gui-invalid.log || rc=$$?; \
		test "$$rc" = 1 && grep -q '^Usage:' $(COV_BUILD)/gui-invalid.log
	LC_ALL=C $(GCOV) -t -b -c $(ALL_NOTES) > $(REPORTS)/all.gcov.tmp
	./$(COV_BUILD)/coverage_summary $(ALL_SOURCES) < $(REPORTS)/all.gcov.tmp > $(REPORTS)/all.txt.tmp
	mv $(REPORTS)/all.gcov.tmp $(REPORTS)/all.gcov
	mv $(REPORTS)/all.txt.tmp $(REPORTS)/all.txt
	cat $(REPORTS)/all.txt
