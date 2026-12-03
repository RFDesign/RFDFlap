#include "nc_application.h"
#include "nc_arena.h"
#include "nc_config.h"

#include "flap_eval.h"
#include "flap_widgets.h"

#define FLAP_FLIGHT_MEMBER(N, T, F, K, S) { Str8Lit(N), (u32) OFFSETOF(T, F), EVAL_TYPE_KIND_##K, FLAP_FLIGHT_SOURCE_KIND_##S }
#define FLAP_FLIGHT_RAW(N, T, F, K) { Str8Lit(N), (u32) OFFSETOF(T, F), EVAL_TYPE_KIND_##K, FLAP_FLIGHT_SOURCE_KIND_ROW, TRUE }

global readonly FLAPFlightMember FLAP_FLIGHT_INFO_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Vehicle",        FLIFileInfo, VehicleStringIndex,    U8,  STRING),
    FLAP_FLIGHT_MEMBER("Firmware",       FLIFileInfo, FirmwareStringIndex,   U8,  STRING),
    FLAP_FLIGHT_MEMBER("Start",          FLIFileInfo, StartUnixUSecs,        U8,  START),
    FLAP_FLIGHT_MEMBER("Duration",       FLIFileInfo, EndTimeUSecs,          U8,  DURATION),
    FLAP_FLIGHT_MEMBER("SourcePath",     FLIFileInfo, SourcePathStringIndex, U8,  STRING),
    FLAP_FLIGHT_RAW("RecordCount",       FLIFileInfo, RecordCount,           U64),
    FLAP_FLIGHT_RAW("SkippedRecordCount", FLIFileInfo, SkippedRecordCount,   U64),
    FLAP_FLIGHT_RAW("OriginLat",         FLIFileInfo, OriginLat,             F64),
    FLAP_FLIGHT_RAW("OriginLng",         FLIFileInfo, OriginLng,             F64),
    FLAP_FLIGHT_RAW("StartTimeUSecs",    FLIFileInfo, StartTimeUSecs,        U64),
    FLAP_FLIGHT_RAW("EndTimeUSecs",      FLIFileInfo, EndTimeUSecs,          U64),
    FLAP_FLIGHT_RAW("StartUnixUSecs",    FLIFileInfo, StartUnixUSecs,        U64)
};

global readonly FLAPFlightMember FLAP_FLIGHT_TYPE_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Format",      FLIMessageType, FormatStringIndex, U8,  STRING),
    FLAP_FLIGHT_MEMBER("RecordCount", FLIMessageType, RecordCount,       U64, ROW),
    FLAP_FLIGHT_RAW("ID",             FLIMessageType, ID,                U8),
    FLAP_FLIGHT_RAW("Length",         FLIMessageType, Length,            U8)
};

global readonly FLAPFlightMember FLAP_FLIGHT_FIELD_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Unit",       FLIField,  UnitStringIndex, U8,    STRING),
    FLAP_FLIGHT_MEMBER("Multiplier", FLIField,  Multiplier,      F64,   ROW),
    FLAP_FLIGHT_MEMBER("Count",      FLIColumn, Count,           U64,   COLUMN),
    FLAP_FLIGHT_MEMBER("Min",        FLIColumn, Min,             F64,   COLUMN),
    FLAP_FLIGHT_MEMBER("Max",        FLIColumn, Max,             F64,   COLUMN),
    FLAP_FLIGHT_MEMBER("Mean",       FLIColumn, Mean,            F64,   COLUMN),
    FLAP_FLIGHT_MEMBER("Plot",       FLIColumn, Mean,            F64,   PLOT),
    FLAP_FLIGHT_RAW("FormatChar",    FLIField,  FormatChar,      CHAR8)
};

global readonly FLAPFlightMember FLAP_FLIGHT_PARAM_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Name",    FLIParam, NameStringIndex, U8,  STRING),
    FLAP_FLIGHT_MEMBER("Value",   FLIParam, Value,           F32, ROW),
    FLAP_FLIGHT_MEMBER("Default", FLIParam, Default,         F32, ROW),
    FLAP_FLIGHT_MEMBER("Time",    FLIParam, TimeUSecs,       U8,  TIME),
    FLAP_FLIGHT_RAW("TimeUSecs",  FLIParam, TimeUSecs,       U64)
};

global readonly FLAPFlightMember FLAP_FLIGHT_MESSAGE_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Time",   FLIMessage, TimeUSecs,       U8, TIME),
    FLAP_FLIGHT_MEMBER("Text",   FLIMessage, TextStringIndex, U8, STRING),
    FLAP_FLIGHT_RAW("TimeUSecs", FLIMessage, TimeUSecs,       U64)
};

global readonly FLAPFlightMember FLAP_FLIGHT_MODE_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Time",     FLIMode, TimeUSecs, U8, TIME),
    FLAP_FLIGHT_MEMBER("Mode",     FLIMode, Mode,      U8, MODE),
    FLAP_FLIGHT_MEMBER("Duration", FLIMode, TimeUSecs, U8, SPAN),
    FLAP_FLIGHT_MEMBER("Reason",   FLIMode, Reason,    U8, ROW),
    FLAP_FLIGHT_RAW("TimeUSecs",   FLIMode, TimeUSecs, U64),
    FLAP_FLIGHT_RAW("ModeNum",     FLIMode, ModeNum,   U8)
};

global readonly FLAPFlightMember FLAP_FLIGHT_EVENT_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Time",   FLIEvt, TimeUSecs, U8, TIME),
    FLAP_FLIGHT_MEMBER("ID",     FLIEvt, ID,        U8, ROW),
    FLAP_FLIGHT_RAW("TimeUSecs", FLIEvt, TimeUSecs, U64)
};

global readonly FLAPFlightMember FLAP_FLIGHT_ERROR_MEMBER_TABLE[] = {
    FLAP_FLIGHT_MEMBER("Time",      FLIError, TimeUSecs, U8, TIME),
    FLAP_FLIGHT_MEMBER("Subsystem", FLIError, Subsystem, U8, ROW),
    FLAP_FLIGHT_MEMBER("Code",      FLIError, Code,      U8, ROW),
    FLAP_FLIGHT_RAW("TimeUSecs",    FLIError, TimeUSecs, U64)
};

#undef FLAP_FLIGHT_MEMBER
#undef FLAP_FLIGHT_RAW

global readonly FLAPFlightRootMember FLAP_FLIGHT_ROOT_MEMBER_TABLE[] = {
    { 
        Str8Lit("info"),
        FLI_SECTION_KIND_FILE_INFO,
        FLAP_FLIGHT_TYPE_KIND_ROW
    },
    { 
        Str8Lit("types"),
        FLI_SECTION_KIND_MESSAGE_TYPES,
        FLAP_FLIGHT_TYPE_KIND_TABLE
    },
    { 
        Str8Lit("fields"),
        FLI_SECTION_KIND_MESSAGE_TYPES,
        FLAP_FLIGHT_TYPE_KIND_FIELDS
    },
    {
        Str8Lit("params"),
        FLI_SECTION_KIND_PARAMS,
        FLAP_FLIGHT_TYPE_KIND_TABLE,
        { 
            Str8Lit("$.Name"), 
            Str8Lit("$.Value"), 
            Str8Lit("$.Default"), 
            Str8Lit("$.Time") 
        }
    },
    {
        Str8Lit("messages"),
        FLI_SECTION_KIND_MESSAGES,
        FLAP_FLIGHT_TYPE_KIND_TABLE,
        { 
            Str8Lit("$.Time"), 
            Str8Lit("$.Text") 
        }
    },
    {
        Str8Lit("modes"),
        FLI_SECTION_KIND_MODES,
        FLAP_FLIGHT_TYPE_KIND_TABLE,
        { 
            Str8Lit("$.Time"), 
            Str8Lit("$.Mode"), 
            Str8Lit("$.Duration") 
        }
    },
    {
        Str8Lit("events"),
        FLI_SECTION_KIND_EVENTS,
        FLAP_FLIGHT_TYPE_KIND_TABLE,
        { 
            Str8Lit("$.Time"), 
            Str8Lit("$.ID") 
        }
    },
    {
        Str8Lit("errors"),
        FLI_SECTION_KIND_ERRORS,
        FLAP_FLIGHT_TYPE_KIND_TABLE,
        { 
            Str8Lit("$.Time"), 
            Str8Lit("$.Subsystem"), 
            Str8Lit("$.Code") 
        }
    }
};

// NOTE(nc): what the rows of a section have: their members, and for a
//         : section whose rows have names, where the name is in a row
//         : and the name map that finds a row by it.
INTERNAL FLAPFlightSection
FLAPFlightSectionFromKind(FLISectionKind Kind)
{
    FLAPFlightSection Result = {};

    Result.NameOffset = U32_MAX;
    Result.FilterOffset = U32_MAX;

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
            Result.FilterOffset = Result.NameOffset;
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
            Result.FilterOffset = Result.NameOffset;
            Result.NameMap = FLI_NAME_MAP_KIND_PARAMS;
        } break;

        case FLI_SECTION_KIND_MESSAGES: {
            Result.Members = FLAP_FLIGHT_MESSAGE_MEMBER_TABLE;
            Result.MembersCount = ARRAY_COUNT(FLAP_FLIGHT_MESSAGE_MEMBER_TABLE);
            Result.FilterOffset = OFFSETOF(FLIMessage, TextStringIndex);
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

        case FLAP_FLIGHT_TYPE_KIND_FIELDS: {
            Result = EvalTypeKeyConstruct(
                __Params.Kind = EVAL_TYPE_KIND_SET,
                __Params.Name = "flight_fields"_s8,
                __Params.IRExtFunc = EVAL_TYPE_IR_EXT_FUNC_NAME(Flight),
                __Params.AccessFunc = EVAL_TYPE_ACCESS_FUNC_NAME(FlightFields),
                __Params.ExpandRule.ExpandInfoFunc = EVAL_TYPE_EXPAND_INFO_FUNC_NAME(FlightFields),
                __Params.ExpandRule.ExpandRangeFunc = EVAL_TYPE_EXPAND_RANGE_FUNC_NAME(FlightFields),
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

// NOTE(nc): a text of a flight: a string that a row has the index of, or
//         : a value of a row as it is read. a time is the seconds of the
//         : time axis of a graph, and a mode is its name. Place is the
//         : last word of the space of the text: the offset of the value
//         : in its section, and above the sub kind, the source and the
//         : section. it is made when it is read, so nothing keeps it. a
//         : flight that is not loaded has one text for all of them.
INTERNAL Str8
FLAPFlightText(Arena* MemPool, FLIParsed* FLI, u64 Place)
{
    FLAPFlightSourceKind Source = (u8) (Place >> 40);
    FLISectionKind Section = (FLISectionKind) (u8) (Place >> 48);
    u64 Offset = (u32) Place;
    Str8 Result = (FLI == EMPTY_FLI_PARSED_VALUE)
        ? "loading flight..."_s8
        : "-"_s8;
    u64 Count = 0;
    u64 InfosCount = 0;
    u8* Table = (u8*) FLISectionRawTableFromKind(FLI, Section, &Count);
    FLIFileInfo* Infos = FLITableFromName(
        FLI,
        FileInfo,
        FILE_INFO,
        &InfosCount
    );

    if (
        !InfosCount ||
        Offset >= Count * FLI_SECTION_ELEMENT_SIZE_TABLE[Section]
    ) {
        return Result;
    }

    FLIFileInfo* Info = &Infos[InfosCount - 1];
    u8* Value = Table + Offset;

    switch (Source) {
        default: {} break;

        case FLAP_FLIGHT_SOURCE_KIND_STRING: {
            u64 Size = 0;
            u8* Base = FLIStrFromIndex(FLI, *(u32*) Value, &Size);

            if (Size)
                Result = Str(Base, Size);
        } break;

        case FLAP_FLIGHT_SOURCE_KIND_START: {
            if (Info->StartUnixUSecs) {
                FLAPGraphClock Clock = {};
                i64 OffsetSecs = TimeLocalOffsetSecs(
                    Info->StartUnixUSecs / MILLION(1)
                );

                Clock.LocalStartUSecs = (u64) (
                    (i64) Info->StartUnixUSecs +
                    OffsetSecs * (i64) MILLION(1)
                );
                Clock.Has = TRUE;
                Result = FLAPGraphStrFromTime(
                    MemPool,
                    &Clock,
                    0,
                    0,
                    TRUE
                );
            }
        } break;

        case FLAP_FLIGHT_SOURCE_KIND_DURATION: {
            if (Info->EndTimeUSecs > Info->StartTimeUSecs) {
                u64 Secs = (
                    Info->EndTimeUSecs - Info->StartTimeUSecs
                ) / MILLION(1);

                Result = ArenaPushStrFmt(
                    MemPool,
                    "%lluh %02llum %02llus",
                    Secs / 3600,
                    (Secs / 60) % 60,
                    Secs % 60
                );
            }
        } break;

        case FLAP_FLIGHT_SOURCE_KIND_TIME: {
            Result = FLAPGraphStrFromTime(
                MemPool,
                NULL,
                *(u64*) Value,
                3,
                FALSE
            );
        } break;

        case FLAP_FLIGHT_SOURCE_KIND_MODE: {
            u64 Size = 0;
            u8* Base = FLIStrFromIndex(
                FLI,
                Info->VehicleStringIndex,
                &Size
            );
            FLVVehicleKind Vehicle = FLVVehicleKindFromStr(Str(Base, Size));
            b32 HasNames = (Vehicle < FLV_VEHICLE_KIND_COUNT);

            Result = FLAPGraphModeName(
                MemPool,
                HasNames ? FLV_MODE_TABLE[Vehicle] : NULL,
                HasNames ? FLV_MODE_TABLE_COUNT[Vehicle] : 0,
                *Value
            );
        } break;

        case FLAP_FLIGHT_SOURCE_KIND_SPAN: {
            u64 Size = FLI_SECTION_ELEMENT_SIZE_TABLE[Section];

            Result = "to the end"_s8;

            if (Offset + Size < Count * Size) {
                Result = ArenaPushStrFmt(
                    MemPool,
                    "for %S",
                    PRINT_STR(
                        FLAPGraphStrFromTime(
                            MemPool,
                            NULL,
                            *(u64*) (Value + Size) - *(u64*) Value,
                            3,
                            FALSE
                        )
                    )
                );
            }
        } break;
    }

    return Result;
}

// NOTE(nc): a place in a flight: the flight, a table of it or a text of
//         : it, and an offset in bytes. it is read only. a text is an
//         : array of its characters, so its type has its size, and the
//         : text is made here to have it.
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

    if ((u8) Sub == FLAP_FLIGHT_SUB_KIND_TEXT) {
        Str8 Text = FLAPFlightText(
            MemPool,
            FLIParsedFromKey(APP_STATE->FrameAccess, Key, FALSE, 0),
            Space.U64s[2]
        );

        TypeKey = EvalTypeKeyConstructArray(
            EvalTypeKeyBasic(EVAL_TYPE_KIND_U8),
            Text.Size,
            (
                EVAL_TYPE_FLAG_IS_PLAIN_TEXT |
                EVAL_TYPE_FLAG_IS_NOT_EDITABLE
            )
        );
    }

    Result.Root = EvalIRTreeSetSpace(
        MemPool,
        Space,
        EvalIRTreeConstU(MemPool, Offset)
    );
    Result.TypeKey = TypeKey;
    Result.Mode = EVAL_MODE_OFFSET;

    return Result;
}

// NOTE(nc): the end of every access. the watch draws the name of a row
//         : from the display name of its type, so a tree that was found
//         : has one. a tree that was not found has a message at its
//         : place in the expression, so the cell says what is not
//         : there. the ident function has no expression: the eval has
//         : its own message for a name.
INTERNAL void
FLAPFlightTreeEnd(
    Arena* MemPool,
    EvalIRTreeAndType* Tree,
    Str8 Name,
    EvalExpr* Expr
) {
    if (Tree->Root != EMPTY_EVAL_IR_NODE_VALUE && Name.Size) {
        Tree->TypeKey = EvalTypeKeyConstructMetaDisplayName(
            Tree->TypeKey,
            ArenaPushStrCpy(MemPool, Name)
        );
    } else if (Tree->Root == EMPTY_EVAL_IR_NODE_VALUE && Expr) {
        EvalMessage(
            MemPool,
            &Tree->Msgs,
            EVAL_MSG_KIND_RESOLUTION_FAILURE,
            Expr->Range,
            "`%S` could not be found.",
            PRINT_STR(Name)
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
    u32 Index = (u32) Space.U64s[2];
    TempArena Scratch = GetScratch(NULL, 0);
    u8* Base = NULL;
    u64 Size = 0;

    if ((u8) (Space.U64s[2] >> 32) == FLAP_FLIGHT_SUB_KIND_TEXT) {
        Str8 Text = FLAPFlightText(Scratch.MemPool, FLI, Space.U64s[2]);

        Base = Text.Str;
        Size = Text.Size;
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

    ReleaseScratch(Scratch);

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

// NOTE(nc): what a filter is matched with for a flight: its path, and
//         : for a flight that is loaded, its vehicle and its firmware.
Str8
FLAPFlightFilterText(Arena* MemPool, Str8 Path)
{
    Str8 Result = Path;
    FLIParsed* FLI = FLIParsedFromKey(
        APP_STATE->FrameAccess,
        FLIKeyFromPathTimeStamp(Path, 0),
        FALSE,
        0
    );
    u64 InfosCount = 0;
    FLIFileInfo* Infos = NULL;

    if (FLI != EMPTY_FLI_PARSED_VALUE)
        Infos = FLITableFromName(FLI, FileInfo, FILE_INFO, &InfosCount);

    if (InfosCount) {
        FLIFileInfo* Info = &Infos[InfosCount - 1];
        u64 VehicleSize = 0;
        u64 FirmwareSize = 0;
        u8* Vehicle = FLIStrFromIndex(
            FLI,
            Info->VehicleStringIndex,
            &VehicleSize
        );
        u8* Firmware = FLIStrFromIndex(
            FLI,
            Info->FirmwareStringIndex,
            &FirmwareSize
        );

        Result = ArenaPushStrFmt(
            MemPool,
            "%S %S %S",
            PRINT_STR(Path),
            PRINT_STR(Str(Vehicle, VehicleSize)),
            PRINT_STR(Str(Firmware, FirmwareSize))
        );
    }

    return Result;
}

// NOTE(nc): the config of a flight of the list, by its place in the
//         : list, which is what the flight register has, or by its key,
//         : which is what a place in a flight has.
INTERNAL ConfigNode*
FLAPFlightConfigFromIndex(u32 Index)
{
    TempArena Scratch = GetScratch(NULL, 0);
    ConfigNodePtrList Files = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "file"_s8
    );
    ConfigNode* Result = EMPTY_CFG_NODE_VALUE;
    u32 I = 0;

    for (ConfigNodePtrNode* N = Files.Head; N; N = N->Next, ++I) {
        if (I == Index) {
            Result = N->V;
            break;
        }
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL ConfigNode*
FLAPFlightConfigFromKey(FLIKey Key)
{
    TempArena Scratch = GetScratch(NULL, 0);
    ConfigNodePtrList Files = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "file"_s8
    );
    ConfigNode* Result = EMPTY_CFG_NODE_VALUE;

    for (ConfigNodePtrNode* N = Files.Head; N; N = N->Next) {
        if (FLIKeyFromPathTimeStamp(N->V->Head->String, 0) == Key) {
            Result = N->V;
            break;
        }
    }

    ReleaseScratch(Scratch);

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

    FLAPFlightTreeEnd(
        MemPool,
        &Result,
        StrSkipLastSlash(Expr->Head->Next->String),
        Expr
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
        FMRangeList Matches = FuzzyFind(
            Scratch.MemPool,
            Filter,
            Filter.Size
                ? FLAPFlightFilterText(Scratch.MemPool, Path)
                : Path
        );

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

// NOTE(nc): a member of a flight, by its name: one row or one table.
//         : the first element of a table of the FLI is its null, so a
//         : member that is one row is the last row of its table.
INTERNAL EvalIRTreeAndType
FLAPFlightRootTree(Arena* MemPool, FLIParsed* FLI, FLIKey Key, Str8 Name)
{
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };

    for (
        u64 Index = 0;
        Index < ARRAY_COUNT(FLAP_FLIGHT_ROOT_MEMBER_TABLE);
        ++Index
    ) {
        FLAPFlightRootMember const* Member = &FLAP_FLIGHT_ROOT_MEMBER_TABLE[Index];

        if (!StrMatch(Member->Name, Name, 0))
            continue;

        // NOTE(nc): a flight that is not loaded has no rows, so a member
        //         : of it is the text that says so. the frame is asked
        //         : for again, so the text goes when it is loaded.
        if (FLI == EMPTY_FLI_PARSED_VALUE) {
            Result = FLAPFlightTree(
                MemPool,
                Key,
                FLAP_FLIGHT_SUB_KIND_TEXT,
                0,
                0,
                EMPTY_EVAL_TYPE_KEY_VALUE
            );
            AppRequestFrame();
            break;
        }

        u64 Offset = 0;

        if (Member->Kind == FLAP_FLIGHT_TYPE_KIND_ROW) {
            u64 Count = 0;

            FLISectionRawTableFromKind(FLI, Member->Section, &Count);

            if (Count) {
                Offset = (
                    (Count - 1) *
                    FLI_SECTION_ELEMENT_SIZE_TABLE[Member->Section]
                );
            }
        }

        // NOTE(nc): the columns lens over the type of the table. the
        //         : name of the member is under the lens, so two
        //         : tables with the same count of columns are two
        //         : types: a constructed type is not found by its
        //         : arguments.
        EvalTypeKey TypeKey = FLAPFlightTypeKey(Member->Kind);
        EvalExpr* Columns[ARRAY_COUNT(Member->Columns)] = {};
        u64 ColumnsCount = 0;

        for (
            ;
            ColumnsCount < ARRAY_COUNT(Member->Columns) &&
            Member->Columns[ColumnsCount].Size;
            ++ColumnsCount
        ) {
            Columns[ColumnsCount] = EvalParseFromStr(
                Member->Columns[ColumnsCount]
            ).Expr;
        }

        if (ColumnsCount) {
            TypeKey = EvalTypeKeyConstruct(
                __Params.Kind = EVAL_TYPE_KIND_LENS,
                __Params.Name = "columns"_s8,
                __Params.DirectKey = EvalTypeKeyConstructMetaDisplayName(
                    TypeKey,
                    Member->Name
                ),
                __Params.Count = ColumnsCount,
                __Params.Args = Columns
            );
        }


        Result = FLAPFlightTree(
            MemPool,
            Key,
            FLAP_FLIGHT_SUB_KIND_TABLE,
            Member->Section,
            Offset,
            TypeKey
        );
        break;
    }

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
        Result = FLAPFlightRootTree(
            MemPool,
            Ext->FLI,
            Ext->Key,
            Expr->Head->Next->String
        );
    }

    FLAPFlightTreeEnd(MemPool, &Result, Expr->Head->Next->String, Expr);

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

    // NOTE(nc): a row that is found by its index has the name of its
    //         : string, so a message is read in the list. with no
    //         : string its name is its index.
    Str8 Name = {};

    if (Expr->Kind == EVAL_EXPR_KIND_MEMBER_ACCESS) {
        Name = Expr->Head->Next->String;
    } else if (
        Row >= 1 &&
        Row < Count &&
        Section.FilterOffset != U32_MAX
    ) {
        Name = FLAPFlightRowName(
            Ext->FLI,
            Ext->Section,
            Section.FilterOffset,
            (u32) Row
        );
    }

    if (!Name.Size)
        Name = ArenaPushStrFmt(MemPool, "%llu", Row);

    FLAPFlightTreeEnd(MemPool, &Result, Name, Expr);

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
            Member->Source >= FLAP_FLIGHT_SOURCE_KIND_STRING
        ) {
            Result = FLAPFlightTree(
                MemPool,
                Ext->Key,
                (
                    FLAP_FLIGHT_SUB_KIND_TEXT |
                    (Member->Source << 8) |
                    ((u32) Ext->Section << 16)
                ),
                (u32) (Ext->Offset + Member->Offset),
                0,
                EMPTY_EVAL_TYPE_KEY_VALUE
            );
        } else if (Member) {
            u32 ColumnIndex = ((FLIField*) Row)->ColumnIndex;
            EvalTypeKey TypeKey = EvalTypeKeyBasic(Member->Kind);

            // NOTE(nc): the plot of a field is its column under the lens
            //         : that draws it. its value is the mean, so the row
            //         : says something before it is opened.
            if (Member->Source == FLAP_FLIGHT_SOURCE_KIND_PLOT) {
                TypeKey = EvalTypeKeyConstruct(
                    __Params.Kind = EVAL_TYPE_KIND_LENS,
                    __Params.Name = "flight_column"_s8,
                    __Params.DirectKey = TypeKey
                );
            }

            Result = FLAPFlightTree(
                MemPool,
                Ext->Key,
                FLAP_FLIGHT_SUB_KIND_TABLE,
                FLI_SECTION_KIND_COLUMNS,
                (u64) ColumnIndex * sizeof(FLIColumn) + Member->Offset,
                TypeKey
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

    FLAPFlightTreeEnd(MemPool, &Result, Expr->Head->Next->String, Expr);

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
        if (Section.Members[Index].IsRaw)
            continue;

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

// NOTE(nc): all the fields of a flight as one list, each by the name of
//         : its message type and its own name: fields["ATT.Roll"]. it is
//         : the row that types.ATT.Roll is.
EVAL_TYPE_ACCESS_FUNC_DEF(FlightFields)
{
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) LHSIRTree->UserData;
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };
    Str8 Name = {};

    UNUSED(Overridden);

    if (
        Expr->Kind == EVAL_EXPR_KIND_ARRAY_INDEX &&
        Expr->Head->Next->Kind == EVAL_EXPR_KIND_LEAF_STR_LIT
    ) {
        u64 TypesCount = 0;
        u64 Dot = 0;
        u32 TypeRow = 0;

        Name = Expr->Head->Next->String;
        FLISectionRawTableFromKind(
            Ext->FLI,
            FLI_SECTION_KIND_MESSAGE_TYPES,
            &TypesCount
        );

        for ( ; Dot < Name.Size && Name.Str[Dot] != '.'; ++Dot);

        if (Dot < Name.Size) {
            TypeRow = FLAPFlightIndexFromName(
                Ext->FLI,
                FLI_NAME_MAP_KIND_MESSAGE_TYPES,
                StrPrefix(Name, Dot),
                1,
                (u32) TypesCount
            );
        }

        if (TypeRow) {
            FLIMessageType* Type = FLIElementFromNameIndex(
                Ext->FLI,
                MessageTypes,
                MESSAGE_TYPES,
                TypeRow
            );
            u32 Field = FLAPFlightIndexFromName(
                Ext->FLI,
                FLI_NAME_MAP_KIND_FIELDS,
                StrSkip(Name, Dot + 1),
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

    FLAPFlightTreeEnd(MemPool, &Result, Name, Expr);

    return Result;
}

// NOTE(nc): a field is in the list when the filter is in its name with
//         : the name of its message type before it, so "att" finds all
//         : the fields of ATT and "roll" finds the Roll of each type.
EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightFields)
{
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) Eval.IRTree.UserData;
    FLAPFlightFieldsAccel* Accel = ArenaPushArrayZero(
        MemPool,
        FLAPFlightFieldsAccel,
        1
    );
    TempArena Scratch = GetScratch(&MemPool, 1);
    u64 TypesCount = 0;
    u64 FieldsCount = 0;
    FLIMessageType* Types = (FLIMessageType*) FLISectionRawTableFromKind(
        Ext->FLI,
        FLI_SECTION_KIND_MESSAGE_TYPES,
        &TypesCount
    );

    FLISectionRawTableFromKind(
        Ext->FLI,
        FLI_SECTION_KIND_FIELDS,
        &FieldsCount
    );
    Accel->Types = ArenaPushArray(MemPool, u32, FieldsCount);
    Accel->Fields = ArenaPushArray(MemPool, u32, FieldsCount);

    for (u32 TypeRow = 1; TypeRow < TypesCount; ++TypeRow) {
        FLIMessageType* Type = &Types[TypeRow];
        Str8 TypeName = FLAPFlightRowName(
            Ext->FLI,
            FLI_SECTION_KIND_MESSAGE_TYPES,
            OFFSETOF(FLIMessageType, NameStringIndex),
            TypeRow
        );

        for (u32 Index = 0; Index < Type->FieldCount; ++Index) {
            u32 Field = Type->HeadField + Index;

            if (Field >= FieldsCount || Accel->Count >= FieldsCount)
                break;

            if (Filter.Size) {
                Str8 Name = ArenaPushStrFmt(
                    Scratch.MemPool,
                    "%S.%S",
                    PRINT_STR(TypeName),
                    PRINT_STR(
                        FLAPFlightRowName(
                            Ext->FLI,
                            FLI_SECTION_KIND_FIELDS,
                            OFFSETOF(FLIField, NameStringIndex),
                            Field
                        )
                    )
                );
                FMRangeList Matches = FuzzyFind(
                    Scratch.MemPool,
                    Filter,
                    Name
                );

                if (Matches.Count != Matches.StrPartCount)
                    continue;
            }

            Accel->Types[Accel->Count] = TypeRow;
            Accel->Fields[Accel->Count] = Field;
            ++Accel->Count;
        }
    }

    ReleaseScratch(Scratch);

    EvalTypeExpandInfo Result = {
        Accel,
        Accel->Count
    };

    return Result;
}

EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightFields)
{
    FLAPFlightFieldsAccel* Accel = (FLAPFlightFieldsAccel*) UserData;
    FLAPFlightIRExt* Ext = (FLAPFlightIRExt*) Eval.IRTree.UserData;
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
            "$[\"%S.%S\"]",
            PRINT_STR(
                FLAPFlightRowName(
                    Ext->FLI,
                    FLI_SECTION_KIND_MESSAGE_TYPES,
                    OFFSETOF(FLIMessageType, NameStringIndex),
                    Accel->Types[Index]
                )
            ),
            PRINT_STR(
                FLAPFlightRowName(
                    Ext->FLI,
                    FLI_SECTION_KIND_FIELDS,
                    OFFSETOF(FLIField, NameStringIndex),
                    Accel->Fields[Index]
                )
            )
        );
    }
}

EV_EXPAND_RULE_INFO_FUNC_DEF(FlightColumn)
{
    EVExpandInfo Result = {};

    Result.RowCount = 12;
    Result.SingleItem = TRUE;

    return Result;
}

// NOTE(nc): a name that nothing else has is a name of the flight of the
//         : flight register: a member of the flight, as flight:"a.bin"
//         : has them, or one of its message types. so ATT.Roll is the
//         : field of the active flight, and fields is all of its fields.
EvalIRTreeAndType
AppFlightIdent(Arena* MemPool, Str8 String)
{
    EvalIRTreeAndType Result = {
        EMPTY_EVAL_IR_NODE_VALUE
    };
    ConfigNode* File = FLAPFlightConfigFromIndex(Registers()->FlightIndex);

    if (File != EMPTY_CFG_NODE_VALUE) {
        FLIKey Key = FLIKeyFromPathTimeStamp(File->Head->String, 0);
        FLIParsed* FLI = FLIParsedFromKey(
            APP_STATE->FrameAccess,
            Key,
            FALSE,
            0
        );

        Result = FLAPFlightRootTree(MemPool, FLI, Key, String);

        if (
            Result.Root == EMPTY_EVAL_IR_NODE_VALUE &&
            FLI != EMPTY_FLI_PARSED_VALUE
        ) {
            FLAPFlightSection Section = FLAPFlightSectionFromKind(
                FLI_SECTION_KIND_MESSAGE_TYPES
            );
            u64 Count = 0;

            FLISectionRawTableFromKind(
                FLI,
                FLI_SECTION_KIND_MESSAGE_TYPES,
                &Count
            );

            u32 Row = FLAPFlightIndexFromName(
                FLI,
                Section.NameMap,
                String,
                1,
                (u32) Count
            );

            if (Row) {
                Result = FLAPFlightTree(
                    MemPool,
                    Key,
                    FLAP_FLIGHT_SUB_KIND_TABLE,
                    FLI_SECTION_KIND_MESSAGE_TYPES,
                    (u64) Row * sizeof(FLIMessageType),
                    FLAPFlightTypeKey(FLAP_FLIGHT_TYPE_KIND_ROW)
                );
            }
        } else if (Result.Root == EMPTY_EVAL_IR_NODE_VALUE) {
            // NOTE(nc): the message types of a flight that is not
            //         : loaded are not known, so the name is asked for
            //         : again.
            AppRequestFrame();
        }

        FLAPFlightTreeEnd(MemPool, &Result, String, NULL);
    }

    return Result;
}
