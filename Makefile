CROSS ?= x86_64-w64-mingw32-
CC = $(CROSS)gcc
RC = $(CROSS)windres

build/filer.exe: filer.c menu.c menu.h history.c history.h selection.c selection.h fileops.c fileops.h resource.h build/resources.o
	$(CC) -std=c11 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Wpedantic -municode -mwindows -s $(filter %.c %.o,$^) -o $@ -lcomctl32 -lshell32 -lshlwapi -lgdi32 -lole32 -luuid

build/resources.o: filer.rc filer.manifest resource.h filer.ico
	mkdir -p build
	$(RC) $< $@

.PHONY: clean test test-windows test-wine
clean:
	$(RM) build/filer.exe build/resources.o build/test-selection build/test-selection.exe

HOSTCC ?= cc
TEST_FLAGS = -std=c11 -Wall -Wextra -Wpedantic -Werror -I.
TEST_SOURCES = tests/test_selection.c selection.c history.c

test: build/test-selection
	./build/test-selection

build/test-selection: $(TEST_SOURCES) selection.h history.h
	mkdir -p build
	$(HOSTCC) $(TEST_FLAGS) $(TEST_SOURCES) -o $@

test-windows: build/test-selection.exe

build/test-selection.exe: $(TEST_SOURCES) selection.h history.h
	mkdir -p build
	$(CC) $(TEST_FLAGS) $(TEST_SOURCES) -o $@

test-wine: test-windows
	wine build/test-selection.exe
