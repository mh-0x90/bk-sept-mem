UNAME_S  := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
CXX      := xcrun clang++
MACOS_SDK := $(shell xcrun --show-sdk-path 2>/dev/null)
ifneq ($(MACOS_SDK),)
SYS_INCLUDES := -isysroot $(MACOS_SDK) -isystem $(MACOS_SDK)/usr/include/c++/v1
endif
else
CXX      ?= clang++
endif
AR       ?= ar
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS := -Iinclude $(SYS_INCLUDES) -MMD -MP

ifneq ($(SANITIZE),)
CXXFLAGS += -g -O1 -fsanitize=$(SANITIZE) -fno-omit-frame-pointer
LDFLAGS  += -fsanitize=$(SANITIZE)
endif

BUILD_DIR := build
BIN_DIR   := bin

LIB_SRCS := \
	src/common.cpp \
	src/config.cpp \
	src/arena.cpp \
	src/slab_cache.cpp \
	src/ring_buffer.cpp \
	src/varint.cpp \
	src/wire_format.cpp \
	src/codec.cpp \
	src/radix_router.cpp \
	src/hash_index.cpp \
	src/storage_engine.cpp \
	src/wal_journal.cpp \
	src/timeseries.cpp \
	src/query_filter.cpp \
	src/multipart.cpp \
	src/snapshot.cpp \
	src/session.cpp \
	src/broker.cpp

TEST_SRCS := \
	tests/test_main.cpp \
	tests/test_memory.cpp \
	tests/test_wire_codec.cpp \
	tests/test_storage_wal.cpp \
	tests/test_broker_session.cpp

CLI_SRC := tools/meridian_cli.cpp

LIB_OBJS  := $(patsubst src/%.cpp,$(BUILD_DIR)/src/%.o,$(LIB_SRCS))
TEST_OBJS := $(patsubst tests/%.cpp,$(BUILD_DIR)/tests/%.o,$(TEST_SRCS))
CLI_OBJ   := $(BUILD_DIR)/tools/meridian_cli.o

STATIC_LIB := $(BUILD_DIR)/libmeridian.a
TEST_BIN   := $(BIN_DIR)/meridian-tests
CLI_BIN    := $(BIN_DIR)/meridian-cli

.PHONY: all test clean

all: $(STATIC_LIB) $(CLI_BIN) $(TEST_BIN)

$(BUILD_DIR)/src/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/tests/%.o: tests/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -Itests -c $< -o $@

$(BUILD_DIR)/tools/%.o: tools/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(STATIC_LIB): $(LIB_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(CLI_BIN): $(CLI_OBJ) $(STATIC_LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(SYS_INCLUDES) $(CXXFLAGS) $(CLI_OBJ) $(STATIC_LIB) $(LDFLAGS) -o $@

$(TEST_BIN): $(TEST_OBJS) $(STATIC_LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(SYS_INCLUDES) $(CXXFLAGS) $(TEST_OBJS) $(STATIC_LIB) $(LDFLAGS) -o $@

test: $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)

-include $(LIB_OBJS:.o=.d) $(TEST_OBJS:.o=.d) $(CLI_OBJ:.o=.d)
