#include "zset.h"
#include "lua.h"
#include "lauxlib.h"
#include <limits.h>
#include <string.h>

_Static_assert(sizeof(lua_Integer) == sizeof(int64_t), "lua-zset requires 64-bit lua_Integer");

#define ZSET_ACT_INSERTED  1
#define ZSET_ACT_UPDATED   2
#define ZSET_ACT_UNCHANGED 3
#define ZSET_ACT_REJECTED  4

static const char *zset_metatable = "zset.core";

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

static objid check_key(lua_State *L, int idx) {
    if (!lua_isinteger(L, idx)) {
        luaL_argerror(L, idx, "key must be an integer");
    }
    return (objid)lua_tointeger(L, idx);
}

static int8_t parse_dir_value(lua_State *L, int val_idx, int arg_idx) {
    if (lua_isinteger(L, val_idx)) {
        lua_Integer v = lua_tointeger(L, val_idx);
        if (v == 1) {
            return 1;
        }
        if (v == -1) {
            return -1;
        }
    }
    return (int8_t)luaL_argerror(L, arg_idx, "direction must be 1 (asc) or -1 (desc)");
}

static void parse_order_arg(lua_State *L, int arg_idx,
                            uint8_t *out_nkeys, int8_t *out_dirs, int8_t *out_key_dir) {
    if (lua_isnoneornil(L, arg_idx)) {
        *out_nkeys = 1;
        out_dirs[0] = 1;
        *out_key_dir = 1;
        return;
    }
    if (lua_isboolean(L, arg_idx)) {
        int8_t dir = lua_toboolean(L, arg_idx) ? -1 : 1;
        *out_nkeys = 1;
        out_dirs[0] = dir;
        *out_key_dir = dir;
        return;
    }
    if (lua_type(L, arg_idx) == LUA_TNUMBER) {
        lua_Integer r = luaL_checkinteger(L, arg_idx);
        int8_t dir = (r != 0) ? -1 : 1;
        *out_nkeys = 1;
        out_dirs[0] = dir;
        *out_key_dir = dir;
        return;
    }
    if (!lua_istable(L, arg_idx)) {
        luaL_argerror(L, arg_idx, "expected boolean, integer, or order table");
    }

    uint8_t seen = 0;
    uint8_t max_k = 0;
    uint8_t mask = 0;
    int8_t key_dir = 1;

    lua_pushnil(L);
    while (lua_next(L, arg_idx) != 0) {
        if (lua_isinteger(L, -2)) {
            lua_Integer k = lua_tointeger(L, -2);
            if (k < 1 || k > ZSET_MAX_KEYS) {
                luaL_argerror(L, arg_idx, "order dimension index out of range (1..8)");
            }
            uint8_t idx = (uint8_t)(k - 1);
            out_dirs[idx] = parse_dir_value(L, -1, arg_idx);
            if (!(mask & (uint8_t)(1u << idx))) {
                mask |= (uint8_t)(1u << idx);
                seen++;
            }
            if ((uint8_t)k > max_k) {
                max_k = (uint8_t)k;
            }
        } else if (lua_type(L, -2) == LUA_TSTRING) {
            size_t klen = 0;
            const char *ks = lua_tolstring(L, -2, &klen);
            if (klen == sizeof("key_dir") - 1 && memcmp(ks, "key_dir", sizeof("key_dir") - 1) == 0) {
                key_dir = parse_dir_value(L, -1, arg_idx);
            } else {
                luaL_argerror(L, arg_idx, "unexpected key in order table (only 1..8 and 'key_dir' allowed)");
            }
        } else {
            luaL_argerror(L, arg_idx, "unexpected key in order table (only 1..8 and 'key_dir' allowed)");
        }
        lua_pop(L, 1);
    }

    if (seen == 0) {
        luaL_argerror(L, arg_idx, "order table must specify at least 1 dimension");
    }
    if (seen != max_k) {
        luaL_argerror(L, arg_idx, "order table dimensions must be contiguous starting from 1");
    }

    *out_nkeys = seen;
    *out_key_dir = key_dir;
}

static void read_scores(lua_State *L, const zset *zs, int first_arg, int64_t *out) {
    uint8_t nkeys = zsetGetDims(zs);
    int top = lua_gettop(L);
    int expected_top = first_arg + (int)nkeys - 1;
    if (top != expected_top) {
        luaL_error(L, "expected %d score argument(s), got %d",
                   (int)nkeys, (top >= first_arg) ? (top - first_arg + 1) : 0);
    }
    for (uint8_t i = 0; i < nkeys; i++) {
        out[i] = (int64_t)luaL_checkinteger(L, first_arg + (int)i);
    }
}

static int lfree(lua_State *L) {
    lua_zset *ud = (lua_zset *)luaL_checkudata(L, 1, zset_metatable);
    if (ud->ob != NULL) {
        zsetFree(ud->ob);
        ud->ob = NULL;
    }
    return 0;
}

/* create(max_length?, order?) -> userdata */
static int lcreate(lua_State *L) {
    lua_Integer max_length = luaL_optinteger(L, 1, 0);
    luaL_argcheck(L, max_length >= 0 && (uint64_t)max_length <= SIZE_MAX, 1, "max_length out of range");

    uint8_t nkeys = 1;
    int8_t dirs[ZSET_MAX_KEYS];
    int8_t key_dir = 1;
    parse_order_arg(L, 2, &nkeys, dirs, &key_dir);

    lua_zset *ud = (lua_zset *)lua_newuserdatauv(L, sizeof(lua_zset), 1);
    ud->ob = NULL;
    luaL_getmetatable(L, zset_metatable);
    lua_setmetatable(L, -2);

    lua_newtable(L);
    lua_setiuservalue(L, -2, 1);

    ud->ob = zsetCreateMulti((size_t)max_length, nkeys, dirs, key_dir);
    if (ud->ob == NULL) {
        return luaL_error(L, "out of memory creating zset");
    }
    return 1;
}

/* update / update_if_better(self, key, s1, ..., sn) -> action, evicted_key|nil */
static int do_update(lua_State *L, int only_if_better) {
    zset *zs = check_zset(L, 1);
    objid ele = check_key(L, 2);
    int64_t newscores[ZSET_MAX_KEYS];
    read_scores(L, zs, 3, newscores);

    uint8_t nkeys = zsetGetDims(zs);
    lua_getiuservalue(L, 1, 1);
    int node_tbl = lua_gettop(L);

    int action = ZSET_ACT_UNCHANGED;
    int has_evicted = 0;
    objid evicted_ele = 0;

    for (;;) {
        lua_pushinteger(L, (lua_Integer)ele);
        int t = lua_rawget(L, node_tbl);
        skiplistNode *oldnode = (t == LUA_TLIGHTUSERDATA) ? (skiplistNode *)lua_touserdata(L, -1) : NULL;
        lua_pop(L, 1);

        if (oldnode == NULL) {
            if (zsetWouldBeEvicted(zs, newscores, ele)) {
                lua_pushinteger(L, ZSET_ACT_REJECTED);
                lua_pushnil(L);
                return 2;
            }

            /* Reserve slot in node_tbl first so Lua OOM never leaves an orphan node in skiplist.
             * A GC finalizer may run during table growth and mutate zs; re-verify uv[1] and slot. */
            lua_pushinteger(L, (lua_Integer)ele);
            lua_pushboolean(L, 0);
            lua_rawset(L, node_tbl);

            lua_getiuservalue(L, 1, 1);
            if (!lua_rawequal(L, -1, node_tbl)) {
                lua_replace(L, node_tbl);
                continue;
            }
            lua_pop(L, 1);

            lua_pushinteger(L, (lua_Integer)ele);
            int post_t = lua_rawget(L, node_tbl);
            lua_pop(L, 1);
            if (post_t != LUA_TBOOLEAN) {
                continue;
            }

            if (zsetWouldBeEvicted(zs, newscores, ele)) {
                lua_pushinteger(L, (lua_Integer)ele);
                lua_pushnil(L);
                lua_rawset(L, node_tbl);
                lua_pushinteger(L, ZSET_ACT_REJECTED);
                lua_pushnil(L);
                return 2;
            }

            skiplistNode *newnode = zslInsert(zs->zsl, newscores, ele);
            if (newnode == NULL) {
                /* Setting an existing key to nil does not allocate in Lua. */
                lua_pushinteger(L, (lua_Integer)ele);
                lua_pushnil(L);
                lua_rawset(L, node_tbl);
                return luaL_error(L, "out of memory inserting into zset");
            }
            /* Updating an existing key does not allocate in Lua. */
            lua_pushinteger(L, (lua_Integer)ele);
            lua_pushlightuserdata(L, newnode);
            lua_rawset(L, node_tbl);
            action = ZSET_ACT_INSERTED;
            break;
        } else {
            if (only_if_better) {
                if (zslCompare(zs->zsl, newscores, ele, oldnode->scores, ele) >= 0) {
                    lua_pushinteger(L, ZSET_ACT_UNCHANGED);
                    lua_pushnil(L);
                    return 2;
                }
            }
            if (zslScoresEqual(oldnode->scores, newscores, nkeys)) {
                lua_pushinteger(L, ZSET_ACT_UNCHANGED);
                lua_pushnil(L);
                return 2;
            }
            skiplistNode *newnode = zslUpdateScore(zs->zsl, oldnode->scores, ele, newscores);
            if (newnode == NULL) {
                return luaL_error(L, "failed to update zset score");
            }
            if (newnode != oldnode) {
                /* Updating an existing key does not allocate in Lua. */
                lua_pushinteger(L, (lua_Integer)ele);
                lua_pushlightuserdata(L, newnode);
                lua_rawset(L, node_tbl);
            }
            action = ZSET_ACT_UPDATED;
            break;
        }
    }

    if (zs->max_length > 0 && zsetGetLength(zs) > zs->max_length) {
        /* max_length is immutable so a single insert exceeds it by at most 1;
         * loop defensively to guarantee length <= max_length invariant. */
        while (zsetGetLength(zs) > zs->max_length) {
            objid buf[16];
            size_t excess = zsetGetLength(zs) - zs->max_length;
            size_t batch = (excess > 16) ? 16 : excess;
            size_t removed = zslDeleteRangeByRank(zs->zsl, zs->max_length + 1,
                                                  zs->max_length + batch, buf, batch);
            if (removed == 0) {
                break;
            }
            for (size_t i = 0; i < removed; i++) {
                lua_pushinteger(L, (lua_Integer)buf[i]);
                lua_pushnil(L);
                lua_rawset(L, node_tbl);
            }
            if (!has_evicted) {
                evicted_ele = buf[0];
                has_evicted = 1;
            }
        }
    }

    lua_pushinteger(L, action);
    if (has_evicted) {
        lua_pushinteger(L, (lua_Integer)evicted_ele);
    } else {
        lua_pushnil(L);
    }
    return 2;
}

static int lupdate(lua_State *L) {
    return do_update(L, 0);
}

static int lupdate_if_better(lua_State *L) {
    return do_update(L, 1);
}

/* has(self, key) -> boolean */
static int lhas(lua_State *L) {
    check_zset(L, 1);
    objid ele = check_key(L, 2);

    lua_getiuservalue(L, 1, 1);
    lua_pushinteger(L, (lua_Integer)ele);
    int exists = (lua_rawget(L, -2) == LUA_TLIGHTUSERDATA);
    lua_pushboolean(L, exists);
    return 1;
}

/* getscore(self, key) -> s1, ..., sn | nil */
static int lgetscore(lua_State *L) {
    zset *zs = check_zset(L, 1);
    objid ele = check_key(L, 2);

    lua_getiuservalue(L, 1, 1);
    lua_pushinteger(L, (lua_Integer)ele);
    if (lua_rawget(L, -2) != LUA_TLIGHTUSERDATA) {
        lua_pushnil(L);
        return 1;
    }

    const skiplistNode *node = (const skiplistNode *)lua_touserdata(L, -1);
    uint8_t nkeys = zsetGetDims(zs);
    luaL_checkstack(L, (int)nkeys, "too many score dimensions");
    for (uint8_t i = 0; i < nkeys; i++) {
        lua_pushinteger(L, (lua_Integer)node->scores[i]);
    }
    return (int)nkeys;
}

/* rank(self, key) -> rank(1-based) | nil */
static int lrank(lua_State *L) {
    zset *zs = check_zset(L, 1);
    objid ele = check_key(L, 2);

    lua_getiuservalue(L, 1, 1);
    lua_pushinteger(L, (lua_Integer)ele);
    if (lua_rawget(L, -2) != LUA_TLIGHTUSERDATA) {
        lua_pushnil(L);
        return 1;
    }

    const skiplistNode *node = (const skiplistNode *)lua_touserdata(L, -1);
    size_t rank = zsetGetRank(zs, node->scores, ele);
    if (rank == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, (lua_Integer)rank);
    return 1;
}

/* delete(self, key) -> boolean */
static int ldelete(lua_State *L) {
    zset *zs = check_zset(L, 1);
    objid ele = check_key(L, 2);

    lua_getiuservalue(L, 1, 1);
    int node_tbl = lua_gettop(L);

    lua_pushinteger(L, (lua_Integer)ele);
    if (lua_rawget(L, node_tbl) != LUA_TLIGHTUSERDATA) {
        lua_pushboolean(L, 0);
        return 1;
    }

    const skiplistNode *node = (const skiplistNode *)lua_touserdata(L, -1);
    lua_pop(L, 1);

    int deleted = zslDelete(zs->zsl, node->scores, ele, NULL);

    lua_pushinteger(L, (lua_Integer)ele);
    lua_pushnil(L);
    lua_rawset(L, node_tbl);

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
    int64_t scores[ZSET_MAX_KEYS];
} zset_range_item;

#define RANGE_STACK_BUF_SIZE 64

/* range(self, start, stop) -> entry[] */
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
    uint8_t nkeys = zsetGetDims(zs);
    size_t scores_bytes = (size_t)nkeys * sizeof(int64_t);
    skiplistNode *ln = (real_start == 0)
        ? zs->zsl->header->level[0].forward
        : zslGetElementByRank(zs->zsl, real_start + 1);

    size_t actual = 0;
    for (; actual < count && ln != NULL; actual++) {
        items[actual].ele = ln->ele;
        memcpy(items[actual].scores, ln->scores, scores_bytes);
        ln = ln->level[0].forward;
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
    int k_scores = 0;
    if (nkeys > 1) {
        lua_pushliteral(L, "scores");
        k_scores = lua_gettop(L);
    }

    for (size_t i = 0; i < actual; i++) {
        lua_createtable(L, 0, (nkeys > 1) ? 4 : 3);

        lua_pushvalue(L, k_key);
        lua_pushinteger(L, (lua_Integer)items[i].ele);
        lua_rawset(L, -3);

        lua_pushvalue(L, k_score);
        lua_pushinteger(L, (lua_Integer)items[i].scores[0]);
        lua_rawset(L, -3);

        if (nkeys > 1) {
            lua_pushvalue(L, k_scores);
            lua_createtable(L, (int)nkeys, 0);
            for (uint8_t d = 0; d < nkeys; d++) {
                lua_pushinteger(L, (lua_Integer)items[i].scores[d]);
                lua_rawseti(L, -2, (lua_Integer)(d + 1));
            }
            lua_rawset(L, -3);
        }

        lua_pushvalue(L, k_rank);
        lua_pushinteger(L, (lua_Integer)(real_start + i + 1));
        lua_rawset(L, -3);

        lua_rawseti(L, res_tbl, (lua_Integer)(i + 1));
    }

    lua_pop(L, (nkeys > 1) ? 4 : 3);
    return 1;
}

#define RANGE_KEYS_STACK_BUF_SIZE 128

/* range_keys(self, start?, stop?) -> key[] */
static int lrange_keys(lua_State *L) {
    zset *zs = check_zset(L, 1);
    lua_Integer start = luaL_optinteger(L, 2, 0);
    lua_Integer end = luaL_optinteger(L, 3, -1);

    size_t len = zsetGetLength(zs);
    size_t real_start = 0;
    size_t real_end = 0;
    if (!normalize_range(len, start, end, &real_start, &real_end)) {
        lua_createtable(L, 0, 0);
        return 1;
    }

    size_t count = real_end - real_start + 1;

    objid stack_buf[RANGE_KEYS_STACK_BUF_SIZE];
    objid *keys = stack_buf;
    int has_ud_buf = 0;

    if (count > RANGE_KEYS_STACK_BUF_SIZE) {
        size_t cap = 0;
        for (;;) {
            if (count > SIZE_MAX / sizeof(objid)) {
                return luaL_error(L, "range size overflow");
            }
            if (has_ud_buf) {
                lua_pop(L, 1);
                has_ud_buf = 0;
            }
            keys = (objid *)lua_newuserdatauv(L, count * sizeof(objid), 0);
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
    skiplistNode *ln = (real_start == 0)
        ? zs->zsl->header->level[0].forward
        : zslGetElementByRank(zs->zsl, real_start + 1);

    size_t actual = 0;
    for (; actual < count && ln != NULL; actual++) {
        keys[actual] = ln->ele;
        ln = ln->level[0].forward;
    }

    int narr = (actual > (size_t)INT_MAX) ? INT_MAX : (int)actual;
    lua_createtable(L, narr, 0);
    int res_tbl = lua_gettop(L);

    for (size_t i = 0; i < actual; i++) {
        lua_pushinteger(L, (lua_Integer)keys[i]);
        lua_rawseti(L, res_tbl, (lua_Integer)(i + 1));
    }

    return 1;
}

static int llen(lua_State *L) {
    zset *zs = check_zset(L, 1);
    lua_pushinteger(L, (lua_Integer)zsetGetLength(zs));
    return 1;
}

static int ldims(lua_State *L) {
    zset *zs = check_zset(L, 1);
    lua_pushinteger(L, (lua_Integer)zsetGetDims(zs));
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
    {"update_if_better", lupdate_if_better},
    {"has", lhas},
    {"getscore", lgetscore},
    {"rank", lrank},
    {"delete", ldelete},
    {"range", lrange},
    {"range_keys", lrange_keys},
    {"len", llen},
    {"dims", ldims},
    {"clear", lclear},
    {NULL, NULL}
};

int luaopen_zset_core(lua_State *L) {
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
    lua_pushinteger(L, ZSET_ACT_INSERTED);
    lua_setfield(L, -2, "INSERTED");
    lua_pushinteger(L, ZSET_ACT_UPDATED);
    lua_setfield(L, -2, "UPDATED");
    lua_pushinteger(L, ZSET_ACT_UNCHANGED);
    lua_setfield(L, -2, "UNCHANGED");
    lua_pushinteger(L, ZSET_ACT_REJECTED);
    lua_setfield(L, -2, "REJECTED");
    return 1;
}
