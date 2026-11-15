# Communication. Protocol headers come from the protocol repo.
# libruleset5.a comes from the ruleset repo.
CC := cc
CFLAGS := -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -I../protocol
MYSQL_CFLAGS := $(shell pkg-config --cflags libmariadb)
MYSQL_LIBS := $(shell pkg-config --libs libmariadb)
CRYPTO_LIBS := $(shell pkg-config --libs libcrypto)

.PHONY: all test clean

all: build/communication

test: build/token_test build/belief_test build/bus_test build/claim_test
	./build/token_test
	./build/belief_test
	./build/bus_test
	./build/claim_test

build/claim_test: communication.c bus.c bus.h belief.c belief.h ../ruleset/build/libruleset5.a ../ruleset/build/libruleset6.a | build
	$(CC) $(CFLAGS) -Wno-unused-function $(MYSQL_CFLAGS) -DCOMMUNICATION_TEST -o $@ communication.c bus.c belief.c ../ruleset/build/libruleset5.a ../ruleset/build/libruleset6.a $(MYSQL_LIBS) $(CRYPTO_LIBS) -lpthread

build/token_test: token_test.c | build
	$(CC) $(CFLAGS) -o $@ token_test.c

build/belief_test: belief_test.c belief.c belief.h | build
	$(CC) $(CFLAGS) -o $@ belief_test.c belief.c

build/bus_test: bus_test.c bus.c bus.h belief.c belief.h | build
	$(CC) $(CFLAGS) -o $@ bus_test.c bus.c belief.c -lpthread

build:
	mkdir -p build

../ruleset/build/libruleset5.a:
	$(MAKE) -C ../ruleset build/libruleset5.a

../ruleset/build/libruleset6.a:
	$(MAKE) -C ../ruleset build/libruleset6.a

build/communication: communication.c bus.c bus.h belief.c belief.h ../ruleset/build/libruleset5.a ../ruleset/build/libruleset6.a | build
	$(CC) $(CFLAGS) $(MYSQL_CFLAGS) -o $@ communication.c bus.c belief.c ../ruleset/build/libruleset5.a ../ruleset/build/libruleset6.a $(MYSQL_LIBS) $(CRYPTO_LIBS) -lpthread

clean:
	rm -rf build
