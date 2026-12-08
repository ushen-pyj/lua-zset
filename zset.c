#include "zset.h"
#include <stdlib.h>

static inline int _objid_cmp(objid a, objid b) {
    return (a < b) ? -1 : (a > b ? 1 : 0);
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

static skiplistNode *_zslCreateNode(int level, int64_t score, objid ele) {
    skiplistNode *zn = malloc(sizeof(*zn) + (size_t)level * sizeof(struct skiplistLevel));
    if (!zn) {
        return NULL;
    }
    zn->score = score;
    zn->ele = ele;
    zn->backward = NULL;
    return zn;
}

static void _zslFreeNode(skiplistNode *node) {
    free(node);
}

static skiplist *_zslCreate(void) {
    skiplist *zsl = malloc(sizeof(*zsl));
    if (!zsl) {
        return NULL;
    }
    zsl->header = _zslCreateNode(ZSKIPLIST_MAXLEVEL, 0, 0);
    if (!zsl->header) {
        free(zsl);
        return NULL;
    }
    zsl->level = 1;
    zsl->length = 0;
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
    int64_t score = newnode->score;
    objid ele = newnode->ele;

    skiplistNode *x = zsl->header;
    for (int i = zsl->level - 1; i >= 0; i--) {
        rank[i] = (i == zsl->level - 1) ? 0 : rank[i + 1];
        while (x->level[i].forward &&
               (x->level[i].forward->score < score ||
                (x->level[i].forward->score == score &&
                 _objid_cmp(x->level[i].forward->ele, ele) < 0))) {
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

zset *zsetCreate(size_t max_length, int reverse) {
    zset *zs = malloc(sizeof(*zs));
    if (!zs) {
        return NULL;
    }
    zs->zsl = _zslCreate();
    if (!zs->zsl) {
        free(zs);
        return NULL;
    }
    zs->reverse = reverse ? 1 : 0;
    zs->max_length = max_length;
    return zs;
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

skiplistNode *zslInsert(skiplist *zsl, int64_t score, objid ele) {
    if (!zsl) {
        return NULL;
    }
    int level = _zslRandomLevel(zsl);
    skiplistNode *newnode = _zslCreateNode(level, score, ele);
    if (!newnode) {
        return NULL;
    }
    return _zslInsertNode(zsl, newnode, level);
}

skiplistNode *zslUpdateScore(skiplist *zsl, int64_t curscore, objid ele, int64_t newscore) {
    if (!zsl) {
        return NULL;
    }

    skiplistNode *update[ZSKIPLIST_MAXLEVEL];
    skiplistNode *x = zsl->header;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward &&
               (x->level[i].forward->score < curscore ||
                (x->level[i].forward->score == curscore &&
                 _objid_cmp(x->level[i].forward->ele, ele) < 0))) {
            x = x->level[i].forward;
        }
        update[i] = x;
    }

    x = x->level[0].forward;
    if (!x || x->score != curscore || x->ele != ele) {
        return NULL;
    }

    if (curscore == newscore) {
        return x;
    }

    if ((x->backward == NULL || x->backward->score < newscore) &&
        (x->level[0].forward == NULL || x->level[0].forward->score > newscore)) {
        x->score = newscore;
        return x;
    }

    /* Pre-allocate before deleting so OOM leaves the skiplist intact. */
    int level = _zslRandomLevel(zsl);
    skiplistNode *newnode = _zslCreateNode(level, newscore, x->ele);
    if (!newnode) {
        return NULL;
    }

    _zslDeleteNode(zsl, x, update);
    _zslInsertNode(zsl, newnode, level);
    _zslFreeNode(x);
    return newnode;
}

int zslDelete(skiplist *zsl, int64_t score, objid ele, skiplistNode **node) {
    if (!zsl) {
        return 0;
    }

    skiplistNode *update[ZSKIPLIST_MAXLEVEL];
    skiplistNode *x = zsl->header;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward &&
               (x->level[i].forward->score < score ||
                (x->level[i].forward->score == score &&
                 _objid_cmp(x->level[i].forward->ele, ele) < 0))) {
            x = x->level[i].forward;
        }
        update[i] = x;
    }

    x = x->level[0].forward;
    if (x && x->score == score && x->ele == ele) {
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

size_t zslGetRank(const skiplist *zsl, int64_t score, objid ele) {
    if (!zsl) {
        return 0;
    }

    skiplistNode *x = zsl->header;
    size_t rank = 0;
    for (int i = zsl->level - 1; i >= 0; i--) {
        while (x->level[i].forward &&
               (x->level[i].forward->score < score ||
                (x->level[i].forward->score == score &&
                 _objid_cmp(x->level[i].forward->ele, ele) <= 0))) {
            rank += x->level[i].span;
            x = x->level[i].forward;
        }
        if (x != zsl->header && x->score == score && x->ele == ele) {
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

size_t zsetGetRank(const zset *zs, int64_t score, objid ele) {
    if (!zs || !zs->zsl) {
        return 0;
    }
    size_t rank = zslGetRank(zs->zsl, score, ele);
    if (rank == 0) {
        return 0;
    }
    return zs->reverse ? (zs->zsl->length - rank + 1) : rank;
}

int zsetWouldBeEvicted(const zset *zs, int64_t score, objid ele) {
    if (!zs || !zs->zsl || zs->max_length == 0 || zs->zsl->length < zs->max_length) {
        return 0;
    }
    const skiplistNode *worst = zs->reverse ? zs->zsl->header->level[0].forward : zs->zsl->tail;
    if (!worst) {
        return 0;
    }
    int cmp = (score < worst->score) ? -1 : (score > worst->score ? 1 : _objid_cmp(ele, worst->ele));
    return zs->reverse ? (cmp < 0) : (cmp > 0);
}
