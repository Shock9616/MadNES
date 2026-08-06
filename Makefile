# Directories
SRC_DIR := src
INCLUDE_DIR := include
BUILD_DIR := build
BIN_DIR := $(BUILD_DIR)/bin
TESTS_DIR := tests
CUNIT_INCLUDE_DIR := /opt/homebrew/Cellar/cunit/2.1-3/include/
CUNIT_LIB_DIR := /opt/homebrew/Cellar/cunit/2.1-3/lib/
UNIT_TESTS_DIR := $(TESTS_DIR)/unit
TESTS_BUILD_DIR := $(BUILD_DIR)/tests

# Locate SDL3 via `brew --prefix` instead of a hardcoded Cellar version
# number, since that changes every time SDL3 is updated. Falls back to
# pkg-config, and finally to the old hardcoded-ish /opt/homebrew/include
# layout, in case Homebrew isn't what installed it.
SDL3_PREFIX := $(shell brew --prefix sdl3 2>/dev/null)
ifneq ($(SDL3_PREFIX),)
    SDL3_INCLUDE_DIR := $(SDL3_PREFIX)/include/
    SDL3_LIB_DIR := $(SDL3_PREFIX)/lib/
else
    SDL3_INCLUDE_DIR := $(shell pkg-config --variable=includedir sdl3 2>/dev/null)/
    SDL3_LIB_DIR := $(shell pkg-config --variable=libdir sdl3 2>/dev/null)/
    ifeq ($(strip $(SDL3_INCLUDE_DIR)),/)
        SDL3_INCLUDE_DIR := /opt/homebrew/include/
        SDL3_LIB_DIR := /opt/homebrew/lib/
    endif
endif

# Compiler and flags
CC := clang
CFLAGS := -Wall -I $(INCLUDE_DIR) -I $(TESTS_DIR) -I $(CUNIT_INCLUDE_DIR) -I $(SDL3_INCLUDE_DIR) -g3 -std=c2x
# The graphics pipeline (video.c) links against SDL3 for windowing/rendering
SDL_LDFLAGS := -L$(SDL3_LIB_DIR) -lSDL3
LDFLAGS := -L$(CUNIT_LIB_DIR) -lcunit $(SDL_LDFLAGS)

# Source files, object files, and executable
SRC_FILES := $(wildcard $(SRC_DIR)/*.c)
OBJ_FILES := $(patsubst $(SRC_DIR)/%.c,$(BUILD_DIR)/%.o,$(SRC_FILES))
OBJ_FILES_TEST_MODE := $(patsubst $(SRC_DIR)/%.c,$(BUILD_DIR)/%.test.o,$(SRC_FILES))
EXECUTABLE := $(BIN_DIR)/nes

# Test source files and object files
TEST_SRC_FILES := $(wildcard $(UNIT_TESTS_DIR)/*.c)
TEST_OBJ_FILES := $(patsubst $(UNIT_TESTS_DIR)/%.c,$(TESTS_BUILD_DIR)/%.o,$(TEST_SRC_FILES))
TEST_EXECUTABLE := $(BIN_DIR)/tests

# Default target
all: $(EXECUTABLE)

# Link object files into the final executable
$(EXECUTABLE): $(OBJ_FILES) | $(BIN_DIR)
	$(CC) $(OBJ_FILES) $(SDL_LDFLAGS) -o $@

# Compile each .c file into a .o file for the application
$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# Compile each .c file into a .test.o file for testing
$(BUILD_DIR)/%.test.o: $(SRC_DIR)/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -DTEST -c $< -o $@

# Compile unit tests
$(TESTS_BUILD_DIR)/%.o: $(UNIT_TESTS_DIR)/%.c | $(TESTS_BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# Create test executable
$(TEST_EXECUTABLE): $(TEST_OBJ_FILES) $(OBJ_FILES_TEST_MODE) | $(BIN_DIR)
	$(CC) $(OBJ_FILES_TEST_MODE) $(TEST_OBJ_FILES) $(LDFLAGS) -o $@

test: $(TEST_EXECUTABLE)
	./$(TEST_EXECUTABLE)

# Create directories if they do not exist
$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(TESTS_BUILD_DIR):
	mkdir -p $(TESTS_BUILD_DIR)

# Clean build files
clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
