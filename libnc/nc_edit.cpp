#include "nc_edit.h"
#include "nc_sync.h"
#include "nc_memory.h"
#include "nc_text.h"
#include "nc_file_stream.h"
#include "nc_log.h"

EditShared* EDIT_SHARED = NULL;

void 
EditInit(void)
{
    Arena* MemPool = ArenaAlloc();

    EDIT_SHARED = ArenaPushArrayZero(
        MemPool,
        EditShared,
        1
    );
    EDIT_SHARED->MemPool = MemPool;
    EDIT_SHARED->Root = CRootAlloc();
    EDIT_SHARED->RWMtx = RWMutexAlloc();
    EDIT_SHARED->CondVar = CondVarAlloc();
    EDIT_SHARED->Thread = ThreadLaunch(
        EditMutateThreadEntryPoint,
        NULL
    );
}

EditNode* 
EditNodeFromKey(
    CKey Key, 
    OUT u128* VersionHash, 
    OUT u64* AppliedGeneration
) {
    EditNode* Result = NULL;

    LOCK_SCOPE_R(EDIT_SHARED->RWMtx) {
        for (
            Result = EDIT_SHARED->Head;
            Result && Result->Key != Key;
            Result = Result->Next
        );

        if (Result) {
            *VersionHash = Result->VersionHash;
            *AppliedGeneration = Result->AppliedGeneration;
        }
    }

    return Result;
}

void 
EditPushOp(
    CKey Key, 
    EditOp Op, 
    i64 Rollback, 
    u128 BaseHash, 
    Str8 BaseData
) {
    LOCK_SCOPE_W(EDIT_SHARED->RWMtx) {
        EditNode* Node = EDIT_SHARED->Head;
        EditOp* Source = NULL;

        // NOTE(nc): find our guy
        for ( ; Node && Node->Key != Key; Node = Node->Next);

        if (!Node && !Rollback) {
            Node = ArenaPushArrayZero(
                EDIT_SHARED->MemPool,
                EditNode,
                1
            );
            Node->Key = Key;
            Node->MemPool = ArenaAlloc();
            Node->OpsMemPool = ArenaAllocEx(GB(1));
            Node->Ops = (EditOp*) ArenaExBase(Node->OpsMemPool);
            Node->VersionHash = BaseHash;
            Node->SavedHash = BaseHash;
            SLL_STACK_PUSH(EDIT_SHARED->Head, Node);

            if (CHashFromKey(Key, 0) != BaseHash)
                CSubmitData(Key, NULL, BaseData);
        }

        if (
            Node && 
            Rollback > 0 && 
            Node->HeadUndo
        ) {
            Source = &Node->Ops[Node->HeadUndo - 1];
            Op.Range = Rng(
                Source->Range.Min,
                Source->Range.Min + Source->Replace.Size
            );
            Op.Replace = Source->Removed;
            Op.Removed = Source->Replace;
            Node->HeadUndo = Source->Prev;
            Source->Prev = Node->HeadRedo;
            Node->HeadRedo = (u64) (Source - Node->Ops) + 1;
        }

        if (
            Node && 
            Rollback < 0 && 
            Node->HeadRedo
        ) {
            Source = &Node->Ops[Node->HeadRedo - 1];
            Op =  *Source;
            Node->HeadRedo = Source->Prev;
        }

        if (
            Node && 
            (
                Source || 
                !Rollback
            )
        ) {
            EditOp* NewOp = ArenaPushArrayZero(
                Node->OpsMemPool,
                EditOp,
                1
            );

            if (!Rollback) {
                Op.Replace = ArenaPushStrCpy(
                    Node->MemPool,
                    Op.Replace
                );
                Op.Removed = ArenaPushStrCpy(
                    Node->MemPool,
                    Op.Removed
                );
                Node->HeadRedo = 0;
            }

            if (Rollback <= 0) {
                Op.Prev = Node->HeadUndo;
                Node->HeadUndo = Node->Generation + 1;
            }

            *NewOp = Op;
            ++Node->Generation;
        }
    }

    CondVarBroadcast(EDIT_SHARED->CondVar);
}

void 
EditMutateThreadEntryPoint(void* Params)
{
    ThreadSetName("[EDIT_MUTATE_THREAD]"_s8);

    for (;;) {
        TempArena Scratch = GetScratch(NULL, 0);
        EditNode* Node = NULL;
        u64 Generation = 0;
        u64 Applied = 0;
        u64 Saves = 0;
        u128 VersionHash = {};
        Str8 Path = {};

        LOCK_SCOPE_R(EDIT_SHARED->RWMtx) {
            for (;;) {
                for (
                    Node = EDIT_SHARED->Head;
                    Node &&
                    Node->AppliedGeneration == Node->Generation &&
                    Node->SavesCompleted == Node->SaveRequests;
                    Node = Node->Next
                );

                if (Node)
                    break;

                CondVarWaitR(
                    EDIT_SHARED->CondVar,
                    EDIT_SHARED->RWMtx,
                    U64_MAX
                );
            }

            Generation = Node->Generation;
            Applied = Node->AppliedGeneration;
            Saves = Node->SaveRequests;
            VersionHash = Node->VersionHash;
            Path = Node->Path;
        }

        Access* Acc = AccessOpen();
        Str8 Data = CDataFromHash(Acc, VersionHash);
        Arena* MemPool = NULL;

        for (u64 Index = Applied; Index < Generation; ++Index) {
            EditOp* Op = &Node->Ops[Index];
            r1u64 Range = Rng(
                MIN(Op->Range.Min, Data.Size),
                MIN(Op->Range.Max, Data.Size)
            );
            Arena* Dst = Scratch.MemPool;
            Str8 Next = {};

            Next.Size = Data.Size + Op->Replace.Size - Length(Range);

            if (Index + 1 == Generation) {
                MemPool = ArenaAlloc(
                    __Params.CommitSize = Next.Size + ARENA_HEADER_SIZE,
                    __Params.ReserveSize = Next.Size + ARENA_HEADER_SIZE
                );
                Dst = MemPool;
            }

            Next.Str = ArenaPushArray(Dst, u8, Next.Size);

            if (Range.Min)
                MemCpy(Next.Str, Data.Str, Range.Min);

            if (Op->Replace.Size) {
                MemCpy(
                    Next.Str + Range.Min,
                    Op->Replace.Str,
                    Op->Replace.Size
                );
            }

            if (Data.Size > Range.Max) {
                MemCpy(
                    Next.Str + Range.Min + Op->Replace.Size,
                    Data.Str + Range.Max,
                    Data.Size - Range.Max
                );
            }

            Data = Next;
        }

        b32 Saved = (
            Saves != Node->SavesCompleted && 
            FSWriteFile(Path, Data)
        );

        if (
            Saves != Node->SavesCompleted && 
            !Saved
        ) {
            LogError("Could not save `%S`", PRINT_STR(Path));
        }

        u128 NewHash = VersionHash;

        if (Applied != Generation) {
            NewHash = CSubmitData(Node->Key, &MemPool, Data);
            OCObjectFromKey(
                Acc,
                Str8Struct(&NewHash),
                TEXTObjectCreate,
                TEXTObjectDestroy,
                U64_MAX,
                __Params.Flags = OC_HIGH_PRIORITY
            );
        }

        LOCK_SCOPE_W(EDIT_SHARED->RWMtx) {
            Node->VersionHash = NewHash;
            Node->AppliedGeneration = Generation;
            Node->SavesCompleted = Saves;

            if (Saved)
                Node->SavedHash = NewHash;
        }

        AccessClose(Acc);
        ReleaseScratch(Scratch);
    }
}
