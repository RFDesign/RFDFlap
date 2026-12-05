#if !defined(__NC_APPLICATION_VIEWS_H__)
#define __NC_APPLICATION_VIEWS_H__

#include "nc_types.h"
#include "nc_application.h"


// @defines_____________________________________________________________________


// @types_______________________________________________________________________
struct AppTextViewState {
    u128  Hash;
    u64   LinesCount;
    v2i64 Cursor;
    v2i64 Mark;
};

// @runtime_____________________________________________________________________


// @functions___________________________________________________________________

APP_VIEW_UI_FUNC_DEF(Text);
APP_VIEW_UI_FUNC_DEF(Bitmap);
APP_VIEW_UI_FUNC_DEF(Colour);
APP_VIEW_UI_FUNC_DEF(Geo3D);

#endif // __NC_APPLICATION_VIEWS_H__
