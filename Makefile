# make                 build the three programs into build/release/
# make test            unit and integration tests
# make check           everything: tests in all variants plus static analysis
# VARIANT=release|asan|tsan selects the build used by "make" and "make test"

CC      ?= gcc
PYTHON  ?= python3
VARIANT ?= release
INTEGRATION := test_*.py
BUILD   := build/$(VARIANT)

WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes \
            -Wmissing-prototypes -Wvla -Werror
CFLAGS   := -std=c11 -g $(WARNINGS) -pthread
CPPFLAGS := -D_POSIX_C_SOURCE=200809L -Isrc/common -Isrc/proxy -Isrc/chat \
            -Isrc/client -MMD -MP
LDFLAGS  := -pthread

ifeq ($(VARIANT),release)
CFLAGS   += -O2 -fstack-protector-strong -fPIE
CPPFLAGS += -D_FORTIFY_SOURCE=2
LDFLAGS  += -pie -Wl,-z,relro,-z,now
else ifeq ($(VARIANT),asan)
CFLAGS   += -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
            -fno-sanitize-recover=all
LDFLAGS  += -fsanitize=address,undefined
else ifeq ($(VARIANT),tsan)
# ThreadSanitizer looks for data races, and only the proxy has several threads.
# It also holds back signals while a program waits in select(), so the chat
# server cannot be stopped normally in this variant.
INTEGRATION := test_proxy.py
CFLAGS   += -O1 -fno-omit-frame-pointer -fsanitize=thread
LDFLAGS  += -fsanitize=thread
else
$(error VARIANT must be release, asan or tsan)
endif

COMMON  := src/common/net.c src/common/stop.c src/common/http.c \
           src/common/thread_pool.c
PROXY   := src/proxy/filter.c src/proxy/proxy.c
CHAT    := src/chat/chat.c
CLIENT  := src/client/url.c src/client/cache.c src/client/client.c
MAINS   := src/proxy/main.c src/chat/main.c src/client/main.c
UNIT    := $(wildcard tests/unit/test_*.c)
SOURCES := $(COMMON) $(PROXY) $(CHAT) $(CLIENT) $(MAINS)

object   = $(patsubst %.c,$(BUILD)/obj/%.o,$(1))
PROGRAMS := $(BUILD)/proxy $(BUILD)/chat-server $(BUILD)/http-client
UNIT_BIN := $(patsubst tests/unit/%.c,$(BUILD)/%,$(UNIT))
LIBRARY  := $(call object,$(COMMON) $(PROXY) $(CHAT) $(CLIENT))

.PHONY: all unit integration test analyze check clean
.SECONDARY:

all: $(PROGRAMS)

$(BUILD)/proxy: $(call object,$(COMMON) $(PROXY) src/proxy/main.c)
$(BUILD)/chat-server: $(call object,$(COMMON) $(CHAT) src/chat/main.c)
$(BUILD)/http-client: $(call object,$(COMMON) $(CLIENT) src/client/main.c)

$(PROGRAMS):
	$(CC) $(LDFLAGS) $^ -o $@

$(BUILD)/test_%: $(BUILD)/obj/tests/unit/test_%.o $(LIBRARY)
	$(CC) $(LDFLAGS) $^ -o $@

$(BUILD)/obj/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

unit: $(UNIT_BIN)
	@set -e; for test in $(UNIT_BIN); do $$test; done

integration: all
	BIN_DIR=$(CURDIR)/$(BUILD) $(PYTHON) -B -m unittest discover \
	    -s tests/integration -p '$(INTEGRATION)'

test: unit integration

# The analyzers read the code without running it.
analyze:
	@for file in $(SOURCES); do \
	    echo "gcc -fanalyzer $$file"; \
	    $(CC) $(filter-out -MMD -MP,$(CPPFLAGS)) $(CFLAGS) -O2 -fanalyzer \
	        -c $$file -o /dev/null || exit 1; \
	done
	cppcheck --std=c11 --check-level=exhaustive --enable=warning,style,performance,portability \
	    --inline-suppr --suppress=missingIncludeSystem --error-exitcode=1 \
	    --quiet -D_POSIX_C_SOURCE=200809L -Isrc/common -Isrc/proxy \
	    -Isrc/chat -Isrc/client src

check:
	$(MAKE) VARIANT=release test
	$(MAKE) VARIANT=asan test
	$(MAKE) VARIANT=tsan test
	$(MAKE) analyze

clean:
	rm -rf build

-include $(patsubst %.c,$(BUILD)/obj/%.d,$(SOURCES) $(UNIT))
