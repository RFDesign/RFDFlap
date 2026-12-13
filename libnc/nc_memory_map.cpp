#include "nc_memory.h"
#include "nc_memory_map.h"
#include "nc_arena.h"

void 
MemMapPush(Arena* MemPool, MemMap* Map, r1u64 AddressRange, void* Data)
{
    MemMapRangeNode* Node = ArenaPushArrayZero(
        MemPool,
        MemMapRangeNode,
        1
    );

    Node->V.AddressRange = AddressRange;
    Node->V.Base = Data;
    SLL_QUEUE_PUSH_FRONT(
        Map->HeadRange,
        Map->TailRange,
        Node
    );
}

u64 
MemMapRead(MemMap* Map, r1u64 Range, OUT void* Data)
{
    u64 DataAddress = Range.Min;

    {
        for (;;) {
            u64 HeadDataAddress = DataAddress;
            b32 Found = FALSE;

            for (
                MemMapRangeNode* Node = Map->HeadRange;
                Node;
                Node = Node->Next
            ) {
                if (InRange(Node->V.AddressRange, DataAddress)) {
                    u64 SourceOffset = DataAddress - Node->V.AddressRange.Min;
                    u64 BytesAvailable = Node->V.AddressRange.Max - DataAddress;
                    u64 BytesRequired = Range.Max - DataAddress;
                    u64 BytesToRead = MIN(BytesRequired, BytesAvailable);

                    MemCpy(
                        (u8*) Data + (DataAddress - Range.Min),
                        (u8*) Node->V.Base + SourceOffset,
                        BytesToRead
                    );
                    DataAddress += BytesToRead;
                    Found = TRUE;
                }
            }

            if (!Found || HeadDataAddress == DataAddress)
                break;
        }
    }

    u64 Result = (DataAddress - Range.Min);

    return Result;
}

Str8 
MemMapStrFromRng(Arena* MemPool, MemMap* Map, r1u64 Range)
{
    Str8 Result = {};

    Result.Size = Length(Range);
    Result.Str = ArenaPushArrayZero(
        MemPool,
        u8,
        Result.Size
    );
    MemMapRead(Map, Range, Result.Str);

    return Result;
}
