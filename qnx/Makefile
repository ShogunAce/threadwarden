# Builds threadwarden for the QNX 8.0 x86_64 target with qcc (gcc 12.2.0, gcc_ntox86_64).
# From the repo root on Windows: scripts\qnx.cmd make -C qnx
CC      = qcc
TARGET  = -Vgcc_ntox86_64
CFLAGS  = $(TARGET) -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -Iinclude
LDLIBS  = -lm
SRCS    = src/main.c src/common.c src/controller.c src/perception.c src/warden.c src/recorder.c src/metrics.c
OUT     = ../build/threadwarden

all: $(OUT)

$(OUT): $(SRCS) include/threadwarden.h
	mkdir -p ../build
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDLIBS)

clean:
	rm -f $(OUT)

.PHONY: all clean
