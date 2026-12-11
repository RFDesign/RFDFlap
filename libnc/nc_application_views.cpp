#include "nc_application.h"
#include "nc_application_views.h"
#include "nc_ui.h"
#include "nc_file.h"
#include "nc_ui_components.h"
#include "nc_file_stream.h"
#include "nc_arena.h"
#include "nc_draw.h"
#include "nc_log.h"
#include "nc_memory_map.h"
#include "nc_text.h"
#include "nc_edit.h"

#include "flv_lexer.h"

AppCodeSliceSignal
AppCodeSlice(
    AppCodeSliceParams* Params,
    u64* Cursor,
    u64* Mark,
    i64* PreferredColumn,
    Str8 String
) {
    AppCodeSliceSignal Result = {};
    TempArena Scratch = GetScratch(NULL, 0);
    b32 IsFocused = UIIsFocusActive();
    u64 LineCount = (u64) Length(Params->LineNumberRange) + 1;
    f32 LinesHeightPX = Params->LineHeightPX * (f32) LineCount;
    f32 LineNumberPaddingPX = UIHeadFontSize();
    b32 DoScopeLines = AppSettingFromNameB32("cursor_scope_lines"_s8);
    b32 DoScopeEndAnnotations = AppSettingFromNameB32(
        "cursor_scope_end_annotations"_s8
    );
    b32 DoCursorTrail = (
        AppSettingFromNameB32("animations"_s8) &&
        AppSettingFromNameB32("cursor_trail"_s8)
    );
    v4f32 PopColour = {};
    v4f32 HighlightColour = {};

    UITag("pop"_s8) {
        PopColour = UIColourFromName("background"_s8);
    }

    UITag("focus"_s8) {
        HighlightColour = UIColourFromName("border"_s8);
    }

    UISetNextChildLayoutAxis(AXIS_2D_X);
    UISetNextPreferredWidth(UI_PX(Params->LineTextMaxWidthPX, 1.0f));
    UISetNextPreferredHeight(UI_SUM_OF_CHILDREN(1.0f));

    UIBox* TopContainerBox = UIBuildBoxFromStr(
        UI_BOX_KIND_DISABLE_FOCUS_EFFECTS | UI_BOX_KIND_DRAW_BORDER,
        String
    );

    if (Params->Flags & APP_CODE_SLICE_FLAG_LINE_NUMBERS) {
        UIParent(TopContainerBox) {
            UIFocus(UI_FOCUS_KIND_OFF) {
                UITag("floating"_s8) {
                    UISetNextFixedX(FloorF32(Params->MarginFloatOffsetPX));
                    UISetNextPreferredWidth(
                        UI_PX(Params->LineNumberWidthPX, 1.0f)
                    );
                    UISetNextPreferredHeight(UI_PX(LinesHeightPX, 1.0f));
                    UISetNextFlags(UI_BOX_KIND_DRAW_SIDE_RIGHT);

                    UIColumn() {
                        UIPreferredHeight(UI_PX(Params->LineHeightPX, 1.0f)) {
                            AppFont(APP_FONT_SLOT_CODE) {
                                UIFontSize(Params->FontSize) {
                                    UICornerRadius(0.0f) {
                                        for (
                                            u64 LineIndex = 0;
                                            LineIndex < LineCount;
                                            ++LineIndex
                                        ) {
                                            r1u64 LineRange = Params->LineRanges[LineIndex];
                                            b32 LineIsSelected = (
                                                (
                                                    MIN(*Cursor, *Mark) < LineRange.Max &&
                                                    MAX(*Cursor, *Mark) > LineRange.Min
                                                ) ||
                                                (
                                                    LineRange.Min <= *Cursor &&
                                                    *Cursor <= LineRange.Max
                                                )
                                            );

                                            UITag(LineIsSelected ? ""_s8 : "weak"_s8) {
                                                UIBuildBoxFromStrFmt(
                                                    UI_BOX_KIND_DRAW_TEXT,
                                                    "%lld##line_num",
                                                    Params->LineNumberRange.Min + (i64) LineIndex
                                                );
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    UIParent(TopContainerBox) {
        UITag("floating"_s8) {
            UISetNextPreferredWidth(UI_PX(Params->LineNumberWidthPX, 1.0f));
            UISetNextPreferredHeight(UI_PX(LinesHeightPX, 1.0f));
            UISetNextFixedX(FloorF32(Params->MarginFloatOffsetPX));
            UIBuildBoxFromKey(
                (
                    UI_BOX_KIND_DRAW_BACKGROUND_BLUR |
                    UI_BOX_KIND_DRAW_BACKGROUND |
                    UI_BOX_KIND_DRAW_DROP_SHADOW
                ),
                EMPTY_UI_KEY_VALUE
            );
        }
    }

    UIBox* TextContainerBox = EMPTY_UI_BOX_VALUE;

    UIParent(TopContainerBox) {
        UIFocus(UI_FOCUS_KIND_OFF) {
            UISetNextHoverCursor(CURSOR_KIND_I_BAR);
            UISetNextPreferredWidth(UI_PERCENT(1.0f, 0.0f));
            UISetNextPreferredHeight(UI_PX(LinesHeightPX, 1.0f));
            TextContainerBox = UIBuildBoxFromStr(
                UI_BOX_KIND_CLICKABLE * !!(
                    Params->Flags & APP_CODE_SLICE_FLAG_CLICKABLE
                ),
                "text_container"_s8
            );
        }
    }

    v2f32 Mouse = UIMouse();
    u64 MouseLineIndex = (u64) CLAMP(
        (i64) 0,
        (i64) ((Mouse.Y - TextContainerBox->Rect.Y0) / Params->LineHeightPX),
        (i64) LineCount - 1
    );
    r1u64 MouseLineRange = Params->LineRanges[MouseLineIndex];
    Str8 MouseLineText = Params->LineText[MouseLineIndex];
    TokenArray* MouseLineTokens = &Params->LineTokens[MouseLineIndex];
    u64 MouseOffset = MouseLineRange.Min + FontCharPositionFromTagSizeString(
        Params->Font,
        Params->FontSize,
        0.0f,
        Params->TabSize,
        MouseLineText,
        (
            Mouse.X -
            TextContainerBox->Rect.X0 -
            Params->LineNumberWidthPX -
            LineNumberPaddingPX
        )
    );

    MouseOffset = CLAMP(
        Params->LineRanges[0].Min,
        MouseOffset,
        Params->LineRanges[LineCount - 1].Max
    );
    Result.MouseOffset = MouseOffset;

    r1u64 MouseTokenRange = Rng(MouseOffset, MouseOffset);

    for (u32 Index = 0; Index < MouseLineTokens->TokensCount; ++Index) {
        Token* Tok = &MouseLineTokens->Tokens[Index];
        u64 TokenMin = Tok->Offset;
        u64 TokenMax = TokenMin + Tok->Count;

        if (TokenMin <= MouseOffset && MouseOffset < TokenMax) {
            MouseTokenRange = Rng(
                MAX(TokenMin, MouseLineRange.Min),
                MIN(TokenMax, MouseLineRange.Max)
            );
            break;
        }
    }

    b32 SearchQueryInvalidated = FALSE;
    UISignal TextContainerSig = UISignalFromBox(TextContainerBox);

    {
        r1u64 MouseDragRange = Rng(MouseOffset, MouseOffset);

        if (TextContainerSig.Kind & UI_SIGNAL_KIND_LEFT_TRIPLE_DRAGGING)
            MouseDragRange = MouseLineRange;
        else if (TextContainerSig.Kind & UI_SIGNAL_KIND_LEFT_DOUBLE_DRAGGING)
            MouseDragRange = MouseTokenRange;

        if (UI_DRAGGING(TextContainerSig)) {
            if (UI_PRESSED(TextContainerSig)) {
                *Cursor = MouseDragRange.Max;
                *Mark = MouseDragRange.Min;
            }

            *Cursor = (MouseOffset < *Mark)
                ? MouseDragRange.Min
                : MouseDragRange.Max;
            *PreferredColumn = (i64) (*Cursor - MouseLineRange.Min);
        }

        if (UI_DRAGGING(TextContainerSig) || UI_RELEASED(TextContainerSig))
            SearchQueryInvalidated = TRUE;

        if (UI_RIGHT_CLICKED(TextContainerSig)) {
            if (*Cursor == *Mark) {
                *Cursor = MouseOffset;
                *Mark = MouseOffset;
            }

            AppCmd(APP_COMMAND_KIND_FOCUS_PANEL);
            AppCmd(
                APP_COMMAND_KIND_PUSH_QUERY,
                __Registers.Expression = ArenaPushStrFmt(
                    UIBuildMemPool(),
                    "query:config.$%llx",
                    Registers()->View
                ),
                __Registers.DoImplicitRoot = TRUE,
                __Registers.DoLister = TRUE,
                __Registers.DoSmall = TRUE,
                __Registers.ActivateWithSingleClick = TRUE,
                __Registers.UI = UIGetSelectedState()->Root->Key,
                __Registers.OffsetPX = UIMouse(),
                __Registers.Cursor = *Cursor,
                __Registers.Mark = *Mark
            );
        }

        Result.Base = TextContainerSig;
    }

    TEXTScopeNode* CursorScopeNode = TEXTScopeNodeFromInfoOffset(
        Params->TextInfo,
        *Cursor
    );

    if (DoScopeLines && CursorScopeNode != EMPTY_TEXT_SCOPE_NODE_VALUE) {
        f32 ScopeLineThickness = MAX(Params->FontSize * 0.1f, 1.0f);
        DBucket* Bucket = DBucketAlloc();

        DBucketScope(Bucket) {
            Token* Tokens = Params->TextInfo->Tokens.Tokens;
            v2f32 TextBasePosition = Vec(
                (
                    TextContainerBox->Rect.X0 +
                    Params->LineNumberWidthPX +
                    LineNumberPaddingPX
                ),
                TextContainerBox->Rect.Y0
            );
            f32 AncestorChainDepth = 0.0f;

            for (
                TEXTScopeNode* Scope = CursorScopeNode;
                Scope != EMPTY_TEXT_SCOPE_NODE_VALUE;
                Scope = TEXTScopeNodeFromInfoNumber(
                    Params->TextInfo,
                    Scope->ParentNumber
                ),
                AncestorChainDepth += 1.0f
            ) {
                v4f32 ScopeLineColour = HighlightColour;
                f32 ScopeLineColourTarget = MAX(
                    0.2f,
                    HighlightColour.W * (1.0f - AncestorChainDepth / 6.0f)
                );
                f32 ScopeLineColourT = UIAnimate(
                    UIKeyFromStrFmt(
                        TextContainerBox->Key,
                        "###scope_depth_%llx_%llx",
                        Scope->TokenIndexRange.Min,
                        Scope->TokenIndexRange.Max
                    ),
                    ScopeLineColourTarget,
                    __Params.Rate = APP_STATE->MenuAnimationRateSlow
                );
                f32 T = UIAnimate(
                    UIKeyFromStrFmt(
                        TextContainerBox->Key,
                        "###scope_%llx_%llx",
                        Scope->TokenIndexRange.Min,
                        Scope->TokenIndexRange.Max
                    ),
                    1.0f,
                    __Params.Rate = APP_STATE->CatchAllAnimationRate
                );
                r1u64 OffsetRange = Rng(
                    (u64) Tokens[Scope->TokenIndexRange.Min].Offset,
                    (u64) Tokens[Scope->TokenIndexRange.Max].Offset
                );
                TextPoint MinPoint = TEXTTextPointFromOffset(
                    Params->TextInfo,
                    Params->Patches,
                    OffsetRange.Min
                );
                TextPoint MaxPoint = TEXTTextPointFromOffset(
                    Params->TextInfo,
                    Params->Patches,
                    OffsetRange.Max
                );

                ScopeLineColour.W = ScopeLineColourT * 0.5f;

                if (
                    MinPoint.Line == MaxPoint.Line &&
                    InRange(Params->LineNumberRange, MinPoint.Line)
                ) {
                    u64 LineIndex = (u64) (
                        MinPoint.Line - Params->LineNumberRange.Min
                    );
                    Str8 LineString = Params->LineText[LineIndex];
                    u64 LineMin = Params->LineRanges[LineIndex].Min;
                    f32 X0 = FontDimensionsFromTagSizeString(
                        Params->Font,
                        Params->FontSize,
                        0.0f,
                        Params->TabSize,
                        StrPrefix(LineString, OffsetRange.Min - LineMin)
                    ).X;
                    f32 X1 = FontDimensionsFromTagSizeString(
                        Params->Font,
                        Params->FontSize,
                        0.0f,
                        Params->TabSize,
                        StrPrefix(LineString, OffsetRange.Max + 1 - LineMin)
                    ).X;
                    f32 LineY = (f32) LineIndex * Params->LineHeightPX;
                    r2f32 UnderlineRect = Rng(
                        TextBasePosition.X + X0,
                        TextBasePosition.Y + LineY + Params->LineHeightPX * 0.5f,
                        TextBasePosition.X + X1 + 1.0f,
                        (
                            TextBasePosition.Y +
                            LineY +
                            Params->LineHeightPX +
                            Params->FontSize * 0.1f
                        )
                    );
                    f32 Mid = 0.5f * (UnderlineRect.X0 + UnderlineRect.X1);
                    r2f32 UnderlineClip = Rng(
                        Mid + (UnderlineRect.X0 - Params->FontSize - Mid) * T,
                        (
                            UnderlineRect.Y0 +
                            (UnderlineRect.Y1 - UnderlineRect.Y0) * 0.65f
                        ),
                        Mid + (UnderlineRect.X1 + Params->FontSize - Mid) * T,
                        10000.0f
                    );

                    DClipScope(UnderlineClip) {
                        DrawRect(
                            UnderlineRect,
                            ScopeLineColour,
                            Params->FontSize * 0.1f,
                            ScopeLineThickness,
                            1.0f
                        );
                    }
                }

                if (
                    MinPoint.Line != MaxPoint.Line &&
                    Params->LineNumberRange.Max > MinPoint.Line &&
                    Params->LineNumberRange.Min < MaxPoint.Line
                ) {
                    Str8 OpenerLine = TEXTStrFromInfoDataLineNumber(
                        Params->TextInfo,
                        Params->TextData,
                        MinPoint.Line
                    );
                    Str8 CloserLine = TEXTStrFromInfoDataLineNumber(
                        Params->TextInfo,
                        Params->TextData,
                        MaxPoint.Line
                    );
                    f32 OpenerPX = FontDimensionsFromTagSizeString(
                        Params->Font,
                        Params->FontSize,
                        0.0f,
                        Params->TabSize,
                        StrPrefix(OpenerLine, (u64) (MinPoint.Column - 1))
                    ).X;
                    f32 CloserPX = FontDimensionsFromTagSizeString(
                        Params->Font,
                        Params->FontSize,
                        0.0f,
                        Params->TabSize,
                        StrPrefix(CloserLine, (u64) (MaxPoint.Column - 1))
                    ).X;
                    f32 IndentDepthPX = MIN(OpenerPX, CloserPX);
                    r1f32 ScopeRangeY = Rng(
                        0.0f,
                        Length(TextContainerBox->Rect).Y
                    );

                    if (InRange(Params->LineNumberRange, MinPoint.Line)) {
                        ScopeRangeY.Min = (f32) (
                            MinPoint.Line - Params->LineNumberRange.Min
                        ) * Params->LineHeightPX;
                    }

                    if (InRange(Params->LineNumberRange, MaxPoint.Line)) {
                        ScopeRangeY.Max = (f32) (
                            MaxPoint.Line - Params->LineNumberRange.Min + 1
                        ) * Params->LineHeightPX;
                    }

                    f32 Mid = 0.5f * (ScopeRangeY.Min + ScopeRangeY.Max);
                    f32 ScopeX = (
                        TextBasePosition.X +
                        IndentDepthPX -
                        Params->FontSize * 0.2f
                    );
                    r2f32 ScopeRect = Rng(
                        ScopeX,
                        TextBasePosition.Y + ScopeRangeY.Min,
                        ScopeX + Params->FontSize,
                        TextBasePosition.Y + ScopeRangeY.Max
                    );
                    r2f32 ScopeClip = Rng(
                        ScopeRect.X0 - Params->FontSize * 10.0f,
                        Mid + (
                            ScopeRect.Y0 - Params->FontSize * 0.1f - Mid
                        ) * T,
                        ScopeRect.X0 + (ScopeRect.X1 - ScopeRect.X0) * 0.4f,
                        Mid + (
                            ScopeRect.Y1 + Params->FontSize * 0.1f - Mid
                        ) * T
                    );

                    DClipScope(ScopeClip) {
                        DrawRect(
                            ScopeRect,
                            ScopeLineColour,
                            Params->FontSize * 0.1f,
                            ScopeLineThickness,
                            1.0f
                        );
                    }

                    Str8 Title = StrSkipChopWhitespace(OpenerLine);

                    if (
                        StrMatch(Title, "{"_s8, 0) ||
                        StrMatch(Title, "["_s8, 0) ||
                        StrMatch(Title, "("_s8, 0)
                    ) {
                        Title = StrSkipChopWhitespace(
                            TEXTStrFromInfoDataLineNumber(
                                Params->TextInfo,
                                Params->TextData,
                                MinPoint.Line - 1
                            )
                        );
                    }

                    if (
                        DoScopeEndAnnotations &&
                        InRange(Params->LineNumberRange, MaxPoint.Line) &&
                        !StrMatch(Title, "{"_s8, 0) &&
                        !StrMatch(Title, "["_s8, 0) &&
                        !StrMatch(Title, "("_s8, 0)
                    ) {
                        v4f32 Colour = {};

                        UITag("weak"_s8) {
                            Colour = UIColourFromName("text"_s8);
                        }

                        Colour.W *= 0.5f * T;
                        NC_DrawText(
                            Params->Font,
                            Params->FontSize * 0.85f,
                            0.0f,
                            0.0f,
                            UIHeadTextRasterKind(),
                            Vec(
                                (
                                    TextBasePosition.X +
                                    FontDimensionsFromTagSizeString(
                                        Params->Font,
                                        Params->FontSize,
                                        0.0f,
                                        Params->TabSize,
                                        CloserLine
                                    ).X +
                                    UIHeadFontSize() * 0.5f * T
                                ),
                                (
                                    TextBasePosition.Y +
                                    (f32) (
                                        MaxPoint.Line -
                                        Params->LineNumberRange.Min
                                    ) * Params->LineHeightPX +
                                    Params->LineHeightPX * 0.7f
                                )
                            ),
                            Colour,
                            Title
                        );
                    }
                }
            }
        }

        UIBoxEquipDrawBucket(TextContainerBox, Bucket);
    }

    FancyStrList* LinesFStrings = ArenaPushArrayZero(
        Scratch.MemPool,
        FancyStrList,
        LineCount
    );

    for (u64 LineIndex = 0; LineIndex < LineCount; ++LineIndex) {
        Str8 LineString = Params->LineText[LineIndex];
        r1u64 LineRange = Params->LineRanges[LineIndex];
        TokenArray* LineTokens = &Params->LineTokens[LineIndex];
        FancyStr FString = {};
        b32 PrecededByDot = FALSE;

        FString.String = LineString;
        FString.Params.Font = Params->Font;
        FString.Params.RasterKind = AppRasterKindFromSlot(APP_FONT_SLOT_CODE);
        FString.Params.Colour = AppRGBAFromCodeColourSlot(
            APP_CODE_COLOUR_SLOT_CODE_DEFAULT
        );
        FString.Params.Size = Params->FontSize;

        u64 Position = LineRange.Min;

        for (u32 Index = 0; Index < LineTokens->TokensCount; ++Index) {
            Token* Tok = &LineTokens->Tokens[Index];
            u64 TokenMin = MAX((u64) Tok->Offset, LineRange.Min);
            u64 TokenMax = MIN((u64) Tok->Offset + Tok->Count, LineRange.Max);

            if (TokenMin > Position) {
                FString.String = StrSub(
                    LineString,
                    Rng(Position - LineRange.Min, TokenMin - LineRange.Min)
                );
                FString.Params.Colour = AppRGBAFromCodeColourSlot(
                    APP_CODE_COLOUR_SLOT_CODE_DEFAULT
                );
                ListPush(Scratch.MemPool, &LinesFStrings[LineIndex], &FString);
            }
            b32 FollowedByDot = (
                Index + 1 < LineTokens->TokensCount &&
                LineTokens->Tokens[Index + 1].Kind == TOKEN_KIND_PERIOD
            );
            AppCodeColourSlotKind Slot = APP_CODE_COLOUR_SLOT_CODE_DELIMITER_OR_OPERATOR;

            if (Tok->Kind == TOKEN_KIND_IDENT && PrecededByDot)
                Slot = APP_CODE_COLOUR_SLOT_CODE_LOCAL;
            else if (Tok->Kind == TOKEN_KIND_IDENT && FollowedByDot)
                Slot = APP_CODE_COLOUR_SLOT_CODE_TYPE;
            else if (Tok->Kind == TOKEN_KIND_IDENT)
                Slot = APP_CODE_COLOUR_SLOT_CODE_DEFAULT;
            else if (Tok->Kind == TOKEN_KIND_NUMBER)
                Slot = APP_CODE_COLOUR_SLOT_CODE_NUMERIC;
            else if (
                Tok->Kind == TOKEN_KIND_STR_LIT ||
                Tok->Kind == TOKEN_KIND_CHAR_LIT
            ) {
                Slot = APP_CODE_COLOUR_SLOT_CODE_STRING;
            } else if (Tok->Kind == TOKEN_KIND_LINE_COMMENT)
                Slot = APP_CODE_COLOUR_SLOT_CODE_COMMENT;
            else if (Tok->Kind >= TOKEN_KIND_VAR && Tok->Kind <= TOKEN_KIND_MAP)
                Slot = APP_CODE_COLOUR_SLOT_CODE_KEYWORD;

            FString.String = StrSub(
                LineString,
                Rng(TokenMin - LineRange.Min, TokenMax - LineRange.Min)
            );
            FString.Params.Colour = AppRGBAFromCodeColourSlot(Slot);

            for (
                TEXTScopeNode* Scope = CursorScopeNode;
                Scope != EMPTY_TEXT_SCOPE_NODE_VALUE;
                Scope = TEXTScopeNodeFromInfoNumber(
                    Params->TextInfo,
                    Scope->ParentNumber
                )
            ) {
                Token* Tokens = Params->TextInfo->Tokens.Tokens;

                if (
                    Tokens[Scope->TokenIndexRange.Min].Offset == Tok->Offset ||
                    Tokens[Scope->TokenIndexRange.Max].Offset == Tok->Offset
                ) {
                    FString.Params.Colour = HighlightColour;
                    break;
                }
            }

            ListPush(Scratch.MemPool, &LinesFStrings[LineIndex], &FString);
            PrecededByDot = (Tok->Kind == TOKEN_KIND_PERIOD);
            Position = TokenMax;
        }

        if (Position < LineRange.Max || !LineTokens->TokensCount) {
            FString.String = StrSub(
                LineString,
                Rng(Position - LineRange.Min, LineRange.Max - LineRange.Min)
            );
            FString.Params.Colour = AppRGBAFromCodeColourSlot(
                APP_CODE_COLOUR_SLOT_CODE_DEFAULT
            );
            ListPush(Scratch.MemPool, &LinesFStrings[LineIndex], &FString);
        }
    }

    Str8 MouseExpr = {};
    v2f32 MouseExprBaselinePosition = {};
    b32 MouseExprIsExplicit = FALSE;

    if (UI_HOVERING(TextContainerSig)) {
        r1u64 SelectedRange = Rng(MIN(*Cursor, *Mark), MAX(*Cursor, *Mark));
        r1u64 ExprRange = {};

        if (*Cursor != *Mark && InRange(SelectedRange, MouseOffset)) {
            ExprRange = Intersect(MouseLineRange, SelectedRange);
            MouseExprIsExplicit = TRUE;
        } else {
            ExprRange = TEXTExprOffsetRngFromLineOffsetRngStrTokens(
                MouseOffset,
                MouseLineRange,
                MouseLineText,
                MouseLineTokens
            );
        }

        if (ExprRange.Max > ExprRange.Min) {
            Result.MouseExprRange = ExprRange;
            MouseExpr = StrSub(
                MouseLineText,
                Rng(
                    ExprRange.Min - MouseLineRange.Min,
                    ExprRange.Max - MouseLineRange.Min
                )
            );
            MouseExprBaselinePosition = Vec(
                (
                    TextContainerBox->Rect.X0 +
                    Params->LineNumberWidthPX +
                    LineNumberPaddingPX +
                    FontDimensionsFromTagSizeString(
                        Params->Font,
                        Params->FontSize,
                        0.0f,
                        Params->TabSize,
                        StrPrefix(
                            MouseLineText,
                            ExprRange.Min - MouseLineRange.Min
                        )
                    ).X
                ),
                (
                    TextContainerBox->Rect.Y0 +
                    (f32) MouseLineIndex * Params->LineHeightPX +
                    Params->LineHeightPX * 0.85f
                )
            );
        }
    }

    if (
        !UI_DRAGGING(TextContainerSig) &&
        !TextContainerSig.EventKind &&
        MouseExpr.Size
    ) {
        EvalEval Eval = EvalEvalFromStr(MouseExpr);
        b32 IsImplicitHover = (
            Eval.IRTree.Mode != EVAL_MODE_NULL &&
            Eval.Space.Kind == APP_EVAL_SPACE_KIND_FLIGHT
        );

        if (
            Eval.Msgs.MaxKind == EVAL_MSG_KIND_NULL &&
            Eval.Code == EVAL_INTERP_CODE_OKAY &&
            (IsImplicitHover || MouseExprIsExplicit)
        ) {
            AppSetHoverEval(MouseExprBaselinePosition, MouseExpr);
        }
    }

    if (Params->Flags & APP_CODE_SLICE_FLAG_LINE_NUMBERS) {
        UIParent(TextContainerBox) {
            UIFocus(UI_FOCUS_KIND_OFF) {
                UISetNextPreferredWidth(UI_PX(Params->LineNumberWidthPX, 1.0f));
                UISetNextPreferredHeight(UI_PX(LinesHeightPX, 1.0f));
                UIBuildBoxFromKey(0, EMPTY_UI_KEY_VALUE);
            }
        }
    }

    UIParent(TextContainerBox) {
        UIFocus(UI_FOCUS_KIND_OFF) {
            UISetNextPreferredHeight(UI_PX(LinesHeightPX, 1.0f));

            UIWidthFill() {
                UIColumn() {
                    UIPreferredHeight(UI_PX(Params->LineHeightPX, 1.0f)) {
                        AppFont(APP_FONT_SLOT_CODE) {
                            UIFontSize(Params->FontSize) {
                                UICornerRadius(0.0f) {
                                    for (
                                        u64 LineIndex = 0;
                                        LineIndex < LineCount;
                                        ++LineIndex
                                    ) {
                                        Str8 LineString = Params->LineText[LineIndex];
                                        r1u64 LineRange = Params->LineRanges[LineIndex];
                                        DBucket* LineBucket = DBucketAlloc();

                                        UISetNextTextPadding(LineNumberPaddingPX);
                                        UISetNextTabSize(Params->TabSize);

                                        UIBox* LineBox = UIBuildBoxFromKey(
                                            (
                                                UI_BOX_KIND_DISABLE_TEXT_TRUNC |
                                                UI_BOX_KIND_DRAW_TEXT |
                                                UI_BOX_KIND_DISABLE_ID_STRING
                                            ),
                                            UIKeyFromStrFmt(
                                                TopContainerBox->Key,
                                                "ln_%llx",
                                                Params->LineNumberRange.Min + (i64) LineIndex
                                            )
                                        );
                                        f32 TextX = LineBox->Rect.X0 + LineNumberPaddingPX;

                                        UIBoxEquipDisplayFancyStrs(
                                            LineBox,
                                            &LinesFStrings[LineIndex]
                                        );

                                        DBucketScope(LineBucket) {
                                            for (
                                                u64 NeedlePosition = 0;
                                                !SearchQueryInvalidated &&
                                                Params->SearchQuery.Size &&
                                                NeedlePosition < LineString.Size;
                                                ++NeedlePosition
                                            ) {
                                                NeedlePosition = StrFindSubStr(
                                                    LineString,
                                                    Params->SearchQuery,
                                                    NeedlePosition,
                                                    STR_MATCH_ALL_CASES
                                                );

                                                if (NeedlePosition >= LineString.Size)
                                                    break;

                                                v4f32 Colour = PopColour;

                                                Colour.W *= IsFocused ? 0.2f : 0.1f;
                                                DrawRect(
                                                    Rng(
                                                        TextX + FontDimensionsFromTagSizeString(
                                                            LineBox->Font,
                                                            LineBox->FontSize,
                                                            0.0f,
                                                            Params->TabSize,
                                                            StrPrefix(LineString, NeedlePosition)
                                                        ).X,
                                                        LineBox->Rect.Y0,
                                                        TextX + FontDimensionsFromTagSizeString(
                                                            LineBox->Font,
                                                            LineBox->FontSize,
                                                            0.0f,
                                                            Params->TabSize,
                                                            StrPrefix(
                                                                LineString,
                                                                NeedlePosition + Params->SearchQuery.Size
                                                            )
                                                        ).X + 2.0f,
                                                        LineBox->Rect.Y1
                                                    ),
                                                    Colour,
                                                    4.0f,
                                                    0.0f,
                                                    1.0f
                                                );
                                            }

                                            r1u64 Select = Rng(
                                                MIN(*Cursor, *Mark),
                                                MAX(*Cursor, *Mark)
                                            );
                                            r1u64 InLine = Intersect(Select, LineRange);

                                            if (InLine.Min < InLine.Max) {
                                                r1u64 PrevRange = LineIndex
                                                    ? Params->LineRanges[LineIndex - 1]
                                                    : r1u64{};
                                                r1u64 NextRange = (LineIndex + 1 < LineCount)
                                                    ? Params->LineRanges[LineIndex + 1]
                                                    : r1u64{};
                                                r1u64 InPrev = Intersect(PrevRange, Select);
                                                r1u64 InNext = Intersect(NextRange, Select);
                                                b32 PrevIsGood = (InPrev.Min < InPrev.Max);
                                                b32 NextIsGood = (InNext.Min < InNext.Max);
                                                r1u64 Current = Rng(
                                                    InLine.Min - LineRange.Min,
                                                    InLine.Max - LineRange.Min
                                                );
                                                r1u64 Prev = Rng(
                                                    InPrev.Min - PrevRange.Min,
                                                    InPrev.Max - PrevRange.Min
                                                );
                                                r1u64 Next = Rng(
                                                    InNext.Min - NextRange.Min,
                                                    InNext.Max - NextRange.Min
                                                );
                                                v4f32 Colour = UIColourFromName("selection"_s8);
                                                f32 Radius = Params->FontSize * 0.4f;

                                                if (!IsFocused)
                                                    Colour.W *= 0.5f;

                                                Rect2DInstr* Instruction = DrawRect(
                                                    Rng(
                                                        TextX + FontDimensionsFromTagSizeString(
                                                            LineBox->Font,
                                                            LineBox->FontSize,
                                                            0.0f,
                                                            Params->TabSize,
                                                            StrPrefix(LineString, Current.Min)
                                                        ).X - 2.0f,
                                                        FloorF32(LineBox->Rect.Y0) - 1.0f,
                                                        TextX + FontDimensionsFromTagSizeString(
                                                            LineBox->Font,
                                                            LineBox->FontSize,
                                                            0.0f,
                                                            Params->TabSize,
                                                            StrPrefix(LineString, Current.Max)
                                                        ).X + 2.0f,
                                                        CeilF32(LineBox->Rect.Y1) + 1.0f
                                                    ),
                                                    Colour,
                                                    Radius,
                                                    0.0f,
                                                    1.0f
                                                );

                                                Instruction->CornerRadii[CORNER_00] = (
                                                    !PrevIsGood || Prev.Min > Current.Min
                                                ) ? Radius : 0.0f;
                                                Instruction->CornerRadii[CORNER_10] = (
                                                    !PrevIsGood ||
                                                    Current.Max > Prev.Max ||
                                                    Current.Max < Prev.Min
                                                ) ? Radius : 0.0f;
                                                Instruction->CornerRadii[CORNER_01] = (
                                                    !NextIsGood ||
                                                    Next.Min > Current.Min ||
                                                    Next.Max < Current.Min
                                                ) ? Radius : 0.0f;
                                                Instruction->CornerRadii[CORNER_11] = (
                                                    !NextIsGood || Current.Max > Next.Max
                                                ) ? Radius : 0.0f;
                                            }

                                            if (
                                                LineRange.Min <= *Cursor &&
                                                *Cursor <= LineRange.Max
                                            ) {
                                                f32 CursorOffset = FontDimensionsFromTagSizeString(
                                                    LineBox->Font,
                                                    LineBox->FontSize,
                                                    0.0f,
                                                    Params->TabSize,
                                                    StrPrefix(LineString, *Cursor - LineRange.Min)
                                                ).X;
                                                f32 CursorY = (
                                                    TextContainerBox->Rect.Y0 +
                                                    (f32) LineIndex * Params->LineHeightPX -
                                                    Params->FontSize * 0.125f
                                                );
                                                f32 CursorYAnimated = UIAnimate(
                                                    UIKeyFromStr(
                                                        TextContainerBox->Key,
                                                        "cursor_y_px"_s8
                                                    ),
                                                    CursorY,
                                                    __Params.Initial = CursorY
                                                );
                                                f32 CursorOffsetAnimated = UIAnimate(
                                                    UIKeyFromStr(
                                                        TextContainerBox->Key,
                                                        "cursor_off_px"_s8
                                                    ),
                                                    CursorOffset,
                                                    __Params.Initial = CursorOffset
                                                );
                                                f32 Thickness = MAX(
                                                    1.0f,
                                                    FloorF32(LineBox->FontSize / 10.0f)
                                                );
                                                f32 X = UIBoxTextPosition(LineBox).X;
                                                f32 Y0 = LineBox->Rect.Y0 - Params->FontSize * 0.125f;
                                                f32 Y1 = LineBox->Rect.Y1 + Params->FontSize * 0.125f;
                                                v4f32 CursorColour = UIColourFromName("cursor"_s8);
                                                v4f32 TrailColour = CursorColour;

                                                if (!IsFocused)
                                                    CursorColour.W *= 0.5f;

                                                TrailColour.W *= 0.25f;
                                                DrawRect(
                                                    Rng(
                                                        X + CursorOffset,
                                                        Y0,
                                                        X + CursorOffset + Thickness,
                                                        Y1
                                                    ),
                                                    CursorColour,
                                                    1.0f,
                                                    0.0f,
                                                    0.0f
                                                );

                                                if (
                                                    DoCursorTrail &&
                                                    UIActiveKey(UI_MOUSE_BTN_KIND_LEFT) != TextContainerBox->Key
                                                ) {
                                                    Rect2DInstr* Trail = DrawRect(
                                                        Rng(
                                                            X + MIN(CursorOffsetAnimated, CursorOffset),
                                                            Y0,
                                                            X + MAX(CursorOffsetAnimated, CursorOffset),
                                                            Y1
                                                        ),
                                                        TrailColour,
                                                        UIHeadFontSize() * 0.2f,
                                                        0.0f,
                                                        1.0f
                                                    );

                                                    Trail->Sheer = CursorY - CursorYAnimated;

                                                    if (CursorOffset > CursorOffsetAnimated) {
                                                        Trail->Dst = Shift(
                                                            Trail->Dst,
                                                            Vec(0.0f, -Trail->Sheer)
                                                        );
                                                        Trail->Colours[CORNER_00].W *= 0.1f;
                                                        Trail->Colours[CORNER_01].W *= 0.1f;
                                                    } else {
                                                        Trail->Sheer *= -1.0f;
                                                        Trail->Colours[CORNER_10].W *= 0.1f;
                                                        Trail->Colours[CORNER_11].W *= 0.1f;
                                                    }
                                                }
                                            }
                                        }

                                        UIBoxEquipDrawBucket(LineBox, LineBucket);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    ReleaseScratch(Scratch);

    return Result;
}

void
AppCodeViewBuild(
    Arena* MemPool,
    AppCodeViewState* CV,
    r2f32 Rect,
    Str8 TextData,
    TEXTTextInfo* TextInfo
) {
    TempArena Scratch = GetScratch(&MemPool, 1);
    UIScrollPoint2D ScrollPosition = AppViewScrollPosition();
    f32 MainFontSize = UITailFontSize();
    FontTag CodeFont = AppFontFromSlot(APP_FONT_SLOT_CODE);
    f32 CodeFontSize = UIHeadFontSize();
    f32 CodeTabSize = (
        FontColumnSizeFromTagSize(CodeFont, CodeFontSize) *
        (f32) AppSettingFromNameU64("tab_width"_s8)
    );
    FontMetrics CodeFontMetrics = FontMetricsFromTagSize(
        CodeFont,
        CodeFontSize
    );
    f32 CodeLineHeight = CeilF32(
        FontLineHeightFromMetrics(&CodeFontMetrics) * 1.5f
    );
    f32 BigGlyphAdvance = FontDimensionsFromTagSizeString(
        CodeFont,
        CodeFontSize,
        0.0f,
        0.0f,
        "H"_s8
    ).X;
    v2f32 PanelBoxDim = Length(Rect);
    f32 ScrollBarDim = FloorF32(MainFontSize * 1.5f);
    v2f32 CodeAreaDim = Vec(
        PanelBoxDim.X - ScrollBarDim,
        PanelBoxDim.Y - ScrollBarDim
    );
    i64 NumPossibleVisibleLines = (i64) (CodeAreaDim.Y / CodeLineHeight) + 1;
    b32 DoLineNumbers = AppSettingFromNameB32("show_line_numbers"_s8);
    b32 TextIsReady = (TextInfo->LinesCount != 0);
    u64* Cursor = &Registers()->Cursor;
    u64* Mark = &Registers()->Mark;

    for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
        AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);

        switch (Kind) {
            default: {} break;

            case APP_COMMAND_KIND_GOTO_LINE: {
                CV->GotoLineNumber = (i64) Cmd->Regs->LineNumber;
            } break;

            case APP_COMMAND_KIND_CENTRE_CURSOR: {
                CV->CentreCursor = TRUE;
            } break;

            case APP_COMMAND_KIND_CONTAIN_CURSOR: {
                CV->ContainCursor = TRUE;
            } break;

            case APP_COMMAND_KIND_SEARCH: {
                ArenaClear(CV->FindTextMemPool);
                CV->FindTextForward = ArenaPushStrCpy(
                    CV->FindTextMemPool,
                    Cmd->Regs->String
                );
            } break;

            case APP_COMMAND_KIND_SEARCH_BACKWARDS: {
                ArenaClear(CV->FindTextMemPool);
                CV->FindTextBackward = ArenaPushStrCpy(
                    CV->FindTextMemPool,
                    Cmd->Regs->String
                );
            } break;

            case APP_COMMAND_KIND_FIND_NEXT: {
                ArenaClear(CV->FindTextMemPool);
                CV->FindTextForward = ArenaPushStrCpy(
                    CV->FindTextMemPool,
                    AppViewQueryInput()
                );
            } break;

            case APP_COMMAND_KIND_FIND_PREV: {
                ArenaClear(CV->FindTextMemPool);
                CV->FindTextBackward = ArenaPushStrCpy(
                    CV->FindTextMemPool,
                    AppViewQueryInput()
                );
            } break;
        }
    }

    TEXTPatched Patched = TEXTPatchedFromInfoDataPatches(
        Scratch.MemPool,
        TextInfo,
        TextData,
        &CV->Patches
    );
    u64 TotalLineCount = Patched.LineMap.TotalLineCount;
    b32 Snap[AXIS_2D_COUNT] = {};

    UIFocus(UI_FOCUS_KIND_ON) {
        if (UIIsFocusActive()) {
            u64 LineCountPerPage = (u64) (
                MAX(NumPossibleVisibleLines, 10) - 10
            );

            APP_STATE->TextEditMode = TRUE;

            for (UIEvent* Evt = NULL; UINextEvent(&Evt); ) {
                b32 IsNewline = (
                    Evt->Kind == UI_EVENT_KIND_PRESS &&
                    Evt->Slot == UI_EVENT_ACTION_SLOT_ACCEPT
                );

                if (
                    !IsNewline &&
                    Evt->Kind != UI_EVENT_KIND_NAVIGATE &&
                    Evt->Kind != UI_EVENT_KIND_EDIT &&
                    Evt->Kind != UI_EVENT_KIND_TEXT
                ) {
                    continue;
                }

                u64 StartCursor = *Cursor;
                u64 StartMark = *Mark;
                v2i32 Delta = Evt->DeltaI32;
                UIEventDeltaStride Stride = Evt->DeltaStride;
                u64 LineNumber = TEXTLineNumberFromOffset(
                    &Patched.LineMap,
                    *Cursor
                );
                r1u64 LineRange = TEXTRangeFromLineNumber(
                    &Patched.LineMap,
                    LineNumber
                );
                Str8 Line = MemMapStrFromRng(
                    Scratch.MemPool,
                    &Patched.MemoryMap,
                    LineRange
                );
                u64 MarkLineNumber = TEXTLineNumberFromOffset(
                    &Patched.LineMap,
                    *Mark
                );
                r1u64 MarkLineRange = TEXTRangeFromLineNumber(
                    &Patched.LineMap,
                    MarkLineNumber
                );
                UITextOp Op = UISingleLineTextOpFromEvent(
                    Scratch.MemPool,
                    Evt,
                    Line,
                    TxtPt(
                        (i64) LineNumber,
                        (i64) (*Cursor - LineRange.Min) + 1
                    ),
                    TxtPt(
                        (i64) MarkLineNumber,
                        (i64) (*Mark - MarkLineRange.Min) + 1
                    )
                );

                b32 IsTab = (
                    Evt->Kind == UI_EVENT_KIND_NAVIGATE &&
                    Evt->Flags & UI_EVENT_FLAG_SECONDARY &&
                    !(
                        Evt->Flags & (
                            UI_EVENT_FLAG_EXPLICIT_DIRECTIONAL |
                            UI_EVENT_FLAG_KEEP_MARK
                        )
                    ) &&
                    Delta.Y
                );

                if (
                    IsNewline ||
                    IsTab ||
                    Op.Replace.Size ||
                    Evt->Flags & (UI_EVENT_FLAG_DELETE | UI_EVENT_FLAG_PASTE)
                ) {
                    r1u64 Range = Rng(
                        MIN(*Cursor, *Mark),
                        MAX(*Cursor, *Mark)
                    );
                    Str8 Replace = Op.Replace;
                    u64 TabWidth = MAX(
                        (u64) 1,
                        AppSettingFromNameU64("tab_width"_s8)
                    );

                    if (IsNewline) {
                        Replace = (
                            TextInfo->LineEndKind == TEXT_LINE_END_KIND_CRLF
                        )
                            ? "\r\n"_s8
                            : "\n"_s8;
                    }

                    if (IsTab && Delta.Y > 0) {
                        u64 Column = Range.Min - TEXTRangeFromLineNumber(
                            &Patched.LineMap,
                            TEXTLineNumberFromOffset(
                                &Patched.LineMap,
                                Range.Min
                            )
                        ).Min;

                        Replace.Size = TabWidth - Column % TabWidth;
                        Replace.Str = ArenaPushArray(
                            Scratch.MemPool,
                            u8,
                            Replace.Size
                        );
                        MemSet(Replace.Str, ' ', Replace.Size);
                    }

                    if (
                        *Cursor == *Mark &&
                        Evt->Flags & UI_EVENT_FLAG_DELETE
                    ) {
                        Range = Rng(
                            LineRange.Min + (u64) (
                                CLAMP(
                                    (i64) 1,
                                    Op.Range.Min.Column,
                                    (i64) Line.Size + 1
                                ) - 1
                            ),
                            LineRange.Min + (u64) (
                                CLAMP(
                                    (i64) 1,
                                    Op.Range.Max.Column,
                                    (i64) Line.Size + 1
                                ) - 1
                            )
                        );

                        if (
                            Delta.X < 0 &&
                            *Cursor == LineRange.Min &&
                            LineNumber > 1
                        ) {
                            Range.Min = TEXTRangeFromLineNumber(
                                &Patched.LineMap,
                                LineNumber - 1
                            ).Max;
                        }

                        if (
                            Delta.X > 0 &&
                            *Cursor == LineRange.Max &&
                            LineNumber + 1 <= TotalLineCount
                        ) {
                            Range.Max = TEXTRangeFromLineNumber(
                                &Patched.LineMap,
                                LineNumber + 1
                            ).Min;
                        }
                    }

                    u64 NextCursor = Range.Min + Replace.Size;

                    if (IsTab && Delta.Y < 0) {
                        u64 Count = 0;

                        for (
                            ;
                            Count < TabWidth &&
                            Count < Line.Size &&
                            Line.Str[Count] == ' ';
                            ++Count
                        );

                        Range = Rng(LineRange.Min, LineRange.Min + Count);
                        NextCursor = *Cursor - MIN(
                            Count,
                            *Cursor - LineRange.Min
                        );
                    }

                    if (
                        Evt->Flags & UI_EVENT_FLAG_COPY &&
                        Range.Max > Range.Min
                    ) {
                        SetClipboardText(
                            MemMapStrFromRng(
                                Scratch.MemPool,
                                &Patched.MemoryMap,
                                Range
                            )
                        );
                    }

                    if (
                        TextIsReady &&
                        (Range.Max > Range.Min || Replace.Size)
                    ) {
                        EditOp Edit = {};

                        Edit.Range = Range;
                        Edit.Replace = ArenaPushStrCpy(
                            CV->PatchesMemPool,
                            Replace
                        );
                        EditPushOp(Registers()->TextKey, Edit);
                        ListPush(
                            CV->PatchesMemPool,
                            &CV->Patches,
                            Edit.Range,
                            Edit.Replace
                        );
                        Patched = TEXTPatchedFromInfoDataPatches(
                            Scratch.MemPool,
                            TextInfo,
                            TextData,
                            &CV->Patches
                        );
                        TotalLineCount = Patched.LineMap.TotalLineCount;

                        TempArena Temp = ArenaBeginTemp(Scratch.MemPool);

                        CV->Patches.Tail->V.Hash = BigHash(
                            MemMapStrFromRng(
                                Temp.MemPool,
                                &Patched.MemoryMap,
                                Rng((u64) 0ULL, Patched.Size)
                            )
                        );
                        ArenaEndTemp(Temp);

                        CV->UndoDepth = 0;
                        CV->UndoSubmitCount = 0;
                        *Cursor = NextCursor;
                        *Mark = *Cursor;
                        CV->PreferredColumn = (i64) (
                            *Cursor - TEXTRangeFromLineNumber(
                                &Patched.LineMap,
                                TEXTLineNumberFromOffset(
                                    &Patched.LineMap,
                                    *Cursor
                                )
                            ).Min
                        );
                        Snap[AXIS_2D_X] = TRUE;
                        Snap[AXIS_2D_Y] = TRUE;
                    }

                    UIEatEvent(Evt);

                    continue;
                }

                *Cursor = LineRange.Min + (u64) (Op.Cursor.Column - 1);

                if (
                    StartCursor != StartMark &&
                    Evt->Flags & UI_EVENT_FLAG_PICK_SELECT_SIDE
                ) {
                    if (Delta.X < 0 || Delta.Y < 0)
                        *Cursor = MIN(StartCursor, StartMark);
                    else if (Delta.X > 0 || Delta.Y > 0)
                        *Cursor = MAX(StartCursor, StartMark);
                }

                b32 NeedNav = (
                    StartCursor == StartMark ||
                    !(Evt->Flags & UI_EVENT_FLAG_ZERO_DELTA_ON_SELECT)
                );
                b32 CanWrap = (
                    NeedNav &&
                    Stride != UI_EVENT_DELTA_STRIDE_WHOLE &&
                    Stride != UI_EVENT_DELTA_STRIDE_LINE
                );

                if (
                    CanWrap &&
                    Delta.X > 0 &&
                    StartCursor == LineRange.Max &&
                    LineNumber + 1 <= TotalLineCount
                ) {
                    *Cursor = TEXTRangeFromLineNumber(
                        &Patched.LineMap,
                        LineNumber + 1
                    ).Min;
                }

                if (
                    CanWrap &&
                    Delta.X < 0 &&
                    StartCursor == LineRange.Min &&
                    LineNumber > 1
                ) {
                    *Cursor = TEXTRangeFromLineNumber(
                        &Patched.LineMap,
                        LineNumber - 1
                    ).Max;
                }

                if (
                    NeedNav &&
                    Stride == UI_EVENT_DELTA_STRIDE_CHAR &&
                    Delta.Y &&
                    LineNumber + Delta.Y >= 1 &&
                    LineNumber + Delta.Y <= TotalLineCount
                ) {
                    r1u64 NextRange = TEXTRangeFromLineNumber(
                        &Patched.LineMap,
                        (Delta.Y > 0) ? LineNumber + 1 : LineNumber - 1
                    );

                    *Cursor = CLAMP(
                        NextRange.Min,
                        NextRange.Min + (u64) CV->PreferredColumn,
                        NextRange.Max
                    );
                }

                if (
                    NeedNav &&
                    Stride == UI_EVENT_DELTA_STRIDE_WORD &&
                    Delta.Y > 0 &&
                    LineNumber + 1 <= TotalLineCount
                ) {
                    *Cursor = Patched.Size;

                    for (
                        u64 Scan = LineNumber + 1;
                        Scan <= TotalLineCount;
                        ++Scan
                    ) {
                        r1u64 ScanRange = TEXTRangeFromLineNumber(
                            &Patched.LineMap,
                            Scan
                        );
                        TempArena Temp = ArenaBeginTemp(Scratch.MemPool);
                        b32 IsBlank = !StrSkipChopWhitespace(
                            MemMapStrFromRng(
                                Temp.MemPool,
                                &Patched.MemoryMap,
                                ScanRange
                            )
                        ).Size;

                        ArenaEndTemp(Temp);

                        if (IsBlank) {
                            *Cursor = ScanRange.Min;
                            break;
                        }
                    }
                }

                if (
                    NeedNav &&
                    Stride == UI_EVENT_DELTA_STRIDE_WORD &&
                    Delta.Y < 0 &&
                    LineNumber > 1
                ) {
                    *Cursor = 0;

                    for (u64 Scan = LineNumber - 1; Scan > 0; --Scan) {
                        r1u64 ScanRange = TEXTRangeFromLineNumber(
                            &Patched.LineMap,
                            Scan
                        );
                        TempArena Temp = ArenaBeginTemp(Scratch.MemPool);
                        b32 IsBlank = !StrSkipChopWhitespace(
                            MemMapStrFromRng(
                                Temp.MemPool,
                                &Patched.MemoryMap,
                                ScanRange
                            )
                        ).Size;

                        ArenaEndTemp(Temp);

                        if (IsBlank) {
                            *Cursor = ScanRange.Min;
                            break;
                        }
                    }
                }

                if (
                    NeedNav &&
                    Stride == UI_EVENT_DELTA_STRIDE_PAGE &&
                    Delta.Y
                ) {
                    i64 NextLine = (Delta.Y > 0)
                        ? (i64) (LineNumber + LineCountPerPage)
                        : (i64) LineNumber - (i64) LineCountPerPage;

                    *Cursor = TEXTRangeFromLineNumber(
                        &Patched.LineMap,
                        (u64) CLAMP((i64) 1, NextLine, (i64) TotalLineCount)
                    ).Min;
                }

                if (NeedNav && Stride == UI_EVENT_DELTA_STRIDE_WHOLE) {
                    if (Delta.Y > 0 || Delta.X > 0)
                        *Cursor = Patched.Size;
                    else if (Delta.Y < 0 || Delta.X < 0)
                        *Cursor = 0;
                }

                if (Evt->Flags & UI_EVENT_FLAG_COPY) {
                    SetClipboardText(
                        MemMapStrFromRng(
                            Scratch.MemPool,
                            &Patched.MemoryMap,
                            Rng(
                                MIN(*Cursor, StartMark),
                                MAX(*Cursor, StartMark)
                            )
                        )
                    );
                }

                if (!(Evt->Flags & UI_EVENT_FLAG_KEEP_MARK))
                    *Mark = *Cursor;

                if (!Delta.Y) {
                    CV->PreferredColumn = (i64) (
                        *Cursor - TEXTRangeFromLineNumber(
                            &Patched.LineMap,
                            TEXTLineNumberFromOffset(&Patched.LineMap, *Cursor)
                        ).Min
                    );
                }

                UIEatEvent(Evt);

                if (*Cursor != StartCursor)
                    Snap[AXIS_2D_X] = TRUE;

                if (*Cursor < LineRange.Min || LineRange.Max < *Cursor)
                    Snap[AXIS_2D_Y] = TRUE;
            }
        }
    }

    i64 ScrollLine = ScrollPosition.Y.Index + (i64) ScrollPosition.Y.Offset;
    i64 LastLine = MAX((i64) 1, (i64) TotalLineCount);
    r1i64 VisibleLineNumberRange = Rng(
        CLAMP(
            (i64) 1,
            ScrollLine + 1 - !!(ScrollPosition.Y.Offset < 0.0f),
            LastLine
        ),
        CLAMP((i64) 1, ScrollLine + 1 + NumPossibleVisibleLines, LastLine)
    );
    r1i64 TargetVisibleLineNumberRange = Rng(
        CLAMP((i64) 1, ScrollPosition.Y.Index + 1, LastLine),
        CLAMP(
            (i64) 1,
            ScrollPosition.Y.Index + 1 + NumPossibleVisibleLines,
            LastLine
        )
    );
    u64 VisibleLineCount = (u64) Length(VisibleLineNumberRange) + 1;
    i64 LineSizeX = (i64) (
        (f32) TextInfo->LinesMaxSize * BigGlyphAdvance * 1.5f
    );

    LineSizeX = MAX(LineSizeX, (i64) BigGlyphAdvance * 120);
    LineSizeX = MAX(LineSizeX, (i64) CodeAreaDim.X);

    r1i64 ScrollIndexRange[AXIS_2D_COUNT] = {
        Rng((i64) 0, LineSizeX - (i64) CodeAreaDim.X),
        Rng((i64) 0, LastLine - 1)
    };
    f32 LineNumberWidthPX = 0.0f;

    if (DoLineNumbers) {
        f32 Digits = 2.0f;

        for (i64 Number = VisibleLineNumberRange.Max; Number; Number /= 10)
            Digits += 1.0f;

        LineNumberWidthPX = FloorF32(BigGlyphAdvance * Digits);
    }

    {
        r1u64 CursorLineRange = TEXTRangeFromLineNumber(
            &Patched.LineMap,
            TEXTLineNumberFromOffset(&Patched.LineMap, *Cursor)
        );
        ConfigNode* View = ConfigNodeFromID(Registers()->View);

        if (
            CursorLineRange.Min <= *Mark &&
            *Mark <= CursorLineRange.Max &&
            !AppViewStateFromConfig(View)->QueryIsOpen
        ) {
            ConfigNode* Input = ConfigNodeChildFromStrOrAlloc(
                APP_STATE->Config,
                ConfigNodeChildFromStrOrAlloc(
                    APP_STATE->Config,
                    View,
                    "query"_s8
                ),
                "input"_s8
            );
            Str8 Text = MemMapStrFromRng(
                Scratch.MemPool,
                &Patched.MemoryMap,
                Rng(MIN(*Cursor, *Mark), MAX(*Cursor, *Mark))
            );

            if (Text.Size >= 256)
                Text = {};

            if (!StrMatch(Input->Head->String, Text, 0))
                ConfigNodeNewReplace(APP_STATE->Config, Input, Text);
        }
    }

    AppCodeSliceParams SliceParams = {};

    SliceParams.Flags = APP_CODE_SLICE_FLAG_CLICKABLE;

    if (DoLineNumbers)
        SliceParams.Flags |= APP_CODE_SLICE_FLAG_LINE_NUMBERS;

    SliceParams.LineNumberRange = VisibleLineNumberRange;
    SliceParams.LineText = ArenaPushArrayZero(
        Scratch.MemPool,
        Str8,
        VisibleLineCount
    );
    SliceParams.LineRanges = ArenaPushArrayZero(
        Scratch.MemPool,
        r1u64,
        VisibleLineCount
    );
    SliceParams.LineTokens = ArenaPushArrayZero(
        Scratch.MemPool,
        TokenArray,
        VisibleLineCount
    );
    SliceParams.TextInfo = TextInfo;
    SliceParams.Patches = &CV->Patches;
    SliceParams.TextData = TextData;
    SliceParams.Font = CodeFont;
    SliceParams.FontSize = CodeFontSize;
    SliceParams.TabSize = CodeTabSize;
    SliceParams.SearchQuery = AppViewQueryInput();
    SliceParams.LineHeightPX = CodeLineHeight;
    SliceParams.LineNumberWidthPX = LineNumberWidthPX;
    SliceParams.LineTextMaxWidthPX = (f32) LineSizeX;
    SliceParams.MarginFloatOffsetPX = (
        (f32) ScrollPosition.X.Index + FloorF32(ScrollPosition.X.Offset)
    );

    if (CV->Patches.Count) {
        r1u64 VisibleByteRange = Rng(
            TEXTRangeFromLineNumber(
                &Patched.LineMap,
                (u64) VisibleLineNumberRange.Min
            ).Min,
            TEXTRangeFromLineNumber(
                &Patched.LineMap,
                (u64) VisibleLineNumberRange.Max
            ).Max
        );
        TokenPoint CtxTokenPoint = TEXTTokenPointFromNumber(
            &Patched.TokenPointMap,
            TEXTTokenPointNumberFromOffset(
                &Patched.TokenPointMap,
                VisibleByteRange.Min
            )
        );
        Str8 VisibleSource = {};

        VisibleSource.Size = Length(VisibleByteRange);
        VisibleSource.Str = ArenaPushArrayZero(
            Scratch.MemPool,
            u8,
            VisibleSource.Size + 64
        );
        MemMapRead(&Patched.MemoryMap, VisibleByteRange, VisibleSource.Str);

        TokenArray Tokens = LexString(
            Scratch.MemPool,
            VisibleSource,
            NULL,
            CtxTokenPoint.Kind,
            (u32) VisibleByteRange.Min
        );
        u32 TokenIndex = 0;

        for (
            u64 LineIndex = 0;
            LineIndex < VisibleLineCount &&
            (u64) VisibleLineNumberRange.Min + LineIndex <= TotalLineCount;
            ++LineIndex
        ) {
            r1u64 LineRange = TEXTRangeFromLineNumber(
                &Patched.LineMap,
                (u64) VisibleLineNumberRange.Min + LineIndex
            );
            TokenArray* LineTokens = &SliceParams.LineTokens[LineIndex];

            SliceParams.LineRanges[LineIndex] = LineRange;
            SliceParams.LineText[LineIndex] = MemMapStrFromRng(
                Scratch.MemPool,
                &Patched.MemoryMap,
                LineRange
            );

            for ( ; TokenIndex < Tokens.TokensCount; ) {
                Token* Tok = &Tokens.Tokens[TokenIndex];
                u64 TokenMin = Tok->Offset;
                u64 TokenMax = TokenMin + Tok->Count;

                if (TokenMin < LineRange.Max && TokenMax > LineRange.Min) {
                    if (!LineTokens->Tokens)
                        LineTokens->Tokens = Tok;

                    ++LineTokens->TokensCount;
                    LineTokens->TokensCapacity = LineTokens->TokensCount;
                }

                if (TokenMax > LineRange.Max)
                    break;

                ++TokenIndex;
            }
        }
    } else if (TextInfo->LinesCount) {
        SliceParams.LineTokens = TEXTLineTokensSliceFromInfoDataLineRng(
            Scratch.MemPool,
            TextInfo,
            TextData,
            VisibleLineNumberRange
        );

        for (u64 LineIndex = 0; LineIndex < VisibleLineCount; ++LineIndex) {
            r1u64 LineRange = TextInfo->LinesRanges[
                (u64) VisibleLineNumberRange.Min - 1 + LineIndex
            ];

            SliceParams.LineRanges[LineIndex] = LineRange;
            SliceParams.LineText[LineIndex] = StrSub(TextData, LineRange);
        }
    }

    UISetNextPreferredWidth(UI_PX(CodeAreaDim.X, 1.0f));
    UISetNextPreferredHeight(UI_PX(CodeAreaDim.Y, 1.0f));
    UISetNextChildLayoutAxis(AXIS_2D_Y);

    UIBox* ContainerBox = UIBuildBoxFromStr(
        (
            UI_BOX_KIND_CLIP |
            UI_BOX_KIND_SCROLL |
            UI_BOX_KIND_ALLOW_OVERFLOW_X |
            UI_BOX_KIND_ALLOW_OVERFLOW_Y
        ),
        "###code_area"_s8
    );

    {
        u64 ChunkSize = KB(4);
        StrMatchKind HintFlags = STR_MATCH_ALL_CASES | STR_MATCH_JUNK_AFTER;

        if (CV->FindTextForward.Size) {
            Str8 Needle = CV->FindTextForward;
            u64 Split = MIN(*Cursor + 1, Patched.Size);
            r1u64 Ranges[2] = {
                Rng(Split, Patched.Size),
                Rng((u64) 0, Split)
            };
            b32 Found = FALSE;

            for (u64 Index = 0; Index < ARRAY_COUNT(Ranges) && !Found; ++Index) {
                for (
                    u64 Offset = Ranges[Index].Min;
                    Offset < Ranges[Index].Max && !Found;
                    Offset += ChunkSize
                ) {
                    TempArena Temp = ArenaBeginTemp(Scratch.MemPool);
                    Str8 Data = MemMapStrFromRng(
                        Temp.MemPool,
                        &Patched.MemoryMap,
                        Rng(Offset, MIN(Offset + ChunkSize, Patched.Size))
                    );
                    u64 Hint = StrFindSubStr(Data, Needle, 0, HintFlags);

                    if (
                        Hint < Data.Size &&
                        StrMatch(
                            MemMapStrFromRng(
                                Temp.MemPool,
                                &Patched.MemoryMap,
                                Rng(
                                    Offset + Hint,
                                    MIN(
                                        Offset + Hint + Needle.Size,
                                        Patched.Size
                                    )
                                )
                            ),
                            Needle,
                            STR_MATCH_ALL_CASES
                        )
                    ) {
                        Found = TRUE;
                        *Mark = Offset + Hint;
                        *Cursor = *Mark + Needle.Size;
                    }

                    ArenaEndTemp(Temp);
                }
            }

            if (!Found) {
                LogError("Could not find `%S`", PRINT_STR(Needle));
            }

            CV->CentreCursor = Found;
        }

        if (CV->FindTextBackward.Size && *Cursor > 0) {
            Str8 Needle = CV->FindTextBackward;
            r1u64 Ranges[2] = {
                Rng((u64) 0, MIN(*Cursor, *Mark)),
                Rng(MIN(*Cursor + 1, Patched.Size), Patched.Size)
            };
            b32 Found = FALSE;

            for (u64 Index = 0; Index < ARRAY_COUNT(Ranges) && !Found; ++Index) {
                if (Ranges[Index].Max <= Ranges[Index].Min)
                    continue;

                u64 StartOffset = Ranges[Index].Max + (ChunkSize - 1);

                StartOffset -= StartOffset % ChunkSize;
                StartOffset -= ChunkSize;

                for (u64 Offset = StartOffset; !Found; Offset -= ChunkSize) {
                    TempArena Temp = ArenaBeginTemp(Scratch.MemPool);
                    Str8 Data = MemMapStrFromRng(
                        Temp.MemPool,
                        &Patched.MemoryMap,
                        Rng(Offset, MIN(Offset + ChunkSize, Ranges[Index].Max))
                    );
                    u64 Hint = StrFindSubStr(Data, Needle, 0, HintFlags);

                    for ( ; Hint < Data.Size; ) {
                        u64 NextHint = StrFindSubStr(
                            Data,
                            Needle,
                            Hint + 1,
                            HintFlags
                        );

                        if (NextHint >= Data.Size)
                            break;

                        Hint = NextHint;
                    }

                    if (
                        Hint < Data.Size &&
                        StrMatch(
                            MemMapStrFromRng(
                                Temp.MemPool,
                                &Patched.MemoryMap,
                                Rng(
                                    Offset + Hint,
                                    MIN(
                                        Offset + Hint + Needle.Size,
                                        Patched.Size
                                    )
                                )
                            ),
                            Needle,
                            STR_MATCH_ALL_CASES
                        )
                    ) {
                        Found = TRUE;
                        *Mark = Offset + Hint;
                        *Cursor = *Mark + Needle.Size;
                    }

                    ArenaEndTemp(Temp);

                    if (!Offset)
                        break;
                }
            }

            if (!Found) {
                LogError("Could not find `%S`", PRINT_STR(Needle));
            }

            CV->CentreCursor = Found;
        }

        CV->FindTextForward = {};
        CV->FindTextBackward = {};
        ArenaClear(CV->FindTextMemPool);
    }

    if (CV->GotoLineNumber && TextIsReady) {
        i64 LineNumber = CLAMP((i64) 1, CV->GotoLineNumber, LastLine);

        CV->GotoLineNumber = 0;
        *Cursor = TEXTRangeFromLineNumber(
            &Patched.LineMap,
            (u64) LineNumber
        ).Min;
        *Mark = *Cursor;
        CV->CentreCursor = (
            !CV->ContainCursor ||
            LineNumber < TargetVisibleLineNumberRange.Min + 4 ||
            TargetVisibleLineNumberRange.Max - 4 < LineNumber
        );
    }

    UIParent(ContainerBox) {
        AppCodeSliceSignal Sig = {};

        ContainerBox->ViewOffset.X = (
            (f32) ScrollPosition.X.Index + ScrollPosition.X.Offset
        );
        ContainerBox->ViewOffset.Y = (
            CodeLineHeight * FMod(ScrollPosition.Y.Offset, 1.0f) +
            CodeLineHeight * (f32) (ScrollPosition.Y.Offset < 0.0f) -
            CodeLineHeight * (f32) (
                ScrollPosition.Y.Offset == -1.0f &&
                ScrollPosition.Y.Index == 1
            )
        );
        ContainerBox->ViewOffsetTarget = ContainerBox->ViewOffset;

        UIFocus(UI_FOCUS_KIND_ON) {
            Sig = AppCodeSlice(
                &SliceParams,
                Cursor,
                Mark,
                &CV->PreferredColumn,
                "code_slice"_s8
            );
        }

        if (UI_PRESSED(Sig.Base))
            AppCmd(APP_COMMAND_KIND_FOCUS_PANEL);

        if (UI_DRAGGING(Sig.Base) && !Sig.Base.EventKind) {
            if (!InRange(Sig.Base.Box->Rect, UIMouse()))
                CV->ContainCursor = TRUE;
            else
                Snap[AXIS_2D_X] = TRUE;
        }
    }

    if (TextIsReady) {
        u64 CursorLineNumber = TEXTLineNumberFromOffset(
            &Patched.LineMap,
            *Cursor
        );
        b32 CursorInRange = (
            1 <= CursorLineNumber && CursorLineNumber <= TotalLineCount
        );
        r1u64 CursorLineRange = TEXTRangeFromLineNumber(
            &Patched.LineMap,
            CursorLineNumber
        );

        Registers()->LineNumber = CursorLineNumber;
        Registers()->ColumnNumber = *Cursor - CursorLineRange.Min;

        f32 CursorAdvance = FontDimensionsFromTagSizeString(
            CodeFont,
            CodeFontSize,
            0.0f,
            CodeTabSize,
            StrPrefix(
                MemMapStrFromRng(
                    Scratch.MemPool,
                    &Patched.MemoryMap,
                    CursorLineRange
                ),
                *Cursor - CursorLineRange.Min
            )
        ).X;

        if (CV->ContainCursor) {
            CV->ContainCursor = FALSE;
            Snap[AXIS_2D_X] = TRUE;
            Snap[AXIS_2D_Y] = TRUE;
        }

        if (CV->CentreCursor) {
            CV->CentreCursor = FALSE;

            if (CursorInRange) {
                UIScrollPointTargetIndex(
                    &ScrollPosition.X,
                    CLAMP(
                        ScrollIndexRange[AXIS_2D_X].Min,
                        (i64) (CursorAdvance - CodeAreaDim.X / 2.0f),
                        ScrollIndexRange[AXIS_2D_X].Max
                    )
                );
                UIScrollPointTargetIndex(
                    &ScrollPosition.Y,
                    CLAMP(
                        ScrollIndexRange[AXIS_2D_Y].Min,
                        (
                            (i64) CursorLineNumber - 1 -
                            NumPossibleVisibleLines / 2 + 2
                        ),
                        ScrollIndexRange[AXIS_2D_Y].Max
                    )
                );
                Snap[AXIS_2D_X] = FALSE;
                Snap[AXIS_2D_Y] = FALSE;

                if (CV->InitialCentre) {
                    ScrollPosition.X.Offset = 0.0f;
                    ScrollPosition.Y.Offset = 0.0f;
                    CV->InitialCentre = FALSE;
                }
            }
        }

        if (Snap[AXIS_2D_X] && CursorInRange) {
            i64 CursorPX = (i64) (CursorAdvance + LineNumberWidthPX);
            i64 MinDelta = MIN(
                (i64) 0,
                (
                    CursorPX -
                    (i64) (BigGlyphAdvance * 4.0f) -
                    (i64) LineNumberWidthPX -
                    ScrollPosition.X.Index
                )
            );
            i64 MaxDelta = MAX(
                (i64) 0,
                (
                    CursorPX +
                    (i64) (BigGlyphAdvance * 4.0f) -
                    ScrollPosition.X.Index -
                    (i64) CodeAreaDim.X
                )
            );

            UIScrollPointTargetIndex(
                &ScrollPosition.X,
                CLAMP(
                    ScrollIndexRange[AXIS_2D_X].Min,
                    ScrollPosition.X.Index + MinDelta + MaxDelta,
                    ScrollIndexRange[AXIS_2D_X].Max
                )
            );
        }

        if (Snap[AXIS_2D_Y]) {
            i64 MinDelta = MIN(
                (i64) 0,
                (
                    MAX((i64) 0, (i64) CursorLineNumber - 4) -
                    TargetVisibleLineNumberRange.Min
                )
            );
            i64 MaxDelta = MAX(
                (i64) 0,
                (
                    (i64) CursorLineNumber + 4 -
                    TargetVisibleLineNumberRange.Min -
                    NumPossibleVisibleLines
                )
            );

            UIScrollPointTargetIndex(
                &ScrollPosition.Y,
                CLAMP(
                    (i64) 0,
                    ScrollPosition.Y.Index + MinDelta + MaxDelta,
                    LastLine - 1
                )
            );
        }
    }

    UISetNextFixedX(0.0f);
    UISetNextFixedY(CodeAreaDim.Y);
    UISetNextFixedWidth(PanelBoxDim.X - ScrollBarDim);
    UISetNextFixedHeight(ScrollBarDim);
    ScrollPosition.X = UIScrollBar(
        AXIS_2D_X,
        UI_PX(ScrollBarDim, 1.0f),
        ScrollPosition.X,
        ScrollIndexRange[AXIS_2D_X],
        (i64) CodeAreaDim.X
    );
    UISetNextFixedX(CodeAreaDim.X);
    UISetNextFixedY(0.0f);
    UISetNextFixedWidth(ScrollBarDim);
    UISetNextFixedHeight(PanelBoxDim.Y - ScrollBarDim);
    ScrollPosition.Y = UIScrollBar(
        AXIS_2D_Y,
        UI_PX(ScrollBarDim, 1.0f),
        ScrollPosition.Y,
        ScrollIndexRange[AXIS_2D_Y],
        NumPossibleVisibleLines
    );

    if (TextIsReady) {
        UISignal Sig = UISignalFromBox(ContainerBox);

        if (Sig.Scroll.X) {
            UIScrollPointTargetIndex(
                &ScrollPosition.X,
                CLAMP(
                    ScrollIndexRange[AXIS_2D_X].Min,
                    (
                        ScrollPosition.X.Index +
                        (i64) ((f32) Sig.Scroll.X * BigGlyphAdvance)
                    ),
                    ScrollIndexRange[AXIS_2D_X].Max
                )
            );
        }

        if (Sig.Scroll.Y) {
            UIScrollPointTargetIndex(
                &ScrollPosition.Y,
                CLAMP(
                    ScrollIndexRange[AXIS_2D_Y].Min,
                    ScrollPosition.Y.Index + Sig.Scroll.Y,
                    ScrollIndexRange[AXIS_2D_Y].Max
                )
            );
        }

        UIScrollPointClampIndex(
            &ScrollPosition.X,
            ScrollIndexRange[AXIS_2D_X]
        );
        UIScrollPointClampIndex(
            &ScrollPosition.Y,
            ScrollIndexRange[AXIS_2D_Y]
        );

        for (
            UIEvent* Evt = NULL;
            UI_MOUSE_OVER(Sig) && UINextEvent(&Evt);
        ) {
            if (
                Evt->Kind != UI_EVENT_KIND_SCROLL ||
                !(Evt->Modifiers & INPUT_MOD_KIND_CTRL) ||
                !(Evt->Modifiers & INPUT_MOD_KIND_SHIFT)
            ) {
                continue;
            }

            UIEatEvent(Evt);

            if (Evt->DeltaF32.Y < 0.0f)
                AppCmd(APP_COMMAND_KIND_INC_VIEW_FONT_SIZE);
            else if (Evt->DeltaF32.Y > 0.0f)
                AppCmd(APP_COMMAND_KIND_DEC_VIEW_FONT_SIZE);
        }
    }

    AppStoreViewScrollPosition(ScrollPosition);
    ReleaseScratch(Scratch);
}

APP_VIEW_UI_FUNC_DEF(Text)
{
    AppCodeViewState* CV = GetAppViewState(AppCodeViewState);
    TempArena Scratch = GetScratch(NULL, 0);
    Access* Acc = APP_STATE->FrameAccess;
    f32 MainFontSize = UITailFontSize();
    f32 BottomBarHeight = MainFontSize * 2.0f;
    r2f32 CodeAreaRect = Rng(
        Rect.X0,
        Rect.Y0,
        Rect.X1,
        Rect.Y1 - BottomBarHeight
    );
    r2f32 BottomBarRect = Rng(
        Rect.X0,
        Rect.Y1 - BottomBarHeight,
        Rect.X1,
        Rect.Y1
    );

    if (!CV->IsInitialised) {
        CV->IsInitialised = TRUE;
        CV->FindTextMemPool = AppPushViewMemPool();
        CV->PatchesMemPool = AppPushViewMemPool();
        CV->InitialCentre = TRUE;
        CV->CentreCursor = TRUE;
    }

    for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
        AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);
        Str8 Src = Registers()->FilePath;
        Str8 Dst = Cmd->Regs->FilePath;

        if (Kind == APP_COMMAND_KIND_PICK_FILE && Src.Size && Dst.Size)
            AppStoreViewExprStr(AppEvalStrFromFilePath(Scratch.MemPool, Dst));

        if (Kind == APP_COMMAND_KIND_UNDO)
            ++CV->RollbackPending;

        if (Kind == APP_COMMAND_KIND_REDO)
            --CV->RollbackPending;

        if (Kind == APP_COMMAND_KIND_SAVE)
            CV->SavePending = TRUE;
    }

    Registers()->FilePath = AppFilePathFromEval(AppFrameMemPool(), Eval);
    Registers()->Cursor = AppViewSettingValueFromName("cursor"_s8).U64;
    Registers()->Mark = AppViewSettingValueFromName("mark"_s8).U64;

    r1u64 TextRange = AppSpaceRangeFromEval(Eval);

    if (
        Eval.Space.Kind == EVAL_SPACE_KIND_FILE &&
        !TextRange.Min &&
        !AppViewSettingValueFromName("size"_s8).U64
    ) {
        TextRange.Max = U64_MAX;
    }

    Registers()->TextKey = AppKeyFromEvalSpaceRange(
        Eval.Space,
        TextRange,
        TRUE
    );

    if (Registers()->TextKey != CV->TextKey) {
        CV->TextKey = Registers()->TextKey;
        CV->SavedHash = {};
        CV->UndoDepth = 0;
        CV->UndoSubmitCount = 0;
    }

    u64 StoredCursor = Registers()->Cursor;
    u64 StoredMark = Registers()->Mark;
    u128 Hash = {};
    TEXTTextInfo Info = TEXTTextInfoFromKey(Acc, Registers()->TextKey, &Hash);
    Str8 Data = CDataFromHash(Acc, Hash);

    if (CV->SavedHash == u128{})
        CV->SavedHash = Hash;

    if (
        CV->Patches.Count &&
        (
            Hash != CV->PatchesBaseHash ||
            Hash == CV->Patches.Tail->V.Hash
        )
    ) {
        TEXTPatchNode* Landed = CV->Patches.Tail;

        if (Landed->V.Hash != Hash) {
            for (
                Landed = CV->Patches.Head;
                Landed && Landed->V.Hash != Hash;
                Landed = Landed->Next
            );
        }

        for (b32 Done = FALSE; CV->Patches.Head && !Done; ) {
            TEXTPatchNode* Node = CV->Patches.Head;

            Done = (Node == Landed);
            DLL_REMOVE(CV->Patches.Head, CV->Patches.Tail, Node);
            --CV->Patches.Count;
        }

        CV->PatchesBaseHash = Hash;
    }

    if (!CV->Patches.Count) {
        CV->PatchesBaseHash = Hash;
        ArenaClear(CV->PatchesMemPool);
    }

    if (!CV->Patches.Count && CV->RollbackPending) {
        i64 Depth = (i64) CV->UndoDepth + CV->RollbackPending;
        u64 Rewind = CV->UndoSubmitCount + (u64) MAX((i64) 0, Depth);
        u128 TargetHash = {};

        if (Depth >= 0 && Rewind < C_KEY_HASH_HISTORY_COUNT)
            TargetHash = CHashFromKey(Registers()->TextKey, Rewind);

        Str8 Target = CDataFromHash(Acc, TargetHash);
        Str8 Current = CDataFromHash(
            Acc,
            CHashFromKey(Registers()->TextKey, 0)
        );

        if (Target.Size) {
            u64 Prefix = 0;

            for (
                ;
                Prefix < Current.Size &&
                Prefix < Target.Size &&
                Current.Str[Prefix] == Target.Str[Prefix];
                ++Prefix
            );

            Registers()->Cursor = Prefix;

            if (Target.Size > Current.Size)
                Registers()->Cursor += Target.Size - Current.Size;

            Registers()->Mark = Registers()->Cursor;

            Arena* MemPool = ArenaAlloc(
                __Params.CommitSize = Target.Size + ARENA_HEADER_SIZE,
                __Params.ReserveSize = Target.Size + ARENA_HEADER_SIZE
            );
            u8* Base = ArenaPushArray(MemPool, u8, Target.Size);

            MemCpy(Base, Target.Str, Target.Size);
            CSubmitData(
                Registers()->TextKey,
                &MemPool,
                Str(Base, Target.Size)
            );
            CV->UndoDepth = (u64) Depth;
            ++CV->UndoSubmitCount;
            CV->ContainCursor = TRUE;
            Info = TEXTTextInfoFromKey(Acc, Registers()->TextKey, &Hash);
            Data = CDataFromHash(Acc, Hash);
            CV->PatchesBaseHash = Hash;
            AppRequestFrame();
        }

        CV->RollbackPending = 0;
    }

    if (!CV->Patches.Count && CV->SavePending) {
        u128 NewestHash = CHashFromKey(Registers()->TextKey, 0);

        if (
            Registers()->FilePath.Size &&
            !TextRange.Min &&
            TextRange.Max == U64_MAX
        ) {
            if (
                FSWriteFile(
                    Registers()->FilePath,
                    CDataFromHash(Acc, NewestHash)
                )
            ) {
                CV->SavedHash = NewestHash;
            } else {
                LogError(
                    "Could not save `%S`",
                    PRINT_STR(Registers()->FilePath)
                );
            }
        }

        CV->SavePending = FALSE;
    }

    if (CV->Patches.Count && (CV->SavePending || CV->RollbackPending))
        AppRequestFrame();

    b32 KeyHasData = (
        Hash != u128{} && 
        Info.LinesCount
    );
    b32 FileIsMissing = (
        !KeyHasData &&
        Registers()->FilePath.Size &&
        !SystemGetFileProperties(Registers()->FilePath).Modified
    );
    b32 IsLoading = (
        !FileIsMissing &&
        !Info.LinesCount &&
        Eval.Msgs.MaxKind == EVAL_MSG_KIND_NULL &&
        Eval.Space.Kind != EVAL_SPACE_KIND_NULL
    );

    if (FileIsMissing) {
        UIWidthFill() {
            UIHeightFill() {
                UIColumn() {
                    UIPadding(UI_PERCENT(1.0f, 0.0f)) {
                        UIPreferredHeight(UI_EM(3.0f, 1.0f)) {
                            UIRow() {
                                UIPadding(UI_PERCENT(1.0f, 0.0f)) {
                                    UIPreferredWidth(UI_TEXT_DIM(1.0f, 1.0f)) {
                                        UITag("weak"_s8) {
                                            AppFont(APP_FONT_SLOT_ICONS) {
                                                UILabel(
                                                    APP_ICON_KIND_TEXT_TABLE[
                                                        APP_ICON_KIND_WARNING_BIG
                                                    ]
                                                );
                                            }

                                            UILabel(
                                                "Could not find \"%S\".",
                                                PRINT_STR(Registers()->FilePath)
                                            );
                                        }
                                    }
                                }
                            }

                            UIRow() {
                                UIPadding(UI_PERCENT(1.0f, 0.0f)) {
                                    UIPreferredWidth(UI_TEXT_DIM(10.0f, 1.0f)) {
                                        UICornerRadius(UIHeadFontSize() / 3.0f) {
                                            UIFocus(UI_FOCUS_KIND_ON) {
                                                UITextAlignment(UI_TEXT_ALIGN_CENTRE) {
                                                    UITag("pop"_s8) {
                                                        UISignal Sig = UIButton(
                                                            "Find alternative..."_s8
                                                        );

                                                        if (UI_CLICKED(Sig)) {
                                                            AppCmd(
                                                                APP_COMMAND_KIND_RUN_COMMAND,
                                                                __Registers.CommandName = APP_COMMAND_KIND_INFO_TABLE[
                                                                    APP_COMMAND_KIND_PICK_FILE
                                                                ].String
                                                            );
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    AppStoreViewLoadingInfo(
        IsLoading, 
        Info.BytesProcessed, 
        Info.BytesRemaining
    );

    if (IsLoading)
        AppRequestFrame();

    if (!FileIsMissing && Eval.Space.Kind != EVAL_SPACE_KIND_NULL) {
        UIFontSize(
            AppSettingFromNameF32("code_font_size"_s8)
        ) {
            AppCodeViewBuild(
                Scratch.MemPool, 
                CV, 
                CodeAreaRect, 
                Data, 
                &Info
            );
        }
    }

    if (!FileIsMissing && KeyHasData) {
        UIFontSize(MainFontSize) {
            UISetNextRect(Shift(BottomBarRect, Vec(-Rect.X0, -Rect.Y0)));
            UISetNextFlags(UI_BOX_KIND_DRAW_BACKGROUND);

            UIRow() {
                UITextAlignment(UI_TEXT_ALIGN_CENTRE) {
                    UIPreferredWidth(UI_TEXT_DIM(10.0f, 1.0f)) {
                        UITag("weak"_s8) {
                            AppFont(APP_FONT_SLOT_CODE) {
                                if (Registers()->FilePath.Size) {
                                    UILabel(Registers()->FilePath);
                                    UISpacer(UI_EM(1.5f, 1.0f));
                                }

                                UILabel(
                                    "Line: %llu, Column: %llu, Offset: 0x%llx",
                                    Registers()->LineNumber,
                                    1 + Registers()->ColumnNumber,
                                    Registers()->Cursor
                                );
                                UISpacer(UI_PERCENT(1.0f, 0.0f));
                                UILabel(
                                    (
                                        CV->Patches.Count ||
                                        CHashFromKey(
                                            Registers()->TextKey,
                                            0
                                        ) != CV->SavedHash
                                    )
                                        ? "(modified)"_s8
                                        : "(saved)"_s8
                                );
                                UILabel(
                                    (Info.LineEndKind == TEXT_LINE_END_KIND_LF)
                                        ? "lf"_s8
                                        : (Info.LineEndKind == TEXT_LINE_END_KIND_CRLF)
                                            ? "crlf"_s8
                                            : "bin"_s8
                                );
                            }
                        }
                    }
                }
            }
        }
    }

    if (Registers()->Cursor != StoredCursor)
        AppStoreViewParameterU64("cursor"_s8, Registers()->Cursor);

    if (Registers()->Mark != StoredMark)
        AppStoreViewParameterU64("mark"_s8, Registers()->Mark);

    ReleaseScratch(Scratch);
}
