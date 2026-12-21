CROSS ?= x86_64-w64-mingw32-
CC = $(CROSS)gcc
RC = $(CROSS)windres

build/Filer.exe: filer.c build/resources.o
	$(CC) -std=c11 -O2 -Wall -Wextra -Wpedantic -municode -mwindows -s $^ -o $@ -lcomctl32 -lshell32 -lshlwapi -lgdi32 -lole32

build/resources.o: filer.rc filer.manifest resource.h filer.ico
	mkdir -p build
	$(RC) $< $@

.PHONY: clean
clean:
	$(RM) build/Filer.exe build/resources.o
