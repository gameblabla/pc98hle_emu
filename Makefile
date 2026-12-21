CC ?= gcc
CXX ?= g++
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Isrc -Isrc/np2
SDL_CONFIG := $(shell command -v sdl-config 2>/dev/null)
ifeq ($(SDL_CONFIG),)
CFLAGS += -DUSE_LOCAL_SDL_STUB
SDL_STUB_SRCS = src/host/sdl_stub.c
LIBS = -lm -ldl -lstdc++
else
CFLAGS += $(shell sdl-config --cflags)
LIBS = $(shell sdl-config --libs) -lm -ldl -lstdc++
endif
# The headless front end never links a real SDL: it always compiles against
# the local stub, so it builds and runs with no graphics or audio libraries.
HEADLESS_CFLAGS = -std=gnu11 -O2 -Wall -Wextra -Isrc -Isrc/np2 -DUSE_LOCAL_SDL_STUB
HOST_SRCS_NOEMU = src/host/media.c src/host/dbg.c src/host/json.c
HOST_SRCS = src/host/media.c src/host/dbg.c src/host/json.c src/host/session.c src/host/mcp.c
# ymfm (C++), behind the C interface of fm.h.
FM_OBJS = src/pc98/fm.o src/ymfm/ymfm_ssg.o src/ymfm/ymfm_adpcm.o
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc
OPNA_SRCS = src/pc98/opna.c $(FM_OBJS) src/np2/sound/adpcmc.c src/np2/sound/adpcmg.c src/np2/sound/rhythm.c
MIDI_SRCS = src/pc98/midi.c
PCM86_SRCS = src/pc98/pcm86.c
SRCS = src/main.c src/pc98/pc98.c $(OPNA_SRCS) $(PCM86_SRCS) $(MIDI_SRCS) src/pc98/text.c src/pc98/cgrom.c src/pc98/hdi.c src/pc98/zx0.c src/pc98/render.c src/pc98/input.c src/cpu/i386.c src/cpu/fpu.c src/cpu/native_x86.c $(SDL_STUB_SRCS)
OBJS = $(SRCS:.c=.o)
DEPS = $(OBJS:.o=.d)
TARGET = pc98_hle
HEADLESS_TARGET = pc98_headless
HEADLESS_SRCS = src/host/headless_main.c $(HOST_SRCS) $(filter-out src/main.c,$(SRCS)) src/host/sdl_stub.c
TEST_TARGET = tests/render_test
NATIVE_TEST_TARGET = tests/native_x86_test
GDC_TEST_TARGET = tests/gdc_test
OPNA_TEST_TARGET = tests/opna_test
MIDI_TEST_TARGET = tests/midi_test
FONT_TEST_TARGET = tests/font_test
DBG_TEST_TARGET = tests/dbg_test
HDI_TEST_TARGET = tests/hdi_test
PCM86_TEST_TARGET = tests/pcm86_test
.PHONY: all headless clean run test dist

all: $(TARGET) $(HEADLESS_TARGET)
$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LIBS)
$(HEADLESS_TARGET): $(sort $(HEADLESS_SRCS))
	$(CC) $(HEADLESS_CFLAGS) -o $@ $^ -lm -ldl -lz -lstdc++

headless: $(HEADLESS_TARGET)

clean:
	rm -f $(OBJS) $(DEPS) $(TARGET) $(HEADLESS_TARGET) $(TEST_TARGET) $(NATIVE_TEST_TARGET) $(GDC_TEST_TARGET) $(OPNA_TEST_TARGET) $(MIDI_TEST_TARGET) $(FONT_TEST_TARGET) $(DBG_TEST_TARGET) $(HDI_TEST_TARGET) $(PCM86_TEST_TARGET)

DIST_NAME = pc98_hle
DIST_DIR = dist/$(DIST_NAME)
DIST_ARCHIVE = dist/$(DIST_NAME).tar.gz

dist:
	rm -rf $(DIST_DIR)
	mkdir -p $(DIST_DIR)/src
	cp -a Makefile $(DIST_DIR)/
	rsync -a --exclude='*.o' --exclude='*.d' src/. $(DIST_DIR)/src/
	cp -a General_User.sf2 $(DIST_DIR)/
	cp -a 98font.ttf $(DIST_DIR)/
	cp -a README.md $(DIST_DIR)/
	mkdir -p $(DIST_DIR)/docs
	cp -a docs/. $(DIST_DIR)/docs/
	tar -C dist -czf $(DIST_ARCHIVE) $(DIST_NAME)
	@echo "Created $(DIST_ARCHIVE)"
run: $(TARGET)
	./$(TARGET)
test: $(TEST_TARGET) $(NATIVE_TEST_TARGET) $(GDC_TEST_TARGET) $(OPNA_TEST_TARGET) $(MIDI_TEST_TARGET) $(FONT_TEST_TARGET) $(DBG_TEST_TARGET) $(HDI_TEST_TARGET) $(PCM86_TEST_TARGET)
	./$(TEST_TARGET)
	./$(NATIVE_TEST_TARGET)
	./$(GDC_TEST_TARGET)
	./$(OPNA_TEST_TARGET)
	./$(MIDI_TEST_TARGET)
	./$(FONT_TEST_TARGET)
	./$(DBG_TEST_TARGET)
	./$(HDI_TEST_TARGET)
	./$(PCM86_TEST_TARGET)
$(PCM86_TEST_TARGET): tests/pcm86_test.c $(PCM86_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(HDI_TEST_TARGET): tests/hdi_test.c src/pc98/hdi.c
	$(CC) $(CFLAGS) -o $@ $^
$(TEST_TARGET): tests/render_test.c src/pc98/render.c src/pc98/text.c src/pc98/cgrom.c src/host/sdl_stub.c
	$(CC) $(CFLAGS) -DUSE_LOCAL_SDL_STUB -o $@ $^ -lm
$(NATIVE_TEST_TARGET): tests/native_x86_test.c src/cpu/native_x86.c src/cpu/i386.c src/cpu/fpu.c
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(OPNA_TEST_TARGET): tests/opna_test.c $(OPNA_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ -lm -lstdc++
$(MIDI_TEST_TARGET): tests/midi_test.c $(MIDI_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(FONT_TEST_TARGET): tests/font_test.c src/pc98/cgrom.c
	$(CC) $(CFLAGS) -o $@ $^ -ldl
$(DBG_TEST_TARGET): tests/dbg_test.c $(HOST_SRCS_NOEMU)
	$(CC) $(CFLAGS) -o $@ $^ -lz
$(GDC_TEST_TARGET): tests/gdc_test.c $(filter-out src/main.c src/host/sdl_stub.c,$(SRCS)) src/host/sdl_stub.c
	$(CC) $(CFLAGS) -DUSE_LOCAL_SDL_STUB -o $@ $^ -lm -ldl -lstdc++
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -MMD -MP -c -o $@ $<
%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<
-include $(DEPS)
