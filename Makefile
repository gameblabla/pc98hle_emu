CC ?= gcc
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Isrc -Isrc/np2
SDL_CONFIG := $(shell command -v sdl-config 2>/dev/null)
ifeq ($(SDL_CONFIG),)
CFLAGS += -DUSE_LOCAL_SDL_STUB
SDL_STUB_SRCS = src/host/sdl_stub.c
LIBS = -lm -ldl
else
CFLAGS += $(shell sdl-config --cflags)
LIBS = $(shell sdl-config --libs) -lm -ldl
endif
OPNA_SRCS = src/pc98/opna.c src/np2/sound/opngenc.c src/np2/sound/opngeng.c src/np2/sound/adpcmc.c src/np2/sound/adpcmg.c src/np2/sound/rhythm.c
MIDI_SRCS = src/pc98/midi.c
SRCS = src/main.c src/pc98/pc98.c $(OPNA_SRCS) $(MIDI_SRCS) src/pc98/text.c src/pc98/cgrom.c src/pc98/hdi.c src/pc98/zx0.c src/pc98/render.c src/pc98/input.c src/cpu/i386.c src/cpu/fpu.c src/cpu/native_x86.c $(SDL_STUB_SRCS)
OBJS = $(SRCS:.c=.o)
DEPS = $(OBJS:.o=.d)
TARGET = pc98_hle
TEST_TARGET = tests/render_test
NATIVE_TEST_TARGET = tests/native_x86_test
GDC_TEST_TARGET = tests/gdc_test
OPNA_TEST_TARGET = tests/opna_test
MIDI_TEST_TARGET = tests/midi_test
FONT_TEST_TARGET = tests/font_test
all: $(TARGET)
$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LIBS)
clean:
	rm -f $(OBJS) $(DEPS) $(TARGET) $(TEST_TARGET) $(NATIVE_TEST_TARGET) $(GDC_TEST_TARGET) $(OPNA_TEST_TARGET) $(MIDI_TEST_TARGET) $(FONT_TEST_TARGET)
run: $(TARGET)
	./$(TARGET)
test: $(TEST_TARGET) $(NATIVE_TEST_TARGET) $(GDC_TEST_TARGET) $(OPNA_TEST_TARGET) $(MIDI_TEST_TARGET) $(FONT_TEST_TARGET)
	./$(TEST_TARGET)
	./$(NATIVE_TEST_TARGET)
	./$(GDC_TEST_TARGET)
	./$(OPNA_TEST_TARGET)
	./$(MIDI_TEST_TARGET)
	./$(FONT_TEST_TARGET)
$(TEST_TARGET): tests/render_test.c src/pc98/render.c src/pc98/text.c src/pc98/cgrom.c src/host/sdl_stub.c
	$(CC) $(CFLAGS) -DUSE_LOCAL_SDL_STUB -o $@ $^ -lm
$(NATIVE_TEST_TARGET): tests/native_x86_test.c src/cpu/native_x86.c src/cpu/i386.c src/cpu/fpu.c
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(OPNA_TEST_TARGET): tests/opna_test.c $(OPNA_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(MIDI_TEST_TARGET): tests/midi_test.c $(MIDI_SRCS)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(FONT_TEST_TARGET): tests/font_test.c src/pc98/cgrom.c
	$(CC) $(CFLAGS) -o $@ $^ -ldl
$(GDC_TEST_TARGET): tests/gdc_test.c $(filter-out src/main.c src/host/sdl_stub.c,$(SRCS)) src/host/sdl_stub.c
	$(CC) $(CFLAGS) -DUSE_LOCAL_SDL_STUB -o $@ $^ -lm -ldl
%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<
-include $(DEPS)
