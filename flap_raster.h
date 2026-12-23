#if !defined(__FLAP_RASTER_H__)
#define __FLAP_RASTER_H__

#include "nc_types.h"
#include "nc_math.h"
#include "nc_ring.h"

#include "fli.h"

#include "flv_compile.h"
#include "flv_visualisation.h"

struct Arena;
struct Str8;
struct FPHandle;
struct FLAPGraphHold;
struct FLAPGraphClock;
struct FLAPMapDrawData;

// @defines____________________________________________________________________
#define FLAP_RASTER_LANE_WIDTH     8
#define FLAP_RASTER_CURVE_COLOURS  8
#define FLAP_RASTER_GLYPH_FIRST   32
#define FLAP_RASTER_GLYPH_COUNT   95

#define FLAP_RASTER_FONT_SIZE  12.0f
#define FLAP_RASTER_ROW_HEIGHT (2.0f * FLAP_RASTER_FONT_SIZE)
#define FLAP_RASTER_GRID_ALPHA 0.15f

#define FLAP_RASTER_COLOUR_BACKGROUND 0x0A0E14FF
#define FLAP_RASTER_COLOUR_PLOT       0x131721FF
#define FLAP_RASTER_COLOUR_LABEL      0xB3B1ADFF

#define FLAP_RASTER_GRAPH_WIDTH  1600
#define FLAP_RASTER_GRAPH_HEIGHT  900
#define FLAP_RASTER_TAB_WIDTH    1920
#define FLAP_RASTER_TAB_HEIGHT   1080

// @types______________________________________________________________________
struct FLAPRasterImage {
    u32* Pixels;
    u32  Width;
    u32  Height;
};

struct FLAPRasterMask {
    u8* Coverage;
    u32 Width;
    u32 Height;
    u32 Pitch;
    u32 __Padding;
};

struct FLAPRasterGlyph {
    u8*   Coverage;
    v2i16 Size;
    f32   Advance;
};

struct FLAPRasterFont {
    FLAPRasterGlyph Glyphs[FLAP_RASTER_GLYPH_COUNT];
    f32             Size;
    f32             Ascent;
    f32             Descent;
    u32             __Padding;
};

struct FLAPRasterCanvas {
    FLAPRasterImage Image;
    FLAPRasterMask  Mask;
};

struct FLAPRasterTicks {
    u64 TimeStepUSecs;
    u64 TimeFirstUSecs;
    f32 ValueSteps[2];
    f32 ValueFirsts[2];
    u32 TimeDigits;
    u32 __Padding;
};

struct FLAPRasterOptions {
    FLAPRasterFont const* Font;
    FLAPGraphHold const*  Hold;
    FLAPGraphClock const* Clock;
    SafeByteRing*         TileRing;
    r1u64                 TimeRangeUSecs;
    b32                   HasGrid;
    b32                   HasFlags;
    b32                   HasModes;
    b32                   HasTiles;
};

// @runtime____________________________________________________________________
extern u32 FLAP_RASTER_CURVE_COLOUR_TABLE[FLAP_RASTER_CURVE_COLOURS];

// @functions__________________________________________________________________
FLAPRasterImage FLAPRasterImageAlloc(Arena* MemPool, u32 Width, u32 Height);
u32 FLAPRasterPixelFromColour(u32 Colour);
void FLAPRasterFill(FLAPRasterImage* Image, r2i32 Rect, u32 Pixel);
void FLAPRasterBlend(FLAPRasterImage* Image, r2i32 Rect, u32 Pixel, f32 Alpha);
FLAPRasterCanvas FLAPRasterCanvasAlloc(Arena* MemPool, u32 Width, u32 Height);
void FLAPRasterMaskClear(FLAPRasterMask* Mask);
void FLAPRasterRibbon(FLAPRasterMask* Mask, v2f32 Top0, v2f32 Top1, f32 Bottom0, f32 Bottom1, f32 Radius);
void FLAPRasterLine(FLAPRasterMask* Mask, v2f32 From, v2f32 To, f32 Radius);
void FLAPRasterDisc(FLAPRasterMask* Mask, v2f32 Centre, f32 Radius);
void FLAPRasterBlendMask(FLAPRasterImage* Image, FLAPRasterMask const* Mask, v2i32 Origin, u32 Pixel);
v4f32 FLAPRasterVecFromColour(u32 Colour);
FLAPRasterFont* FLAPRasterFontFromHandle(Arena* MemPool, FPHandle Handle, f32 Size);
f32 FLAPRasterTextWidth(FLAPRasterFont const* Font, Str8 String);
void FLAPRasterText(FLAPRasterImage* Image, FLAPRasterFont const* Font, v2f32 Position, Str8 String, u32 Pixel);
b32 FLAPRasterGraphImage(Arena* MemPool, FLAPRasterOptions const* Options, FLAPRasterCanvas* Canvas, Access* Acc, FLIKey Flight, FLIParsed* FLI, FLVProgram const* P, FLVRenderItem* Items, u32 Head, u32 Tail);
FLAPRasterImage FLAPRasterMapImage(Arena* MemPool, FLAPRasterFont const* Font, FLAPMapDrawData const* Data);
FLAPRasterImage FLAPRasterMapFromEmit(Arena* MemPool, FLAPRasterOptions const* Options, Access* Acc, FLIKey Flight, FLIParsed* FLI, FLVProgram const* P, FLVRenderItem* Items, u32 Emit, v2i32 Size);
r2i32* FLAPRasterTabRects(Arena* MemPool, FLVUnit const* Unit, u32 Root, v2i32 Size);
b32 FLAPRasterTabAnalysis(Arena* MemPool, FLAPRasterOptions const* Options, FLAPRasterImage* Tab, Access* Acc, FLIKey Flight, FLIParsed* FLI, FLVUnit const* Unit, u32 NodeIndex, FLVRenderItem* Items, r2i32 Rect);

#endif // __FLAP_RASTER_H__
