#if !defined(__FLAP_VIEWS_H__)
#define __FLAP_VIEWS_H__

#include "nc_types.h"
#include "nc_math.h"
#include "nc_string.h"
#include "nc_ui.h"
#include "nc_config.h"
#include "nc_eval.h"

#include "fli.h"

#include "flv_lower.h"
#include "flv_compile.h"

#include "flap_export.h"
#include "flap_widgets.h"

struct FLAPViewTabCtx;

// @defines____________________________________________________________________
typedef u32 FLAPExplorerRowKind;
enum : u32 {
    FLAP_EXPLORER_ROW_KIND_ROOT,
    FLAP_EXPLORER_ROW_KIND_FOLDER,
    FLAP_EXPLORER_ROW_KIND_FILE,
    FLAP_EXPLORER_ROW_KIND_DIVIDER
};

#define FLAP_CHILD_FUNC_DEF(X) void X(FLAPViewTabCtx* Ctx, r2f32 Rect)
#define FLAP_CHILD_FUNC_NAME(X) __FLAPChildFunc##X
#define FLAP_CHILD_FUNC_SIG(X) FLAP_CHILD_FUNC_DEF(FLAP_CHILD_FUNC_NAME(X))
typedef FLAP_CHILD_FUNC_DEF(FLAPChildFuncType);

// @types______________________________________________________________________
struct FLAPGraphViewState {
    Arena*            ColumnsMemPool;
    FLAPGraphColumns* Columns;
    u32               ColumnsCount;
    u32               __Padding;
};

struct FLAPTableViewState {
    v2i64          Cursor;
    v2i64          Mark;
    FLAPExportKind ExportKind;
    u32            __Padding;
};

struct FLAPMapViewState {
    u64 SettleEndUSecs;
};

struct FLAPFlagsViewState {
    v2i64 Cursor;
    v2i64 Mark;
};

struct FLAPViewTabState {
    u64            UnitHash;
    FLIKey         Flight;
    FLAPGraphState Graph;
    v2i64          ErrorCursor;
    v2i64          ErrorMark;
    ConfigID       FocusChild;
    FLAPGraphClock GraphClock;
    b32            IsFitRequested;
    u32            PrevGraphSettings;
    b32            HasPrevGraphSettings;
    b32            HasFlight;
    b32            IsCursorSource;
};

struct FLAPViewTabCtx {
    Str8              MinimapSource;
    Str8              Path;
    Access*           Acc;
    ConfigNode*       View;
    ConfigNode*       RootConfig;
    FLVUnit const*    Unit;
    FLIKey const*     Keys;
    u64               KeysCount;
    FLVRenderItem*    Items;
    FLVRenderItem**   NodeItems;
    FLIParsed*        FLI;
    FLAPViewTabState* State;
    ConfigID          FirstTable;
    ConfigID          FirstGraph;
    u32               Flight;
    u32               GraphSettings;
    FLAPGraphTimeKind GraphTimeKind;
    u32               Root;
    u32               Node;
    u32               Emit;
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
    Arena*           ColumnsMemPool;
    FLAPGraphColumns Columns;
    FLAPGraphState   Graph;
    FLVRenderItem    Item;
    r1u64            Range;
    FLIKey           Flight;
    u32              Column;
    u32              __Padding;
};

// @runtime____________________________________________________________________


// @functions__________________________________________________________________
void FLAPFlightActivate(ConfigNode* File);
r1u64 FLAPTimeRangeCentre(r1u64 Range, u64 TimeUSecs);

#endif // __FLAP_VIEWS_H__
