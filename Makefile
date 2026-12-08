LUA_INC ?= /usr/include/lua5.4
EXTRA_CFLAGS ?=
CFLAGS := -O2 -Wall -Wextra -fPIC -std=c11 $(EXTRA_CFLAGS)
CC ?= gcc

UNAME := $(shell uname)
ifeq ($(UNAME),Darwin)
	SHARED := -bundle -undefined dynamic_lookup
else
	SHARED := -shared
endif

OBJS := zset.o lua-zset.o

all: zset.so

linux: zset.so

zset.so: $(OBJS)
	$(CC) $(SHARED) -o $@ $(OBJS)

lua-zset: zset.o lua-zset.o
	$(CC) -shared -o $@.dll $(OBJS) -L/usr/local/bin -llua5.4

zset.o: zset.c zset.h
	$(CC) $(CFLAGS) -I. -c -o $@ zset.c

lua-zset.o: lua-zset.c zset.h
	$(CC) $(CFLAGS) -I. -I$(LUA_INC) -c -o $@ lua-zset.c

clean:
	rm -f zset.so lua-zset.dll $(OBJS)

.PHONY: all linux lua-zset clean
