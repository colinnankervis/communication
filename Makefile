# Communication. Protocol headers come from the protocol repo.
# libruleset5.a comes from the ruleset repo.
CC := cc
CFLAGS := -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -I../protocol
MYSQL_CFLAGS := $(shell pkg-config --cflags libmariadb)
MYSQL_LIBS := $(shell pkg-config --libs libmariadb)
CRYPTO_LIBS := $(shell pkg-config --libs libcrypto)

.PHONY: all test clean

all: build/communication

test: build/token_test
	./build/token_test

build/token_test: token_test.c | build
	$(CC) $(CFLAGS) -o $@ token_test.c

build:
	mkdir -p build

../ruleset/build/libruleset5.a:
	$(MAKE) -C ../ruleset build/libruleset5.a

../ruleset/build/libruleset6.a:
	$(MAKE) -C ../ruleset build/libruleset6.a

build/communication: communication.c ../ruleset/build/libruleset5.a ../ruleset/build/libruleset6.a | build
	$(CC) $(CFLAGS) $(MYSQL_CFLAGS) -o $@ communication.c ../ruleset/build/libruleset5.a ../ruleset/build/libruleset6.a $(MYSQL_LIBS) $(CRYPTO_LIBS) -lpthread

clean:
	rm -rf build
