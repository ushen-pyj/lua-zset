#ifndef ZSET_H
#define ZSET_H

#include <stddef.h>
#include <stdint.h>

#define ZSKIPLIST_MAXLEVEL 32
#define ZSKIPLIST_P 0.25
#define ZSET_MAX_KEYS 8

typedef int64_t objid;

typedef struct skiplistLevel {
    struct skiplistNode *forward;
    size_t span;
} skiplistLevel;

typedef struct skiplistNode {
    objid ele;
    struct skiplistNode *backward;
    skiplistLevel *level;
    int64_t scores[];
} skiplistNode;

typedef struct skiplist {
    struct skiplistNode *header, *tail;
    size_t length;
    int level;
    uint8_t nkeys;
    int8_t dirs[ZSET_MAX_KEYS]; /* +1: asc, -1: desc */
    int8_t key_dir;             /* +1: asc, -1: desc */
    uint64_t rng_state;
} skiplist;

typedef struct zset {
    skiplist *zsl;
    size_t max_length;
} zset;

zset *zsetCreate(size_t max_length, int reverse);
zset *zsetCreateMulti(size_t max_length, uint8_t nkeys, const int8_t *dirs, int8_t key_dir);
void zsetFree(zset *zs);
void zsetClear(zset *zs);

int zslCompare(const skiplist *zsl, const int64_t *scores_a, objid ele_a,
               const int64_t *scores_b, objid ele_b);
int zslScoresEqual(const int64_t *a, const int64_t *b, uint8_t nkeys);

skiplistNode *zslInsert(skiplist *zsl, const int64_t *scores, objid ele);
skiplistNode *zslUpdateScore(skiplist *zsl, const int64_t *curscores, objid ele, const int64_t *newscores);
int zslDelete(skiplist *zsl, const int64_t *scores, objid ele, skiplistNode **node);
skiplistNode *zslGetElementByRank(const skiplist *zsl, size_t rank);
size_t zslGetRank(const skiplist *zsl, const int64_t *scores, objid ele);
/* Deletes elements in 1-based rank range [start, end].
 * When removed_buf is non-NULL, deletes at most buf_cap elements and writes
 * all deleted IDs into removed_buf; returns the actual number deleted. */
size_t zslDeleteRangeByRank(skiplist *zsl, size_t start, size_t end, objid *removed_buf, size_t buf_cap);

size_t zsetGetLength(const zset *zs);
uint8_t zsetGetDims(const zset *zs);
size_t zsetGetRank(const zset *zs, const int64_t *scores, objid ele);
int zsetWouldBeEvicted(const zset *zs, const int64_t *scores, objid ele);

#endif /* ZSET_H */
