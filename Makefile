CROSS ?= x86_64-w64-mingw32-
CC = $(CROSS)gcc
RC = $(CROSS)windres

build/Filer.exe: filer.c fileops.c fileops.h resource.h build/resources.o
	$(CC) -std=c11 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Wpedantic -municode -mwindows -s $(filter %.c %.o,$^) -o $@ -lcomctl32 -lshell32 -lshlwapi -lgdi32 -lole32 -luuid

build/resources.o: filer.rc filer.manifest resource.h filer.ico
	mkdir -p build
	$(RC) $< $@

.PHONY: clean
clean:
	$(RM) build/Filer.exe build/resources.o
