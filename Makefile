CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
TARGETS = poc poc16 poc17 nvaregs

all: $(TARGETS)

poc: src/poc.c
	$(CC) $(CFLAGS) -o $@ src/poc.c

poc16: src/poc16.c
	$(CC) $(CFLAGS) -o $@ src/poc16.c

poc17: src/poc17.c
	$(CC) $(CFLAGS) -o $@ src/poc17.c

nvaregs: src/nvaregs.c
	$(CC) $(CFLAGS) -o $@ src/nvaregs.c

clean:
	rm -f $(TARGETS) *.log

.PHONY: all clean
