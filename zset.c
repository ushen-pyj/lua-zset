#include "zset.h"
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(skiplistNode) % alignof(int64_t) == 0,
               "skiplistNode must be aligned for int64_t scores");
_Static_assert(alignof(skiplistLevel) <= alignof(int64_t),
               "skiplistLevel alignment must not exceed int64_t");

static inline int _cmp_i64(int64_t a, int64_t b, int8_t dir) {
    int cmp = (a < b) ? -1 : (a > b ? 1 : 0);
    return dir < 0 ? -cmp : cmp;
}

int zslCompare(const skiplist *zsl, const int64_t *scores_a, objid ele_a,
               const int64_t *scores_b, objid ele_b) {
    uint8_t nkeys = zsl->nkeys;
    for (uint8_t i = 0; i < nkeys; i++) {
        if (scores_a[i] != scores_b[i]) {
            return _cmp_i64(scores_a[i], scores_b[i], zsl->dirs[i]);
        }
    }
    if (ele_a != ele_b) {
        return _cmp_i64(ele_a, ele_b, zsl->key_dir);
    }
    return 0;
}

int zslScoresEqual(const int64_t *a, const int64_t *b, uint8_t nkeys) {
    for (uint8_t i = 0; i < nkeys; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

static uint64_t _zslSeed(const void *ptr) {
    static uint64_t seq = 0;
    uint64_t s = __atomic_add_fetch(&seq, 1, __ATOMIC_RELAXED);
    uint64_t z = ((uint64_t)(uintptr_t)ptr) ^ (s * 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z = z ^ (z >> 31);
    return z != 0 ? z : 0x9E3779B97F4A7C15ULL;
}

static uint64_t _zslNextRand(skiplist *zsl) {
    uint64_t x = zsl->rng_state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    zsl->rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static int _zslRandomLevel(skiplist *zsl) {
    static const uint64_t threshold = (uint64_t)(ZSKIPLIST_P * 0x10000);
    int level = 1;
    while (level < ZSKIPLIST_MAXLEVEL && (_zslNextRand(zsl) >> 48) < threshold) {
        level += 1;
    }
    return level;
}

static skiplistNode *_zslCreateNode(int level, uint8_t nkeys, const int64_t *scores, objid ele) {
    size_t scores_bytes = (size_t)nkeys * sizeof(int64_t);
    size_t total = sizeof(skiplistNode) + scores_bytes + (size_t)level * sizeof(skiplistLevel);
    skiplistNode *zn = malloc(total);
    if (!zn) {
        return NULL;
    }
    zn->ele = ele;
    zn->backward = NULL;
    zn->level = (skiplistLevel *)((char *)zn + sizeof(skiplistNode) + scores_bytes);
    if (scores) {
        memcpy(zn->scores, scores, scores_bytes);
    } else {
        memset(zn->scores, 0, scores_bytes);
    }
    return zn;
}

static void _zslFreeNode(skiplistNode *node) {
    free(node);
}

static skiplist *_zslCreate(uint8_t nkeys, const int8_t *dirs, int8_t key_dir) {
    if (nkeys == 0 || nkeys > ZSET_MAX_KEYS || !dirs) {
        return NULL;
    }
    skiplist *zsl = malloc(sizeof(*zsl));
    if (!zsl) {
        return NULL;
    }
    zsl->header = _zslCreateNode(ZSKIPLIST_MAXLEVEL, nkeys, NULL, 0);
    if (!zsl->header) {
        free(zsl);
        return NULL;
    }
    zsl->level = 1;
    zsl->length = 0;
    zsl->nkeys = nkeys;
    for (uint8_t i = 0; i < nkeys; i++) {
        zsl->dirs[i] = dirs[i] < 0 ? -1 : 1;
    }
    for (uint8_t i = nkeys; i < ZSET_MAX_KEYS; i++) {
        zsl->dirs[i] = 1;
    }
    zsl->key_dir = key_dir < 0 ? -1 : 1;
    zsl->rng_state = _zslSeed(zsl);
    for (int j = 0; j < ZSKIPLIST_MAXLEVEL; j++) {
        zsl->header->level[j].forward = NULL;
        zsl->header->level[j].span = 0;
    }
    zsl->header->backward = NULL;
    zsl->tail = NULL;
    return zsl;
}

static void _zslClearNodes(skiplist *zsl) {
    skiplistNode *node = zsl->header->level[0].forward;
    while (node) {
        skiplistNode *next = node->level[0].forward;
        _zslFreeNode(node);
        node = next;
    }
    for (int j = 0; j < ZSKIPLIST_MAXLEVEL; j++) {
        zsl->header->level[j].forward = NULL;
        zsl->header->level[j].span = 0;
    }
    zsl->header->backward = NULL;
    zsl->tail = NULL;
    zsl->level = 1;
    zsl->length = 0;
}

static void _zslFree(skiplist *zsl) {
    if (!zsl) {
        return;
    }
    _zslClearNodes(zsl);
    free(zsl->header);
    free(zsl);
}

static void _zslDeleteNode(skiplist *zsl, skiplistNode *x, skiplistNode **update) {
    for (int i = 0; i < zsl->level; i++) {
        if (update[i]->level[i].forward == x) {
            update[i]->level[i].span = update[i]->level[i].span + x->level[i].span - 1;
            update[i]->level[i].forward = x->level[i].forward;
        } else {
            update[i]->level[i].span -= 1;
        }
    }
    if (x->level[0].forward) {
        x->level[0].forward->backward = x->backward;
    } else {
        zsl->tail = x->backward;
    }
    while (zsl->level > 1 && zsl->header->level[zsl->level - 1].forward == NULL) {
        zsl->level--;
    }
    zsl->length--;
}

static skiplistNode *_zslInsertNode(skiplist *zsl, skiplistNode *newnode, int level) {
    skiplistNode *update[ZSKIPLIST_MAXLEVEL];
    size_t rank[ZSKIPLIST_MAXLEVEL];
    const int64_t *scores = newnode->scores;
    objid ele = newnode->ele;

    skiplistNode *x = zsl->header;
    for (int i = zsl->level - 1; i >= 0; i--) {
        rank[i] = (i == zsl->level - 1) ? 0 : rank[i + 1];
        while (x->level[i].forward &&
               zslCompare(zsl, x->level[i].forward->scores, x->level[i].forward->ele, scores, ele) < 0) {
            rank[i] += x->level[i].span;
            x = x->level[i].forward;
        }
        update[i] = x;
    }

    if (level > zsl->level) {
        for (int i = zsl->level; i < level; i++) {
            rank[i] = 0;
            update[i] = zsl->header;
            update[i]->level[i].span = zsl->length;
        }
        zsl->level = level;
    }

    for (int i = 0; i < level; i++) {
        newnode->level[i].forward = update[i]->level[i].forward;
        update[i]->level[i].forward = newnode;

        newnode->level[i].span = update[i]->level[i].span - (rank[0] - rank[i]);
        update[i]->level[i].span = (rank[0] - rank[i]) + 1;
    }

    for (int i = level; i < zsl->level; i++) {
        update[i]->level[i].span++;
    }

    newnode->backward = (update[0] == zsl->header) ? NULL : update[0];
    if (newnode->level[0].forward) {
        newnode->level[0].forward->backward = newnode;
    } else {
        zsl->tail = newnode;
    }
    zsl->length++;
    return newnode;
}

zset *zsetCreateMulti(size_t max_length, uint8_t nkeys, const int8_t *dirs, int8_t key_dir) {
    if (nkeys == 0 || nkeys > ZSET_MAX_KEYS || !dirs) {
        return NULL;
    }
    zset *zs = malloc(sizeof(*zs));
    if (!zs) {
        return NULL;
    }
    zs->zsl = _zslCreate(nkeys, dirs, key_dir);
    if (!zs->zsl) {
        free(zs);
        return NULL;
    }
    zs->max_length = max_length;
    return zs;
}

zset *zsetCreate(size_t max_length, int reverse) {
    int8_t dir = reverse ? -1 : 1;
    return zsetCreateMulti(max_length, 1, &dir, dir);
}

void zsetFree(zset *zs) {
    if (!zs) {
        return;
    }
    _zslFree(zs->zsl);
    free(zs);
}

void zsetClear(zset *zs) {
    if (!zs || !zs->zsl) {
        return;
    }
    _zslClearNodes(zs->zsl);
}

skiplistNode *zslInsert(skiplist *zsl, const int64_t *scores, objid ele) {
    if (!zsl || !scores) {
        return NULL;
    }
    int level = _zslRandomLevel(zsl);
    skiplistNode *newnode = _zslCreateNode(level, zsl->nkeys, scores, ele);
    if (!newnode) {
        return NULL;
    }
    return _zslInsertNode(zsl, newnode, level);
}

skiplistNode *zslUpdateScore(skiplist *zsl, const int64_t *curscores, objid ele, const int64_t *newscores) {
    if (!zsl || !curscores || !newscores) {
        return NULL;
    }

    skiplistNode *update[ZSKIPLIST_MAXLEVEL];
    skiplistNode *x = zsl->header;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward &&
               zslCompare(zsl, x->level[i].forward->scores, x->level[i].forward->ele, curscores, ele) < 0) {
            x = x->level[i].forward;
        }
        update[i] = x;
    }

    x = x->level[0].forward;
    if (!x || x->ele != ele || !zslScoresEqual(x->scores, curscores, zsl->nkeys)) {
        return NULL;
    }

    if (zslScoresEqual(curscores, newscores, zsl->nkeys)) {
        return x;
    }

    if ((x->backward == NULL ||
         zslCompare(zsl, x->backward->scores, x->backward->ele, newscores, ele) < 0) &&
        (x->level[0].forward == NULL ||
         zslCompare(zsl, newscores, ele, x->level[0].forward->scores, x->level[0].forward->ele) < 0)) {
        memcpy(x->scores, newscores, (size_t)zsl->nkeys * sizeof(int64_t));
        return x;
    }

    /* Pre-allocate before deleting so OOM leaves the skiplist intact. */
    int level = _zslRandomLevel(zsl);
    skiplistNode *newnode = _zslCreateNode(level, zsl->nkeys, newscores, x->ele);
    if (!newnode) {
        return NULL;
    }

    _zslDeleteNode(zsl, x, update);
    _zslInsertNode(zsl, newnode, level);
    _zslFreeNode(x);
    return newnode;
}

int zslDelete(skiplist *zsl, const int64_t *scores, objid ele, skiplistNode **node) {
    if (!zsl || !scores) {
        return 0;
    }

    skiplistNode *update[ZSKIPLIST_MAXLEVEL];
    skiplistNode *x = zsl->header;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward &&
               zslCompare(zsl, x->level[i].forward->scores, x->level[i].forward->ele, scores, ele) < 0) {
            x = x->level[i].forward;
        }
        update[i] = x;
    }

    x = x->level[0].forward;
    if (x && x->ele == ele && zslScoresEqual(x->scores, scores, zsl->nkeys)) {
        _zslDeleteNode(zsl, x, update);
        if (!node) {
            _zslFreeNode(x);
        } else {
            *node = x;
        }
        return 1;
    }
    return 0;
}

skiplistNode *zslGetElementByRank(const skiplist *zsl, size_t rank) {
    if (!zsl || rank == 0 || rank > zsl->length) {
        return NULL;
    }

    skiplistNode *x = zsl->header;
    size_t traversed = 0;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward && (traversed + x->level[i].span) <= rank) {
            traversed += x->level[i].span;
            x = x->level[i].forward;
        }
        if (traversed == rank) {
            return x;
        }
    }
    return NULL;
}

size_t zslGetRank(const skiplist *zsl, const int64_t *scores, objid ele) {
    if (!zsl || !scores) {
        return 0;
    }

    skiplistNode *x = zsl->header;
    size_t rank = 0;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward &&
               zslCompare(zsl, x->level[i].forward->scores, x->level[i].forward->ele, scores, ele) <= 0) {
            rank += x->level[i].span;
            x = x->level[i].forward;
        }
        if (x != zsl->header && x->ele == ele && zslScoresEqual(x->scores, scores, zsl->nkeys)) {
            return rank;
        }
    }
    return 0;
}

size_t zslDeleteRangeByRank(skiplist *zsl, size_t start, size_t end, objid *removed_buf, size_t buf_cap) {
    if (!zsl || start == 0 || start > end || start > zsl->length) {
        return 0;
    }
    if (end > zsl->length) {
        end = zsl->length;
    }
    if (removed_buf) {
        if (buf_cap == 0) {
            return 0;
        }
        size_t count = end - start + 1;
        if (count > buf_cap) {
            end = start + buf_cap - 1;
        }
    }

    skiplistNode *update[ZSKIPLIST_MAXLEVEL];
    size_t traversed = 0;
    skiplistNode *x = zsl->header;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward && (traversed + x->level[i].span) < start) {
            traversed += x->level[i].span;
            x = x->level[i].forward;
        }
        update[i] = x;
    }

    traversed++;
    x = x->level[0].forward;
    size_t removed = 0;
    while (x && traversed <= end) {
        skiplistNode *next = x->level[0].forward;
        if (removed_buf) {
            removed_buf[removed] = x->ele;
        }
        _zslDeleteNode(zsl, x, update);
        _zslFreeNode(x);
        removed++;
        traversed++;
        x = next;
    }
    return removed;
}

size_t zsetGetLength(const zset *zs) {
    if (!zs || !zs->zsl) {
        return 0;
    }
    return zs->zsl->length;
}

uint8_t zsetGetDims(const zset *zs) {
    if (!zs || !zs->zsl) {
        return 0;
    }
    return zs->zsl->nkeys;
}

size_t zsetGetRank(const zset *zs, const int64_t *scores, objid ele) {
    if (!zs || !zs->zsl) {
        return 0;
    }
    return zslGetRank(zs->zsl, scores, ele);
}

int zsetWouldBeEvicted(const zset *zs, const int64_t *scores, objid ele) {
    if (!zs || !zs->zsl || !scores || zs->max_length == 0 || zs->zsl->length < zs->max_length) {
        return 0;
    }
    const skiplistNode *worst = zs->zsl->tail;
    if (!worst) {
        return 0;
    }
    return zslCompare(zs->zsl, scores, ele, worst->scores, worst->ele) > 0;
}
