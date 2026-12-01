#include "nc_application.h"
#include "nc_arena.h"
#include "nc_config.h"

#include "flap_eval.h"

#define FLAP_FLIGHT_MEMBER(N, T, F, K, S) { Str8Lit(N), (u32) OFFSETOF(T, F), EVAL_TYPE_KIND_##K, FLAP_FLIGHT_SOURCE_KIND_##S }

global readonly FLAPFlightMember FLAP_FLIGHT_INFO_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Vehicle",            FLIFileInfo, VehicleStringIndex,    U8,  STRING),
    FLAP_FLIGHT_MEMBER("Firmware",           FLIFileInfo, FirmwareStringIndex,   U8,  STRING),
    FLAP_FLIGHT_MEMBER("SourcePath",         FLIFileInfo, SourcePathStringIndex, U8,  STRING),
    FLAP_FLIGHT_MEMBER("StartTimeUSecs",     FLIFileInfo, StartTimeUSecs,        U64, ROW),
    FLAP_FLIGHT_MEMBER("EndTimeUSecs",       FLIFileInfo, EndTimeUSecs,          U64, ROW),
    FLAP_FLIGHT_MEMBER("RecordCount",        FLIFileInfo, RecordCount,           U64, ROW),
    FLAP_FLIGHT_MEMBER("SkippedRecordCount", FLIFileInfo, SkippedRecordCount,    U64, ROW),
    FLAP_FLIGHT_MEMBER("StartUnixUSecs",     FLIFileInfo, StartUnixUSecs,        U64, ROW),
    FLAP_FLIGHT_MEMBER("OriginLat",          FLIFileInfo, OriginLat,             F64, ROW),
    FLAP_FLIGHT_MEMBER("OriginLng",          FLIFileInfo, OriginLng,             F64, ROW)
};

global readonly FLAPFlightMember FLAP_FLIGHT_TYPE_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Format",      FLIMessageType, FormatStringIndex, U8,  STRING),
    FLAP_FLIGHT_MEMBER("ID",          FLIMessageType, ID,                U8,  ROW),
    FLAP_FLIGHT_MEMBER("Length",      FLIMessageType, Length,            U8,  ROW),
    FLAP_FLIGHT_MEMBER("RecordCount", FLIMessageType, RecordCount,       U64, ROW)
};

global readonly FLAPFlightMember FLAP_FLIGHT_FIELD_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Unit",       FLIField,  UnitStringIndex, U8,    STRING),
    FLAP_FLIGHT_MEMBER("Multiplier", FLIField,  Multiplier,      F64,   ROW),
    FLAP_FLIGHT_MEMBER("FormatChar", FLIField,  FormatChar,      CHAR8, ROW),
    FLAP_FLIGHT_MEMBER("Count",      FLIColumn, Count,           U64,   COLUMN),
    FLAP_FLIGHT_MEMBER("Min",        FLIColumn, Min,             F64,   COLUMN),
    FLAP_FLIGHT_MEMBER("Max",        FLIColumn, Max,             F64,   COLUMN),
    FLAP_FLIGHT_MEMBER("Mean",       FLIColumn, Mean,            F64,   COLUMN)
};

global readonly FLAPFlightMember FLAP_FLIGHT_PARAM_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Value",     FLIParam, Value,     F32, ROW),
    FLAP_FLIGHT_MEMBER("Default",   FLIParam, Default,   F32, ROW),
    FLAP_FLIGHT_MEMBER("TimeUSecs", FLIParam, TimeUSecs, U64, ROW)
};

global readonly FLAPFlightMember FLAP_FLIGHT_MESSAGE_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("TimeUSecs", FLIMessage, TimeUSecs,       U64, ROW),
    FLAP_FLIGHT_MEMBER("Text",      FLIMessage, TextStringIndex, U8,  STRING)
};

global readonly FLAPFlightMember FLAP_FLIGHT_MODE_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("TimeUSecs", FLIMode, TimeUSecs, U64, ROW),
    FLAP_FLIGHT_MEMBER("Mode",      FLIMode, Mode,      U8,  ROW),
    FLAP_FLIGHT_MEMBER("ModeNum",   FLIMode, ModeNum,   U8,  ROW),
    FLAP_FLIGHT_MEMBER("Reason",    FLIMode, Reason,    U8,  ROW)
};

global readonly FLAPFlightMember FLAP_FLIGHT_EVENT_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("TimeUSecs", FLIEvt, TimeUSecs, U64, ROW),
    FLAP_FLIGHT_MEMBER("ID",        FLIEvt, ID,        U8,  ROW)
};

global readonly FLAPFlightMember FLAP_FLIGHT_ERROR_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("TimeUSecs", FLIError, TimeUSecs, U64, ROW),
    FLAP_FLIGHT_MEMBER("Subsystem", FLIError, Subsystem, U8,  ROW),
    FLAP_FLIGHT_MEMBER("Code",      FLIError, Code,      U8,  ROW)
};

#undef FLAP_FLIGHT_MEMBER

global readonly FLAPFlightRootMember FLAP_FLIGHT_ROOT_MEMBER_TABLE[] = {
    { Str8Lit("info"),     FLI_SECTION_KIND_FILE_INFO,     TRUE  },
    { Str8Lit("types"),    FLI_SECTION_KIND_MESSAGE_TYPES, FALSE },
    { Str8Lit("params"),   FLI_SECTION_KIND_PARAMS,        FALSE },
    { Str8Lit("messages"), FLI_SECTION_KIND_MESSAGES,      FALSE },
    { Str8Lit("modes"),    FLI_SECTION_KIND_MODES,         FALSE },
    { Str8Lit("events"),   FLI_SECTION_KIND_EVENTS,        FALSE },
    { Str8Lit("errors"),   FLI_SECTION_KIND_ERRORS,        FALSE }
};

// NOTE(nc): what the rows of a section have: their members, and for a
//         : section whose rows have names, where the name is in a row
//         : and the name map that finds a row by it.
INTERNAL FLAPFlightSection
FLAPFlightSectionFromKind(FLISectionKind Kind)
{
    FLAPFlightSection Result = {};

    Result.NameOffset = U32_MAX;

    switch (Kind) {
        default: {} break;

        case FLI_SECTION_KIND_FILE_INFO: {
            Result.Members = FLAP_FLIGHT_INFO_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_INFO_MEMBER_TABLE);
        } break;

        case FLI_SECTION_KIND_MESSAGE_TYPES: {
            Result.Members = FLAP_FLIGHT_TYPE_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_TYPE_MEMBER_TABLE);
            Result.NameOffset = OFFSETOF(FLIMessageType, NameStringIndex);
            Result.NameMap = FLI_NAME_MAP_KIND_MESSAGE_TYPES;
        } break;

        case FLI_SECTION_KIND_FIELDS: {
            Result.Members = FLAP_FLIGHT_FIELD_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_FIELD_MEMBER_TABLE);
        } break;

        case FLI_SECTION_KIND_PARAMS: {
            Result.Members = FLAP_FLIGHT_PARAM_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_PARAM_MEMBER_TABLE);
            Result.NameOffset = OFFSETOF(FLIParam, NameStringIndex);
            Result.NameMap = FLI_NAME_MAP_KIND_PARAMS;
        } break;

        case FLI_SECTION_KIND_MESSAGES: {
            Result.Members = FLAP_FLIGHT_MESSAGE_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_MESSAGE_MEMBER_TABLE);
        } break;

        case FLI_SECTION_KIND_MODES: {
            Result.Members = FLAP_FLIGHT_MODE_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_MODE_MEMBER_TABLE);
        } break;

        case FLI_SECTION_KIND_EVENTS: {
            Result.Members = FLAP_FLIGHT_EVENT_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_EVENT_MEMBER_TABLE);
        } break;

        case FLI_SECTION_KIND_ERRORS: {
            Result.Members = FLAP_FLIGHT_ERROR_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_ERROR_MEMBER_TABLE);
        } break;
    }

    return Result;
}

INTERNAL EvalTypeKey
FLAPFlightTypeKey(FLAPFlightTypeKind Kind)
{
    EvalTypeKey Result = {};

    switch (Kind) {
        default: {} break;

        case FLAP_FLIGHT_TYPE_KIND_ROOT: {
            Result = EvalTypeKeyConstruct(
                __Params.Kind = EVAL_TYPE_KIND_SET,
                __Params.Name = "flight"_s8,
                __Params.IRExtFunc = EVAL_TYPE_IR_EXT_FUNC_NAME(Flight),
                __Params.AccessFunc = EVAL_TYPE_ACCESS_FUNC_NAME(FlightRoot),
                __Params.ExpandRule.ExpandInfoFunc = EVAL_TYPE_EXPAND_INFO_FUNC_NAME(FlightRoot),
                __Params.ExpandRule.ExpandRangeFunc = EVAL_TYPE_EXPAND_RANGE_FUNC_NAME(FlightRoot),
                __Params.ExpandRule.ExpandIDFromNumFunc = EVAL_TYPE_EXPAND_ID_FROM_NUM_FUNC_NAME(Identity),
                __Params.ExpandRule.ExpandNumFromIDFunc = EVAL_TYPE_EXPAND_NUM_FROM_ID_FUNC_NAME(Identity)
            );
        } break;

        case FLAP_FLIGHT_TYPE_KIND_TABLE: {
            Result = EvalTypeKeyConstruct(
                __Params.Kind = EVAL_TYPE_KIND_SET,
                __Params.Name = "flight_table"_s8,
                __Params.IRExtFunc = EVAL_TYPE_IR_EXT_FUNC_NAME(Flight),
                __Params.AccessFunc = EVAL_TYPE_ACCESS_FUNC_NAME(FlightTable),
                __Params.ExpandRule.ExpandInfoFunc = EVAL_TYPE_EXPAND_INFO_FUNC_NAME(FlightTable),
                __Params.ExpandRule.ExpandRangeFunc = EVAL_TYPE_EXPAND_RANGE_FUNC_NAME(FlightTable),
                __Params.ExpandRule.ExpandIDFromNumFunc = EVAL_TYPE_EXPAND_ID_FROM_NUM_FUNC_NAME(Identity),
                __Params.ExpandRule.ExpandNumFromIDFunc = EVAL_TYPE_EXPAND_NUM_FROM_ID_FUNC_NAME(Identity)
            );
        } break;

        case FLAP_FLIGHT_TYPE_KIND_ROW: {
            Result = EvalTypeKeyConstruct(
                __Params.Kind = EVAL_TYPE_KIND_SET,
                __Params.Name = "flight_row"_s8,
                __Params.IRExtFunc = EVAL_TYPE_IR_EXT_FUNC_NAME(Flight),
                __Params.AccessFunc = EVAL_TYPE_ACCESS_FUNC_NAME(FlightRow),
                __Params.ExpandRule.ExpandInfoFunc = EVAL_TYPE_EXPAND_INFO_FUNC_NAME(FlightRow),
                __Params.ExpandRule.ExpandRangeFunc = EVAL_TYPE_EXPAND_RANGE_FUNC_NAME(FlightRow),
                __Params.ExpandRule.ExpandIDFromNumFunc = EVAL_TYPE_EXPAND_ID_FROM_NUM_FUNC_NAME(Identity),
                __Params.ExpandRule.ExpandNumFromIDFunc = EVAL_TYPE_EXPAND_NUM_FROM_ID_FUNC_NAME(Identity)
            );
        } break;
    }

    return Result;
}

// NOTE(nc): the name `flight`: the set of the flights of the session.
//         : flight:"a.bin" is one of them.
EvalTypeKey
AppFlightsTypeKey(void)
{
    EvalTypeKey Result = EvalTypeKeyConstruct(
        __Params.Kind = EVAL_TYPE_KIND_SET,
        __Params.Name = "flights"_s8,
        __Params.AccessFunc = EVAL_TYPE_ACCESS_FUNC_NAME(Flights),
        __Params.ExpandRule.ExpandInfoFunc = EVAL_TYPE_EXPAND_INFO_FUNC_NAME(Flights),
        __Params.ExpandRule.ExpandRangeFunc = EVAL_TYPE_EXPAND_RANGE_FUNC_NAME(Flights),
        __Params.ExpandRule.ExpandIDFromNumFunc = EVAL_TYPE_EXPAND_ID_FROM_NUM_FUNC_NAME(Identity),
        __Params.ExpandRule.ExpandNumFromIDFunc = EVAL_TYPE_EXPAND_NUM_FROM_ID_FUNC_NAME(Identity)
    );

    return Result;
}

// NOTE(nc): a place in a flight: the flight, a table of it or one of
//         : its strings, and an offset in bytes. it is read only.
INTERNAL EvalIRTreeAndType
FLAPFlightTree(
    Arena* MemPool,
    FLIKey Key,
    FLAPFlightSubKind Sub,
    u32 Index,
    u64 Offset,
    EvalTypeKey TypeKey
) {
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };
    EvalSpace Space = EvalSpaceAlloc(APP_EVAL_SPACE_KIND_FLIGHT);

    Space.U64s[0] = Key.U64[0];
    Space.U64s[1] = Key.U64[1];
    Space.U64s[2] = ((u64) Sub << 32) | (u64) Index;
    Result.Root = EvalIRTreeSetSpace(
        MemPool,
        Space,
        EvalIRTreeConstU(MemPool, Offset)
    );
    Result.TypeKey = TypeKey;
    Result.Mode = EVAL_MODE_OFFSET;

    return Result;
}

// NOTE(nc): the watch draws the name of a row from the display name of
//         : its type, so every tree of a flight has one.
INTERNAL void
FLAPFlightTreeName(Arena* MemPool, EvalIRTreeAndType* Tree, Str8 Name)
{
    if (Tree->Root != EMPTY_EVAL_IR_NODE_VALUE && Name.Size) {
        Tree->TypeKey = EvalTypeKeyConstructMetaDisplayName(
            Tree->TypeKey,
            ArenaPushStrCpy(MemPool, Name)
        );
    }
}

u64
AppFlightSpaceGen(void)
{
    u64 Result = FLILoadGeneration();

    return Result;
}

b32
AppFlightSpaceRead(EvalSpace Space, OUT void* Data, r1u64 Range)
{
    FLIKey Key = {};

    Key.U64[0] = Space.U64s[0];
    Key.U64[1] = Space.U64s[1];

    FLIParsed* FLI = FLIParsedFromKey(APP_STATE->FrameAccess, Key, FALSE, 0);
    FLAPFlightSubKind Sub = (FLAPFlightSubKind) (Space.U64s[2] >> 32);
    u32 Index = (u32) Space.U64s[2];
    u8* Base = NULL;
    u64 Size = 0;

    if (Sub == FLAP_FLIGHT_SUB_KIND_STRING) {
        Base = FLIStrFromIndex(FLI, Index, &Size);
    } else if (Index < FLI_SECTION_KIND_COUNT) {
        u64 Count = 0;

        Base = (u8*) FLISectionRawTableFromKind(
            FLI,
            (FLISectionKind) Index,
            &Count
        );
        Size = Count * FLI_SECTION_ELEMENT_SIZE_TABLE[Index];
    }

    // NOTE(nc): a reader of a string asks for more than the string has,
    //         : so a range that starts in the data is read as far as the
    //         : data goes, and the rest of it is zero.
    b32 Result = (Base && Range.Min <= Range.Max && Range.Min < Size);

    if (Result) {
        u64 CopySize = MIN(Range.Max, Size) - Range.Min;

        MemCpy(Data, Base + Range.Min, CopySize);
        MemSet((u8*) Data + CopySize, 0, Length(Range) - CopySize);
    }

    return Result;
}

// NOTE(nc): the row that the tree of a table or of a row is at
INTERNAL u8*
FLAPFlightRowFromExt(FLAPFlightIRExt* Ext)
{
    u64 Count = 0;
    u8* Table = (u8*) FLISectionRawTableFromKind(
        Ext->FLI,
        Ext->Section,
        &Count
    );
    u64 Size = FLI_SECTION_ELEMENT_SIZE_TABLE[Ext->Section];
    u8* Result = (Table && Ext->Offset + Size <= Count * Size)
        ? Table + Ext->Offset
        : NULL;

    return Result;
}

// NOTE(nc): the last row with this name whose index is in the range,
//         : or zero. the first row of every table is its null row.
INTERNAL u32
FLAPFlightIndexFromName(
    FLIParsed* FLI,
    FLINameMapKind Kind,
    Str8 Name,
    u32 First,
    u32 End
) {
    FLINameMap* NameMap = FLIElementFromNameIndex(
        FLI,
        NameMaps,
        NAME_MAPS,
        Kind
    );
    FLIParsedNameMap Parsed = {};
    u32 Num = 0;
    u32 Result = 0;

    FLIParsedFromNameMap(FLI, NameMap, &Parsed);

    u32* Run = FLIMatchesFromMapNode(
        FLI,
        FLINameMapLookup(FLI, &Parsed, Name.Str, Name.Size),
        &Num
    );

    for (u32 Index = 0; Index < Num; ++Index) {
        if (First <= Run[Index] && Run[Index] < End)
            Result = Run[Index];
    }

    return Result;
}

INTERNAL Str8
FLAPFlightRowName(
    FLIParsed* FLI,
    FLISectionKind Kind,
    u32 NameOffset,
    u32 Row
) {
    u8* Element = (u8*) FLISectionRawElementFromKindIndex(FLI, Kind, Row);
    u64 Size = 0;
    u8* Base = FLIStrFromIndex(FLI, *(u32*) (Element + NameOffset), &Size);
    Str8 Result = Str(Base, Size);

    return Result;
}

INTERNAL b32
FLAPStrIsIdentifier(Str8 String)
{
    b32 Result = (
        String.Size != 0 &&
        !(String.Str[0] >= '0' && String.Str[0] <= '9')
    );

    for (u64 Index = 0; Index < String.Size && Result; ++Index) {
        u8 Char = String.Str[Index];

        Result = (
            (Char >= 'a' && Char <= 'z') ||
            (Char >= 'A' && Char <= 'Z') ||
            (Char >= '0' && Char <= '9') ||
            Char == '_'
        );
    }

    return Result;
}

// NOTE(nc): the flight of the list with this path, or with this file
//         : name. the key is made from the path of the list, so it is
//         : the key of the flight that the views show.
EVAL_TYPE_ACCESS_FUNC_DEF(Flights)
{
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };

    UNUSED(Overridden);
    UNUSED(LHSIRTree);

    if (
        Expr->Kind == EVAL_EXPR_KIND_ARRAY_INDEX &&
        Expr->Head->Next->Kind == EVAL_EXPR_KIND_LEAF_STR_LIT
    ) {
        TempArena Scratch = GetScratch(&MemPool, 1);
        Str8 Name = Expr->Head->Next->String;
        ConfigNodePtrList Files = ConfigNodeTopLevelListFromStr(
            Scratch.MemPool,
            "file"_s8
        );
        ConfigNode* Found = EMPTY_CFG_NODE_VALUE;

        for (ConfigNodePtrNode* N = Files.Head; N; N = N->Next) {
            Str8 Path = N->V->Head->String;

            if (PathMatchNormalised(Path, Name)) {
                Found = N->V;
                break;
            }

            if (
                Found == EMPTY_CFG_NODE_VALUE &&
                StrMatch(StrSkipLastSlash(Path), Name, 0)
            ) {
                Found = N->V;
            }
        }

        if (Found != EMPTY_CFG_NODE_VALUE) {
            Result = FLAPFlightTree(
                MemPool,
                FLIKeyFromPathTimeStamp(Found->Head->String, 0),
                FLAP_FLIGHT_SUB_KIND_TABLE,
                FLI_SECTION_KIND_NULL,
                0,
                FLAPFlightTypeKey(FLAP_FLIGHT_TYPE_KIND_ROOT)
            );
        }

        ReleaseScratch(Scratch);
    }

    FLAPFlightTreeName(
        MemPool,
        &Result,
        StrSkipLastSlash(Expr->Head->Next->String)
    );

    return Result;
}

EVAL_TYPE_EXPAND_INFO_FUNC_DEF(Flights)
{
    EvalTypeExpandInfo Result = {};
    TempArena Scratch = GetScratch(&MemPool, 1);
    ConfigNodePtrList Files = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "file"_s8
    );
    Str8List Paths = {};

    UNUSED(Eval);

    for (ConfigNodePtrNode* N = Files.Head; N; N = N->Next) {
        Str8 Path = N->V->Head->String;
        FMRangeList Matches = FuzzyFind(Scratch.MemPool, Filter, Path);

        if (Matches.Count == Matches.StrPartCount) {
            ListPush(
                Scratch.MemPool,
                &Paths,
                ArenaPushStrCpy(MemPool, Path)
            );
        }
    }

    Str8Array* Accel = ArenaPushArrayZero(MemPool, Str8Array, 1);

    *Accel = StrArrayFromList(MemPool, &Paths);
    Result.UserData = Accel;
    Result.ExprCount = Accel->Count;
    ReleaseScratch(Scratch);

    return Result;
}

EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(Flights)
{
    Str8Array* Accel = (Str8Array*) UserData;
    u64 I = 0;

    UNUSED(Filter);

    for (
        u64 Index = IndexRange.Min;
        Index < IndexRange.Max;
        ++Index, ++I
    ) {
        Evals[I] = EvalEvalWrapFmt(
            Eval,
            "$[\"%S\"]",
            PRINT_STR(EVEscapedFromRawStr(MemPool, Accel->Data[Index]))
        );
    }
}

// NOTE(nc): what the tree on the left of an access is at: its flight,
//         : its table and its offset. the flight is asked for one time
//         : here, for the access and for the expansion.
EVAL_TYPE_IR_EXT_FUNC_DEF(Flight)
{
    FLAPFlightIRExt* Ext = ArenaPushArrayZero(MemPool, FLAPFlightIRExt, 1);

    UNUSED(Expr);

    {
        TempArena Scratch = GetScratch(&MemPool, 1);
        EvalOpList OpList = EvalOpListFromIRTree(
            Scratch.MemPool,
            IRTree->Root
        );
        Str8 ByteCode = EvalByteCodeFromOpList(Scratch.MemPool, &OpList);
        EvalInterp Interp = EvalInterpret(ByteCode);

        Ext->Key.U64[0] = Interp.Space.U64s[0];
        Ext->Key.U64[1] = Interp.Space.U64s[1];
        Ext->Section = (FLISectionKind) (u32) Interp.Space.U64s[2];
        Ext->Offset = Interp.Value.U64;
        Ext->FLI = FLIParsedFromKey(
            APP_STATE->FrameAccess,
            Ext->Key,
            FALSE,
            0
        );
        ReleaseScratch(Scratch);
    }

    EvalIRExt Result = {
        Ext
    };

    return Result;
}

EVAL_TYPE_ACCESS_FUNC_DEF(FlightRoot)
{
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) LHSIRTree->UserData;
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };

    UNUSED(Overridden);

    if (Expr->Kind == EVAL_EXPR_KIND_MEMBER_ACCESS) {
        Str8 Name = Expr->Head->Next->String;

        for (
            u64 Index = 0;
            Index < ARRAY_COUNT(FLAP_FLIGHT_ROOT_MEMBER_TABLE);
            ++Index
        ) {
            FLAPFlightRootMember const* Member = &FLAP_FLIGHT_ROOT_MEMBER_TABLE[Index];

            if (StrMatch(Member->Name, Name, 0)) {
                Result = FLAPFlightTree(
                    MemPool,
                    Ext->Key,
                    FLAP_FLIGHT_SUB_KIND_TABLE,
                    Member->Section,
                    0,
                    FLAPFlightTypeKey(
                        Member->IsRow
                            ? FLAP_FLIGHT_TYPE_KIND_ROW
                            : FLAP_FLIGHT_TYPE_KIND_TABLE
                    )
                );
                break;
            }
        }
    }

    FLAPFlightTreeName(MemPool, &Result, Expr->Head->Next->String);

    return Result;
}

EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightRoot)
{
    EvalTypeExpandInfo Result = {};
    TempArena Scratch = GetScratch(&MemPool, 1);
    Str8List Names = {};

    UNUSED(Eval);

    for (
        u64 Index = 0;
        Index < ARRAY_COUNT(FLAP_FLIGHT_ROOT_MEMBER_TABLE);
        ++Index
    ) {
        Str8 Name = FLAP_FLIGHT_ROOT_MEMBER_TABLE[Index].Name;
        FMRangeList Matches = FuzzyFind(Scratch.MemPool, Filter, Name);

        if (Matches.Count == Matches.StrPartCount)
            ListPush(Scratch.MemPool, &Names, Name);
    }

    Str8Array* Accel = ArenaPushArrayZero(MemPool, Str8Array, 1);

    *Accel = StrArrayFromList(MemPool, &Names);
    Result.UserData = Accel;
    Result.ExprCount = Accel->Count;
    ReleaseScratch(Scratch);

    return Result;
}

EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightRoot)
{
    Str8Array* Accel = (Str8Array*) UserData;
    u64 I = 0;

    UNUSED(MemPool);
    UNUSED(Filter);

    for (
        u64 Index = IndexRange.Min;
        Index < IndexRange.Max;
        ++Index, ++I
    ) {
        Evals[I] = EvalEvalWrapFmt(
            Eval,
            "$.%S",
            PRINT_STR(Accel->Data[Index])
        );
    }
}

// NOTE(nc): a row of a table, by its index, or for a table whose rows
//         : have names, by its name.
EVAL_TYPE_ACCESS_FUNC_DEF(FlightTable)
{
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) LHSIRTree->UserData;
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };
    FLAPFlightSection Section = FLAPFlightSectionFromKind(Ext->Section);
    u64 Count = 0;
    u64 Row = 0;

    UNUSED(Overridden);
    FLISectionRawTableFromKind(Ext->FLI, Ext->Section, &Count);

    if (Expr->Kind == EVAL_EXPR_KIND_ARRAY_INDEX) {
        Row = EvalValueFromExpr(Expr->Head->Next).U64;
    } else if (
        Expr->Kind == EVAL_EXPR_KIND_MEMBER_ACCESS &&
        Section.NameOffset != U32_MAX
    ) {
        Row = FLAPFlightIndexFromName(
            Ext->FLI,
            Section.NameMap,
            Expr->Head->Next->String,
            1,
            (u32) Count
        );
    }

    if (Row >= 1 && Row < Count) {
        Result = FLAPFlightTree(
            MemPool,
            Ext->Key,
            FLAP_FLIGHT_SUB_KIND_TABLE,
            Ext->Section,
            Row * FLI_SECTION_ELEMENT_SIZE_TABLE[Ext->Section],
            FLAPFlightTypeKey(FLAP_FLIGHT_TYPE_KIND_ROW)
        );
    }

    FLAPFlightTreeName(
        MemPool,
        &Result,
        (Expr->Kind == EVAL_EXPR_KIND_MEMBER_ACCESS)
            ? Expr->Head->Next->String
            : ArenaPushStrFmt(MemPool, "%llu", Row)
    );

    return Result;
}

// NOTE(nc): the rows of a table, without its null row. with a filter,
//         : and only then, the names of all the rows are read.
EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightTable)
{
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) Eval.IRTree.UserData;
    FLAPFlightSection Section = FLAPFlightSectionFromKind(Ext->Section);
    FLAPFlightRowsAccel* Accel = ArenaPushArrayZero(
        MemPool,
        FLAPFlightRowsAccel,
        1
    );
    u64 Count = 0;

    FLISectionRawTableFromKind(Ext->FLI, Ext->Section, &Count);
    Accel->Count = Count ? Count - 1 : 0;

    if (Filter.Size && Section.NameOffset != U32_MAX) {
        TempArena Scratch = GetScratch(&MemPool, 1);
        u64 Matched = 0;

        Accel->Rows = ArenaPushArray(MemPool, u32, Accel->Count);

        for (u32 Row = 1; Row < Count; ++Row) {
            FMRangeList Matches = FuzzyFind(
                Scratch.MemPool,
                Filter,
                FLAPFlightRowName(
                    Ext->FLI,
                    Ext->Section,
                    Section.NameOffset,
                    Row
                )
            );

            if (Matches.Count == Matches.StrPartCount)
                Accel->Rows[Matched++] = Row;
        }

        Accel->Count = Matched;
        ReleaseScratch(Scratch);
    }

    EvalTypeExpandInfo Result = {
        Accel,
        Accel->Count
    };

    return Result;
}

EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightTable)
{
    FLAPFlightRowsAccel* Accel = (FLAPFlightRowsAccel*) UserData;
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) Eval.IRTree.UserData;
    FLAPFlightSection Section = FLAPFlightSectionFromKind(Ext->Section);
    u64 I = 0;

    UNUSED(MemPool);
    UNUSED(Filter);

    for (
        u64 Index = IndexRange.Min;
        Index < IndexRange.Max;
        ++Index, ++I
    ) {
        u32 Row = Accel->Rows ? Accel->Rows[Index] : (u32) (Index + 1);
        Str8 Name = {};

        if (Section.NameOffset != U32_MAX) {
            Name = FLAPFlightRowName(
                Ext->FLI,
                Ext->Section,
                Section.NameOffset,
                Row
            );
        }

        // NOTE(nc): a name that is not an identifier can not be a
        //         : member, so its row is found by its index.
        Evals[I] = FLAPStrIsIdentifier(Name)
            ? EvalEvalWrapFmt(Eval, "$.%S", PRINT_STR(Name))
            : EvalEvalWrapFmt(Eval, "$[%u]", Row);
    }
}

// NOTE(nc): a member of a row: a value in the row, a string that the
//         : row has the index of, or for a field, a value of its
//         : column. a message type also has its fields, by name.
EVAL_TYPE_ACCESS_FUNC_DEF(FlightRow)
{
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) LHSIRTree->UserData;
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };
    FLAPFlightSection Section = FLAPFlightSectionFromKind(Ext->Section);
    u8* Row = FLAPFlightRowFromExt(Ext);

    UNUSED(Overridden);

    if (Row && Expr->Kind == EVAL_EXPR_KIND_MEMBER_ACCESS) {
        Str8 Name = Expr->Head->Next->String;
        FLAPFlightMember const* Member = NULL;

        for (u32 Index = 0; Index < Section.MembersCount; ++Index) {
            if (StrMatch(Section.Members[Index].Name, Name, 0)) {
                Member = &Section.Members[Index];
                break;
            }
        }

        if (Member && Member->Source == FLAP_FLIGHT_SOURCE_KIND_ROW) {
            Result = FLAPFlightTree(
                MemPool,
                Ext->Key,
                FLAP_FLIGHT_SUB_KIND_TABLE,
                Ext->Section,
                Ext->Offset + Member->Offset,
                EvalTypeKeyBasic(Member->Kind)
            );
        } else if (
            Member &&
            Member->Source == FLAP_FLIGHT_SOURCE_KIND_STRING
        ) {
            u32 StringIndex = *(u32*) (Row + Member->Offset);
            u64 Size = 0;

            FLIStrFromIndex(Ext->FLI, StringIndex, &Size);
            Result = FLAPFlightTree(
                MemPool,
                Ext->Key,
                FLAP_FLIGHT_SUB_KIND_STRING,
                StringIndex,
                0,
                EvalTypeKeyConstructArray(
                    EvalTypeKeyBasic(EVAL_TYPE_KIND_U8),
                    Size,
                    (
                        EVAL_TYPE_FLAG_IS_PLAIN_TEXT |
                        EVAL_TYPE_FLAG_IS_NOT_EDITABLE
                    )
                )
            );
        } else if (Member) {
            u32 ColumnIndex = ((FLIField*) Row)->ColumnIndex;

            Result = FLAPFlightTree(
                MemPool,
                Ext->Key,
                FLAP_FLIGHT_SUB_KIND_TABLE,
                FLI_SECTION_KIND_COLUMNS,
                (u64) ColumnIndex * sizeof(FLIColumn) + Member->Offset,
                EvalTypeKeyBasic(Member->Kind)
            );
        } else if (Ext->Section == FLI_SECTION_KIND_MESSAGE_TYPES) {
            FLIMessageType* Type = (FLIMessageType*) Row;
            u32 Field = FLAPFlightIndexFromName(
                Ext->FLI,
                FLI_NAME_MAP_KIND_FIELDS,
                Name,
                Type->HeadField,
                Type->HeadField + Type->FieldCount
            );

            if (Field) {
                Result = FLAPFlightTree(
                    MemPool,
                    Ext->Key,
                    FLAP_FLIGHT_SUB_KIND_TABLE,
                    FLI_SECTION_KIND_FIELDS,
                    (u64) Field * sizeof(FLIField),
                    FLAPFlightTypeKey(FLAP_FLIGHT_TYPE_KIND_ROW)
                );
            }
        }
    }

    FLAPFlightTreeName(MemPool, &Result, Expr->Head->Next->String);

    return Result;
}

EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightRow)
{
    EvalTypeExpandInfo Result = {};
    TempArena Scratch = GetScratch(&MemPool, 1);
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) Eval.IRTree.UserData;
    FLAPFlightSection Section = FLAPFlightSectionFromKind(Ext->Section);
    u8* Row = FLAPFlightRowFromExt(Ext);
    Str8List Names = {};

    for (u32 Index = 0; Row && Index < Section.MembersCount; ++Index) {
        Str8 Name = Section.Members[Index].Name;
        FMRangeList Matches = FuzzyFind(Scratch.MemPool, Filter, Name);

        if (Matches.Count == Matches.StrPartCount)
            ListPush(Scratch.MemPool, &Names, Name);
    }

    if (Row && Ext->Section == FLI_SECTION_KIND_MESSAGE_TYPES) {
        FLIMessageType* Type = (FLIMessageType*) Row;

        for (u32 Index = 0; Index < Type->FieldCount; ++Index) {
            FLIField* Field = FLIElementFromNameIndex(
                Ext->FLI,
                Fields,
                FIELDS,
                Type->HeadField + Index
            );
            u64 Size = 0;
            u8* Base = FLIStrFromIndex(
                Ext->FLI,
                Field->NameStringIndex,
                &Size
            );
            Str8 Name = Str(Base, Size);
            FMRangeList Matches = FuzzyFind(Scratch.MemPool, Filter, Name);

            if (Matches.Count == Matches.StrPartCount)
                ListPush(Scratch.MemPool, &Names, Name);
        }
    }

    Str8Array* Accel = ArenaPushArrayZero(MemPool, Str8Array, 1);

    *Accel = StrArrayFromList(MemPool, &Names);
    Result.UserData = Accel;
    Result.ExprCount = Accel->Count;
    ReleaseScratch(Scratch);

    return Result;
}

EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightRow)
{
    Str8Array* Accel = (Str8Array*) UserData;
    u64 I = 0;

    UNUSED(MemPool);
    UNUSED(Filter);

    for (
        u64 Index = IndexRange.Min;
        Index < IndexRange.Max;
        ++Index, ++I
    ) {
        Evals[I] = EvalEvalWrapFmt(
            Eval,
            "$.%S",
            PRINT_STR(Accel->Data[Index])
        );
    }
}
