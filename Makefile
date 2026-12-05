# Makefile d'ocsh
CC      = gcc
CFLAGS  = -Wall -Wextra -std=gnu11 -Iinclude
SOURCES = src/main.c src/scanner.c src/runner.c src/tasks.c src/internals.c src/script.c src/screen.c src/memory.c

ocsh: $(SOURCES) include/shell.h
	$(CC) $(CFLAGS) -DUSE_READLINE -o $@ $(SOURCES) -lreadline

# version sans readline
simple: $(SOURCES) include/shell.h
	$(CC) $(CFLAGS) -o ocsh $(SOURCES)

clean:
	rm -f ocsh

.PHONY: simple clean
