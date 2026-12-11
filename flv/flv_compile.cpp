#include "nc_print.h"
#include "nc_types.h"
#include "nc_memory.h"
#include "nc_content.h"
#include "nc_file_stream.h"
#include "nc_sync.h"

#include "flv_compile.h"
#include "flv_schema.h"
#include "flv_run.h"
#include "flv_token.h"
#include "flv_lexer.h"
#include "flv_parser.h"
#include "flv_type_check.h"
#include "flv_symbol_table.h"

FLVClosureTable FLV_CLOSURES = {};
FLVShapeTable FLV_SHAPES = {};

INTERNAL void
FLVCompilerSchemaSet(
    FLVCompiler* Compiler,
    FLIParsed** Flights,
    u32 Count,
    u64 KeyHash
) {
    ArenaClear(Compiler->SchemaMemPool);
    Compiler->Schema = ArenaPushArrayZero(
        Compiler->SchemaMemPool,
        FLVSchema,
        1
    );
    FLVSchemaBuild(
        Compiler->SchemaMemPool,
        Flights,
        Count,
        Compiler->Schema
    );
    Compiler->SchemaKeyHash = KeyHash;
}

INTERNAL b32
FLVCompilerSchemaUpdate(
    FLVCompiler* Compiler,
    Access* Acc,
    FLIKey const* Keys,
    u64 Count,
    u64 KeyHash
) {
    if (Compiler->SchemaKeyHash == KeyHash && Compiler->Schema)
        return TRUE;

    TempArena Scratch = GetScratch(NULL, 0);
    FLIParsed** Flights = ArenaPushArray(Scratch.MemPool, FLIParsed*, Count);
    b32 Ready = TRUE;

    for (u64 Index = 0; Index < Count; ++Index) {
        Flights[Index] = FLIParsedFromKey(Acc, Keys[Index], TRUE, 0);

        if (Flights[Index] == EMPTY_FLI_PARSED_VALUE)
            Ready = FALSE;
    }

    if (Ready)
        FLVCompilerSchemaSet(Compiler, Flights, (u32) Count, KeyHash);

    ReleaseScratch(Scratch);

    return Ready;
}

INTERNAL u128
FLVSourceHash(Str8 Path)
{
    u128 Result = FSHashFromPathRange(Path, Rng((u64) 0ULL, U64_MAX), 0);

    return Result;
}

INTERNAL u64
FLVFoldHashes(u64 Seed, u128 const* Hashes, u32 Count)
{
    u64 Result = Seed;

    for (u32 Index = 0; Index < Count; ++Index) {
        Result = (
            (Result * 0x9E3779B97F4A7C15ULL) ^
            Hash(Str8Struct(&Hashes[Index]))
        );
    }

    return Result;
}

INTERNAL Str8
FLVSourceCpy(Arena* MemPool, Str8 Source)
{
    Str8 Result = {};

    Result.Size = Source.Size;
    Result.Str = (u8*) ArenaPushSize(
        MemPool,
        Source.Size + 64,
        NC_SIMD_ALIGN256,
        FALSE
    );
    MemCpy(Result.Str, Source.Str, Source.Size);
    MemZero(Result.Str + Source.Size, 64);

    return Result;
}

Str8 
FLVImportSource(Arena *MemPool, Str8 Path, u128 *Hash)
{
    Str8 Result = {};

    // NOTE(nc): the CLI does not wait on the file cache, it reads the file
#if defined(NC_CLI)
    TempArena Scratch = GetScratch(&MemPool, 1);
    Str8 Source = ReadFileContents(Scratch.MemPool, Path);

    if (Source.Size) {
        Result = FLVSourceCpy(MemPool, Source);
        *Hash = BigHash(Source);
    }

    ReleaseScratch(Scratch);
#else
    Access* Acc = AccessOpen();
    u128 SourceHash = FLVSourceHash(Path);
    Str8 Source = CDataFromHash(Acc, SourceHash);

    if (Source.Size) {
        Result = FLVSourceCpy(MemPool, Source);
        *Hash = SourceHash;
    }

    AccessClose(Acc);
#endif

    return Result;
}

INTERNAL FLVClosureSlot*
FLVClosureSlotFromKey(u64 Key)
{
    if (!FLV_CLOSURES.MemPool) {
        FLV_CLOSURES.MemPool = ArenaAlloc();
        FLV_CLOSURES.SlotsCount = 256;
        FLV_CLOSURES.Slots = ArenaPushArrayZero(
            FLV_CLOSURES.MemPool,
            FLVClosureSlot,
            FLV_CLOSURES.SlotsCount
        );
    }

    u64 SlotIndex = Key % FLV_CLOSURES.SlotsCount;
    FLVClosureSlot* Result = &FLV_CLOSURES.Slots[SlotIndex];

    return Result;
}

INTERNAL FLVClosure*
FLVClosureFromPath(Str8 Path)
{
    FLVClosure* Result = NULL;
    u64 Key = Hash(Path);
    FLVClosureSlot* Slot = FLVClosureSlotFromKey(Key);

    for (FLVClosureNode* Node = Slot->Head; Node; Node = Node->Next) {
        if (Node->V.Key == Key && StrMatch(Node->V.Path, Path, 0)) {
            Result = &Node->V;
            break;
        }
    }

    return Result;
}

INTERNAL void
FLVClosureUpdate(Str8 Path, FLVUnit const* Unit)
{
    FLVClosure* Closure = FLVClosureFromPath(Path);

    if (!Closure && !Unit->ImportCount)
        return;

    if (!Closure) {
        u64 Key = Hash(Path);
        FLVClosureSlot* Slot = FLVClosureSlotFromKey(Key);
        FLVClosureNode* Node = ArenaPushArrayZero(
            FLV_CLOSURES.MemPool,
            FLVClosureNode,
            1
        );

        Node->V.Key = Key;
        Node->V.Path = ArenaPushStrCpy(
            FLV_CLOSURES.MemPool,
            Path
        );
        DLL_PUSH_BACK(Slot->Head, Slot->Tail, Node);
        Closure = &Node->V;
    }

    b32 IsSame = (Closure->ImportCount == Unit->ImportCount);

    for (u32 Index = 0; IsSame && Index < Unit->ImportCount; ++Index) {
        IsSame = StrMatch(
            Closure->ImportPaths[Index],
            Unit->ImportPaths[Index],
            0
        );
    }

    if (IsSame)
        return;

    Closure->ImportCount = Unit->ImportCount;
    Closure->ImportPaths = ArenaPushArray(
        FLV_CLOSURES.MemPool,
        Str8,
        Unit->ImportCount
    );

    for (u32 Index = 0; Index < Unit->ImportCount; ++Index) {
        Closure->ImportPaths[Index] = ArenaPushStrCpy(
            FLV_CLOSURES.MemPool,
            Unit->ImportPaths[Index]
        );
    }
}

void
FLVShapeTableInit(void)
{
    FLV_SHAPES.MemPool = ArenaAlloc();
    FLV_SHAPES.Mtx = MutexAlloc();
    FLV_SHAPES.SlotsCount = 256;
    FLV_SHAPES.Slots = ArenaPushArrayZero(
        FLV_SHAPES.MemPool,
        FLVShape*,
        FLV_SHAPES.SlotsCount
    );
}

// NOTE(nc): the shape set of a list of flights: the shapes that its
//         : flights have, each one time, with one flight for each. the
//         : key of the set is from the shapes alone, so a flight with a
//         : shape that the list has already does not change it. a flight
//         : that is not loaded has no shape yet and is left out, and it
//         : is not waited for. the result is FALSE when the list has
//         : flights and none of them is loaded.
INTERNAL b32
FLVShapeSetKeyFromFlights(
    Access* Acc,
    FLIKey const* Keys,
    u64 KeysCount,
    OUT u64* SetKey
) {
    TempArena Scratch = GetScratch(NULL, 0);
    u64* Hashes = ArenaPushArray(Scratch.MemPool, u64, KeysCount);
    FLIKey* Flights = ArenaPushArray(Scratch.MemPool, FLIKey, KeysCount);
    u32 Count = 0;

    MutexLock(FLV_SHAPES.Mtx);

    for (u64 Index = 0; Index < KeysCount; ++Index) {
        FLIKey Flight = Keys[Index];
        u64 SlotIndex = (
            (Flight.U64[0] ^ Flight.U64[1]) % FLV_SHAPES.SlotsCount
        );
        FLVShape* Shape = FLV_SHAPES.Slots[SlotIndex];

        for ( ; Shape && Shape->Flight != Flight; Shape = Shape->Next);

        if (!Shape) {
            FLIParsed* FLI = FLIParsedFromKey(Acc, Flight, FALSE, 0);

            if (FLI == EMPTY_FLI_PARSED_VALUE)
                continue;

            Shape = ArenaPushArrayZero(FLV_SHAPES.MemPool, FLVShape, 1);
            Shape->Flight = Flight;
            Shape->Hash = Hash(FLI);
            SLL_STACK_PUSH(FLV_SHAPES.Slots[SlotIndex], Shape);
        }

        // NOTE(nc): the shapes are kept in order, so the key is the same
        //         : for any order of the flights
        u32 Cursor = 0;

        for (
            ; 
            Cursor < Count && Hashes[Cursor] < Shape->Hash; 
            ++Cursor
        );

        if (Cursor < Count && Hashes[Cursor] == Shape->Hash)
            continue;

        for (u32 Move = Count; Move > Cursor; --Move) {
            Hashes[Move] = Hashes[Move - 1];
            Flights[Move] = Flights[Move - 1];
        }

        Hashes[Cursor] = Shape->Hash;
        Flights[Cursor] = Flight;
        ++Count;
    }

    b32 Result = (Count || !KeysCount);

    if (Result) {
        u64 Key = Count;

        for (u32 Index = 0; Index < Count; ++Index)
            Key = (Key * 0x9E3779B97F4A7C15ULL) ^ Hashes[Index];

        FLVShapeSet* Set = FLV_SHAPES.HeadSet;

        for ( ; Set && Set->Key != Key; Set = Set->Next);

        if (!Set) {
            Set = ArenaPushArrayZero(FLV_SHAPES.MemPool, FLVShapeSet, 1);
            Set->Key = Key;
            Set->Count = Count;

            if (Count) {
                Set->Flights = ArenaPushArray(
                    FLV_SHAPES.MemPool,
                    FLIKey,
                    Count
                );
            }

            SLL_STACK_PUSH(FLV_SHAPES.HeadSet, Set);
        }

        // NOTE(nc): the flights of the set are the ones of the newest
        //         : list, so a flight that was taken out of the list is
        //         : not asked for again
        MemCpy(
            Set->Flights,
            Flights,
            MIN(Count, Set->Count) * sizeof(FLIKey)
        );
        *SetKey = Key;
    }

    MutexUnlock(FLV_SHAPES.Mtx);
    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL b32
FLVShapeSetFlights(Arena* MemPool, u64 Key, OUT FLIKeyArray* Flights)
{
    b32 Result = FALSE;

    MutexLock(FLV_SHAPES.Mtx);

    FLVShapeSet* Set = FLV_SHAPES.HeadSet;

    for ( ; Set && Set->Key != Key; Set = Set->Next);

    if (Set) {
        Flights->Count = Set->Count;
        Flights->V = ArenaPushArray(MemPool, FLIKey, Set->Count);
        MemCpy(Flights->V, Set->Flights, Set->Count * sizeof(FLIKey));
        Result = TRUE;
    }

    MutexUnlock(FLV_SHAPES.Mtx);

    return Result;
}

INTERNAL Str8
FLVUnitKey(
    Arena* MemPool, 
    Str8 Path, 
    u64 ShapeSetKey,
    u128 RootHash,
    u64 ImportsHash,
    Str8 const* SearchPaths,
    u64 SearchPathsCount
) {
    Str8List Parts = {};

    ListPush(MemPool, &Parts, Str8Struct(&Path.Size));
    ListPush(MemPool, &Parts, Path);
    ListPush(MemPool, &Parts, Str8Struct(&ShapeSetKey));
    ListPush(MemPool, &Parts, Str8Struct(&RootHash));
    ListPush(MemPool, &Parts, Str8Struct(&ImportsHash));
    ListPush(MemPool, &Parts, Str8Struct(&SearchPathsCount));

    for (u64 Index = 0; Index < SearchPathsCount; ++Index) {
        ListPush(MemPool, &Parts, Str8Struct(&SearchPaths[Index].Size));
        ListPush(MemPool, &Parts, SearchPaths[Index]);
    }

    return StrListJoin(MemPool, &Parts, NULL);
}

// NOTE(nc): the compiler is locked and has its schema when this is called.
//         : the result is NULL, with Retry set, when an import is not ready.
INTERNAL FLVUnit*
FLVUnitCompile(
    FLVCompiler* Compiler,
    Str8 Key,
    Str8 Path,
    Str8 Source,
    u128 RootHash,
    Str8 const* SearchPaths,
    u64 SearchPathsCount,
    OUT b32* Retry
) {
    SymTabMark BindingsMark = SymTabMarkGet();
    Arena* MemPool = ArenaAlloc();
    FLVUnit* Unit = ArenaPushStructZero(MemPool, FLVUnit);
    ParsedFile Root = {};

    Unit->MemPool = MemPool;
    Unit->Key = ArenaPushStrCpy(MemPool, Key);
    Unit->Path = ArenaPushStrCpy(MemPool, Path);
    Compiler->ErrorsMemPool = MemPool;                                          // WARN(nc): need to have the Unit own the arena so that it can be used before compiler dies
    Compiler->Errors = {};
    Root.Path = Unit->Path;
    Root.Source = FLVSourceCpy(MemPool, Source);
    Root.Hash = RootHash;
    Root.Tokens = LexString(
        MemPool, 
        Root.Source, 
        Compiler->Names,
        TOKEN_KIND_EOF,
        0
    );
    Root.LineOffsets = LineOffsetsFromSource(
        MemPool, 
        Root.Source, 
        &Root.LineCount
    );

    AST* Tree = ParseTokens(
        MemPool, 
        &Root, 
        SearchPaths,
        SafeTruncateU64(SearchPathsCount)
    );

    if (GetTLS()->PARSER_STATE->ImportNotReady) {
        SymTabPopToMark(BindingsMark);
        ArenaRelease(MemPool);
        *Retry = TRUE;

        return NULL;
    }

    CheckAST(
        MemPool,
        Tree,
        Compiler->Schema,
        &Unit->Slots,
        &Unit->SlotsCount
    );

    Unit->Lowered = FLVLower(
        MemPool, 
        Tree, 
        Compiler->Schema, 
        Unit->Slots, 
        Unit->SlotsCount
    );
    Unit->Errors = Compiler->Errors;
    Unit->HasError = (Unit->Lowered.HasError || Unit->Errors.Count);
    Unit->SlotNames = ArenaPushArrayZero(
        MemPool, 
        FLVSlotName, 
        Unit->SlotsCount
    );

    for (u32 Index = 0; Index < Unit->SlotsCount; ++Index) {
        FLVSlot const* Slot = &Unit->Slots[Index];
        FLVSlotName* Name = &Unit->SlotNames[Index];

        if (Slot->Kind == FLV_SLOT_KIND_MODE) {
            Name->Mode = ArenaPushStrCpy(
                MemPool, 
                GetName(Compiler->Names, Slot->Field)
            );
        } else {
            Name->Message = ArenaPushStrCpy(
                MemPool, 
                GetName(Compiler->Names, Slot->Message)
            );

            if (Slot->Field.V != NAME_INDEX_INVALID_VALUE) {
                Name->Field = ArenaPushStrCpy(
                    MemPool, 
                    GetName(Compiler->Names, Slot->Field)
                );
            }
        }
    }

    Unit->LayoutNames = ArenaPushArrayZero(
        MemPool, 
        Str8, 
        Unit->Lowered.LayoutCount
    );

    for (u32 Index = 0; Index < Unit->Lowered.LayoutCount; ++Index) {
        NameIndex Name = Unit->Lowered.Layout[Index].Name;

        if (Name.V != NAME_INDEX_INVALID_VALUE) {
            Unit->LayoutNames[Index] = ArenaPushStrCpy(
                MemPool, 
                GetName(Compiler->Names, Name)
            );
        }
    }

    Unit->ImportCount = Tree->FilesCount - 1;
    Unit->ImportPaths = ArenaPushArray(MemPool, Str8, Unit->ImportCount);
    Unit->ImportHashes = ArenaPushArray(MemPool, u128, Unit->ImportCount);

    for (u32 Index = 0; Index < Unit->ImportCount; ++Index) {
        ParsedFile const* File = &Tree->Files[Index + 1];

        Unit->ImportPaths[Index] = ArenaPushStrCpy(MemPool, File->Path);
        Unit->ImportHashes[Index] = File->Hash;
    }

    Unit->Hash = FLVFoldHashes(
        Hash(Str8Struct(&RootHash)), 
        Unit->ImportHashes, 
        Unit->ImportCount
    ) ^ Compiler->Schema->Hash;
    SymTabPopToMark(BindingsMark);

    return Unit;
}

// NOTE(nc): the unit of a file, for flights that are open already. nothing
//         : here is from a cache, so it does not wait on the async lanes.
FLVUnit*
FLVUnitFromFlights(
    Str8 Path,
    FLIParsed** Flights,
    u32 FlightsCount,
    Str8 const* SearchPaths,
    u64 SearchPathsCount
) {
    TempArena Scratch = GetScratch(NULL, 0);
    Str8 Source = ReadFileContents(Scratch.MemPool, Path);
    FLVUnit* Result = NULL;

    if (Source.Size) {
        FLVCompiler* Compiler = FLVCompilerLock();
        u64 KeyHash = Hash(
            Str((u8*) Flights, FlightsCount * sizeof(*Flights))
        ) | 1;
        b32 Retry = FALSE;

        if (Compiler->SchemaKeyHash != KeyHash || !Compiler->Schema)
            FLVCompilerSchemaSet(Compiler, Flights, FlightsCount, KeyHash);

        Result = FLVUnitCompile(
            Compiler,
            Path,
            Path,
            Source,
            BigHash(Source),
            SearchPaths,
            SearchPathsCount,
            &Retry
        );
        FLVCompilerUnlock();
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL OCObject
FLVUnitObjectCreate(
    Str8 Key, 
    b32* CancelSignal, 
    OUT b32* Retry, 
    OUT u64* Generation
) {
    OCObject Result = {};
    TempArena Scratch = GetScratch(NULL, 0);
    Access* Acc = AccessOpen();
    u64 Offset = 0;
    Str8 Path = {};
    u64 ShapeSetKey = 0;
    u128 RootHash = {};

    Offset += SerialPopStruct(Key, Offset, &Path.Size);
    Path.Str = ArenaPushArray(Scratch.MemPool, u8, Path.Size);
    Offset += SerialPop(Key, Offset, Path.Str, Path.Size, 1);
    Offset += SerialPopStruct(Key, Offset, &ShapeSetKey);
    Offset += SerialPopStruct(Key, Offset, &RootHash);
    Offset += sizeof(u64);

    u64 SearchPathsCount = 0;

    Offset += SerialPopStruct(Key, Offset, &SearchPathsCount);

    Str8* SearchPaths = ArenaPushArray(
        Scratch.MemPool,
        Str8,
        SearchPathsCount
    );

    for (u64 Index = 0; Index < SearchPathsCount; ++Index) {
        Str8* SearchPath = &SearchPaths[Index];

        Offset += SerialPopStruct(Key, Offset, &SearchPath->Size);
        SearchPath->Str = ArenaPushArray(
            Scratch.MemPool,
            u8,
            SearchPath->Size
        );
        Offset += SerialPop(
            Key, 
            Offset, 
            SearchPath->Str, 
            SearchPath->Size, 
            1
        );
    }

    FLIKeyArray Flights = {};
    b32 SchemaReady = FLVShapeSetFlights(
        Scratch.MemPool,
        ShapeSetKey,
        &Flights
    );
    FLVCompiler* Compiler = FLVCompilerLock();

    // NOTE(nc): the schema is made from one flight of each shape. the
    //         : compiler keeps it for as long as the units that it makes
    //         : have this shape set.
    if (SchemaReady) {
        SchemaReady = FLVCompilerSchemaUpdate(
            Compiler, 
            Acc, 
            Flights.V, 
            Flights.Count, 
            ShapeSetKey
        );
    }

    b32 IsText = (RootHash == u128{});
    Str8 Source = IsText
        ? Path
        : CDataFromHash(Acc, RootHash);

    if (!SchemaReady || !Source.Size) {
        *Retry = TRUE;
        FLVCompilerUnlock();
        AccessClose(Acc);
        ReleaseScratch(Scratch);

        return Result;
    }

    FLVUnit* Unit = FLVUnitCompile(
        Compiler,
        Key,
        IsText
            ? "request"_s8
            : Path,
        Source,
        IsText
            ? BigHash(Source)
            : RootHash,
        SearchPaths,
        SearchPathsCount,
        Retry
    );

    if (Unit) {
        Result.V[0] = INT_FROM_PTR(Unit->MemPool);
        Result.V[1] = INT_FROM_PTR(Unit);
    }

    FLVCompilerUnlock();
    AccessClose(Acc);
    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL void
FLVUnitObjectDestroy(OCObject Object)
{
    if (Object.V[0])
        ArenaRelease((Arena*) PTR_FROM_INT(Object.V[0]));
}

INTERNAL FLVUnit*
FLVUnitFromKey(Access* Acc, Str8 Key, u64 EndTimeUSecs)
{
    OCObject Object = OCObjectFromKey(
        Acc,
        Key,
        FLVUnitObjectCreate,
        FLVUnitObjectDestroy,
        EndTimeUSecs,
        __Params.Generation = 0
    );

    return (FLVUnit*) PTR_FROM_INT(Object.V[1]);
}

INTERNAL Str8
FLVResultKey(
    Arena* MemPool,
    Str8 UnitKey,
    FLIKey Flight,
    u32 Program
) {
    Str8List Parts = {};
 
    ListPush(MemPool, &Parts, Str8Struct(&UnitKey.Size));
    ListPush(MemPool, &Parts, UnitKey);
    ListPush(MemPool, &Parts, Str8Struct(&Flight));
    ListPush(MemPool, &Parts, Str8Struct(&Program));
 
    return StrListJoin(MemPool, &Parts, NULL);
}

// NOTE(nc): the time that each curve of a result has samples in, from
//         : the first sample of its ranges to the last. it is made one
//         : time with the result, so a fit reads no column. a curve with
//         : no samples, or with no time column, has no time.
void
FLVResultTimeRanges(
    Access* Acc,
    FLIKey Flight,
    FLIParsed* FLI,
    FLVRenderItem* Items,
    u32 Count
) {
    for (u32 Index = 0; Index < Count; ++Index) {
        FLVRenderItem* Item = &Items[Index];

        if (Item->IsMissing || Item->Kind != FLV_RENDER_KIND_CURVE)
            continue;

        FLVRenderCurve* Curve = &Item->Curve;
        FLVColumn Time = {};
        r1u64 Fit = {};
        b32 IsReady = FLVColumnInit(
            Acc,
            Flight,
            FLI,
            Curve->TimeColumn,
            U64_MAX,
            &Time
        );

        if (!IsReady || Time.IsMissing)
            continue;

        Fit.Min = U64_MAX;

        for (
            u64 RangeIndex = 0;
            RangeIndex < Curve->RangesCount;
            ++RangeIndex
        ) {
            r1u64 Range = Curve->Ranges[RangeIndex];

            if (Range.Min == Range.Max)
                continue;

            Fit.Min = MIN(Fit.Min, FLVTimeAt(&Time, Range.Min));
            Fit.Max = MAX(Fit.Max, FLVTimeAt(&Time, Range.Max - 1) + 1);
        }

        if (Fit.Min < Fit.Max)
            Curve->TimeRangeUSecs = Fit;
    }
}
 
INTERNAL OCObject
FLVResultObjectCreate(
    Str8 Key, 
    b32* CancelSignal, 
    OUT b32* Retry, 
    OUT u64* Generation
) {
    OCObject Result = {};
    TempArena Scratch = GetScratch(NULL, 0);
    Access* Acc = AccessOpen();
    u64 Offset = 0;
    Str8 UnitKey = {};
    FLIKey Flight = {};
    u32 Program = 0;
 
    *Generation = FLILoadGeneration();
    Offset += SerialPopStruct(Key, Offset, &UnitKey.Size);
    UnitKey.Str = ArenaPushArray(Scratch.MemPool, u8, UnitKey.Size);
    Offset += SerialPop(Key, Offset, UnitKey.Str, UnitKey.Size, 1);
    Offset += SerialPopStruct(Key, Offset, &Flight);
    Offset += SerialPopStruct(Key, Offset, &Program);
 
    FLVUnit* Unit = FLVUnitFromKey(Acc, UnitKey, 0);
    FLIParsed* FLI = FLIParsedFromKey(Acc, Flight, TRUE, 0);
 
    if (!Unit || FLI == EMPTY_FLI_PARSED_VALUE) {
        *Retry = TRUE;
    } else if (Program < Unit->Lowered.ProgramCount) {
        Arena* MemPool = ArenaAlloc();
        Arena* RunMemPool = ArenaAlloc();
        FLVBoundSlot* Bound = FLVBindSlots(
            MemPool,
            FLI,
            Unit->Slots,
            Unit->SlotNames,
            Unit->SlotsCount
        );
        FLVLane CompilerLane = {};
        b32 Ready = FLVLaneInit(
            &CompilerLane,
            Acc,
            RunMemPool,
            MemPool,
            &Unit->Lowered.Program[Program],
            Flight,
            FLI,
            Bound,
            Unit->SlotsCount,
            0,
            0
        );

        if (!Ready) {
            *Retry = TRUE;
            ArenaRelease(RunMemPool);
            ArenaRelease(MemPool);
            AccessClose(Acc);
            ReleaseScratch(Scratch);

            return Result;
        }

         FLVLaneRun(&CompilerLane);
         FLVResultTimeRanges(
             Acc,
             Flight,
             FLI,
             CompilerLane.Items,
             Unit->Lowered.Program[Program].EmitCount
         );
         ArenaRelease(RunMemPool);
        Result.V[0] = INT_FROM_PTR(MemPool);
        Result.V[1] = INT_FROM_PTR(CompilerLane.Items);
        Result.V[2] = Unit->Lowered.Program[Program].EmitCount;
    }
 
    AccessClose(Acc);
    ReleaseScratch(Scratch);
 
    return Result;
}
 
INTERNAL void
FLVResultObjectDestroy(OCObject Object)
{
    if (Object.V[0])
        ArenaRelease((Arena*) PTR_FROM_INT(Object.V[0]));
}
 
FLVRenderItem*
FLVResultFromUnit(
    Access* Acc,
    FLVUnit const* Unit,
    FLIKey const* Keys,
    u64 KeysCount,
    FLIKey Flight,
    u32 Program,
    u64 EndTimeUSecs
) {
    TempArena Scratch = GetScratch(NULL, 0);
    Str8 Key = FLVResultKey(Scratch.MemPool, Unit->Key, Flight, Program);
    OCObject Object = OCObjectFromKey(
        Acc,
        Key,
        FLVResultObjectCreate,
        FLVResultObjectDestroy,
        EndTimeUSecs,
        __Params.Generation = FLILoadGeneration()
    );
 
    ReleaseScratch(Scratch);
 
    return (FLVRenderItem*) PTR_FROM_INT(Object.V[1]);
}

INTERNAL void
FLVSortFLIKeys(FLIKey* Keys, u64 Count)
{
    for (u64 Index = 1; Index < Count; ++Index) {
        FLIKey Key = Keys[Index];
        u64 At = Index;

        while (
            At &&
            (
                Keys[At - 1].U64[0] > Key.U64[0] ||
                (Keys[At - 1].U64[0] == Key.U64[0] && Keys[At - 1].U64[1] > Key.U64[1])
            )
        ) {
            Keys[At] = Keys[At - 1];
            --At;
        }

        Keys[At] = Key;
    }
}

Str8
FLVFlightSetKey(Arena* MemPool, FLIKey const* Keys, u64 Count)
{
    FLIKey* Sorted = ArenaPushArray(MemPool, FLIKey, Count);
    Str8List Parts = {};

    MemCpy(Sorted, Keys, Count * sizeof(FLIKey));
    FLVSortFLIKeys(Sorted, Count);
    ListPush(MemPool, &Parts, Str8Struct(&Count));
    ListPush(MemPool, &Parts, Str((u8*) Sorted, Count * sizeof(FLIKey)));

    return StrListJoin(MemPool, &Parts, NULL);
}

FLVUnit*
FLVUnitFromRoot(
    Access* Acc,
    Str8 Root,
    u128 FileHash,
    FLIKey const* Keys,
    u64 KeysCount,
    Str8 const* SearchPaths,
    u64 SearchPathsCount,
    u64 EndTimeUSecs
) {
    u64 ShapeSetKey = 0;

    if (
        !Root.Size ||
        !FLVShapeSetKeyFromFlights(Acc, Keys, KeysCount, &ShapeSetKey)
    ) {
        return NULL;
    }

    TempArena Scratch = GetScratch(NULL, 0);
    FLVClosure* Closure = FLVClosureFromPath(Root);
    u64 ImportsHash = 0;

    if (Closure) {
        u128* Hashes = ArenaPushArray(
            Scratch.MemPool,
            u128,
            Closure->ImportCount
        );

        for (u32 Index = 0; Index < Closure->ImportCount; ++Index)
            Hashes[Index] = FLVSourceHash(Closure->ImportPaths[Index]);

        ImportsHash = FLVFoldHashes(0, Hashes, Closure->ImportCount);
    }

    Str8 Key = FLVUnitKey(
        Scratch.MemPool,
        Root,
        ShapeSetKey,
        FileHash,
        ImportsHash,
        SearchPaths,
        SearchPathsCount
    );
    FLVUnit* Unit = FLVUnitFromKey(Acc, Key, EndTimeUSecs);

    if (Unit)
        FLVClosureUpdate(Root, Unit);

    ReleaseScratch(Scratch);

    return Unit;
}

FLVUnit*
FLVUnitFromPath(
    Access* Acc,
    Str8 Path,
    FLIKey const* Keys,
    u64 KeysCount,
    Str8 const* SearchPaths,
    u64 SearchPathsCount,
    u64 EndTimeUSecs
) {
    u128 FileHash = FSHashFromPathRange(
        Path,
        Rng((u64) 0, U64_MAX),
        EndTimeUSecs
    );
    FLVUnit* Result = NULL;

    if (FileHash != u128{}) {
        Result = FLVUnitFromRoot(
            Acc,
            Path,
            FileHash,
            Keys,
            KeysCount,
            SearchPaths,
            SearchPathsCount,
            EndTimeUSecs
        );
    }

    return Result;
}
