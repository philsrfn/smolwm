# smolwm Makefile

CC      = gcc
CFLAGS  = -std=c99 -Wall -Wextra -Os -pedantic -D_POSIX_C_SOURCE=200112L
LDFLAGS = -lX11 -lXinerama

WM_OBJ  = build/smolwm.o
MSG_OBJ = build/smolwm-msg.o

all: build/smolwm build/smolwm-msg build/testwin

build/smolwm: $(WM_OBJ)
	$(CC) -o $@ $(WM_OBJ) $(LDFLAGS)

build/smolwm-msg: $(MSG_OBJ)
	$(CC) -o $@ $(MSG_OBJ)

build/testwin: tests/testwin.c | build
	$(CC) -o $@ $< $(LDFLAGS)

build/%.o: src/%.c | build
	$(CC) -c $(CFLAGS) -o $@ $<

build:
	mkdir -p build

clean:
	rm -rf build smolwm smolwm-msg tests/testwin src/*.o

.PHONY: all clean
