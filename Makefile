LUA_INC ?=
LUA_LIB ?= -L/usr/local/bin -llua5.4
EXTRA_CFLAGS ?=
CFLAGS := -O2 -Wall -Wextra -fPIC -std=c11 $(EXTRA_CFLAGS)
TARGET ?= zset/core.so
CC ?= gcc

UNAME := $(shell uname)
ifeq ($(UNAME),Darwin)
	SHARED := -bundle -undefined dynamic_lookup
else
	SHARED := -shared
endif

OBJS := zset.o lua-zset.o

all: $(TARGET)

linux: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(SHARED) -o $@ $(OBJS)

lua-zset: $(OBJS)
	@mkdir -p zset
	$(CC) -shared -o zset/core.dll $(OBJS) $(LUA_LIB)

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
	rm -f $(TARGET) zset/core.dll $(OBJS)
	@rmdir zset 2>/dev/null || true

.PHONY: all linux lua-zset clean check-lua-inc
