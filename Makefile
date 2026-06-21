CC      = gcc
CFLAGS  = -O2 -Wall -Wextra -std=c11 -D_GNU_SOURCE
LDFLAGS = -lpthread -lm

# NEON: aarch64 always has it; armv7l needs explicit flag
ARCH := $(shell uname -m)
ifeq ($(ARCH),aarch64)
    # __ARM_NEON is defined by default on aarch64 — no extra flag needed
else ifeq ($(ARCH),armv7l)
    CFLAGS += -mfpu=neon-vfpv4 -mfloat-abi=hard
endif

# Optional: libusb (full libusb backend)
LIBUSB := $(shell pkg-config --exists libusb-1.0 2>/dev/null && echo yes)
ifeq ($(LIBUSB),yes)
    CFLAGS  += -DHAVE_LIBUSB $(shell pkg-config --cflags libusb-1.0)
    LDFLAGS += $(shell pkg-config --libs libusb-1.0)
endif

SRCS = main.c protocol.c display.c canvas.c sysmon.c bench.c \
       backend_tty.c backend_usb.c module.c
OBJS = $(SRCS:.c=.o)

TARGET = ch340disp

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) -o $@ $^ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)

# Quick install to ~/bin
install: $(TARGET)
	install -m755 $(TARGET) $(HOME)/bin/

.PHONY: all clean install
