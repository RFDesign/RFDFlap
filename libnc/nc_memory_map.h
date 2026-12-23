#if !defined(__NC_MEMORY_MAP_H__)
#define __NC_MEMORY_MAP_H__

#include "nc_types.h"
#include "nc_math.h"
#include "nc_string.h"

// @defines____________________________________________________________________
#define MemMapReadStruct(X, Y, Z) MemMapRead((X), Rng((Y), (Y) + sizeof(*(Z))), (Z))

// @types______________________________________________________________________
struct MemMapRange {
    r1u64 AddressRange;
    void* Base;
};

struct MemMapRangeNode {
    MemMapRangeNode* Next;
    MemMapRange      V;
};

struct MemMap {
    MemMapRangeNode* HeadRange;
    MemMapRangeNode* TailRange;
};

// @runtime____________________________________________________________________


// @functions__________________________________________________________________
void MemMapPush(Arena* MemPool, MemMap* Map, r1u64 AddressRange, void* Data);
u64 MemMapRead(MemMap* Map, r1u64 Range, OUT void* Data);
Str8 MemMapStrFromRng(Arena* MemPool, MemMap* Map, r1u64 Range);

#endif // __NC_MEMORY_MAP_H__
