#include "zset.h"
#include "lua.h"
#include "lauxlib.h"
#include <limits.h>

_Static_assert(sizeof(lua_Integer) == sizeof(int64_t), "lua-zset requires 64-bit lua_Integer");

static const char *zset_metatable = "lua-zset";

typedef struct lua_zset {
    zset *ob;
} lua_zset;

static zset *check_zset(lua_State *L, int idx) {
    lua_zset *ud = (lua_zset *)luaL_checkudata(L, idx, zset_metatable);
    if (ud->ob == NULL) {
        luaL_error(L, "attempt to use a freed zset");
    }
    return ud->ob;
}

static int lfree(lua_State *L) {
    lua_zset *ud = (lua_zset *)luaL_checkudata(L, 1, zset_metatable);
    if (ud->ob != NULL) {
        zsetFree(ud->ob);
        ud->ob = NULL;
    }
    return 0;
}

static int lcreate(lua_State *L) {
    lua_Integer max_length = luaL_optinteger(L, 1, 0);
    luaL_argcheck(L, max_length >= 0 && (uint64_t)max_length <= SIZE_MAX, 1, "max_length out of range");

    int reverse = 0;
    if (lua_isboolean(L, 2)) {
        reverse = lua_toboolean(L, 2);
    } else if (!lua_isnoneornil(L, 2)) {
        reverse = luaL_checkinteger(L, 2) != 0;
    }

    lua_zset *ud = (lua_zset *)lua_newuserdatauv(L, sizeof(lua_zset), 1);
    ud->ob = NULL;
    luaL_getmetatable(L, zset_metatable);
    lua_setmetatable(L, -2);

    lua_newtable(L);
    lua_setiuservalue(L, -2, 1);

    ud->ob = zsetCreate((size_t)max_length, reverse);
    if (ud->ob == NULL) {
        return luaL_error(L, "out of memory creating zset");
    }
    return 1;
}

static int lupdate(lua_State *L) {
    zset *zs = check_zset(L, 1);
    objid ele = (objid)luaL_checkinteger(L, 2);
    int64_t newscore = (int64_t)luaL_checkinteger(L, 3);

    lua_getiuservalue(L, 1, 1);
    int score_tbl = lua_gettop(L);

    lua_pushinteger(L, (lua_Integer)ele);
    int t = lua_rawget(L, score_tbl);

    if (t == LUA_TNIL) {
        lua_pop(L, 1);
        if (zsetWouldBeEvicted(zs, newscore, ele)) {
            lua_createtable(L, 1, 0);
            lua_pushinteger(L, (lua_Integer)ele);
            lua_rawseti(L, -2, 1);
            return 1;
        }
        /* Update Lua table first so Lua OOM never leaves an orphan node in skiplist. */
        lua_pushinteger(L, (lua_Integer)ele);
        lua_pushinteger(L, (lua_Integer)newscore);
        lua_rawset(L, score_tbl);

        if (zslInsert(zs->zsl, newscore, ele) == NULL) {
            /* Setting an existing key to nil does not allocate in Lua. */
            lua_pushinteger(L, (lua_Integer)ele);
            lua_pushnil(L);
            lua_rawset(L, score_tbl);
            return luaL_error(L, "out of memory inserting into zset");
        }
    } else {
        int64_t curscore = (int64_t)lua_tointeger(L, -1);
        lua_pop(L, 1);
        if (curscore != newscore) {
            if (zslUpdateScore(zs->zsl, curscore, ele, newscore) == NULL) {
                return luaL_error(L, "failed to update zset score");
            }
            /* Updating an existing key does not allocate in Lua. */
            lua_pushinteger(L, (lua_Integer)ele);
            lua_pushinteger(L, (lua_Integer)newscore);
            lua_rawset(L, score_tbl);
        }
    }

    size_t len = zsetGetLength(zs);
    if (zs->max_length > 0 && len > zs->max_length) {
        size_t excess = len - zs->max_length;
        int narr = (excess > (size_t)INT_MAX) ? INT_MAX : (int)excess;
        lua_createtable(L, narr, 0);
        int result_tbl = lua_gettop(L);
        lua_Integer out_idx = 0;

        while (zsetGetLength(zs) > zs->max_length) {
            size_t cur_len = zsetGetLength(zs);
            size_t batch = cur_len - zs->max_length;
            if (batch > 16) {
                batch = 16;
            }
            size_t del_start = zs->reverse ? 1 : (cur_len - batch + 1);
            size_t del_end = zs->reverse ? batch : cur_len;
            objid buf[16];
            size_t removed = zslDeleteRangeByRank(zs->zsl, del_start, del_end, buf, batch);
            if (removed == 0) {
                break;
            }
            /* Remove all evicted keys from score_tbl first (no allocation). */
            for (size_t i = 0; i < removed; i++) {
                lua_pushinteger(L, (lua_Integer)buf[i]);
                lua_pushnil(L);
                lua_rawset(L, score_tbl);
            }
            for (size_t i = 0; i < removed; i++) {
                lua_pushinteger(L, (lua_Integer)buf[i]);
                lua_rawseti(L, result_tbl, ++out_idx);
            }
        }
        return 1;
    }

    lua_pushnil(L);
    return 1;
}

static int lgetscore(lua_State *L) {
    check_zset(L, 1);
    objid ele = (objid)luaL_checkinteger(L, 2);

    lua_getiuservalue(L, 1, 1);
    lua_pushinteger(L, (lua_Integer)ele);
    lua_rawget(L, -2);
    return 1;
}

static int lrank(lua_State *L) {
    zset *zs = check_zset(L, 1);
    objid ele = (objid)luaL_checkinteger(L, 2);

    lua_getiuservalue(L, 1, 1);
    lua_pushinteger(L, (lua_Integer)ele);
    if (lua_rawget(L, -2) == LUA_TNIL) {
        return 1;
    }

    int64_t score = (int64_t)lua_tointeger(L, -1);
    size_t rank = zsetGetRank(zs, score, ele);
    if (rank == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, (lua_Integer)rank);
    return 1;
}

static int ldelete(lua_State *L) {
    zset *zs = check_zset(L, 1);
    objid ele = (objid)luaL_checkinteger(L, 2);

    lua_getiuservalue(L, 1, 1);
    int score_tbl = lua_gettop(L);

    lua_pushinteger(L, (lua_Integer)ele);
    if (lua_rawget(L, score_tbl) == LUA_TNIL) {
        lua_pushboolean(L, 0);
        return 1;
    }

    int64_t score = (int64_t)lua_tointeger(L, -1);
    lua_pop(L, 1);

    int deleted = zslDelete(zs->zsl, score, ele, NULL);

    lua_pushinteger(L, (lua_Integer)ele);
    lua_pushnil(L);
    lua_rawset(L, score_tbl);

    lua_pushboolean(L, deleted);
    return 1;
}

static int normalize_range(size_t len, lua_Integer start, lua_Integer end,
                           size_t *out_start, size_t *out_end) {
    if (len == 0) {
        return 0;
    }

    size_t s;
    if (start < 0) {
        uint64_t neg = (uint64_t)(-(start + 1)) + 1;
        s = (neg >= len) ? 0 : (len - (size_t)neg);
    } else {
        if ((uint64_t)start >= len) {
            return 0;
        }
        s = (size_t)start;
    }

    size_t e;
    if (end < 0) {
        uint64_t neg = (uint64_t)(-(end + 1)) + 1;
        if (neg > len) {
            return 0;
        }
        e = len - (size_t)neg;
    } else {
        e = ((uint64_t)end >= len) ? (len - 1) : (size_t)end;
    }

    if (s > e) {
        return 0;
    }
    *out_start = s;
    *out_end = e;
    return 1;
}

typedef struct zset_range_item {
    objid ele;
    int64_t score;
} zset_range_item;

#define RANGE_STACK_BUF_SIZE 64

static int lrange(lua_State *L) {
    zset *zs = check_zset(L, 1);
    lua_Integer start = luaL_checkinteger(L, 2);
    lua_Integer end = luaL_checkinteger(L, 3);

    size_t len = zsetGetLength(zs);
    size_t real_start = 0;
    size_t real_end = 0;
    if (!normalize_range(len, start, end, &real_start, &real_end)) {
        lua_createtable(L, 0, 0);
        return 1;
    }

    size_t count = real_end - real_start + 1;

    zset_range_item stack_buf[RANGE_STACK_BUF_SIZE];
    zset_range_item *items = stack_buf;
    int has_ud_buf = 0;

    if (count > RANGE_STACK_BUF_SIZE) {
        size_t cap = 0;
        for (;;) {
            if (count > SIZE_MAX / sizeof(zset_range_item)) {
                return luaL_error(L, "range size overflow");
            }
            if (has_ud_buf) {
                lua_pop(L, 1);
                has_ud_buf = 0;
            }
            items = (zset_range_item *)lua_newuserdatauv(L, count * sizeof(zset_range_item), 0);
            has_ud_buf = 1;
            cap = count;

            /* lua_newuserdatauv may trigger GC finalizers that mutate zs;
             * recompute the range against the post-GC state. */
            len = zsetGetLength(zs);
            if (!normalize_range(len, start, end, &real_start, &real_end)) {
                lua_pop(L, 1);
                lua_createtable(L, 0, 0);
                return 1;
            }
            count = real_end - real_start + 1;
            if (count <= cap) {
                break;
            }
        }
    }

    /* No Lua API calls until the snapshot completes, so skiplist nodes stay valid. */
    skiplistNode *ln;
    if (zs->reverse) {
        size_t rank = len - real_start;
        ln = (real_start == 0) ? zs->zsl->tail : zslGetElementByRank(zs->zsl, rank);
    } else {
        ln = (real_start == 0) ? zs->zsl->header->level[0].forward : zslGetElementByRank(zs->zsl, real_start + 1);
    }

    size_t actual = 0;
    for (; actual < count && ln != NULL; actual++) {
        items[actual].ele = ln->ele;
        items[actual].score = ln->score;
        ln = zs->reverse ? ln->backward : ln->level[0].forward;
    }

    int narr = (actual > (size_t)INT_MAX) ? INT_MAX : (int)actual;
    lua_createtable(L, narr, 0);
    int res_tbl = lua_gettop(L);
    lua_pushliteral(L, "key");
    int k_key = lua_gettop(L);
    lua_pushliteral(L, "score");
    int k_score = lua_gettop(L);
    lua_pushliteral(L, "rank");
    int k_rank = lua_gettop(L);

    for (size_t i = 0; i < actual; i++) {
        lua_createtable(L, 0, 3);

        lua_pushvalue(L, k_key);
        lua_pushinteger(L, (lua_Integer)items[i].ele);
        lua_rawset(L, -3);

        lua_pushvalue(L, k_score);
        lua_pushinteger(L, (lua_Integer)items[i].score);
        lua_rawset(L, -3);

        lua_pushvalue(L, k_rank);
        lua_pushinteger(L, (lua_Integer)(real_start + i + 1));
        lua_rawset(L, -3);

        lua_rawseti(L, res_tbl, (lua_Integer)(i + 1));
    }

    lua_pop(L, 3);
    return 1;
}

static int llen(lua_State *L) {
    zset *zs = check_zset(L, 1);
    lua_pushinteger(L, (lua_Integer)zsetGetLength(zs));
    return 1;
}

static int lclear(lua_State *L) {
    zset *zs = check_zset(L, 1);
    lua_newtable(L);
    zsetClear(zs);
    lua_setiuservalue(L, 1, 1);
    return 0;
}

static const struct luaL_Reg zsetlib[] = {
    {"create", lcreate},
    {NULL, NULL}
};

static const struct luaL_Reg zset_methods[] = {
    {"update", lupdate},
    {"getscore", lgetscore},
    {"rank", lrank},
    {"delete", ldelete},
    {"range", lrange},
    {"len", llen},
    {"clear", lclear},
    {NULL, NULL}
};

int luaopen_zset(lua_State *L) {
    luaL_newmetatable(L, zset_metatable);
    luaL_newlib(L, zset_methods);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, llen);
    lua_setfield(L, -2, "__len");
    lua_pushcfunction(L, lfree);
    lua_setfield(L, -2, "__gc");
    lua_pushstring(L, "protected");
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);

    luaL_newlib(L, zsetlib);
    return 1;
}
