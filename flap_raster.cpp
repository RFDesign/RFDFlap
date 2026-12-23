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

INTERNAL void
FLAPRasterText(
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    v2f32 Position,
    Str8 String,
    u32 Pixel
) {
    if (!(AbsF32(Position.X) < 1.0e6f && AbsF32(Position.Y) < 1.0e6f))
        return;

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

        if (ModesCount > 1) {
            Data->Modes = ModeTable + 1;
            Data->ModesCount = (u32) (ModesCount - 1);
        }

        Data->ModeColours = ModeColours;
    }
}

INTERNAL u32
FLAPRasterGraphLegend(
    FLAPRasterImage* Image,
    FLAPRasterFont const* Font,
    FLAPGraphDrawData const* Data,
    u32 Width
) {
    f32 FontSize = Font->Size;
    f32 LegendX = FontSize;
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
    Data->Clock = Options->Clock;
    Data->LabelColour = FLAPRasterVecFromColour(FLAP_RASTER_COLOUR_LABEL);
    Fit.Min = U64_MAX;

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

        if (Curve->TimeRangeUSecs.Min < Curve->TimeRangeUSecs.Max) {
            Fit.Min = MIN(Fit.Min, Curve->TimeRangeUSecs.Min);
            Fit.Max = MAX(Fit.Max, Curve->TimeRangeUSecs.Max);
        }
    }

    Data->PlotX = Gutter;
    Data->Width = (Width > Gutters)
        ? Width - Gutters
        : 0;

    if (Fit.Min < Fit.Max)
        Data->TimeRangeUSecs = Fit;

    if (Options->TimeRangeUSecs.Min < Options->TimeRangeUSecs.Max)
        Data->TimeRangeUSecs = Options->TimeRangeUSecs;

    u64 Step = FLAPGraphStepFromSpan(
        Length(Data->TimeRangeUSecs),
        Data->Width * Metrics.ColumnsPerUnit
    );
    r1u64 View = FLAPGraphViewFromTimeRange(Data->TimeRangeUSecs, Step);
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

    u32 LegendRows = Options->Font
        ? FLAPRasterGraphLegend(NULL, Options->Font, Data, Width)
        : 1;
    u32 Rows = (LegendRows + 1) * RowHeight;

    Data->PlotY = LegendRows * RowHeight;
    Data->Height = (Height > Rows)
        ? Height - Rows
        : 0;

    for (u32 Axis = 0; Options->Hold && Axis < 2; ++Axis) {
        if (Options->Hold->HasRange[Axis]) {
            Data->ValueRanges[Axis] = Options->Hold->ValueRanges[Axis];
            Data->HasRange[Axis] = TRUE;
        }
    }

    return Result;
}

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
        f32 Extent = Range.Max - Range.Min;

        if (!(Extent > 0.0f) || Extent * 0.0f != 0.0f)
            continue;
        f32 ValueStep = FLAPGraphTickStep(
            Extent,
            MAX(
                (u32) ((f32) Data->Height / MAX(Metrics.ValueTick, 1.0f)),
                (u32) 2
            )
        );

        Result.ValueSteps[Axis] = ValueStep;
        Result.ValueFirsts[Axis] = CeilF32(Range.Min / ValueStep);
    }

    if (Data->StepUSecs && Span && Data->Width) {
        FLAPGraphClock const* Clock = Data->Clock;
        b32 IsLocal = (Clock && Clock->Has);
        u32 MaxTicks = MAX(
            (u32) ((f32) Data->Width / MAX(Metrics.TimeTick, 1.0f)),
            (u32) 1
        );
        u64 TickUSecs = FLAPGraphTickUSecs(Span, MaxTicks, IsLocal);
        u64 Phase = IsLocal
            ? (TickUSecs - (Clock->LocalStartUSecs % TickUSecs)) % TickUSecs
            : 0;
        u64 First = ViewRange.Min - (ViewRange.Min % TickUSecs) + Phase;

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
                    Data->Clock,
                    TimeUSecs,
                    Ticks->TimeDigits,
                    FALSE
                ),
                LabelPixel
            );
        }
    }
}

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

INTERNAL FLAPRasterImage
FLAPRasterMapImage(
    Arena* MemPool,
    FLAPRasterFont const* Font,
    FLAPMapDrawData const* Data
) {
    readonly local u32 Weights[2][4] = {
        { 
            0, 
            6, 
            3, 
            0 
        },
        { 
            0, 
            6, 
            2, 
            4 
        }
    };
    FLAPGraphDrawData Legend = {};
    u32 Rows = 0;

    Legend.Labels = Data->Labels;
    Legend.LabelsCount = Data->LabelsCount;

    if (Font && Data->LabelsCount)
        Rows = FLAPRasterGraphLegend(NULL, Font, &Legend, Data->Width);

    i32 Top = (i32) (Rows * (u32) FLAP_RASTER_ROW_HEIGHT);
    i32 Width = (i32) Data->Width;
    i32 Height = (i32) Data->Height;
    FLAPRasterCanvas Canvas = FLAPRasterCanvasAlloc(
        MemPool,
        Data->Width,
        Data->Height + (u32) Top
    );
    FLAPRasterImage* Image = &Canvas.Image;
    FLAPRasterMask* Mask = &Canvas.Mask;
    f32 Radius = 0.5f * Data->LineWidth;

    Mask->Height = Data->Height;
    FLAPRasterFill(
        Image,
        Rng(0, 0, Width, Top + Height),
        FLAPGraphMinimapPixel(Data->PlateColour)
    );

    if (Rows)
        FLAPRasterGraphLegend(Image, Font, &Legend, Data->Width);

    for (u64 Index = 0; Index < Data->ImagesCount; ++Index) {
        FLAPMapImage Walk = Data->Images[Index];
        FLAPMapImage const* Tile = &Walk;
        u64 Position = ArenaGetPosition(MemPool);
        Str8 Blocks = {};

        for (u32 Up = 0; ; ++Up) {
            Blocks = ReadFileContents(
                MemPool,
                ArenaPushStrFmt(
                    MemPool,
                    "%S/%S.bc1",
                    PRINT_STR(FLAP_MAP_SHARED->CachePath),
                    PRINT_STR(FLAPMapTileName(MemPool, &Walk.Key))
                )
            );

            if (
                Blocks.Size == FLAP_MAP_TILE_BYTES ||
                Up == FLAP_MAP_TILE_PARENTS ||
                !Walk.Key.Level
            ) {
                break;
            }

            FLAPMapTileParent(&Walk);
        }
        r2i32 Dst = Intersect(
            Rng(
                (i32) Tile->Dst.X0,
                (i32) Tile->Dst.Y0,
                (i32) Tile->Dst.X1,
                (i32) Tile->Dst.Y1
            ),
            Rng(0, 0, Width, Height)
        );
        f32 ScaleX = (
            (Tile->Src.X1 - Tile->Src.X0) / (Tile->Dst.X1 - Tile->Dst.X0)
        );
        f32 ScaleY = (
            (Tile->Src.Y1 - Tile->Src.Y0) / (Tile->Dst.Y1 - Tile->Dst.Y0)
        );

        for (
            i32 Y = Dst.Y0;
            Blocks.Size == FLAP_MAP_TILE_BYTES && Y < Dst.Y1;
            ++Y
        ) {
            u32 V = MIN(
                (u32) (
                    Tile->Src.Y0 + ((f32) Y + 0.5f - Tile->Dst.Y0) * ScaleY
                ),
                (u32) (FLAP_MAP_TILE_SIZE - 1)
            );
            u32* Row = Image->Pixels + (u64) (Top + Y) * Image->Width;

            for (i32 X = Dst.X0; X < Dst.X1; ++X) {
                u32 U = MIN(
                    (u32) (
                        Tile->Src.X0 + ((f32) X + 0.5f - Tile->Dst.X0) * ScaleX
                    ),
                    (u32) (FLAP_MAP_TILE_SIZE - 1)
                );
                u8 const* Block = Blocks.Str + 8 * (
                    (u64) (V / 4) * (FLAP_MAP_TILE_SIZE / 4) + U / 4
                );
                u32 C0 = (u32) Block[0] | ((u32) Block[1] << 8);
                u32 C1 = (u32) Block[2] | ((u32) Block[3] << 8);
                u32 Code = (Block[4 + (V & 3)] >> (2 * (U & 3))) & 3;
                u32 W = Weights[C0 > C1][Code];
                u32 Pixel = 0xFF000000;

                if (C0 > C1 || Code != 3) {
                    u32 Red = (
                        (C0 >> 11) * (6 - W) + (C1 >> 11) * W
                    ) * 255 / (31 * 6);
                    u32 Green = (
                        ((C0 >> 5) & 63) * (6 - W) + ((C1 >> 5) & 63) * W
                    ) * 255 / (63 * 6);
                    u32 Blue = (
                        (C0 & 31) * (6 - W) + (C1 & 31) * W
                    ) * 255 / (31 * 6);

                    Pixel |= Red | (Green << 8) | (Blue << 16);
                }

                Row[X] = Pixel;
            }
        }

        ArenaPopTo(MemPool, Position);
    }

    FLAPRasterMaskClear(Mask);

    for (u64 Index = 0; Index < Data->LegsCount; ++Index) {
        FLAPRasterLine(
            Mask,
            Data->Legs[Index].From,
            Data->Legs[Index].To,
            Radius
        );
    }

    for (u64 Index = 0; Index < Data->WaypointsCount; ++Index) {
        FLAPRasterDisc(
            Mask,
            Data->Waypoints[Index],
            Data->WaypointRadius
        );
    }

    FLAPRasterBlendMask(
        Image,
        Mask,
        Vec(0, Top),
        FLAPGraphMinimapPixel(Data->MissionColour)
    );

    for (u32 Flag = Data->FlagsCount; Data->SegmentFlags && Flag--; ) {
        FLAPRasterMaskClear(Mask);

        for (u64 Index = 0; Index < Data->SegmentsCount; ++Index) {
            if (!(Data->SegmentFlags[Index] & (1 << Flag)))
                continue;

            FLAPRasterLine(
                Mask,
                Data->Segments[Index].From,
                Data->Segments[Index].To,
                Radius * (3.0f + 2.0f * (f32) Flag)
            );
        }

        FLAPRasterBlendMask(
            Image,
            Mask,
            Vec(0, Top),
            FLAPGraphMinimapPixel(Data->FlagColours[Flag])
        );
    }

    u32 Passes = Data->SegmentModes
        ? FLAP_GRAPH_MODE_COLOURS
        : 1;

    for (u32 Pass = 0; Pass < Passes; ++Pass) {
        FLAPRasterMaskClear(Mask);

        for (u64 Index = 0; Index < Data->SegmentsCount; ++Index) {
            if (Data->SegmentModes && Data->SegmentModes[Index] != Pass)
                continue;

            FLAPRasterLine(
                Mask,
                Data->Segments[Index].From,
                Data->Segments[Index].To,
                Radius
            );
        }

        FLAPRasterBlendMask(
            Image,
            Mask,
            Vec(0, Top),
            FLAPGraphMinimapPixel(
                Data->SegmentModes
                    ? Data->ModeColours[Pass]
                    : Data->Colour
            )
        );
    }

    r2i32 Last = {};

    for (u64 Index = 0; Font && Index < Data->WaypointsCount; ++Index) {
        Str8 String = ArenaPushStrFmt(
            MemPool,
            "%u",
            Data->WaypointNumbers[Index]
        );
        i32 Pad = (i32) (0.25f * Font->Size);
        i32 X = (i32) (
            Data->Waypoints[Index].X +
            Data->WaypointRadius +
            Data->LineWidth +
            0.5f * Font->Size
        );
        i32 Y = Top + (i32) (Data->Waypoints[Index].Y - 0.5f * Font->Size);
        r2i32 Plate = Rng(
            X - Pad,
            Y - (i32) CeilF32(Font->Descent),
            X + (i32) CeilF32(FLAPRasterTextWidth(Font, String)) + Pad,
            Y + (i32) CeilF32(Font->Ascent)
        );

        if (
            Plate.Y0 < Top ||
            (
                Plate.X0 < Last.X1 &&
                Plate.X1 > Last.X0 &&
                Plate.Y0 < Last.Y1 &&
                Plate.Y1 > Last.Y0
            )
        ) {
            continue;
        }

        FLAPRasterBlend(
            Image,
            Plate,
            FLAPGraphMinimapPixel(Data->PlateColour),
            Data->PlateColour.W
        );
        FLAPRasterText(
            Image,
            Font,
            Vec((f32) X, (f32) Y),
            String,
            FLAPGraphMinimapPixel(Data->LabelColour)
        );
        Last = Plate;
    }

    return Canvas.Image;
}

INTERNAL FLAPRasterImage
FLAPRasterMapFromEmit(
    Arena* MemPool,
    FLAPRasterOptions const* Options,
    Access* Acc,
    FLIKey Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 Emit,
    v2i32 Size
) {
    FLAPMapParams Params = {};
    FLAPMapDrawData Data = {};
    FLAPMapState State = {};
    FLAPGraphDrawData Legend = {};
    FLAPGraphMetrics Metrics = FLAPGraphMetricsFromFontSize(
        FLAP_RASTER_FONT_SIZE
    );
    v4f32 Colours[FLAP_GRAPH_MODE_COLOURS] = {};
    u32 Top = 0;

    for (u32 Index = 0; Index < FLAP_GRAPH_MODE_COLOURS; ++Index) {
        Colours[Index] = FLAPRasterVecFromColour(
            FLAP_RASTER_CURVE_COLOUR_TABLE[Index % FLAP_RASTER_CURVE_COLOURS]
        );
    }

    Params.MemPool = MemPool;
    Params.Acc = Acc;
    Params.FLI = FLI;
    Params.Program = P;
    Params.Items = Items;
    Params.Map = &Items[Emit].Map;
    Params.TimeRangeUSecs = (
        Options->TimeRangeUSecs.Min < Options->TimeRangeUSecs.Max
    )
        ? Options->TimeRangeUSecs
        : Rng((u64) 0, U64_MAX);
    Params.State = &State;
    Params.Colours = Colours;
    Params.Flight = Flight;
    Params.LineWidth = Metrics.LineWidth;

    if (Options->HasFlags)
        Params.Settings |= (1 << FLAP_GRAPH_SETTING_KIND_SHOW_FLAGS);

    if (Options->HasModes)
        Params.Settings |= (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MODES);

    FLAPMapLegend(&Params, &Data);
    Legend.Labels = Data.Labels;
    Legend.LabelsCount = Data.LabelsCount;

    if (Options->Font && Data.LabelsCount) {
        Top = (u32) FLAP_RASTER_ROW_HEIGHT * FLAPRasterGraphLegend(
            NULL,
            Options->Font,
            &Legend,
            (u32) Size.X
        );
    }

    if (Top >= (u32) Size.Y) {
        Data.LabelsCount = 0;
        Top = 0;
    }

    Data.Width = (u32) Size.X;
    Data.Height = (u32) Size.Y - Top;
    Data.Colour = Colours[0];
    Data.LabelColour = FLAPRasterVecFromColour(FLAP_RASTER_COLOUR_LABEL);
    Data.MissionColour = Data.LabelColour;
    Data.PlateColour = FLAPRasterVecFromColour(FLAP_RASTER_COLOUR_BACKGROUND);
    Data.PlateColour.W = 0.75f;
    Data.LineWidth = Metrics.LineWidth;
    Data.WaypointRadius = 3.0f * Metrics.LineWidth;

    r2f32 Local = Rng(0.0f, 0.0f, (f32) Data.Width, (f32) Data.Height);

    FLAPMapTrack(&Params, &Data, Local);
    FLAPMapMission(&Params, &Data, Local);

    if (Options->HasTiles)
        FLAPMapTiles(&Params, &Data, Local);

    if (Options->TileRing)
        FLAPMapTilesFetch(MemPool, Options->TileRing, &Data);

    if (Data.ImagesCount)
        Data.MissionColour = Vec(0.0f, 0.0f, 0.0f, 1.0f);

    FLAPRasterImage Result = FLAPRasterMapImage(
        MemPool,
        Options->Font,
        &Data
    );

    return Result;
}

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

INTERNAL void
FLAPRasterTabTable(
    Arena* MemPool,
    FLAPRasterImage* Image,
    FLAPRasterOptions const* Options,
    Access* Acc,
    FLIKey Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 HeadEmit,
    r2i32 Rect
) {
    FLAPRasterFont const* Font = Options->Font;
    FLAPTableParams Params = {};
    FLAPTableCtx Ctx = {};
    i32 RowHeight = (i32) FLAP_RASTER_ROW_HEIGHT;
    i32 StripWidth = (i32) (0.25f * FLAP_RASTER_FONT_SIZE);
    u32 LabelPixel = FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_LABEL);

    Params.Acc = Acc;
    Params.FLI = FLI;
    Params.Program = P;
    Params.Items = Items;
    Params.Clock = Options->Clock;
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
            !Column || !FLAPScalarKindIsChar(Table->Columns[Column - 1].Kind)
        );
    }

    u64 RowPosition = ArenaGetPosition(MemPool);

    for (u64 Index = 0; Index < Table->RowCount; ++Index) {
        u64 TimeUSecs = 0;

        Row.Y0 += RowHeight;
        Row.Y1 += RowHeight;

        if (Row.Y1 > Rect.Y1)
            break;

        FLAPExportTableRow(MemPool, &Ctx, Index, Cells, &TimeUSecs);

        i32 StripX = Row.X0;

        for (
            u64 Bits = FLAPTimeIsFlagged(&Ctx, TimeUSecs);
            Bits;
            Bits &= Bits - 1, StripX += StripWidth
        ) {
            FLAPRasterFill(
                Image,
                Rng(StripX, Row.Y0, StripX + StripWidth, Row.Y1),
                FLAPRasterPixelFromColour(
                    FLAP_RASTER_CURVE_COLOUR_TABLE[
                        (FLAP_RASTER_CURVE_COLOURS - 1) -
                        (Ctz64(Bits) % FLAP_RASTER_CURVE_COLOURS)
                    ]
                )
            );
        }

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

INTERNAL void
FLAPRasterTabFlagList(
    Arena* MemPool,
    FLAPRasterImage* Image,
    FLAPRasterOptions const* Options,
    FLVProgram const* P,
    FLVRenderItem* Items,
    r2i32 Rect
) {
    FLAPRasterFont const* Font = Options->Font;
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
            FLAPFlagLine(MemPool, Options->Clock, P, Items, Line),
            LabelPixel,
            FALSE
        );
        Row.Y0 += RowHeight;
        Row.Y1 += RowHeight;
        ArenaPopTo(MemPool, Position);
    }
}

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
    u32 MapEmit = U32_MAX;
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

        if (
            Kind == TOKEN_KIND_MAP &&
            MapEmit == U32_MAX &&
            !Items[Index].IsMissing &&
            Items[Index].Kind == FLV_RENDER_KIND_MAP
        ) {
            MapEmit = Index;
        }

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

    if (CurveCount || MapEmit != U32_MAX) {
        r2i32 GraphBody = Body;
        r2i32 MapBody = Body;

        if (CurveCount && MapEmit != U32_MAX) {
            MapBody.Y0 = (Body.Y0 + Body.Y1) / 2;
            GraphBody.Y1 = MapBody.Y0;
        }

        FLAPRasterTabBlit(Tab, &Cell, Vec(Rect.X0, Rect.Y0));

        if (CurveCount && GraphBody.Y1 > GraphBody.Y0) {
            FLAPRasterCanvas Canvas = FLAPRasterCanvasAlloc(
                MemPool,
                (u32) Width,
                (u32) (GraphBody.Y1 - GraphBody.Y0)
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
                Vec(Rect.X0, Rect.Y0 + GraphBody.Y0)
            );
        }

        if (MapEmit != U32_MAX && MapBody.Y1 > MapBody.Y0) {
            FLAPRasterImage Map = FLAPRasterMapFromEmit(
                MemPool,
                Options,
                Acc,
                Flight,
                FLI,
                P,
                Items,
                MapEmit,
                Vec(Width, MapBody.Y1 - MapBody.Y0)
            );

            FLAPRasterTabBlit(
                Tab,
                &Map,
                Vec(Rect.X0, Rect.Y0 + MapBody.Y0)
            );
        }
    } else {
        if (Font && TableEmit != U32_MAX) {
            FLAPRasterTabTable(
                MemPool,
                &Cell,
                Options,
                Acc,
                Flight,
                FLI,
                P,
                Items,
                TableEmit,
                Body
            );
        } else if (Font && FlagCount) {
            FLAPRasterTabFlagList(MemPool, &Cell, Options, P, Items, Body);
        }

        FLAPRasterTabBlit(Tab, &Cell, Vec(Rect.X0, Rect.Y0));
    }

    ArenaPopTo(MemPool, Position);

    return Result;
}
