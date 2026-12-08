LUA_INC ?=
LUA_LIB ?= -L/usr/local/bin -llua5.4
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

lua-zset: $(OBJS)
	$(CC) -shared -o $@.dll $(OBJS) $(LUA_LIB)

zset.o: zset.c zset.h
	$(CC) $(CFLAGS) -I. -c -o $@ zset.c

lua-zset.o: lua-zset.c zset.h | check-lua-inc
	$(CC) $(CFLAGS) -I. -I$(LUA_INC) -c -o $@ lua-zset.c

check-lua-inc:
ifeq ($(strip $(LUA_INC)),)
	@echo "LUA_INC is empty. usage: make LUA_INC=/path/to/skynet/3rd/lua" >&2; exit 1
endif
	@test -f "$(LUA_INC)/lua.h" \
		|| { echo "lua.h not found in LUA_INC=$(LUA_INC)" >&2; exit 1; }

clean:
	rm -f zset.so lua-zset.dll $(OBJS)

.PHONY: all linux lua-zset clean check-lua-inc
