CC ?= gcc
CFLAGS ?= -std=gnu11 -O2 -Wall -Wextra -Isrc
SDL_CONFIG := $(shell command -v sdl-config 2>/dev/null)
ifeq ($(SDL_CONFIG),)
CFLAGS += -DUSE_LOCAL_SDL_STUB
SDL_STUB_SRCS = src/host/sdl_stub.c
LIBS = -lm -ldl
else
CFLAGS += $(shell sdl-config --cflags)
LIBS = $(shell sdl-config --libs) -lm -ldl
endif
SRCS = src/main.c src/pc98/pc98.c src/pc98/opna.c src/pc98/text.c src/pc98/cgrom.c src/pc98/hdi.c src/pc98/zx0.c src/pc98/render.c src/pc98/input.c src/cpu/i386.c src/cpu/fpu.c src/cpu/native_x86.c $(SDL_STUB_SRCS)
OBJS = $(SRCS:.c=.o)
DEPS = $(OBJS:.o=.d)
TARGET = pc98_hle
TEST_TARGET = tests/render_test
NATIVE_TEST_TARGET = tests/native_x86_test
GDC_TEST_TARGET = tests/gdc_test
OPNA_TEST_TARGET = tests/opna_test
all: $(TARGET)
$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LIBS)
clean:
	rm -f $(OBJS) $(DEPS) $(TARGET) $(TEST_TARGET) $(NATIVE_TEST_TARGET) $(GDC_TEST_TARGET) $(OPNA_TEST_TARGET)
run: $(TARGET)
	./$(TARGET)
test: $(TEST_TARGET) $(NATIVE_TEST_TARGET) $(GDC_TEST_TARGET) $(OPNA_TEST_TARGET)
	./$(TEST_TARGET)
	./$(NATIVE_TEST_TARGET)
	./$(GDC_TEST_TARGET)
	./$(OPNA_TEST_TARGET)
$(TEST_TARGET): tests/render_test.c src/pc98/render.c src/pc98/text.c src/pc98/cgrom.c src/host/sdl_stub.c
	$(CC) $(CFLAGS) -DUSE_LOCAL_SDL_STUB -o $@ $^ -lm
$(NATIVE_TEST_TARGET): tests/native_x86_test.c src/cpu/native_x86.c src/cpu/i386.c src/cpu/fpu.c
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(OPNA_TEST_TARGET): tests/opna_test.c src/pc98/opna.c
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(GDC_TEST_TARGET): tests/gdc_test.c $(filter-out src/main.c src/host/sdl_stub.c,$(SRCS)) src/host/sdl_stub.c
	$(CC) $(CFLAGS) -DUSE_LOCAL_SDL_STUB -o $@ $^ -lm -ldl
%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<
-include $(DEPS)
