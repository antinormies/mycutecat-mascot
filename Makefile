CXX ?= g++
PKGS := gtk+-3.0 epoxy libevdev xkbcommon cairo pangocairo
BASE_FLAGS := -std=c++20 -O2 -g -Wall -Wextra -Wno-unused-parameter -Ithird_party -Ithird_party/glm -Isrc
CXXFLAGS ?= $(BASE_FLAGS)
CXXFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS := $(shell pkg-config --libs $(PKGS)) -lpthread -ldl
BUILD ?= build

MODEL_OBJS := $(BUILD)/model.o $(BUILD)/render.o
SENSE_OBJS := $(BUILD)/keys.o $(BUILD)/audio.o $(BUILD)/react.o
UI_OBJS := $(BUILD)/main.o $(BUILD)/overlay.o $(BUILD)/config.o $(BUILD)/ipc.o $(BUILD)/anim.o
HEADERS := $(wildcard src/*.h)

all: $(BUILD)/preview $(BUILD)/senses_test

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.cpp $(HEADERS) | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: tools/%.cpp $(HEADERS) | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/preview: $(MODEL_OBJS) $(BUILD)/preview.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/senses_test: $(SENSE_OBJS) $(BUILD)/senses_test.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/anim_preview: $(MODEL_OBJS) $(BUILD)/anim.o $(BUILD)/anim_preview.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/overlay_test: $(BUILD)/overlay.o $(BUILD)/overlay_test.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/catmascot: $(UI_OBJS) $(MODEL_OBJS) $(SENSE_OBJS)
	$(CXX) $^ -o $@ $(LDLIBS)

preview: $(BUILD)/preview
senses_test: $(BUILD)/senses_test
anim_preview: $(BUILD)/anim_preview
overlay_test: $(BUILD)/overlay_test
catmascot: $(BUILD)/catmascot

check: $(BUILD)/senses_test
	$(BUILD)/senses_test --react-selftest

clean:
	rm -rf $(BUILD)

.PHONY: all preview senses_test anim_preview overlay_test catmascot check clean
