CC      = gcc
CFLAGS  = -std=c11 -O2 -Wall -Wextra -pedantic
SRC     = src/gui.c src/render.c src/world.c src/level.c src/tex.c src/fb.c
HDR     = src/fb.h src/tex.h src/render.h src/world.h src/level.h
LIBS    = -lgdi32 -luser32 -lshell32 -lm

all: dungeon.exe

dungeon.exe: $(SRC) $(HDR)
	$(CC) $(CFLAGS) -mwindows -o $@ $(SRC) $(LIBS)

# 带控制台的同款程序，用来跑 --shot 导出截图、看调试输出
dungeon-console.exe: $(SRC) $(HDR)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LIBS)

shot: dungeon-console.exe
	./dungeon-console.exe --shot docs/screenshot.bmp

run: dungeon.exe
	./dungeon.exe

clean:
	rm -f dungeon.exe dungeon-console.exe *.o docs/screenshot.bmp

.PHONY: all run clean shot
