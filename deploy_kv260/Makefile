# Build the KV260 VART/XIR C++ runner.
#
# Prefer the system Vitis AI installation (/usr/include, /usr/lib). If it is
# absent, fall back to the conda environment in VAI_ENV. This covers both the
# AMD container and the board.
#
#   make
#   ./run_kv260_dpu model.xmodel image.jpg --classes crack,spalling
#
# Streaming runner (modularized under stream/):
#   make stream
#   make stream USE_REALSENSE=1 USE_ZMQ=1
#   make stream-test

CXX      ?= g++
AR       ?= ar
CXXFLAGS ?= -O2 -g -std=c++17 -Wall -Wextra
TARGET   := run_kv260_dpu
SOURCE   := run_kv260_dpu.cpp
STREAM_TARGET := run_kv260_stream
MODEL    ?= ../checkpoints/compiled_kv260_b3136/yolov8n_seg_kv260_b3136.xmodel

# Optional streaming features:
#   make stream USE_REALSENSE=1 USE_ZMQ=1
ifeq ($(USE_REALSENSE),1)
CPPFLAGS += -DHAVE_REALSENSE
LDLIBS   += -lrealsense2
endif
ifeq ($(USE_ZMQ),1)
CPPFLAGS += -DHAVE_ZMQ
LDLIBS   += -lzmq
endif

# Override on the command line if your Vitis AI environment lives elsewhere:
#   make VAI_ENV=/path/to/env
VAI_ENV ?= /opt/vitis_ai/conda/envs/vitis-ai-pytorch
VAI_INCLUDE :=
VAI_LIBDIR :=

# Prefer the complete system installation (/usr/include, /usr/lib). Some
# container images ship a partial copy of the XIR headers inside the conda
# environment, so only use that copy when the system one is absent.
ifeq ($(wildcard /usr/include/vart/runner.hpp),)
ifneq ($(wildcard $(VAI_ENV)/include/vart/runner.hpp),)
VAI_INCLUDE := -I$(VAI_ENV)/include
endif
ifneq ($(wildcard $(VAI_ENV)/lib/libvart-runner.so),)
VAI_LIBDIR := -L$(VAI_ENV)/lib -Wl,-rpath=$(VAI_ENV)/lib -Wl,-rpath-link=$(VAI_ENV)/lib
endif
endif

# The container ships OpenCV 3 (pkg-config opencv); the board usually ships
# OpenCV 4 (pkg-config opencv4). Try both, then fall back to explicit libs.
OPENCV_CFLAGS := $(shell pkg-config --cflags opencv4 2>/dev/null || pkg-config --cflags opencv 2>/dev/null)
OPENCV_LIBS   := $(shell pkg-config --libs opencv4 2>/dev/null || pkg-config --libs opencv 2>/dev/null)
ifeq ($(strip $(OPENCV_LIBS)),)
OPENCV_LIBS := -lopencv_imgcodecs -lopencv_imgproc -lopencv_core
endif

CPPFLAGS += $(VAI_INCLUDE) $(OPENCV_CFLAGS) -Istream/include -Istream/src
LDFLAGS  += $(VAI_LIBDIR)
LDLIBS   += -lvart-runner -lxir $(OPENCV_LIBS) -lpthread

# ---------------------------------------------------------------------------
# Streaming runner: static library + thin executable.
#
# Targets:
#   stream       builds run_kv260_stream: main.cpp linked against the static
#                library below. Convenience alias: $(STREAM_TARGET).
#   stream-test  builds and runs the pure-module unit tests (no VART/XIR), from
#                stream/tests + only the sources those tests need.
#
# Layout:
#   STREAM_OBJ      build/stream/obj/...   object tree mirroring stream/%.cpp
#   STREAM_LIB      build/stream/libkv260stream.a   static library (ar rcs)
#   STREAM_TESTS_BIN build/stream/tests/stream_tests
# The object path is derived with patsubst so the directory structure matches
# the source tree; the app entry point is linked directly, not archived.
#
# Dependency tracking:
#   Compiles use -MMD -MP, which emits a .d file per object listing the headers
#   it includes. The .d files are included at the bottom so header edits trigger
#   the right recompiles (and deleted headers don't break the build).
#
# Feature-flag stamp:
#   STREAM_FLAGS (.flags) records the current USE_REALSENSE/USE_ZMQ values and
#   is rewritten only when they change. Every stream object depends on it, so
#   toggling a feature rebuilds all objects while an unchanged stamp is a no-op.
# ---------------------------------------------------------------------------
STREAM_BUILD := build/stream
STREAM_OBJ   := $(STREAM_BUILD)/obj
STREAM_LIB   := $(STREAM_BUILD)/libkv260stream.a
STREAM_FLAGS := $(STREAM_BUILD)/.flags

STREAM_LIB_SRCS := \
	stream/src/input/video_capture_source.cpp \
	stream/src/input/realsense_source.cpp \
	stream/src/model/dpu_engine.cpp \
	stream/src/model/seg_decoder.cpp \
	stream/src/tracking/tracking_stage.cpp \
	stream/src/output/json_serializer.cpp \
	stream/src/output/sinks.cpp \
	stream/src/render/annotator.cpp \
	stream/src/artifacts/artifact_pipeline.cpp \
	stream/src/app/cli.cpp \
	stream/src/app/stream_app.cpp
STREAM_APP_SRC := stream/app/main.cpp

STREAM_LIB_OBJS := $(patsubst stream/%.cpp,$(STREAM_OBJ)/%.o,$(STREAM_LIB_SRCS))
STREAM_APP_OBJ  := $(patsubst stream/%.cpp,$(STREAM_OBJ)/%.o,$(STREAM_APP_SRC))
STREAM_DEPS     := $(STREAM_LIB_OBJS:.o=.d) $(STREAM_APP_OBJ:.o=.d)

# Pure-module tests (no VART/XIR needed).
STREAM_TEST_SRCS := \
	stream/tests/test_main.cpp \
	stream/tests/test_json.cpp \
	stream/tests/test_letterbox.cpp \
	stream/tests/test_tracker.cpp \
	stream/tests/test_cli.cpp \
	stream/tests/test_decoder.cpp \
	stream/src/model/seg_decoder.cpp \
	stream/src/output/json_serializer.cpp \
	stream/src/tracking/tracking_stage.cpp \
	stream/src/app/cli.cpp
STREAM_TEST_OBJS := $(patsubst stream/%.cpp,$(STREAM_BUILD)/tests/obj/%.o,$(STREAM_TEST_SRCS))
STREAM_TESTS_BIN := $(STREAM_BUILD)/tests/stream_tests
STREAM_TEST_LDLIBS := $(OPENCV_LIBS) -lpthread

.PHONY: all stream stream-test clean inspect check FORCE

all: $(TARGET)

stream: $(STREAM_TARGET)

$(TARGET): $(SOURCE)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

# Rewritten only when USE_REALSENSE/USE_ZMQ change, so toggling them rebuilds
# every stream object without forcing a rebuild on every `make`.
$(STREAM_FLAGS): FORCE
	@mkdir -p $(@D)
	@printf 'USE_REALSENSE=%s\nUSE_ZMQ=%s\n' '$(USE_REALSENSE)' '$(USE_ZMQ)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv -f $@.tmp $@; fi

$(STREAM_OBJ)/%.o: stream/%.cpp $(STREAM_FLAGS)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(STREAM_LIB): $(STREAM_LIB_OBJS)
	@mkdir -p $(@D)
	$(AR) rcs $@ $^

$(STREAM_TARGET): $(STREAM_APP_OBJ) $(STREAM_LIB)
	$(CXX) $(CXXFLAGS) $< -o $@ $(STREAM_LIB) $(LDFLAGS) $(LDLIBS)

$(STREAM_BUILD)/tests/obj/%.o: stream/%.cpp $(STREAM_FLAGS)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(STREAM_TESTS_BIN): $(STREAM_TEST_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDFLAGS) $(STREAM_TEST_LDLIBS)

stream-test: $(STREAM_TESTS_BIN)
	./$(STREAM_TESTS_BIN)

# Read the XIR metadata without opening /dev/dpu. Override MODEL for another build:
#   make inspect MODEL=../checkpoints/compiled_kv260_b4096/yolov8n_seg_kv260_b4096.xmodel
inspect: $(TARGET)
	./$(TARGET) $(MODEL) --inspect

check: inspect

clean:
	rm -f $(TARGET) $(STREAM_TARGET)
	rm -rf $(STREAM_BUILD)

-include $(STREAM_DEPS) $(STREAM_TEST_OBJS:.o=.d)
