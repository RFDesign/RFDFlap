#if !defined(__NC_APPLICATION_VIEWS_H__)
#define __NC_APPLICATION_VIEWS_H__

#include "nc_types.h"
#include "nc_application.h"
#include "nc_text.h"


// @defines_____________________________________________________________________
typedef u32 AppCodeSliceFlags;
enum : u32 {
    APP_CODE_SLICE_FLAG_CLICKABLE    = (1 << 0),
    APP_CODE_SLICE_FLAG_LINE_NUMBERS = (1 << 1)
};

// @types_______________________________________________________________________
struct AppTextViewState {
    u128  Hash;
    u64   LinesCount;
    v2i64 Cursor;
    v2i64 Mark;
};


struct AppCodeViewState {
    b32           IsInitialised;
    i64           PreferredColumn;
    TEXTPatchList Patches;
    Arena*        PatchesMemPool;
    u128          PatchesBaseHash;
    CKey          TextKey;
    u128          SavedHash;
    u64           UndoDepth;
    u64           UndoSubmitCount;
    i64           RollbackPending;
    b32           SavePending;
    i64           GotoLineNumber;
    b32           InitialCentre;
    b32           CentreCursor;
    b32           ContainCursor;
    Arena*        FindTextMemPool;
    Str8          FindTextForward;
    Str8          FindTextBackward;
};

struct AppCodeSliceParams {
    AppCodeSliceFlags Flags;
    r1i64             LineNumberRange;
    Str8*             LineText;
    r1u64*            LineRanges;
    TokenArray*       LineTokens;
    TEXTTextInfo*     TextInfo;
    TEXTPatchList*    Patches;
    Str8              TextData;
    FontTag           Font;
    f32               FontSize;
    f32               TabSize;
    Str8              SearchQuery;
    f32               LineHeightPX;
    f32               LineNumberWidthPX;
    f32               LineTextMaxWidthPX;
    f32               MarginFloatOffsetPX;
};

struct AppCodeSliceSignal {
    UISignal Base;
    u64      MouseOffset;
    r1u64    MouseExprRange;
};

// @runtime_____________________________________________________________________


// @functions___________________________________________________________________
void AppCodeViewBuild(Arena* MemPool, AppCodeViewState* CV, r2f32 Rect, Str8 TextData, TEXTTextInfo* TextInfo);
AppCodeSliceSignal AppCodeSlice(AppCodeSliceParams* Params, u64* Cursor, u64* Mark, i64* PreferredColumn, Str8 String);

APP_VIEW_UI_FUNC_DEF(Text);
APP_VIEW_UI_FUNC_DEF(Bitmap);
APP_VIEW_UI_FUNC_DEF(Colour);
APP_VIEW_UI_FUNC_DEF(Geo3D);

#endif // __NC_APPLICATION_VIEWS_H__
