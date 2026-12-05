# Makefile d'ocsh
CC      = gcc
CFLAGS  = -Wall -Wextra -std=gnu11
SOURCES = main.c scanner.c runner.c tasks.c internals.c script.c screen.c memory.c

ocsh: $(SOURCES) shell.h
	$(CC) $(CFLAGS) -DUSE_READLINE -o $@ $(SOURCES) -lreadline

# version sans readline
simple: $(SOURCES) shell.h
	$(CC) $(CFLAGS) -o ocsh $(SOURCES)

clean:
	rm -f ocsh

.PHONY: simple clean
