#if !defined(__NC_EDIT_H__)
#define __NC_EDIT_H__

#include "nc_types.h"
#include "nc_math.h"
#include "nc_string.h"
#include "nc_content.h"

// @defines____________________________________________________________________


// @types______________________________________________________________________
struct EditOp {
    r1u64 Range;
    Str8  Replace;
    Str8  Removed;
    u64   Prev;
};

struct EditNode {
    CKey      Key;
    u128      VersionHash;
    u128      SavedHash;
    Str8      Path;
    EditNode* Next;
    Arena*    MemPool;
    Arena*    OpsMemPool;
    EditOp*   Ops;
    u64       Generation;
    u64       AppliedGeneration;
    u64       HeadUndo;
    u64       HeadRedo;
    u64       SaveRequests;
    u64       SavesCompleted;
};

struct EditShared {
    Arena*    MemPool;
    CRoot     Root;
    EditNode* Head;
    Handle    RWMtx;
    Handle    CondVar;
    Handle    Thread;
};

// @runtime____________________________________________________________________
extern EditShared* EDIT_SHARED;

// @functions__________________________________________________________________
void EditInit(void);
EditNode* EditNodeFromKey(CKey Key, OUT u128* VersionHash, OUT u64* AppliedGeneration);
void EditPushOp(CKey Key, EditOp Op, i64 Rollback, u128 BaseHash, Str8 BaseData);
void EditMutateThreadEntryPoint(void* Params);

#endif // __NC_EDIT_H__
