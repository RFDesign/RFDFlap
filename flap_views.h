#if !defined(__FLAP_VIEWS_H__)
#define __FLAP_VIEWS_H__

#include "nc_types.h"
#include "nc_math.h"
#include "nc_string.h"
#include "nc_config.h"
#include "nc_eval.h"

#include "fli.h"

#include "flv_lower.h"
#include "flv_compile.h"

#include "flap_export.h"
#include "flap_widgets.h"

// @defines____________________________________________________________________
typedef u32 FLAPExplorerRowKind;
enum : u32 {
    FLAP_EXPLORER_ROW_KIND_ROOT,
    FLAP_EXPLORER_ROW_KIND_FOLDER,
    FLAP_EXPLORER_ROW_KIND_FILE,
    FLAP_EXPLORER_ROW_KIND_DIVIDER
};

// @types______________________________________________________________________
struct FLAPGraphViewState {
    Arena*            ColumnsMemPool;
    FLAPGraphColumns* Columns;
    u32               ColumnsCount;
    b32               IsCursorSource;
    FLAPGraphClock    Clock;
};

struct FLAPTableViewState {
    v2i64          Cursor;
    v2i64          Mark;
    FLAPExportKind ExportKind;
    u32            __Padding;
};

struct FLAPFlagsViewState {
    v2i64 Cursor;
    v2i64 Mark;
};

struct FLAPMapViewState {
    u64            SettleEndUSecs;
    FLAPGraphClock Clock;
    b32            IsCursorSource;
    u32            __Padding;
};

struct FLAPViewTabState {
    u64      UnitHash;
    FLIKey   Flight;
    v2i64    ErrorCursor;
    v2i64    ErrorMark;
    ConfigID FocusChild;
    b32      IsFitRequested;
    u32      PrevGraphSettings;
    b32      HasPrevGraphSettings;
    b32      HasFlight;
};

struct FLAPLeaf {
    Str8              Path;
    Str8              Message;
    FLVUnit*          Unit;
    FLIParsed*        FLI;
    FLVProgram const* Program;
    FLVRenderItem*    Items;
    ConfigNode*       Tab;
    ConfigNode*       Time;
    FLAPGraphState    Graph;
    FLIKey            Flight;
    u32               Settings;
    FLAPGraphTimeKind TimeKind;
    u32               Node;
    u32               __Padding;
};

struct FLAPFlightSet {
    FLIKeyArray        Keys;
    ConfigNodePtrArray Files;
};

struct FLAPFilesViewState {
    v2i64 Cursor;
    v2i64 Mark;
};

struct FLAPViewsViewState {
    v2i64 Cursor;
    v2i64 Mark;
};

struct FLAPLayoutRecord {
    u32 Next;
    i32 PushCount;
    i32 PopCount;
};

struct FLAPLayoutTask {
    r2f32       Rect;
    ConfigNode* Config;
    Str8        Scope;
    f32         PercentOfParent;
    f32         ChildrenSize;
};

struct FLAPExplorerViewState {
    v2i64 Cursor;
    v2i64 Mark;
};

struct FLAPExplorerFolder {
    Str8 Path;
    u32  First;
    u32  Count;
    u32  Checked;
    u32  __Padding;
};

struct FLAPExplorerRow {
    ConfigNode**        Files;
    Str8                Label;
    Str8                CollapseKey;
    u32                 FilesCount;
    u32                 CheckedCount;
    FLAPExplorerRowKind Kind;
    u32                 Depth;
    b32                 IsFlights;
    b32                 IsExpanded;
};

struct FLAPExplorerRowArray {
    FLAPExplorerRow* V;
    u64              Count;
};

struct FLAPColumnViewState {
    Arena*            ColumnsMemPool;
    FLAPGraphColumns* Columns;
    FLAPGraphState    Graph;
    u64               UnitHash;
    FLIKey            Flight;
};

// @runtime____________________________________________________________________


// @functions__________________________________________________________________
void FLAPFlightActivate(ConfigNode* File);
r1u64 FLAPTimeRangeCentre(r1u64 Range, u64 TimeUSecs);

#endif // __FLAP_VIEWS_H__
