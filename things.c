#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>

static void pool_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

typedef struct vec2 {
    float X, Y;
} vec2;

typedef uint32_t thing_idx;
typedef struct thing_ref {
    thing_idx Idx;
    uint32_t Generation;
} thing_ref;

typedef struct thing {
    union {
        struct {
            vec2 Position;
            // add your data fields here
        };
        thing_idx NextFree; // used only when Used[i] == 0
    };
} thing;

typedef struct thing_pool {
    uint32_t *Generation;
    thing *Things;
    uint8_t *Used;
    uint32_t Capacity;

    // how "full" our pool ever was, never decreases
    // upper bound for iteration
    uint32_t HighWaterMark; 

    uint32_t LiveCount; // currently active things
    thing_idx FirstFree; // 0 means free list is empty
} thing_pool;

thing_ref nil_thing_ref(void) { return (thing_ref){ 0, 0 }; }

thing_pool *create_pool(uint32_t MaxThings) {
    if (MaxThings < 2) MaxThings = 2; // slot 0 is reserved as nil

    const size_t Cap = (size_t)MaxThings;
    thing_pool *Pool = NULL;

    size_t TotalSize = sizeof(*Pool)
        + Cap * sizeof(*Pool->Things)
        + Cap * sizeof(*Pool->Generation)
        + Cap * sizeof(*Pool->Used);

    Pool = (thing_pool *)calloc(1, TotalSize); // zero init
    if (!Pool) {
        pool_log("failed to allocate pool (%zu bytes)!", TotalSize);
        return NULL;
    }

    uint8_t *Cursor = (uint8_t *)(Pool + 1);
    Pool->Capacity = MaxThings;

    Pool->Things = (void *)Cursor;
    Cursor += Cap * sizeof(*Pool->Things);

    Pool->Generation = (void *)Cursor;
    Cursor += Cap * sizeof(*Pool->Generation);

    Pool->Used = (void *)Cursor;
    Cursor += Cap * sizeof(*Pool->Used);

    thing_ref NIL = nil_thing_ref();
    Pool->Used[NIL.Idx] = 1;
    Pool->Generation[NIL.Idx] = 0;
    Pool->HighWaterMark = 1;

    pool_log("inited %zu bytes for %u things", TotalSize, MaxThings);

    return Pool;
}

thing_idx pool_deref(thing_pool *Pool, thing_ref Ref) {
    if (Ref.Idx > 0
        && Ref.Idx < Pool->Capacity
        && Pool->Used[Ref.Idx]
        && Pool->Generation[Ref.Idx] == Ref.Generation) {
        return Ref.Idx;
    }
    return nil_thing_ref().Idx;
}

thing_ref pool_spawn(thing_pool *Pool) {
    thing_idx Idx = 0;
    if (Pool->FirstFree != 0) {
        Idx = Pool->FirstFree;
        Pool->FirstFree = Pool->Things[Idx].NextFree;
    } else if (Pool->HighWaterMark < Pool->Capacity) {
        Idx = Pool->HighWaterMark++;
    } else {
        pool_log("pool full (%u things)!", Pool->Capacity);
        return nil_thing_ref();
    }

    Pool->Things[Idx] = (thing){0}; // zero init (could also memset)
    Pool->Used[Idx] = 1;
    Pool->LiveCount++;

    if (Pool->Generation[Idx] == 0) Pool->Generation[Idx] = 1;
    return (thing_ref){ .Idx = Idx, .Generation = Pool->Generation[Idx] };
}

thing *pool_get(thing_pool *Pool, thing_ref Ref) {
    return &Pool->Things[pool_deref(Pool, Ref)];
}

void pool_delete(thing_pool *Pool, thing_ref Ref) {
    thing_idx Idx = pool_deref(Pool, Ref);
    if (Idx == 0) return;

    Pool->Used[Idx] = 0;
    Pool->Generation[Idx]++;
    Pool->LiveCount--;
    Pool->Things[Idx].NextFree = Pool->FirstFree;
    Pool->FirstFree = Idx;
}

void pool_tick(thing_pool *Pool, float Dt) {
    (void)Dt;

    for (uint32_t i = 1; i < Pool->HighWaterMark; i++) {
        if (!Pool->Used[i]) continue;
        // do stuff
    }
}

#define ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "ASSERT FAILED: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)


static void simple_test(void) {
    thing_pool *Pool = create_pool(1024);
    ASSERT(Pool != NULL);
    ASSERT(Pool->LiveCount == 0);
    ASSERT(Pool->HighWaterMark == 1);
    ASSERT(Pool->FirstFree == 0);

    thing_ref A = pool_spawn(Pool);
    thing_ref B = pool_spawn(Pool);
    ASSERT(A.Idx == 1 && A.Generation == 1);
    ASSERT(B.Idx == 2 && B.Generation == 1);
    ASSERT(Pool->LiveCount == 2);
    ASSERT(Pool->HighWaterMark == 3);
    ASSERT(Pool->Used[1] == 1 && Pool->Used[2] == 1);

    pool_get(Pool, A)->Position = (vec2){ 10.0f, 20.0f };
    pool_get(Pool, B)->Position = (vec2){ 30.0f, 40.0f };
    ASSERT(pool_get(Pool, A)->Position.X == 10.0f && pool_get(Pool, A)->Position.Y == 20.0f);
    ASSERT(pool_get(Pool, B)->Position.X == 30.0f && pool_get(Pool, B)->Position.Y == 40.0f);

    // delete A
    // slot 1 should be in free list and its generation increments
    pool_delete(Pool, A);
    ASSERT(Pool->LiveCount == 1);
    ASSERT(Pool->Used[1] == 0);
    ASSERT(Pool->Generation[1] == 2);
    ASSERT(Pool->FirstFree == 1);

    // outdated ref check, should resolve to nil slot 0
    ASSERT(pool_deref(Pool, A) == 0);
    ASSERT(pool_get(Pool, A) == &Pool->Things[0]);
    pool_log("deleted A valid? %u", pool_deref(Pool, A) != 0);

    // next spawn recycles slot 1 with generation 2
    thing_ref C = pool_spawn(Pool);
    ASSERT(C.Idx == 1 && C.Generation == 2);
    ASSERT(Pool->LiveCount == 2);
    ASSERT(Pool->HighWaterMark == 3);
    ASSERT(Pool->FirstFree == 0);
    ASSERT(Pool->Used[1] == 1);
    ASSERT(pool_get(Pool, C)->Position.X == 0.0f && pool_get(Pool, C)->Position.Y == 0.0f);
    pool_log("C idx=%u gen=%u live=%u watermark=%u",
        C.Idx, C.Generation, Pool->LiveCount, Pool->HighWaterMark);

    pool_tick(Pool, 1.0f / 60.0f);
    free(Pool);
}

static void scrutiny(void) {
    // clamp to one nil and one single usable slot
    thing_pool *Tiny = create_pool(0);
    ASSERT(Tiny != NULL);
    ASSERT(Tiny->Capacity == 2);

    // deleting nil or out of bounds stuff should be no op
    pool_delete(Tiny, nil_thing_ref());
    ASSERT(Tiny->LiveCount == 0); // live count should be untouched
    pool_delete(Tiny, (thing_ref){ 999, 1 });
    ASSERT(Tiny->LiveCount == 0); // live count should be untouched

    // fill to capacity, overflow returns nil
    thing_ref Only = pool_spawn(Tiny);
    ASSERT(Only.Idx == 1 && Only.Generation == 1);
    thing_ref Overflow = pool_spawn(Tiny);
    ASSERT(Overflow.Idx == 0 && Overflow.Generation == 0);
    ASSERT(Tiny->LiveCount == 1);

    // double delete does not break free list, live or gen count
    pool_delete(Tiny, Only);
    pool_delete(Tiny, Only);
    ASSERT(Tiny->LiveCount == 0);
    ASSERT(Tiny->Generation[1] == 2);
    ASSERT(Tiny->FirstFree == 1);
    free(Tiny);
    // end tiny test

    // less tiny start
    thing_pool *Pool = create_pool(4); // 1, 2, 3 usable
    thing_ref R1 = pool_spawn(Pool);
    thing_ref R2 = pool_spawn(Pool);
    thing_ref R3 = pool_spawn(Pool);
    ASSERT(Pool->HighWaterMark == 4);

    // del R1 then R2, free list should pop R2 first then R1
    pool_delete(Pool, R1);
    pool_delete(Pool, R2);
    ASSERT(pool_spawn(Pool).Idx == 2);
    ASSERT(pool_spawn(Pool).Idx == 1);
    free(Pool);
    // end less tiny

    // full pool start
    thing_pool *FullPool = create_pool(4); // slots 1, 2, 3 available
    const int test_refst_num = 10;
    thing_ref TEST_REFS[test_refst_num];
    for (int i = 0; i < test_refst_num; i++) {
        thing_ref ThingI = pool_spawn(FullPool);
        TEST_REFS[i] = ThingI; // i = 0 gets idx 1 (so i + 1) is the assigned index
    }
    ASSERT(FullPool->LiveCount == 3);
    ASSERT(FullPool->HighWaterMark == 4);

    for (int i = 0; i < test_refst_num; i++) {
         if (i < 3) {
            ASSERT(TEST_REFS[i].Idx == i + 1);
        } else if (i >= 3) {
            ASSERT(TEST_REFS[i].Idx == 0);
        }
    }

    // all shoud be used (also nil)
    for (int i = 0; i < FullPool->Capacity; i ++) {
        ASSERT(FullPool->Used[i] == 1);
    }

    free(FullPool);
}


static void example(void) {
    thing_pool *Pool = create_pool(1024);
    
    thing_ref A = pool_spawn(Pool);
    thing_ref B = pool_spawn(Pool);
    pool_get(Pool, A)->Position = (vec2){ 10.0f, 20.0f };
    pool_get(Pool, B)->Position = (vec2){ 30.0f, 40.0f };
    
    // delete A, slot 1 enters the free list and its generation increments
    pool_delete(Pool, A);
    
    // stale ref safely resolves to nil slot 0 instead of crashing
    pool_log("stale A valid? %u", pool_deref(Pool, A) != 0);
    
    // next spawn recycles slot 1 with generation 2
    thing_ref C = pool_spawn(Pool);
    pool_log("C idx=%u gen=%u live=%u watermark=%u",
        C.Idx, C.Generation, Pool->LiveCount, Pool->HighWaterMark);
    
    pool_tick(Pool, 1.0f / 60.0f);
    free(Pool);
}

int main(void) {
    example();
    simple_test();
    scrutiny();
    return 0;
}
