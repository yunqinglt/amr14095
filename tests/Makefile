AMR := ../lib/amr14095
SOURCES := $(AMR)/driver.c $(AMR)/gesture.c $(AMR)/settings.c

.PHONY: check
check: build/core
	./build/core

build/core: core.c $(SOURCES) $(SOURCES:.c=.h) Makefile
	mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c99 -Wall -Wextra -Werror -I$(AMR) core.c $(SOURCES) $(LDFLAGS) -o $@
