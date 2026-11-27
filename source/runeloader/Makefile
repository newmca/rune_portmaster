# runeloader: a 32-bit x86 Linux program. Build it in the i386 container
# (source/build.sh) or on any i386 system with SDL2 and OpenAL headers.
#
# PE code only keeps the stack 4-byte aligned, so everything it can call
# realigns its stack (-mstackrealign).

CC ?= gcc
OUT ?= build
CFLAGS ?= -O2 -g
CFLAGS += -m32 -std=gnu11 -fno-pie -fno-strict-aliasing -fno-omit-frame-pointer \
          -mstackrealign -mincoming-stack-boundary=2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
          -Iinclude $(shell sdl2-config --cflags)
LDFLAGS += -m32 -no-pie -Wl,-z,noexecstack
LIBS = $(shell sdl2-config --libs) -lopenal -lm -ldl -lpthread

SRCS = $(wildcard src/*.c)
ASMS = $(wildcard src/*.S)
OBJS = $(SRCS:src/%.c=$(OUT)/%.o) $(ASMS:src/%.S=$(OUT)/%.S.o)
DEPS = $(OBJS:.o=.d)

all: $(OUT)/runeloader

$(OUT)/runeloader: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LIBS)

$(OUT)/%.o: src/%.c | $(OUT)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OUT)/%.S.o: src/%.S | $(OUT)
	$(CC) -m32 -c -o $@ $<

$(OUT):
	mkdir -p $(OUT)

clean:
	rm -rf $(OUT)

-include $(DEPS)
.PHONY: all clean
