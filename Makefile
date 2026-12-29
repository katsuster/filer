CROSS ?= x86_64-w64-mingw32-
CC = $(CROSS)gcc
RC = $(CROSS)windres

SOURCES = src/filer.c src/tree.c src/list.c src/directory.c \
          src/menu.c src/history.c src/selection.c src/fileops.c src/settings.c
HEADERS = src/filer.h src/tree.h src/list.h src/directory.h \
          src/menu.h src/history.h src/selection.h src/fileops.h src/settings.h src/resource.h

build/filer.exe: $(SOURCES) $(HEADERS) build/resources.o
	$(CC) -std=c11 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Wpedantic -municode -mwindows -s $(filter %.c %.o,$^) -o $@ -lcomctl32 -lshell32 -lshlwapi -lgdi32 -lole32 -luuid

build/resources.o: src/filer.rc src/filer.manifest src/resource.h src/filer.ico
	mkdir -p build
	$(RC) -I src $< $@

.PHONY: clean test test-windows test-wine
clean:
	$(RM) build/filer.exe build/resources.o build/test-selection build/test-selection.exe

HOSTCC ?= cc
TEST_FLAGS = -std=c11 -Wall -Wextra -Wpedantic -Werror -Isrc
TEST_SOURCES = tests/test_selection.c src/selection.c src/history.c
TEST_HEADERS = src/selection.h src/history.h

test: build/test-selection
	./build/test-selection

build/test-selection: $(TEST_SOURCES) $(TEST_HEADERS)
	mkdir -p build
	$(HOSTCC) $(TEST_FLAGS) $(TEST_SOURCES) -o $@

test-windows: build/test-selection.exe

build/test-selection.exe: $(TEST_SOURCES) $(TEST_HEADERS)
	mkdir -p build
	$(CC) $(TEST_FLAGS) $(TEST_SOURCES) -o $@

test-wine: test-windows
	wine build/test-selection.exe
