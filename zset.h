#ifndef ZSET_H
#define ZSET_H

#include <stddef.h>
#include <stdint.h>

#define ZSKIPLIST_MAXLEVEL 32
#define ZSKIPLIST_P 0.25

typedef int64_t objid;

typedef struct skiplistNode {
    objid ele;
    int64_t score;
    struct skiplistNode *backward;
    struct skiplistLevel {
        struct skiplistNode *forward;
        size_t span;
    } level[];
} skiplistNode;

typedef struct skiplist {
    struct skiplistNode *header, *tail;
    size_t length;
    int level;
    uint64_t rng_state;
} skiplist;

typedef struct zset {
    skiplist *zsl;
    int reverse;
    size_t max_length;
} zset;

zset *zsetCreate(size_t max_length, int reverse);
void zsetFree(zset *zs);
void zsetClear(zset *zs);

skiplistNode *zslInsert(skiplist *zsl, int64_t score, objid ele);
skiplistNode *zslUpdateScore(skiplist *zsl, int64_t curscore, objid ele, int64_t newscore);
int zslDelete(skiplist *zsl, int64_t score, objid ele, skiplistNode **node);
skiplistNode *zslGetElementByRank(const skiplist *zsl, size_t rank);
size_t zslGetRank(const skiplist *zsl, int64_t score, objid ele);
/* Deletes elements in 1-based rank range [start, end].
 * When removed_buf is non-NULL, deletes at most buf_cap elements and writes
 * all deleted IDs into removed_buf; returns the actual number deleted. */
size_t zslDeleteRangeByRank(skiplist *zsl, size_t start, size_t end, objid *removed_buf, size_t buf_cap);

size_t zsetGetLength(const zset *zs);
size_t zsetGetRank(const zset *zs, int64_t score, objid ele);
int zsetWouldBeEvicted(const zset *zs, int64_t score, objid ele);

#endif /* ZSET_H */
