#include "flap_widgets.h"
#include "flv_token.h"
#include "nc_arena.h"
#include "nc_simd.h"
#include "nc_string.h"
#include "nc_font_provider.h"

#include "flap_raster.h"

#if NC_SIMD_LEVEL < 6
    #error "flap_raster needs AVX2"
#endif

u32 FLAP_RASTER_CURVE_COLOUR_TABLE[FLAP_RASTER_CURVE_COLOURS] = {
    0x59c2ffff,
    0xffb454ff,
    0xc2d94cff,
    0xf07178ff,
    0xd2a6ffff,
    0x95e6cbff,
    0xffee99ff,
    0xf29668ff
};

global readonly i32 FLAP_RASTER_TAIL_MASK_TABLE[2 * FLAP_RASTER_LANE_WIDTH] = {
    -1, -1, -1, -1, -1, -1, -1, -1,
     0,  0,  0,  0,  0,  0,  0,  0
};

INTERNAL FLAPRasterImage
FLAPRasterImageAlloc(Arena* MemPool, u32 Width, u32 Height)
{
    FLAPRasterImage Result = {};

    Result.Pixels = (u32*) ArenaPushSize(
        MemPool,
        sizeof(u32) * (u64) Width * (u64) Height,
        NC_SIMD_ALIGN256,
        FALSE
    );
    Result.Width = Width;
    Result.Height = Height;

    return Result;
}

INTERNAL u32
FLAPRasterPixelFromColour(u32 Colour)
{
    u32 Result = (
        (Colour >> 24) |
        ((Colour >> 8) & 0x0000FF00) |
        ((Colour << 8) & 0x00FF0000) |
        0xFF000000
    );

    return Result;
}

INTERNAL void
FLAPRasterFill(FLAPRasterImage* Image, r2i32 Rect, u32 Pixel)
{
    r2i32 Clip = Intersect(
        Rect,
        Rng(0, 0, (i32) Image->Width, (i32) Image->Height)
    );

    if (Clip.X1 <= Clip.X0 || Clip.Y1 <= Clip.Y0)
        return;

    u64 Count = (u64) (Clip.X1 - Clip.X0);
    u64 Rows = (u64) (Clip.Y1 - Clip.Y0);
    u32* Row = Image->Pixels + (u64) Clip.Y0 * Image->Width + Clip.X0;

    if (Count == Image->Width) {
        Count *= Rows;
        Rows = 1;
    }

    v256 Wide = _mm256_set1_epi32((i32) Pixel);
    v256 Tail = _mm256_loadu_si256(
        (v256 const*) &FLAP_RASTER_TAIL_MASK_TABLE[
            FLAP_RASTER_LANE_WIDTH - (Count & (FLAP_RASTER_LANE_WIDTH - 1))
        ]
    );

    for (u64 Y = 0; Y < Rows; ++Y, Row += Image->Width) {
        u64 X = 0;

        for (
            ;
            X + FLAP_RASTER_LANE_WIDTH <= Count;
            X += FLAP_RASTER_LANE_WIDTH
        ) {
            _mm256_storeu_si256((v256*) (Row + X), Wide);
        }

        if (X < Count)
            _mm256_maskstore_epi32((int*) (Row + X), Tail, Wide);
    }
}

INTERNAL v256
FLAPRasterBlendChannel(v256 Dst, v256f Src, v256f Alpha)
{
    v256f Value = _mm256_cvtepi32_ps(Dst);

    Value = _mm256_mul_ps(Value, Value);
    Value = _mm256_add_ps(
        Value,
        _mm256_mul_ps(_mm256_sub_ps(Src, Value), Alpha)
    );

    v256 Result = _mm256_cvtps_epi32(_mm256_sqrt_ps(Value));

    return Result;
}

INTERNAL void
FLAPRasterBlend(FLAPRasterImage* Image, r2i32 Rect, u32 Pixel, f32 Alpha)
{
    r2i32 Clip = Intersect(
        Rect,
        Rng(0, 0, (i32) Image->Width, (i32) Image->Height)
    );

    if (Clip.X1 <= Clip.X0 || Clip.Y1 <= Clip.Y0)
        return;

    u64 Count = (u64) (Clip.X1 - Clip.X0);
    u64 Rows = (u64) (Clip.Y1 - Clip.Y0);
    u32* Row = Image->Pixels + (u64) Clip.Y0 * Image->Width + Clip.X0;

    if (Count == Image->Width) {
        Count *= Rows;
        Rows = 1;
    }

    f32 Red = (f32) (Pixel & 0xFF);
    f32 Green = (f32) ((Pixel >> 8) & 0xFF);
    f32 Blue = (f32) ((Pixel >> 16) & 0xFF);
    v256f SrcRed = _mm256_set1_ps(Red * Red);
    v256f SrcGreen = _mm256_set1_ps(Green * Green);
    v256f SrcBlue = _mm256_set1_ps(Blue * Blue);
    v256f WideAlpha = _mm256_set1_ps(CLAMP(0.0f, Alpha, 1.0f));
    v256 ByteMask = _mm256_set1_epi32(0xFF);
    v256 Opaque = _mm256_set1_epi32((i32) 0xFF000000);
    v256 Whole = _mm256_set1_epi32(-1);
    v256 Tail = _mm256_loadu_si256(
        (v256 const*) &FLAP_RASTER_TAIL_MASK_TABLE[
            FLAP_RASTER_LANE_WIDTH - (Count & (FLAP_RASTER_LANE_WIDTH - 1))
        ]
    );

    for (u64 Y = 0; Y < Rows; ++Y, Row += Image->Width) {
        for (u64 X = 0; X < Count; X += FLAP_RASTER_LANE_WIDTH) {
            v256 Mask = (X + FLAP_RASTER_LANE_WIDTH <= Count)
                ? Whole
                : Tail;
            v256 Dst = _mm256_maskload_epi32((int const*) (Row + X), Mask);
            v256 OutRed = FLAPRasterBlendChannel(
                _mm256_and_si256(Dst, ByteMask),
                SrcRed,
                WideAlpha
            );
            v256 OutGreen = FLAPRasterBlendChannel(
                _mm256_and_si256(_mm256_srli_epi32(Dst, 8), ByteMask),
                SrcGreen,
                WideAlpha
            );
            v256 OutBlue = FLAPRasterBlendChannel(
                _mm256_and_si256(_mm256_srli_epi32(Dst, 16), ByteMask),
                SrcBlue,
                WideAlpha
            );
            v256 Out = _mm256_or_si256(
                _mm256_or_si256(OutRed, _mm256_slli_epi32(OutGreen, 8)),
                _mm256_or_si256(_mm256_slli_epi32(OutBlue, 16), Opaque)
            );

            _mm256_maskstore_epi32((int*) (Row + X), Mask, Out);
        }
    }
}

struct FLAPRasterShape {
    v256f X0;
    v256f X1;
    v256f Top0;
    v256f Top1;
    v256f Bottom0;
    v256f Bottom1;
    v256f DeltaX;
    v256f TopDeltaY;
    v256f BottomDeltaY;
    v256f TopInvLengthSq;
    v256f BottomInvLengthSq;
    v256f TopSlope;
    v256f BottomSlope;
    v256f Reach;
    v256f Limit;
};

INTERNAL FLAPRasterCanvas
FLAPRasterCanvasAlloc(Arena* MemPool, u32 Width, u32 Height)
{
    FLAPRasterCanvas Result = {};

    Result.Image = FLAPRasterImageAlloc(MemPool, Width, Height);
    Result.Mask.Width = Width;
    Result.Mask.Height = Height;
    Result.Mask.Pitch = ALIGNTO(Width + FLAP_RASTER_LANE_WIDTH, 32);
    Result.Mask.Coverage = (u8*) ArenaPushSize(
        MemPool,
        (u64) Result.Mask.Pitch * (u64) Height,
        NC_SIMD_ALIGN256,
        TRUE
    );

    return Result;
}

INTERNAL void
FLAPRasterMaskClear(FLAPRasterMask* Mask)
{
    MemZero(Mask->Coverage, (u64) Mask->Pitch * (u64) Mask->Height);
}

// NOTE(nc): the coverage of 8 pixels of one row, as 8 bytes. it is from
//         : the distance of the middle of the pixel to the ribbon: all of
//         : it at Radius - 0.5 and less, none of it at Radius + 0.5 and
//         : more. a pixel past the width of the mask has none.
INTERNAL v128
FLAPRasterRibbonCoverage(FLAPRasterShape const* Shape, v256f PX, f32 PY)
{
    v256f Zero = _mm256_setzero_ps();
    v256f One = _mm256_set1_ps(1.0f);
    v256f Y = _mm256_set1_ps(PY);
    v256f FromX = _mm256_sub_ps(PX, Shape->X0);
    v256f ToX = _mm256_sub_ps(PX, Shape->X1);
    v256f TopY = _mm256_sub_ps(Y, Shape->Top0);
    v256f BottomY = _mm256_sub_ps(Y, Shape->Bottom0);

    // NOTE(nc): the two sides are vertical, so the nearest point of a side
    //         : is Y held between its top and its bottom
    v256f LeftY = _mm256_sub_ps(
        Y,
        _mm256_min_ps(_mm256_max_ps(Y, Shape->Top0), Shape->Bottom0)
    );
    v256f RightY = _mm256_sub_ps(
        Y,
        _mm256_min_ps(_mm256_max_ps(Y, Shape->Top1), Shape->Bottom1)
    );
    v256f DistSq = _mm256_min_ps(
        _mm256_add_ps(
            _mm256_mul_ps(FromX, FromX),
            _mm256_mul_ps(LeftY, LeftY)
        ),
        _mm256_add_ps(
            _mm256_mul_ps(ToX, ToX),
            _mm256_mul_ps(RightY, RightY)
        )
    );

    // NOTE(nc): the top edge and the bottom edge, each as the nearest
    //         : point of a segment
    v256f TopT = _mm256_mul_ps(
        _mm256_add_ps(
            _mm256_mul_ps(FromX, Shape->DeltaX),
            _mm256_mul_ps(TopY, Shape->TopDeltaY)
        ),
        Shape->TopInvLengthSq
    );
    v256f BottomT = _mm256_mul_ps(
        _mm256_add_ps(
            _mm256_mul_ps(FromX, Shape->DeltaX),
            _mm256_mul_ps(BottomY, Shape->BottomDeltaY)
        ),
        Shape->BottomInvLengthSq
    );

    TopT = _mm256_min_ps(_mm256_max_ps(TopT, Zero), One);
    BottomT = _mm256_min_ps(_mm256_max_ps(BottomT, Zero), One);

    v256f TopEX = _mm256_sub_ps(FromX, _mm256_mul_ps(TopT, Shape->DeltaX));
    v256f TopEY = _mm256_sub_ps(
        TopY,
        _mm256_mul_ps(TopT, Shape->TopDeltaY)
    );
    v256f BottomEX = _mm256_sub_ps(
        FromX,
        _mm256_mul_ps(BottomT, Shape->DeltaX)
    );
    v256f BottomEY = _mm256_sub_ps(
        BottomY,
        _mm256_mul_ps(BottomT, Shape->BottomDeltaY)
    );

    DistSq = _mm256_min_ps(
        DistSq,
        _mm256_add_ps(
            _mm256_mul_ps(TopEX, TopEX),
            _mm256_mul_ps(TopEY, TopEY)
        )
    );
    DistSq = _mm256_min_ps(
        DistSq,
        _mm256_add_ps(
            _mm256_mul_ps(BottomEX, BottomEX),
            _mm256_mul_ps(BottomEY, BottomEY)
        )
    );

    // NOTE(nc): a pixel in the ribbon has no distance to it
    v256f Inside = _mm256_and_ps(
        _mm256_and_ps(
            _mm256_cmp_ps(FromX, Zero, _CMP_GE_OQ),
            _mm256_cmp_ps(ToX, Zero, _CMP_LE_OQ)
        ),
        _mm256_and_ps(
            _mm256_cmp_ps(
                TopY,
                _mm256_mul_ps(FromX, Shape->TopSlope),
                _CMP_GE_OQ
            ),
            _mm256_cmp_ps(
                BottomY,
                _mm256_mul_ps(FromX, Shape->BottomSlope),
                _CMP_LE_OQ
            )
        )
    );
    v256f Dist = _mm256_andnot_ps(Inside, _mm256_sqrt_ps(DistSq));
    v256f Cover = _mm256_min_ps(
        _mm256_max_ps(_mm256_sub_ps(Shape->Reach, Dist), Zero),
        One
    );

    Cover = _mm256_and_ps(
        Cover,
        _mm256_cmp_ps(PX, Shape->Limit, _CMP_LT_OQ)
    );

    v256 Wide = _mm256_cvtps_epi32(
        _mm256_mul_ps(Cover, _mm256_set1_ps(255.0f))
    );
    v128 Narrow = _mm_packus_epi32(
        _mm256_castsi256_si128(Wide),
        _mm256_extracti128_si256(Wide, 1)
    );
    v128 Result = _mm_packus_epi16(Narrow, Narrow);

    return Result;
}

// NOTE(nc): a ribbon is the quad from the top edge to the bottom edge,
//         : between two X, and all that is Radius or less from it. the
//         : positions are from the corner of the mask, and the middle of
//         : the first pixel is at 0.5. the mask keeps the larger coverage,
//         : so the shapes of one curve are one shape.
INTERNAL void
FLAPRasterRibbon(
    FLAPRasterMask* Mask,
    v2f32 Top0,
    v2f32 Top1,
    f32 Bottom0,
    f32 Bottom1,
    f32 Radius
) {
    if (Top1.X < Top0.X) {
        SWAP(v2f32, Top0, Top1);
        SWAP(f32, Bottom0, Bottom1);
    }

    if (Bottom0 < Top0.Y)
        SWAP(f32, Top0.Y, Bottom0);

    if (Bottom1 < Top1.Y)
        SWAP(f32, Top1.Y, Bottom1);

    f32 Reach = Radius + 0.5f;
    f32 DeltaX = Top1.X - Top0.X;
    f32 TopDeltaY = Top1.Y - Top0.Y;
    f32 BottomDeltaY = Bottom1 - Bottom0;
    f32 TopMin = MIN(Top0.Y, Top1.Y);
    f32 TopMax = MAX(Top0.Y, Top1.Y);
    f32 BottomMin = MIN(Bottom0, Bottom1);
    f32 BottomMax = MAX(Bottom0, Bottom1);
    f32 Width = (f32) Mask->Width;
    f32 Height = (f32) Mask->Height;
    i32 MinX = (i32) CLAMP(0.0f, FloorF32(Top0.X - Reach), Width);
    i32 MaxX = (i32) CLAMP(0.0f, CeilF32(Top1.X + Reach), Width);
    i32 MinY = (i32) CLAMP(0.0f, FloorF32(TopMin - Reach), Height);
    i32 MaxY = (i32) CLAMP(0.0f, CeilF32(BottomMax + Reach), Height);

    if (MinX >= MaxX || MinY >= MaxY)
        return;

    // NOTE(nc): the rows that are below all of the top edge and above all
    //         : of the bottom edge. the coverage of such a row is from X
    //         : only, so one vector is the coverage of all of them.
    i32 FlatMin = (i32) CLAMP(
        (f32) MinY,
        CeilF32(TopMax - 0.5f),
        (f32) MaxY
    );
    i32 FlatMax = (i32) CLAMP(
        (f32) MinY,
        FloorF32(BottomMin - 0.5f) + 1.0f,
        (f32) MaxY
    );
    b32 HasFlat = (TopMax <= BottomMin && FlatMin < FlatMax);
    FLAPRasterShape Shape = {};

    Shape.X0 = _mm256_set1_ps(Top0.X);
    Shape.X1 = _mm256_set1_ps(Top1.X);
    Shape.Top0 = _mm256_set1_ps(Top0.Y);
    Shape.Top1 = _mm256_set1_ps(Top1.Y);
    Shape.Bottom0 = _mm256_set1_ps(Bottom0);
    Shape.Bottom1 = _mm256_set1_ps(Bottom1);
    Shape.DeltaX = _mm256_set1_ps(DeltaX);
    Shape.TopDeltaY = _mm256_set1_ps(TopDeltaY);
    Shape.BottomDeltaY = _mm256_set1_ps(BottomDeltaY);
    // NOTE(nc): an edge with no length is a point, and its T is 0
    Shape.TopInvLengthSq = _mm256_set1_ps(
        1.0f / MAX(DeltaX * DeltaX + TopDeltaY * TopDeltaY, 1e-12f)
    );
    Shape.BottomInvLengthSq = _mm256_set1_ps(
        1.0f / MAX(DeltaX * DeltaX + BottomDeltaY * BottomDeltaY, 1e-12f)
    );
    Shape.TopSlope = _mm256_set1_ps(
        (DeltaX > 0.0f) ? TopDeltaY / DeltaX : 0.0f
    );
    Shape.BottomSlope = _mm256_set1_ps(
        (DeltaX > 0.0f) ? BottomDeltaY / DeltaX : 0.0f
    );
    Shape.Reach = _mm256_set1_ps(Reach);
    Shape.Limit = _mm256_set1_ps(Width);

    v256f Lanes = _mm256_setr_ps(
        0.5f, 1.5f, 2.5f, 3.5f, 4.5f, 5.5f, 6.5f, 7.5f
    );

    for (i32 X = MinX; X < MaxX; X += FLAP_RASTER_LANE_WIDTH) {
        v256f PX = _mm256_add_ps(_mm256_set1_ps((f32) X), Lanes);
        v128 Flat = _mm_setzero_si128();
        u8* Dst = Mask->Coverage + (u64) MinY * Mask->Pitch + X;

        if (HasFlat) {
            Flat = FLAPRasterRibbonCoverage(
                &Shape,
                PX,
                0.5f * (TopMax + BottomMin)
            );
        }

        for (i32 Y = MinY; Y < MaxY; ++Y, Dst += Mask->Pitch) {
            v128 Cover = (HasFlat && Y >= FlatMin && Y < FlatMax)
                ? Flat
                : FLAPRasterRibbonCoverage(&Shape, PX, (f32) Y + 0.5f);

            _mm_storel_epi64(
                (v128*) Dst,
                _mm_max_epu8(_mm_loadl_epi64((v128 const*) Dst), Cover)
            );
        }
    }
}

// NOTE(nc): a line with round ends is a ribbon with no height
INTERNAL void
FLAPRasterLine(FLAPRasterMask* Mask, v2f32 From, v2f32 To, f32 Radius)
{
    FLAPRasterRibbon(Mask, From, To, From.Y, To.Y, Radius);
}

INTERNAL void
FLAPRasterDisc(FLAPRasterMask* Mask, v2f32 Centre, f32 Radius)
{
    FLAPRasterRibbon(Mask, Centre, Centre, Centre.Y, Centre.Y, Radius);
}

// NOTE(nc): Pixel over the image, with the coverage of the mask as its
//         : alpha. Origin is where the corner of the mask is in the image,
//         : and all of the mask is in the image. a block of 32 pixels with
//         : no coverage is one test, and a pixel with none is not read
//         : and is not written.
INTERNAL void
FLAPRasterBlendMask(
    FLAPRasterImage* Image,
    FLAPRasterMask const* Mask,
    v2i32 Origin,
    u32 Pixel
) {
    ASSERT(Origin.X >= 0 && Origin.X + (i32) Mask->Width <= (i32) Image->Width);
    ASSERT(Origin.Y >= 0 && Origin.Y + (i32) Mask->Height <= (i32) Image->Height);

    f32 Red = (f32) (Pixel & 0xFF);
    f32 Green = (f32) ((Pixel >> 8) & 0xFF);
    f32 Blue = (f32) ((Pixel >> 16) & 0xFF);
    v256f SrcRed = _mm256_set1_ps(Red * Red);
    v256f SrcGreen = _mm256_set1_ps(Green * Green);
    v256f SrcBlue = _mm256_set1_ps(Blue * Blue);
    v256f AlphaScale = _mm256_set1_ps(1.0f / 255.0f);
    v256 ByteMask = _mm256_set1_epi32(0xFF);
    v256 Opaque = _mm256_set1_epi32((i32) 0xFF000000);

    for (u32 Y = 0; Y < Mask->Height; ++Y) {
        u8 const* Coverage = Mask->Coverage + (u64) Y * Mask->Pitch;
        u32* Row = (
            Image->Pixels +
            (u64) (Origin.Y + (i32) Y) * Image->Width +
            Origin.X
        );

        for (u32 X = 0; X < Mask->Width; X += 32) {
            v256 Block = _mm256_load_si256((v256 const*) (Coverage + X));

            if (_mm256_testz_si256(Block, Block))
                continue;

            for (
                u32 Lane = 0;
                Lane < 32;
                Lane += FLAP_RASTER_LANE_WIDTH
            ) {
                v256 Wide = _mm256_cvtepu8_epi32(
                    _mm_loadl_epi64((v128 const*) (Coverage + X + Lane))
                );
                v256 Live = _mm256_cmpgt_epi32(
                    Wide,
                    _mm256_setzero_si256()
                );

                if (_mm256_testz_si256(Live, Live))
                    continue;

                u32* Dst = Row + X + Lane;
                v256f Alpha = _mm256_mul_ps(
                    _mm256_cvtepi32_ps(Wide),
                    AlphaScale
                );
                v256 Pixels = _mm256_maskload_epi32((int const*) Dst, Live);
                v256 OutRed = FLAPRasterBlendChannel(
                    _mm256_and_si256(Pixels, ByteMask),
                    SrcRed,
                    Alpha
                );
                v256 OutGreen = FLAPRasterBlendChannel(
                    _mm256_and_si256(_mm256_srli_epi32(Pixels, 8), ByteMask),
                    SrcGreen,
                    Alpha
                );
                v256 OutBlue = FLAPRasterBlendChannel(
                    _mm256_and_si256(_mm256_srli_epi32(Pixels, 16), ByteMask),
                    SrcBlue,
                    Alpha
                );
                v256 Out = _mm256_or_si256(
                    _mm256_or_si256(OutRed, _mm256_slli_epi32(OutGreen, 8)),
                    _mm256_or_si256(_mm256_slli_epi32(OutBlue, 16), Opaque)
                );

                _mm256_maskstore_epi32((int*) Dst, Live, Out);
            }
        }
    }
}

struct FLAPRasterSource {
    v256f Red;
    v256f Green;
    v256f Blue;
};

INTERNAL FLAPRasterSource
FLAPRasterSourceFromPixel(u32 Pixel)
{
    FLAPRasterSource Result = {};
    f32 Red = (f32) (Pixel & 0xFF);
    f32 Green = (f32) ((Pixel >> 8) & 0xFF);
    f32 Blue = (f32) ((Pixel >> 16) & 0xFF);

    Result.Red = _mm256_set1_ps(Red * Red);
    Result.Green = _mm256_set1_ps(Green * Green);
    Result.Blue = _mm256_set1_ps(Blue * Blue);

    return Result;
}

// NOTE(nc): the source over 8 pixels, with a coverage from 0 to 255 for
//         : each. a pixel with no coverage is not read and is not written,
//         : so the 8 can go past the end of a row.
INTERNAL void
FLAPRasterBlendLanes(u32* Dst, FLAPRasterSource const* Source, v256 Cover)
{
    v256 Live = _mm256_cmpgt_epi32(Cover, _mm256_setzero_si256());

    if (_mm256_testz_si256(Live, Live))
        return;

    v256 ByteMask = _mm256_set1_epi32(0xFF);
    v256f Alpha = _mm256_mul_ps(
        _mm256_cvtepi32_ps(Cover),
        _mm256_set1_ps(1.0f / 255.0f)
    );
    v256 Pixels = _mm256_maskload_epi32((int const*) Dst, Live);
    v256 OutRed = FLAPRasterBlendChannel(
        _mm256_and_si256(Pixels, ByteMask),
        Source->Red,
        Alpha
    );
    v256 OutGreen = FLAPRasterBlendChannel(
        _mm256_and_si256(_mm256_srli_epi32(Pixels, 8), ByteMask),
        Source->Green,
        Alpha
    );
    v256 OutBlue = FLAPRasterBlendChannel(
        _mm256_and_si256(_mm256_srli_epi32(Pixels, 16), ByteMask),
        Source->Blue,
        Alpha
    );
    v256 Out = _mm256_or_si256(
        _mm256_or_si256(OutRed, _mm256_slli_epi32(OutGreen, 8)),
        _mm256_or_si256(
            _mm256_slli_epi32(OutBlue, 16),
            _mm256_set1_epi32((i32) 0xFF000000)
        )
    );

    _mm256_maskstore_epi32((int*) Dst, Live, Out);
}

// NOTE(nc): a colour of a theme as the draw data of a graph has it. the
//         : pixel of it is FLAPGraphMinimapPixel.
INTERNAL v4f32
FLAPRasterVecFromColour(u32 Colour)
{
    v4f32 Result = Vec(
        (f32) ((Colour >> 24) & 0xFF) / 255.0f,
        (f32) ((Colour >> 16) & 0xFF) / 255.0f,
        (f32) ((Colour >> 8) & 0xFF) / 255.0f,
        (f32) (Colour & 0xFF) / 255.0f
    );

    return Result;
}

// NOTE(nc): the provider is called here and nowhere else, one time for
//         : each glyph, so this is for one thread before the lanes draw.
//         : the ascent and the descent are as FontMetricsFromTagSize has
//         : them. a glyph has 8 bytes after its coverage, so a read of 8
//         : lanes at its end is in its memory.
INTERNAL FLAPRasterFont*
FLAPRasterFontFromHandle(Arena* MemPool, FPHandle Handle, f32 Size)
{
    TempArena Scratch = GetScratch(&MemPool, 1);
    FLAPRasterFont* Result = ArenaPushArrayZero(MemPool, FLAPRasterFont, 1);
    FPMetrics Metrics = MetricsFromFont(Handle);
    f32 SizeFloored = FloorF32(Size);

    Result->Size = Size;

    if (Metrics.DesignUnitsPerEM > 0.0f) {
        Result->Ascent = (
            SizeFloored * Metrics.Ascent / Metrics.DesignUnitsPerEM
        );
        Result->Descent = (
            SizeFloored * Metrics.Descent / Metrics.DesignUnitsPerEM
        );
    }

    for (u32 Index = 0; Index < FLAP_RASTER_GLYPH_COUNT; ++Index) {
        FLAPRasterGlyph* Glyph = &Result->Glyphs[Index];
        u64 Position = ArenaGetPosition(Scratch.MemPool);
        u8 Byte = (u8) (FLAP_RASTER_GLYPH_FIRST + Index);
        FPRasterResult Raw = Raster(
            Scratch.MemPool,
            Handle,
            SizeFloored,
            FP_RASTER_KIND_SMOOTH | FP_RASTER_KIND_HINTED,
            Str(&Byte, 1)
        );

        Glyph->Advance = Raw.Advance;

        if (
            Raw.Atlas &&
            Raw.AtlasDimensions.X > 0 &&
            Raw.AtlasDimensions.Y > 0
        ) {
            u64 Count = (
                (u64) Raw.AtlasDimensions.X * (u64) Raw.AtlasDimensions.Y
            );
            u8 const* Atlas = (u8 const*) Raw.Atlas;

            Glyph->Size = Raw.AtlasDimensions;
            Glyph->Coverage = ArenaPushArrayZero(
                MemPool,
                u8,
                Count + FLAP_RASTER_LANE_WIDTH
            );

            // NOTE(nc): the atlas is white with the coverage as its alpha
            for (u64 Pixel = 0; Pixel < Count; ++Pixel)
                Glyph->Coverage[Pixel] = Atlas[Pixel * 4 + 3];
        }

        ArenaPopTo(Scratch.MemPool, Position);
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL f32
FLAPRasterTextWidth(FLAPRasterFont const* Font, Str8 String)
{
    f32 Result = 0.0f;

    for (u64 Index = 0; Index < String.Size; ++Index) {
        u32 Code = String.Str[Index];

        if (
            Code >= FLAP_RASTER_GLYPH_FIRST &&
            Code < FLAP_RASTER_GLYPH_FIRST + FLAP_RASTER_GLYPH_COUNT
        ) {
            Result += Font->Glyphs[Code - FLAP_RASTER_GLYPH_FIRST].Advance;
        }
    }

    return Result;
}

// NOTE(nc): a line of text, with Position as the top left of it, as
//         : FLAPGraphText takes it. the baseline is the top and the
//         : ascent, and the top of a glyph is the ascent and the descent
//         : above the baseline, as the font cache has it for a piece. a
//         : byte that the font has no glyph for is not drawn, and a glyph
//         : that is not all in the image is not drawn.
INTERNAL void
FLAPRasterText(
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    v2f32 Position,
    Str8 String,
    u32 Pixel
) {
    FLAPRasterSource Source = FLAPRasterSourceFromPixel(Pixel);
    i32 Baseline = (i32) FloorF32(Position.Y + Font->Ascent);
    i32 Top = Baseline - (i32) (Font->Ascent + Font->Descent);
    f32 PenX = FloorF32(Position.X);

    for (u64 Index = 0; Index < String.Size; ++Index) {
        u32 Code = String.Str[Index];

        if (
            Code < FLAP_RASTER_GLYPH_FIRST ||
            Code >= FLAP_RASTER_GLYPH_FIRST + FLAP_RASTER_GLYPH_COUNT
        ) {
            continue;
        }

        FLAPRasterGlyph const* Glyph = &Font->Glyphs[
            Code - FLAP_RASTER_GLYPH_FIRST
        ];
        i32 Left = (i32) PenX;
        i32 Width = (i32) Glyph->Size.X;
        i32 Height = (i32) Glyph->Size.Y;

        PenX += Glyph->Advance;

        if (
            !Glyph->Coverage ||
            Left < 0 ||
            Top < 0 ||
            Left + Width > (i32) Image->Width ||
            Top + Height > (i32) Image->Height
        ) {
            continue;
        }

        for (i32 Y = 0; Y < Height; ++Y) {
            u8 const* Coverage = Glyph->Coverage + (u64) Y * (u64) Width;
            u32* Dst = (
                Image->Pixels +
                (u64) (Top + Y) * Image->Width +
                Left
            );

            for (i32 X = 0; X < Width; X += FLAP_RASTER_LANE_WIDTH) {
                i32 Count = Width - X;
                v256 Cover = _mm256_cvtepu8_epi32(
                    _mm_loadl_epi64((v128 const*) (Coverage + X))
                );

                // NOTE(nc): the lanes past the end of the row of the
                //         : glyph are the start of its next row
                if (Count < FLAP_RASTER_LANE_WIDTH) {
                    Cover = _mm256_and_si256(
                        Cover,
                        _mm256_loadu_si256(
                            (v256 const*) &FLAP_RASTER_TAIL_MASK_TABLE[
                                FLAP_RASTER_LANE_WIDTH - Count
                            ]
                        )
                    );
                }

                FLAPRasterBlendLanes(Dst + X, &Source, Cover);
            }
        }
    }
}


// NOTE(nc): the flags and the modes of the draw data, as FLAPGraph has
//         : them, each for its switch. the flags are all the flags of the
//         : program, since a graph directive has none of its own. a flag
//         : takes its colour from the far end of the colours of the
//         : curves, and it is in the legend after the curves.
INTERNAL void
FLAPRasterGraphFlagsAndModes(
    Arena* MemPool,
    FLAPRasterOptions const* Options,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    FLAPGraphDrawData* Data
) {
    if (Options->HasFlags) {
        Data->Flags = ArenaPushArrayZero(
            MemPool,
            FLVRenderFlag const*,
            P->EmitCount
        );
        Data->FlagColours = ArenaPushArrayZero(
            MemPool,
            v4f32,
            P->EmitCount
        );

        for (u32 Index = 0; Index < P->EmitCount; ++Index) {
            if (
                P->Emits[Index].DisplayKind != TOKEN_KIND_FLAG ||
                Items[Index].IsMissing ||
                Items[Index].Kind != FLV_RENDER_KIND_FLAG
            ) {
                continue;
            }

            FLAPGraphDrawLabel* Label = &Data->Labels[Data->LabelsCount++];
            v4f32 Colour = FLAPRasterVecFromColour(
                FLAP_RASTER_CURVE_COLOUR_TABLE[
                    (FLAP_RASTER_CURVE_COLOURS - 1) -
                    (Data->FlagsCount % FLAP_RASTER_CURVE_COLOURS)
                ]
            );

            Data->Flags[Data->FlagsCount] = &Items[Index].Flag;
            Data->FlagColours[Data->FlagsCount] = Colour;
            Label->String = P->Strings[P->Emits[Index].LabelStringIndex];
            Label->Colour = Colour;
            ++Data->FlagsCount;
        }
    }

    // NOTE(nc): the mode records of the flight, and the table of mode
    //         : names of its vehicle
    if (Options->HasModes) {
        u64 ModesCount = 0;
        u64 InfoCount = 0;
        FLIMode* ModeTable = FLITableFromName(
            FLI,
            Modes,
            MODES,
            &ModesCount
        );
        FLIFileInfo* Infos = FLITableFromName(
            FLI,
            FileInfo,
            FILE_INFO,
            &InfoCount
        );
        FLVVehicleKind VehicleKind = FLV_VEHICLE_KIND_UNKNOWN;
        v4f32* ModeColours = ArenaPushArrayZero(
            MemPool,
            v4f32,
            FLAP_GRAPH_MODE_COLOURS
        );

        for (u32 Index = 0; Index < FLAP_GRAPH_MODE_COLOURS; ++Index) {
            ModeColours[Index] = FLAPRasterVecFromColour(
                FLAP_RASTER_CURVE_COLOUR_TABLE[
                    Index % FLAP_RASTER_CURVE_COLOURS
                ]
            );
        }

        if (InfoCount) {
            u64 Length = 0;
            u8* Base = FLIStrFromIndex(
                FLI,
                Infos[InfoCount - 1].VehicleStringIndex,
                &Length
            );

            VehicleKind = FLVVehicleKindFromStr(Str(Base, Length));
        }

        if (VehicleKind < FLV_VEHICLE_KIND_COUNT) {
            Data->ModeNames = FLV_MODE_TABLE[VehicleKind];
            Data->ModeNamesCount = FLV_MODE_TABLE_COUNT[VehicleKind];
        }

        // NOTE(nc): the first element of a table of the FLI is its null
        if (ModesCount > 1) {
            Data->Modes = ModeTable + 1;
            Data->ModesCount = (u32) (ModesCount - 1);
        }

        Data->ModeColours = ModeColours;
    }
}

// NOTE(nc): the legend, as rows at the top of the image, each name in the
//         : colour of its curve or its flag. a label that does not fit in
//         : a row is the first of the next row. with no image nothing is
//         : drawn. the result is the number of rows, and the plot starts
//         : below them.
INTERNAL u32
FLAPRasterGraphLegend(
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    FLAPGraphDrawData const* Data,
    u32 Width
) {
    f32 FontSize = Font->Size;
    f32 LegendX = FontSize;
    // NOTE(nc): the top of a glyph is the descent above the top of its
    //         : line, and a glyph that is not all in the image is not
    //         : drawn. so the text is in the middle of its row, and the
    //         : first row is never at the edge of the image.
    f32 TextY = MAX(
        0.5f * (FLAP_RASTER_ROW_HEIGHT - FontSize),
        Font->Descent + 1.0f
    );
    u32 Result = 1;

    for (u32 Index = 0; Index < Data->LabelsCount; ++Index) {
        FLAPGraphDrawLabel* Label = &Data->Labels[Index];
        f32 LabelWidth = FLAPRasterTextWidth(Font, Label->String);

        if (LegendX > FontSize && LegendX + LabelWidth > (f32) Width) {
            LegendX = FontSize;
            ++Result;
        }

        if (Image) {
            FLAPRasterText(
                Image,
                Font,
                Vec(
                    LegendX,
                    (f32) (Result - 1) * FLAP_RASTER_ROW_HEIGHT + TextY
                ),
                Label->String,
                FLAPGraphMinimapPixel(Label->Colour)
            );
        }

        LegendX += LabelWidth + 2.0f * FontSize;
    }

    return Result;
}


// NOTE(nc): the draw data of the graph of one directive, as FLAPGraph
//         : makes it for its box. the time range is the fit of the curves
//         : and the value axes are the fit of the data in it. there is no
//         : cursor, no hold and no clock. the result is FALSE when a
//         : column is not ready.
INTERNAL b32
FLAPRasterGraphData(
    Arena* MemPool,
    FLAPRasterOptions const* Options,
    Access* Acc,
    FLIKey Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 Head,
    u32 Tail,
    v2i32 Size,
    OUT FLAPGraphDrawData* Data
) {
    b32 Result = TRUE;
    FLAPGraphMetrics Metrics = FLAPGraphMetricsFromFontSize(
        FLAP_RASTER_FONT_SIZE
    );
    u32 Width = (u32) Size.X;
    u32 Height = (u32) Size.Y;
    u32 Gutter = (u32) Metrics.Gutter;
    u32 Gutters = Gutter;
    u32 RowHeight = (u32) FLAP_RASTER_ROW_HEIGHT;
    r1u64 Fit = {};

    MemZero(Data, sizeof(*Data));
    Data->Curves = ArenaPushArrayZero(
        MemPool,
        FLAPGraphDrawCurve,
        Tail - Head
    );
    Data->Labels = ArenaPushArrayZero(
        MemPool,
        FLAPGraphDrawLabel,
        (Tail - Head) + P->EmitCount
    );
    Data->Metrics = Metrics;
    Data->LabelColour = FLAPRasterVecFromColour(FLAP_RASTER_COLOUR_LABEL);
    Fit.Min = U64_MAX;

    // NOTE(nc): the columns are waited for here, so the reduce finds them
    //         : ready. the fit is the time of all the curves.
    for (u32 Index = Head; Index < Tail; ++Index) {
        if (!FLAPGraphEmitIsCurve(P, Items, Index))
            continue;

        FLVRenderCurve const* Curve = &Items[Index].Curve;
        FLVColumn Time = {};
        FLVColumn Value = {};

        if (Curve->Axis == 2)
            Gutters = 2 * Gutter;

        Result &= FLVColumnInit(
            Acc,
            Flight,
            FLI,
            Curve->TimeColumn,
            U64_MAX,
            &Time
        );

        if (Curve->ValueColumn != FLV_COLUMN_NONE) {
            Result &= FLVColumnInit(
                Acc,
                Flight,
                FLI,
                Curve->ValueColumn,
                U64_MAX,
                &Value
            );
        }

        if (Time.IsMissing)
            continue;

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
    }

    Data->PlotX = Gutter;
    Data->Width = (Width > Gutters)
        ? Width - Gutters
        : 0;

    if (Fit.Min < Fit.Max)
        Data->TimeRangeUSecs = Fit;

    // NOTE(nc): the app gives the time that its graph shows
    if (Options->TimeRangeUSecs.Min < Options->TimeRangeUSecs.Max)
        Data->TimeRangeUSecs = Options->TimeRangeUSecs;

    u64 Step = FLAPGraphStepFromSpan(
        Length(Data->TimeRangeUSecs),
        Data->Width * Metrics.ColumnsPerUnit
    );
    r1u64 View = FLAPGraphViewFromTimeRange(Data->TimeRangeUSecs, Step);
    // NOTE(nc): one column more at each side, as the app has, so that the
    //         : curve does not stop at the edge of the plot
    r1u64 Reduce = Rng(View.Min - (View.Min ? 1 : 0), View.Max + 1);

    Data->StepUSecs = Step;
    Data->View = View;

    for (u32 Index = Head; Index < Tail; ++Index) {
        if (P->Emits[Index].DisplayKind != TOKEN_KIND_GRAPH)
            continue;

        FLAPGraphDrawLabel* Label = &Data->Labels[Data->LabelsCount++];
        Str8 Name = P->Strings[P->Emits[Index].LabelStringIndex];

        if (!FLAPGraphEmitIsCurve(P, Items, Index)) {
            Label->String = ArenaPushStrFmt(
                MemPool,
                "%S (missing)",
                PRINT_STR(Name)
            );
            Label->Colour = Data->LabelColour;
            continue;
        }

        FLAPGraphColumns* Columns = ArenaPushArrayZero(
            MemPool,
            FLAPGraphColumns,
            1
        );
        FLAPGraphDrawCurve* Curve = &Data->Curves[Data->CurvesCount];
        FLAPGraphKey Key = {};

        Key.Curve = &Items[Index].Curve;
        Key.Flight = Flight;
        Key.StepUSecs = Step;
        Result &= FLAPGraphColumnsFromKey(
            MemPool,
            Columns,
            &Key,
            Step ? Reduce : Rng((u64) 0ULL, (u64) 0ULL),
            Acc,
            FLI
        );

        Curve->Columns = Columns;
        Curve->Name = Name;
        Curve->Axis = (Key.Curve->Axis == 2);
        Curve->Colour = FLAPRasterVecFromColour(
            FLAP_RASTER_CURVE_COLOUR_TABLE[
                Data->CurvesCount % FLAP_RASTER_CURVE_COLOURS
            ]
        );
        Label->Colour = Curve->Colour;
        Curve->Samples = FLAPGraphFitValueRange(
            Columns,
            View,
            Data->TimeRangeUSecs,
            &Data->ValueRanges[Curve->Axis],
            &Data->HasRange[Curve->Axis]
        );
        Label->String = ArenaPushStrFmt(
            MemPool,
            "%S%S",
            PRINT_STR(Name),
            PRINT_STR(Curve->Axis ? ":2"_s8 : ""_s8)
        );
        ++Data->CurvesCount;
    }

    FLAPRasterGraphFlagsAndModes(
        MemPool, 
        Options,
        FLI, 
        P, 
        Items, 
        Data
    );

    // NOTE(nc): the legend has all its labels now, so its rows are known.
    //         : the plot is below them and above the row of the time.
    u32 LegendRows = Options->Font
        ? FLAPRasterGraphLegend(NULL, Options->Font, Data, Width)
        : 1;
    u32 Rows = (LegendRows + 1) * RowHeight;

    Data->PlotY = LegendRows * RowHeight;
    Data->Height = (Height > Rows)
        ? Height - Rows
        : 0;

    // NOTE(nc): and the value axes that its graph holds
    for (u32 Axis = 0; Options->Hold && Axis < 2; ++Axis) {
        if (Options->Hold->HasRange[Axis]) {
            Data->ValueRanges[Axis] = Options->Hold->ValueRanges[Axis];
            Data->HasRange[Axis] = TRUE;
        }
    }

    // for (u32 Axis = 0; Axis < 2; ++Axis) {
    //     if (Data->ValueRanges[Axis].Max <= Data->ValueRanges[Axis].Min) {
    //         Data->ValueRanges[Axis].Min -= 1.0f;
    //         Data->ValueRanges[Axis].Max += 1.0f;
    //     }
    // }

    return Result;
}

// NOTE(nc): the ticks of the graph, as FLAPGraphDraw has them for its
//         : labels. the time is from the start of the file, so the first
//         : tick is the first whole step in the view.
INTERNAL FLAPRasterTicks
FLAPRasterGraphTicks(FLAPGraphDrawData const* Data)
{
    FLAPRasterTicks Result = {};
    FLAPGraphMetrics Metrics = Data->Metrics;
    r1u64 ViewRange = Data->TimeRangeUSecs;
    u64 Span = Length(ViewRange);

    for (u32 Axis = 0; Axis < 2; ++Axis) {
        if (!Data->HasRange[Axis] || !Data->Height)
            continue;

        r1f32 Range = Data->ValueRanges[Axis];
        f32 ValueStep = FLAPGraphTickStep(
            Range.Max - Range.Min,
            MAX(
                (u32) ((f32) Data->Height / MAX(Metrics.ValueTick, 1.0f)),
                (u32) 2
            )
        );

        Result.ValueSteps[Axis] = ValueStep;
        Result.ValueFirsts[Axis] = CeilF32(Range.Min / ValueStep);
    }

    if (Data->StepUSecs && Span && Data->Width) {
        u32 MaxTicks = MAX(
            (u32) ((f32) Data->Width / MAX(Metrics.TimeTick, 1.0f)),
            (u32) 1
        );
        u64 TickUSecs = FLAPGraphTickUSecs(Span, MaxTicks, FALSE);
        u64 First = ViewRange.Min - (ViewRange.Min % TickUSecs);

        if (First < ViewRange.Min)
            First += TickUSecs;

        Result.TimeStepUSecs = TickUSecs;
        Result.TimeFirstUSecs = First;
        Result.TimeDigits = (TickUSecs >= MILLION(1))
            ? 0
            : (TickUSecs >= THOUSAND(1))
                ? 3
                : 6;
    }

    return Result;
}


// NOTE(nc): one line for each tick, in the colour of the labels with a
//         : low alpha. it is drawn before the curves, so they are over it.
//         : the value lines are for the left axis, and for the right axis
//         : only when the left has no curve.
INTERNAL void
FLAPRasterGraphGrid(
    FLAPRasterImage* Image,
    FLAPGraphDrawData const* Data,
    FLAPRasterTicks const* Ticks,
    r2i32 Plot
) {
    u32 Pixel = FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_LABEL);
    u32 Axis = Data->HasRange[0]
        ? 0
        : 1;
    r1u64 ViewRange = Data->TimeRangeUSecs;

    if (Ticks->ValueSteps[Axis] > 0.0f) {
        r1f32 Range = Data->ValueRanges[Axis];
        f32 Scale = (f32) (Data->Height - 1) / (Range.Max - Range.Min);

        for (u32 Tick = 0; ; ++Tick) {
            f32 Value = (
                (Ticks->ValueFirsts[Axis] + (f32) Tick) *
                Ticks->ValueSteps[Axis]
            );

            if (Value > Range.Max)
                break;

            // NOTE(nc): the row that a curve at this value has its middle
            //         : in
            i32 Y = Plot.Y0 + (i32) FloorF32(
                (Range.Max - Value) * Scale + 0.5f
            );

            FLAPRasterBlend(
                Image,
                Rng(Plot.X0, Y, Plot.X1, Y + 1),
                Pixel,
                FLAP_RASTER_GRID_ALPHA
            );
        }
    }

    if (Ticks->TimeStepUSecs) {
        f64 PXPerUSec = (f64) Data->Width / (f64) Length(ViewRange);

        for (
            u64 TimeUSecs = Ticks->TimeFirstUSecs;
            TimeUSecs < ViewRange.Max;
            TimeUSecs += Ticks->TimeStepUSecs
        ) {
            i32 X = Plot.X0 + (i32) (
                (f64) (TimeUSecs - ViewRange.Min) * PXPerUSec
            );

            FLAPRasterBlend(
                Image,
                Rng(X, Plot.Y0, X + 1, Plot.Y1),
                Pixel,
                FLAP_RASTER_GRID_ALPHA
            );
        }
    }
}

// NOTE(nc): the legend, the value labels and the time labels, where
//         : FLAPGraphDraw has them. the box of the app is the image here.
//         : the time is from the start of the file.
INTERNAL void
FLAPRasterGraphLabels(
    Arena* MemPool,
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    FLAPGraphDrawData const* Data,
    FLAPRasterTicks const* Ticks,
    r2i32 Plot
) {
    f32 FontSize = Font->Size;
    u32 LabelPixel = FLAPGraphMinimapPixel(Data->LabelColour);

    FLAPRasterGraphLegend(Image, Font, Data, Image->Width);

    // NOTE(nc): value labels, left axis then right axis
    for (u32 Axis = 0; Axis < 2; ++Axis) {
        f32 ValueStep = Ticks->ValueSteps[Axis];

        if (ValueStep <= 0.0f)
            continue;

        r1f32 Range = Data->ValueRanges[Axis];
        f32 Scale = (f32) (Data->Height - 1) / (Range.Max - Range.Min);
        char* Fmt = (char*) (
            (ValueStep >= 0.95f)
                ? "%.0f"
                : (ValueStep >= 0.095f)
                    ? "%.1f"
                    : (ValueStep >= 0.0095f)
                        ? "%.2f"
                        : "%.3f"
        );

        for (u32 Tick = 0; ; ++Tick) {
            f32 Value = (Ticks->ValueFirsts[Axis] + (f32) Tick) * ValueStep;

            if (Value > Range.Max)
                break;

            Str8 String = ArenaPushStrFmt(MemPool, Fmt, (f64) Value);
            f32 X = Axis
                ? (f32) Plot.X1 + FontSize
                : (f32) Plot.X0 - FontSize - FLAPRasterTextWidth(Font, String);
            f32 Y = (
                (f32) Plot.Y0 +
                (Range.Max - Value) * Scale -
                0.5f * FontSize
            );

            FLAPRasterText(Image, Font, Vec(X, Y), String, LabelPixel);
        }
    }

    if (Ticks->TimeStepUSecs) {
        r1u64 ViewRange = Data->TimeRangeUSecs;
        f64 PXPerUSec = (f64) Data->Width / (f64) Length(ViewRange);

        for (
            u64 TimeUSecs = Ticks->TimeFirstUSecs;
            TimeUSecs < ViewRange.Max;
            TimeUSecs += Ticks->TimeStepUSecs
        ) {
            f32 X = FloorF32(
                (f32) Plot.X0 + (f32) (
                    (f64) (TimeUSecs - ViewRange.Min) * PXPerUSec
                )
            );

            FLAPRasterText(
                Image,
                Font,
                Vec(X, (f32) Plot.Y1),
                FLAPGraphStrFromTime(
                    MemPool,
                    NULL,
                    TimeUSecs,
                    Ticks->TimeDigits,
                    FALSE
                ),
                LabelPixel
            );
        }
    }
}

// NOTE(nc): the modes and the flags, where FLAPGraphDraw has them. a mode
//         : is a tint of the plot from its record to the next one, with
//         : its name at the top of a span that has the room for it. a flag
//         : is a lane at the bottom edge of the plot, the first flag at
//         : the bottom. both are drawn before the curves. with no font
//         : the modes have no names.
INTERNAL void
FLAPRasterGraphModesAndFlags(
    Arena* MemPool,
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    FLAPGraphDrawData const* Data,
    r2i32 Plot
) {
    r1u64 ViewRange = Data->TimeRangeUSecs;
    u32 Width = Data->Width;
    f64 PXPerUSec = (f64) Width / (f64) Length(ViewRange);
    u32 LabelPixel = FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_LABEL);

    for (u32 Index = 0; Index < Data->ModesCount; ++Index) {
        u64 Start = Data->Modes[Index].TimeUSecs;
        u64 End = (Index + 1 < Data->ModesCount)
            ? Data->Modes[Index + 1].TimeUSecs
            : U64_MAX;

        if (End <= ViewRange.Min)
            continue;

        if (Start >= ViewRange.Max)
            break;

        i32 SpanX0 = Plot.X0 + (i32) (
            (f64) (MAX(Start, ViewRange.Min) - ViewRange.Min) * PXPerUSec
        );
        i32 SpanX1 = Plot.X0 + (i32) (
            (f64) (MIN(End, ViewRange.Max) - ViewRange.Min) * PXPerUSec
        );
        u32 Number = Data->Modes[Index].Mode;
        v4f32 Colour = Data->ModeColours[Number % FLAP_GRAPH_MODE_COLOURS];

        FLAPRasterBlend(
            Image,
            Rng(SpanX0, Plot.Y0, SpanX1, Plot.Y1),
            FLAPGraphMinimapPixel(Colour),
            0.15f * Colour.W
        );

        if (!Font)
            continue;

        Str8 Name = FLAPGraphModeName(
            MemPool,
            Data->ModeNames,
            Data->ModeNamesCount,
            Number
        );
        f32 NameWidth = FLAPRasterTextWidth(Font, Name);

        if ((f32) (SpanX1 - SpanX0) >= NameWidth + Font->Size) {
            FLAPRasterText(
                Image,
                Font,
                Vec((f32) SpanX0 + 0.5f * Font->Size, (f32) Plot.Y0),
                Name,
                LabelPixel
            );
        }
    }

    // NOTE(nc): the flags, on the row of the time below the plot, as
    //         : FLAPGraphDraw has them. the flags that are at one pixel
    //         : share the height of the row in equal parts.
    if (Data->FlagsCount) {
        u64* Masks = FLAPGraphFlagMasks(MemPool, Data);
        i32 RowHeight = (i32) FLAP_RASTER_ROW_HEIGHT;

        for (u32 Band = 0; Band < Width; ) {
            u64 Mask = Masks[Band];
            u32 Start = Band;

            for ( ; Band < Width && Masks[Band] == Mask; ++Band);

            if (!Mask)
                continue;

            i32 Count = (i32) PopCount64(Mask);
            i32 Part = 0;

            for (u64 Bits = Mask; Bits; Bits &= Bits - 1, ++Part) {
                v4f32 Colour = Data->FlagColours[Ctz64(Bits)];

                FLAPRasterBlend(
                    Image,
                    Rng(
                        Plot.X0 + (i32) Start,
                        Plot.Y1 + (RowHeight * Part) / Count,
                        Plot.X0 + (i32) Band,
                        Plot.Y1 + (RowHeight * (Part + 1)) / Count
                    ),
                    FLAPGraphMinimapPixel(Colour),
                    FLAP_GRAPH_FLAG_ALPHA * Colour.W
                );
            }
        }
    }
}

// NOTE(nc): the graph as a picture in the image of the canvas: the
//         : background, the plot, and each curve as a mask that is
//         : blended over them in its colour. the image is all the graph,
//         : so a graph of a tab has a canvas of its own size.
INTERNAL b32
FLAPRasterGraphImage(
    Arena* MemPool,
    FLAPRasterOptions const* Options,
    FLAPRasterCanvas* Canvas,
    Access* Acc,
    FLIKey Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 Head,
    u32 Tail
) {
    FLAPRasterImage* Image = &Canvas->Image;
    FLAPRasterMask* Mask = &Canvas->Mask;
    FLAPGraphDrawData Data = {};
    i32 Width = (i32) Image->Width;
    i32 Height = (i32) Image->Height;
    b32 Result = FLAPRasterGraphData(
        MemPool,
        Options,
        Acc,
        Flight,
        FLI,
        P,
        Items,
        Head,
        Tail,
        Vec(Width, Height),
        &Data
    );
    r2i32 Plot = Rng(
        (i32) Data.PlotX,
        (i32) Data.PlotY,
        (i32) (Data.PlotX + Data.Width),
        (i32) (Data.PlotY + Data.Height)
    );
    b32 HasPlot = (Data.Width && Data.Height && Data.StepUSecs);

    FLAPRasterFill(
        Image,
        Rng(0, 0, Width, Height),
        FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_BACKGROUND)
    );
    FLAPRasterFill(
        Image,
        Plot,
        FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_PLOT)
    );

    FLAPRasterTicks Ticks = FLAPRasterGraphTicks(&Data);

    if (HasPlot && Options->HasGrid)
        FLAPRasterGraphGrid(Image, &Data, &Ticks, Plot);

    if (HasPlot) {
        FLAPRasterGraphModesAndFlags(
            MemPool,
            Image,
            Options->Font,
            &Data,
            Plot
        );
    }

    // NOTE(nc): the mask is the plot, so a curve is cut at its edges
    Mask->Width = Data.Width;
    Mask->Height = Data.Height;

    for (
        u32 CurveIndex = 0;
        HasPlot && CurveIndex < Data.CurvesCount;
        ++CurveIndex
    ) {
        FLAPRasterMaskClear(Mask);
        FLAPGraphCurveDraw(
            Mask,
            &Data,
            &Data.Curves[CurveIndex],
            Rng(0.0f, 0.0f, (f32) Data.Width, (f32) Data.Height)
        );
        FLAPRasterBlendMask(
            Image,
            Mask,
            Vec(Plot.X0, Plot.Y0),
            FLAPGraphMinimapPixel(Data.Curves[CurveIndex].Colour)
        );
    }

    if (Options->Font) {
        FLAPRasterGraphLabels(
            MemPool,
            Image,
            Options->Font,
            &Data,
            &Ticks,
            Plot
        );
    }

    return Result;
}

// NOTE(nc): the rect of each node of the layout, as FLAPLayoutUI has them
//         : with no overrides: the children of a node share its rect in
//         : equal parts, with a boundary between two of them.
INTERNAL r2i32*
FLAPRasterTabRects(
    Arena* MemPool, 
    FLVUnit const* Unit, 
    u32 Root, 
    v2i32 Size
) {
    FLVLayoutNode const* Layout = Unit->Lowered.Layout;
    r2i32* Result = ArenaPushArrayZero(
        MemPool,
        r2i32,
        Unit->Lowered.LayoutCount
    );
    i32 Boundary = (i32) FLAP_RASTER_FONT_SIZE;

    // NOTE(nc): a node that is not under Root has no rect
    Result[Root] = Rng(0, 0, Size.X, Size.Y);

    for (
        u32 Index = Root;
        Index != U32_MAX;
        Index = FLAPLayoutRecDepthFirstPre(Layout, Root, Index).Next
    ) {
        FLVLayoutNode const* Node = &Layout[Index];

        if (Node->AnalysisIndex != U32_MAX || !Node->ChildCount)
            continue;

        Axis2D Axis = !(Node->Depth & 1);
        r2i32 Rect = Result[Index];
        i32 Count = (i32) Node->ChildCount;
        i32 Total = MAX(
            (Rect.Max.V[Axis] - Rect.Min.V[Axis]) - (Count - 1) * Boundary,
            0
        );

        for (i32 Child = 0; Child < Count; ++Child) {
            r2i32* ChildRect = &Result[Node->HeadChild + (u32) Child];
            i32 Start = Rect.Min.V[Axis] + Child * Boundary;

            *ChildRect = Rect;
            ChildRect->Min.V[Axis] = Start + (Total * Child) / Count;
            ChildRect->Max.V[Axis] = Start + (Total * (Child + 1)) / Count;
        }
    }

    return Result;
}

// NOTE(nc): Src over Dst, with its corner at Origin. the part of Src that
//         : is not in Dst is not copied.
INTERNAL void
FLAPRasterTabBlit(
    FLAPRasterImage* Dst, 
    FLAPRasterImage const* Src, 
    v2i32 Origin
) {
    r2i32 Clip = Intersect(
        Rng(
            Origin.X,
            Origin.Y,
            Origin.X + (i32) Src->Width,
            Origin.Y + (i32) Src->Height
        ),
        Rng(0, 0, (i32) Dst->Width, (i32) Dst->Height)
    );

    if (Clip.X1 <= Clip.X0)
        return;

    for (i32 Y = Clip.Y0; Y < Clip.Y1; ++Y) {
        MemCpy(
            Dst->Pixels + (u64) Y * Dst->Width + Clip.X0,
            (
                Src->Pixels +
                (u64) (Y - Origin.Y) * Src->Width +
                (Clip.X0 - Origin.X)
            ),
            sizeof(u32) * (u64) (Clip.X1 - Clip.X0)
        );
    }
}

// NOTE(nc): the start of the string that is not wider than Width
INTERNAL Str8
FLAPRasterTabStrFit(FLAPRasterFont const* Font, Str8 String, f32 Width)
{
    Str8 Result = String;
    f32 Used = 0.0f;

    for (u64 Index = 0; Index < String.Size; ++Index) {
        u32 Code = String.Str[Index];

        if (
            Code >= FLAP_RASTER_GLYPH_FIRST &&
            Code < FLAP_RASTER_GLYPH_FIRST + FLAP_RASTER_GLYPH_COUNT
        ) {
            Used += Font->Glyphs[Code - FLAP_RASTER_GLYPH_FIRST].Advance;
        }

        if (Used > Width) {
            Result.Size = Index;
            break;
        }
    }

    return Result;
}

// NOTE(nc): one line of text in its cell, at the left of it or at the
//         : right. the text that has no room in the cell is not drawn.
INTERNAL void
FLAPRasterTabText(
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    r2i32 Cell,
    Str8 String,
    u32 Pixel,
    b32 IsRight
) {
    f32 Pad = 0.5f * Font->Size;
    f32 Room = (f32) (Cell.X1 - Cell.X0) - 2.0f * Pad;

    if (Room <= 0.0f)
        return;

    Str8 Fit = FLAPRasterTabStrFit(Font, String, Room);
    f32 X = IsRight
        ? (f32) Cell.X1 - Pad - FLAPRasterTextWidth(Font, Fit)
        : (f32) Cell.X0 + Pad;
    f32 Y = (f32) Cell.Y0 + 0.5f * (
        (f32) (Cell.Y1 - Cell.Y0) - Font->Size
    );

    FLAPRasterText(Image, Font, Vec(X, Y), Fit, Pixel);
}

// NOTE(nc): the table as the app shows it at its top: the row of names
//         : and the rows that fit below it. the columns share the width
//         : in equal parts. a row at a time that a flag has is tinted.
INTERNAL void
FLAPRasterTabTable(
    Arena* MemPool,
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    Access* Acc,
    FLIKey Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 HeadEmit,
    r2i32 Rect
) {
    FLAPTableParams Params = {};
    FLAPTableCtx Ctx = {};
    i32 RowHeight = (i32) FLAP_RASTER_ROW_HEIGHT;
    u32 LabelPixel = FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_LABEL);

    Params.Acc = Acc;
    Params.FLI = FLI;
    Params.Program = P;
    Params.Items = Items;
    Params.Flight = Flight;
    Params.HeadEmit = HeadEmit;

    if (
        !FLAPTableCtxFromParams(MemPool, &Params, &Ctx) ||
        (Ctx.Table->RowCount && Ctx.Time.IsMissing)
    ) {
        return;
    }

    FLVRenderTable const* Table = Ctx.Table;
    i32 ColumnCount = (i32) Table->ColumnCount + 1;
    Str8* Cells = ArenaPushArray(MemPool, Str8, (u64) ColumnCount);
    i32 Width = Rect.X1 - Rect.X0;
    r2i32 Row = Rng(Rect.X0, Rect.Y0, Rect.X1, Rect.Y0 + RowHeight);

    FLAPRasterFill(
        Image,
        Row,
        FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_PLOT)
    );

    for (i32 Column = 0; Column < ColumnCount; ++Column) {
        r2i32 Cell = Row;

        Cell.X0 = Rect.X0 + (Width * Column) / ColumnCount;
        Cell.X1 = Rect.X0 + (Width * (Column + 1)) / ColumnCount;
        FLAPRasterTabText(
            Image,
            Font,
            Cell,
            Column
                ? P->Strings[Table->Columns[Column - 1].LabelStringIndex]
                : "time"_s8,
            LabelPixel,
            FALSE
        );
    }

    u64 RowPosition = ArenaGetPosition(MemPool);

    for (u64 Index = 0; Index < Table->RowCount; ++Index) {
        u64 TimeUSecs = 0;

        Row.Y0 += RowHeight;
        Row.Y1 += RowHeight;

        // NOTE(nc): no room for more rows
        if (Row.Y1 > Rect.Y1)
            break;

        FLAPExportTableRow(MemPool, &Ctx, Index, Cells, &TimeUSecs);

        if (FLAPTimeIsFlagged(&Ctx, TimeUSecs))
            FLAPRasterBlend(Image, Row, LabelPixel, FLAP_RASTER_ROW_ALPHA);

        for (i32 Column = 0; Column < ColumnCount; ++Column) {
            r2i32 Cell = Row;
            b32 IsRight = (
                !Column ||
                !FLAPScalarKindIsChar(Table->Columns[Column - 1].Kind)
            );

            Cell.X0 = Rect.X0 + (Width * Column) / ColumnCount;
            Cell.X1 = Rect.X0 + (Width * (Column + 1)) / ColumnCount;
            FLAPRasterTabText(
                Image,
                Font,
                Cell,
                Cells[Column],
                LabelPixel,
                IsRight
            );
        }

        ArenaPopTo(MemPool, RowPosition);
    }
}

// NOTE(nc): the lines of the flags, as FLAPFlagList has them, for the
//         : rows that fit.
INTERNAL void
FLAPRasterTabFlagList(
    Arena* MemPool,
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    FLVProgram const* P,
    FLVRenderItem* Items,
    r2i32 Rect
) {
    i32 RowHeight = (i32) FLAP_RASTER_ROW_HEIGHT;
    u32 LabelPixel = FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_LABEL);
    r2i32 Row = Rng(Rect.X0, Rect.Y0, Rect.X1, Rect.Y0 + RowHeight);
    u64 Position = ArenaGetPosition(MemPool);
    u64 LineCount = 0;

    for (u32 Index = 0; Index < P->EmitCount; ++Index) {
        if (P->Emits[Index].DisplayKind == TOKEN_KIND_FLAG) {
            LineCount += Items[Index].IsMissing
                ? 1
                : 1 + Items[Index].Flag.Count;
        }
    }

    for (u64 Line = 0; Line < LineCount && Row.Y1 <= Rect.Y1; ++Line) {
        FLAPRasterTabText(
            Image,
            Font,
            Row,
            FLAPFlagLine(MemPool, P, Items, Line),
            LabelPixel,
            FALSE
        );
        Row.Y0 += RowHeight;
        Row.Y1 += RowHeight;
        ArenaPopTo(MemPool, Position);
    }
}

// NOTE(nc): one analysis in its rect of the tab, as FLAPAnalysisUI has
//         : it: the row of its title, the lines of its writes, and then
//         : its graph, or its table, or the list of its flags. the graph
//         : is all the curves of the program. the text is drawn in an
//         : image of the size of the rect, so it is cut at its edges.
//         : the result is FALSE when a column of the graph is not ready.
INTERNAL b32
FLAPRasterTabAnalysis(
    Arena* MemPool,
    FLAPRasterOptions const* Options,
    FLAPRasterImage* Tab,
    Access* Acc,
    FLIKey Flight,
    FLIParsed* FLI,
    FLVUnit const* Unit,
    u32 NodeIndex,
    FLVRenderItem* Items,
    r2i32 Rect
) {
    b32 Result = TRUE;
    FLVLayoutNode const* Node = &Unit->Lowered.Layout[NodeIndex];
    FLVProgram const* P = &Unit->Lowered.Program[Node->AnalysisIndex];
    FLAPRasterFont const* Font = Options->Font;
    i32 Width = Rect.X1 - Rect.X0;
    i32 Height = Rect.Y1 - Rect.Y0;
    i32 RowHeight = (i32) FLAP_RASTER_ROW_HEIGHT;

    if (Width <= 0 || Height <= 0)
        return Result;

    u64 Position = ArenaGetPosition(MemPool);
    FLAPRasterImage Cell = FLAPRasterImageAlloc(
        MemPool,
        (u32) Width,
        (u32) Height
    );
    r2i32 Body = Rng(0, RowHeight, Width, Height);
    u32 LabelPixel = FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_LABEL);
    Str8 Title = Unit->LayoutNames[NodeIndex];
    u32 TableEmit = U32_MAX;
    u32 FlagCount = 0;
    u32 CurveCount = 0;

    if (!Title.Size)
        Title = ArenaPushStrFmt(MemPool, "%u", Node->Ordinal);

    for (u32 Index = 0; Index < P->EmitCount; ++Index) {
        u8 Kind = P->Emits[Index].DisplayKind;

        if (
            Kind == TOKEN_KIND_TABLE &&
            TableEmit == U32_MAX &&
            !Items[Index].IsMissing &&
            Items[Index].Kind == FLV_RENDER_KIND_TABLE
        ) {
            TableEmit = Index;
        }

        if (Kind == TOKEN_KIND_FLAG)
            ++FlagCount;

        if (FLAPGraphEmitIsCurve(P, Items, Index))
            ++CurveCount;
    }

    FLAPRasterFill(
        &Cell,
        Rng(0, 0, Width, Height),
        FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_BACKGROUND)
    );
    FLAPRasterFill(
        &Cell,
        Rng(0, 0, Width, RowHeight),
        FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_PLOT)
    );

    if (Font) {
        FLAPRasterTabText(
            &Cell,
            Font,
            Rng(0, 0, Width, RowHeight),
            Title,
            LabelPixel,
            FALSE
        );
    }

    // NOTE(nc): the lines of the writes, above what the analysis shows.
    //         : a write that did not run has no line.
    for (u32 Index = 0; Font && Index < P->EmitCount; ++Index) {
        if (
            P->Emits[Index].DisplayKind != TOKEN_KIND_WRITE ||
            Items[Index].IsMissing ||
            Items[Index].Kind != FLV_RENDER_KIND_TEXT
        ) {
            continue;
        }

        Str8 Text = Items[Index].Text;

        for (u64 Start = 0; Start <= Text.Size; ) {
            u64 End = Start;

            for ( ; End < Text.Size && Text.Str[End] != '\n'; ++End);

            // NOTE(nc): no room for more lines
            if (Body.Y1 - Body.Y0 < 2 * RowHeight)
                break;

            FLAPRasterTabText(
                &Cell,
                Font,
                Rng(0, Body.Y0, Width, Body.Y0 + RowHeight),
                StrSub(Text, Rng(Start, End)),
                LabelPixel,
                FALSE
            );
            Body.Y0 += RowHeight;
            Start = End + 1;
        }
    }

    if (CurveCount) {
        FLAPRasterTabBlit(Tab, &Cell, Vec(Rect.X0, Rect.Y0));

        if (Body.Y1 > Body.Y0) {
            FLAPRasterCanvas Canvas = FLAPRasterCanvasAlloc(
                MemPool,
                (u32) Width,
                (u32) (Body.Y1 - Body.Y0)
            );

            Result = FLAPRasterGraphImage(
                MemPool,
                Options,
                &Canvas,
                Acc,
                Flight,
                FLI,
                P,
                Items,
                0,
                P->EmitCount
            );
            FLAPRasterTabBlit(
                Tab,
                &Canvas.Image,
                Vec(Rect.X0, Rect.Y0 + Body.Y0)
            );
        }
    } else {
        if (Font && TableEmit != U32_MAX) {
            FLAPRasterTabTable(
                MemPool,
                &Cell,
                Font,
                Acc,
                Flight,
                FLI,
                P,
                Items,
                TableEmit,
                Body
            );
        } else if (Font && FlagCount) {
            FLAPRasterTabFlagList(MemPool, &Cell, Font, P, Items, Body);
        }

        FLAPRasterTabBlit(Tab, &Cell, Vec(Rect.X0, Rect.Y0));
    }

    ArenaPopTo(MemPool, Position);

    return Result;
}
