CXX ?= g++
PKGS := gtk+-3.0 epoxy libevdev xkbcommon cairo pangocairo json-glib-1.0 libcurl
BASE_FLAGS := -std=c++20 -O2 -g -Wall -Wextra -Wno-unused-parameter -Ithird_party -Ithird_party/glm -Isrc
CXXFLAGS ?= $(BASE_FLAGS)
CXXFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS := $(shell pkg-config --libs $(PKGS)) -lpthread -ldl
BUILD ?= build

MODEL_OBJS := $(BUILD)/model.o $(BUILD)/render.o
SENSE_OBJS := $(BUILD)/keys.o $(BUILD)/audio.o $(BUILD)/rhythm.o $(BUILD)/react.o
MIND_OBJS := $(BUILD)/reply.o $(BUILD)/brain.o $(BUILD)/director.o
UI_OBJS := $(BUILD)/main.o $(BUILD)/overlay.o $(BUILD)/config.o $(BUILD)/ipc.o $(BUILD)/anim.o $(BUILD)/chat.o
FAMILY_OBJS := $(BUILD)/human.o $(BUILD)/play.o $(BUILD)/smalltalk.o $(BUILD)/family.o $(BUILD)/family_window.o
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

$(BUILD)/stage: $(MODEL_OBJS) $(BUILD)/anim.o $(BUILD)/overlay.o $(BUILD)/stage.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/family_stage: $(MODEL_OBJS) $(FAMILY_OBJS) $(BUILD)/overlay.o $(BUILD)/family_stage.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/overlay_test: $(BUILD)/overlay.o $(BUILD)/overlay_test.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/reply_test: $(BUILD)/reply.o $(BUILD)/reply_test.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/rhythm_test: $(BUILD)/rhythm.o $(BUILD)/rhythm_test.o
	$(CXX) -o $@ $^ $(LDFLAGS) $(LIBS)

$(BUILD)/brain_test: $(BUILD)/brain.o $(BUILD)/config.o $(BUILD)/brain_test.o
	$(CXX) $^ -o $@ $(LDLIBS)

$(BUILD)/catmascot: $(UI_OBJS) $(FAMILY_OBJS) $(MODEL_OBJS) $(SENSE_OBJS) $(MIND_OBJS)
	$(CXX) $^ -o $@ $(LDLIBS)

preview: $(BUILD)/preview
senses_test: $(BUILD)/senses_test
stage: $(BUILD)/stage
family_stage: $(BUILD)/family_stage
overlay_test: $(BUILD)/overlay_test
catmascot: $(BUILD)/catmascot

check: $(BUILD)/senses_test
	$(BUILD)/senses_test --react-selftest

clean:
	rm -rf $(BUILD)

.PHONY: all preview senses_test stage family_stage overlay_test catmascot check clean
