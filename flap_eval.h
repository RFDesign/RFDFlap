#if !defined(__FLAP_EVAL_H__)
#define __FLAP_EVAL_H__

#include "nc_types.h"
#include "nc_string.h"
#include "nc_eval.h"

#include "fli.h"

// @defines____________________________________________________________________
typedef u32 FLAPFlightSubKind;
enum : u32 {
    FLAP_FLIGHT_SUB_KIND_TABLE,
    FLAP_FLIGHT_SUB_KIND_STRING
};

typedef u32 FLAPFlightSourceKind;
enum : u32 {
    FLAP_FLIGHT_SOURCE_KIND_ROW,
    FLAP_FLIGHT_SOURCE_KIND_STRING,
    FLAP_FLIGHT_SOURCE_KIND_COLUMN
};

typedef u32 FLAPFlightTypeKind;
enum : u32 {
    FLAP_FLIGHT_TYPE_KIND_ROOT,
    FLAP_FLIGHT_TYPE_KIND_TABLE,
    FLAP_FLIGHT_TYPE_KIND_ROW
};

// @types______________________________________________________________________
struct FLAPFlightMember {
    Str8                 Name;
    u32                  Offset;
    EvalTypeKind         Kind;
    FLAPFlightSourceKind Source;
    u32                  __Padding;
};

struct FLAPFlightRootMember {
    Str8           Name;
    FLISectionKind Section;
    b32            IsRow;
};

struct FLAPFlightSection {
    FLAPFlightMember const* Members;
    u32                     MembersCount;
    u32                     NameOffset;
    FLINameMapKind          NameMap;
    u32                     __Padding;
};

struct FLAPFlightIRExt {
    FLIParsed*     FLI;
    FLIKey         Key;
    u64            Offset;
    FLISectionKind Section;
    u32            __Padding;
};

struct FLAPFlightRowsAccel {
    u32* Rows;
    u64  Count;
};

// @runtime____________________________________________________________________


// @functions__________________________________________________________________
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

#endif // __FLAP_EVAL_H__
