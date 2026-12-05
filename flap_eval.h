#if !defined(__FLAP_EVAL_H__)
#define __FLAP_EVAL_H__

#include "nc_types.h"
#include "nc_string.h"
#include "nc_eval.h"

#include "fli.h"

struct ConfigNode;

// @defines____________________________________________________________________
typedef u32 FLAPFlightSubKind;
enum : u32 {
    FLAP_FLIGHT_SUB_KIND_TABLE,
    FLAP_FLIGHT_SUB_KIND_TEXT
};


typedef u32 FLAPFlightSourceKind;
enum : u32 {
    FLAP_FLIGHT_SOURCE_KIND_ROW,
    FLAP_FLIGHT_SOURCE_KIND_COLUMN,
    FLAP_FLIGHT_SOURCE_KIND_PLOT,
    FLAP_FLIGHT_SOURCE_KIND_STRING,
    FLAP_FLIGHT_SOURCE_KIND_START,
    FLAP_FLIGHT_SOURCE_KIND_DURATION,
    FLAP_FLIGHT_SOURCE_KIND_TIME,
    FLAP_FLIGHT_SOURCE_KIND_MODE,
    FLAP_FLIGHT_SOURCE_KIND_SPAN
};

typedef u32 FLAPFlightTypeKind;
enum : u32 {
    FLAP_FLIGHT_TYPE_KIND_ROOT,
    FLAP_FLIGHT_TYPE_KIND_TABLE,
    FLAP_FLIGHT_TYPE_KIND_ROW,
    FLAP_FLIGHT_TYPE_KIND_FIELDS
};

// @types______________________________________________________________________
struct FLAPFlightMember {
    Str8                 Name;
    u32                  Offset;
    EvalTypeKind         Kind;
    FLAPFlightSourceKind Source;
    b32                  IsRaw;
};

struct FLAPFlightRootMember {
    Str8               Name;
    FLISectionKind     Section;
    FLAPFlightTypeKind Kind;
    Str8               Columns[4];
};

struct FLAPFlightSection {
    FLAPFlightMember const* Members;
    u32                     MembersCount;
    u32                     NameOffset;
    FLINameMapKind          NameMap;
    u32                     FilterOffset;
};

struct FLAPFlightIRExt {
    FLIParsed*     FLI;
    FLIKey         Key;
    u64            Offset;
    FLISectionKind Section;
    u32            Row;
};

struct FLAPFlightRowsAccel {
    u32* Rows;
    u64  Count;
};

struct FLAPFlightFieldsAccel {
    u32* Types;
    u32* Fields;
    u64  Count;
};

// @runtime____________________________________________________________________


// @functions__________________________________________________________________
Str8 FLAPFlightFilterText(Arena* MemPool, Str8 Path);
ConfigNode* FLAPFlightConfigFromKey(FLIKey Key);
EvalIRTreeAndType FLAPFlightRootTree(Arena* MemPool, FLIParsed* FLI, FLIKey Key, Str8 Name);
FLAPFlightIRExt FLAPFlightExtFromSpace(EvalSpace Space, u64 Offset);
u8* FLAPFlightRowFromExt(FLAPFlightIRExt* Ext);
Str8 FLAPFlightInfoExprFromPath(Arena* MemPool, Str8 Path);

EVAL_TYPE_ACCESS_FUNC_DEF(Flights);
EVAL_TYPE_EXPAND_INFO_FUNC_DEF(Flights);
EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(Flights);
EVAL_TYPE_IR_EXT_FUNC_DEF(Flight);
EVAL_TYPE_ACCESS_FUNC_DEF(FlightRoot);
EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightRoot);
EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightRoot);
EVAL_TYPE_ACCESS_FUNC_DEF(FlightTable);
EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightTable);
EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightTable);
EVAL_TYPE_ACCESS_FUNC_DEF(FlightRow);
EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightRow);
EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightRow);
EVAL_TYPE_ACCESS_FUNC_DEF(FlightFields);
EVAL_TYPE_EXPAND_INFO_FUNC_DEF(FlightFields);
EVAL_TYPE_EXPAND_RANGE_FUNC_DEF(FlightFields);

#endif // __FLAP_EVAL_H__
