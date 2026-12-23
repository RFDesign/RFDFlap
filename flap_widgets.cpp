#include "nc_arena.h"
#include "nc_application.h"
#include "nc_atomics.h"
#include "nc_draw.h"
#include "nc_http.h"
#include "nc_memory.h"
#include "nc_ui_components.h"
#include "nc_render.h"
#include "nc_profile.h"

#include "flv_token.h"
#include "flv_stdlib.h"
#include "flv_compile.h"
#include "flv_run.h"

#include "flap_graph.h"
#include "flap_raster.h"
#include "flap_widgets.h"

global readonly FLAPGraphSettingInfo FLAP_GRAPH_SETTING_INFO_TABLE[FLAP_GRAPH_SETTING_KIND_COUNT] = {
    {
        Str8Lit("lock_y"),
        Str8Lit("Lock Y Axis")
    },
    {
        Str8Lit("show_minimap"),
        Str8Lit("Show Minimap")
    },
    {
        Str8Lit("show_flags"),
        Str8Lit("Show Flags")
    },
    {
        Str8Lit("show_modes"),
        Str8Lit("Show Modes")
    },
    {
        Str8Lit("time_from_cursor"),
        Str8Lit("Relative To Cursor")
    },
    {
        Str8Lit("show_map_tiles"),
        Str8Lit("Show Map Tiles")
    }
};

INTERNAL b32
FLAPScalarKindIsChar(FLIScalarKind Kind)
{
    b32 Result = (
        Kind == FLI_SCALAR_KIND_CHAR4 ||
        Kind == FLI_SCALAR_KIND_CHAR16 ||
        Kind == FLI_SCALAR_KIND_CHAR64
    );
 
    return Result;
}

internal u64
FLAPTablePositionFromRow(FLVRenderTable const* Table, u64 Row)
{
    u64 Result = Row;
 
    if (Table->Mask) {
        u64 Low = 0;
        u64 High = FLVSeriesWordCount(Table->SampleCount);
 
        while (High - Low > 1) {
            u64 Mid = Low + (High - Low) / 2;
 
            if (Table->Rank[Mid] <= Row)
                Low = Mid;
            else
                High = Mid;
        }
 
        u64 Word = Table->Mask[Low];
 
        for (u64 Skip = Row - Table->Rank[Low]; Skip; --Skip)
            Word &= Word - 1;
 
        Result = (Low << 6) + Ctz64(Word);
    }
 
    return Result;
}

internal Str8
FLAPStrFromCell(
    Arena* MemPool,
    FLAPTableCtx* Data,
    u32 ColumnIndex,
    u64 Row,
    u64 Sample
) {
    FLVRenderTableColumn const* Column = &Data->Table->Columns[ColumnIndex];
    FLVColumn const* Ref = &Data->Columns[ColumnIndex];
    Str8 Result = "-"_s8;
 
    if (Column->IsMissing)
        return Result;
 
    if (Column->Column != FLV_COLUMN_NONE) {
        if (Ref->IsMissing)
            return Result;
 
        if (FLAPScalarKindIsChar(Ref->Kind)) {
            u8 const* Chars = (u8 const*) Ref->Data + Sample * Ref->ElementSize;
            u64 Size = 0;
 
            for ( ; Size < Ref->ElementSize && Chars[Size]; ++Size);
 
            Result = Str((u8*) Chars, Size);
        } else {
            f64 Value = FLVColumnF64At(Ref, Sample);
            b32 IsInteger = (
                Ref->Scale == 1.0 &&
                Ref->Kind != FLI_SCALAR_KIND_F32 &&
                Ref->Kind != FLI_SCALAR_KIND_F64
            );
 
            if (Value != Value) {
            } else if (IsInteger) {
                Result = ArenaPushStrFmt(MemPool, "%lld", (i64) Value);
            } else {
                Result = ArenaPushStrFmt(MemPool, "%.3f", Value);
            }
        }
    } else {
        u8 const* Bytes = (u8 const*) Column->Values + Row * Column->Width;
 
        if (FLAPScalarKindIsChar(Column->Kind)) {
            u64 Size = 0;
 
            for ( ; Size < Column->Width && Bytes[Size]; ++Size);
 
            Result = Str((u8*) Bytes, Size);
        } else if (Column->Kind == FLI_SCALAR_KIND_F64) {
            f64 Value = 0.0;
 
            MemCpy(&Value, Bytes, sizeof(Value));
 
            if (Value == Value)
                Result = ArenaPushStrFmt(MemPool, "%.3f", Value);
        } else {
            i64 Value = 0;
 
            MemCpy(&Value, Bytes, sizeof(Value));
 
            if (Value != FLV_I64_HOLE)
                Result = ArenaPushStrFmt(MemPool, "%lld", Value);
        }
    }
 
    return Result;
}

INTERNAL u64
FLAPTimeIsFlagged(FLAPTableCtx* Ctx, u64 TimeUSecs)
{
    u64 Result = 0;

    for (
        u32 FlagIndex = 0;
        FlagIndex < MIN(Ctx->FlagsCount, (u32) 64);
        ++FlagIndex
    ) {
        FLVRenderFlag const* Flag = Ctx->Flags[FlagIndex];

        for (u64 Index = 0; Index < Flag->Count; ++Index) {
            if (InRange(Flag->Ranges[Index], TimeUSecs)) {
                Result |= 1ULL << FlagIndex;
                break;
            }
        }
    }

    return Result;
}

INTERNAL
UI_BOX_CUSTOM_DRAW(FLAPTableRowDraw)
{
    TempArena Scratch = GetScratch(NULL, 0);
    u64* Data = (u64*) UserData;
    f32 Width = FloorF32(0.25f * Box->FontSize);
    f32 X = Box->Rect.X0;

    for (u64 Bits = Data[0]; Bits; Bits &= Bits - 1, X += Width) {
        DrawRect(
            Rng(X, Box->Rect.Y0, X + Width, Box->Rect.Y1),
            UIColourFromTagsKeyName(
                Box->TagsKey,
                ArenaPushStrFmt(
                    Scratch.MemPool,
                    "curve_%u",
                    7 - (u32) (Ctz64(Bits) % 8)
                )
            ),
            0.0f,
            0.0f,
            0.0f
        );
    }

    if (Data[1]) {
        DrawRect(
            Rng(
                Box->Rect.X0,
                Box->Rect.Y0,
                Box->Rect.X1,
                Box->Rect.Y0 + 1.0f
            ),
            UIColourFromTagsKeyName(Box->TagsKey, "selection"_s8),
            0.0f,
            0.0f,
            0.0f
        );
    }

    ReleaseScratch(Scratch);
}

INTERNAL Str8
FLAPFlagLine(
    Arena* MemPool,
    FLAPGraphClock const* Clock,
    FLVProgram const* Program,
    FLVRenderItem* Items,
    u64 Row
) {
    Str8 Result = ""_s8;

    for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
        if (Program->Emits[Index].DisplayKind != TOKEN_KIND_FLAG)
            continue;

        FLVRenderItem const* Item = &Items[Index];
        Str8 Label = Program->Strings[Program->Emits[Index].LabelStringIndex];
        u64 Lines = Item->IsMissing 
            ? 1 
            : 1 + Item->Flag.Count;

        if (Row >= Lines) {
            Row -= Lines;
            continue;
        }

        if (!Row) {
            Result = Item->IsMissing
                ? ArenaPushStrFmt(MemPool, "%S: missing", PRINT_STR(Label))
                : ArenaPushStrFmt(
                    MemPool,
                    "%S: %llu, total %S",
                    PRINT_STR(Label),
                    Item->Flag.Count,
                    PRINT_STR(
                        FLAPGraphStrFromTime(
                            MemPool,
                            NULL,
                            Item->Flag.TotalDurationUSecs,
                            3,
                            FALSE
                        )
                    )
                );
        } else {
            r1u64 Range = Item->Flag.Ranges[Row - 1];

            Result = ArenaPushStrFmt(
                MemPool,
                "  %S for %S",
                PRINT_STR(
                    FLAPGraphStrFromTime(MemPool, Clock, Range.Min, 3, FALSE)
                ),
                PRINT_STR(
                    FLAPGraphStrFromTime(
                        MemPool,
                        NULL,
                        Length(Range),
                        3,
                        FALSE
                    )
                )
            );
        }

        break;
    }

    return Result;
}

INTERNAL b32
FLAPTableCtxFromParams(
    Arena* MemPool,
    FLAPTableParams* Params,
    OUT FLAPTableCtx* Ctx
) {
    FLVProgram const* Program = Params->Program;
    FLVRenderItem* Items = Params->Items;
    FLVRenderTable const* Table = &Items[Params->HeadEmit].Table;
    b32 Result = TRUE;

    MemZero(Ctx, sizeof(*Ctx));
    Ctx->Table = Table;
    Ctx->Program = Program;
    Ctx->Clock = Params->Clock;
    Ctx->Columns = ArenaPushArrayZero(
        MemPool,
        FLVColumn,
        Table->ColumnCount
    );
    Ctx->Flags = ArenaPushArrayZero(
        MemPool,
        FLVRenderFlag const*,
        Program->EmitCount
    );

    Result &= FLVColumnInit(
        Params->Acc,
        Params->Flight,
        Params->FLI,
        Table->TimeColumn,
        0,
        &Ctx->Time
    );

    for (u32 Index = 0; Index < Table->ColumnCount; ++Index) {
        FLVRenderTableColumn const* Column = &Table->Columns[Index];

        if (Column->Column != FLV_COLUMN_NONE) {
            Result &= FLVColumnInit(
                Params->Acc,
                Params->Flight,
                Params->FLI,
                Column->Column,
                0,
                &Ctx->Columns[Index]
            );
        }
    }

    for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
        if (
            Program->Emits[Index].DisplayKind == TOKEN_KIND_FLAG &&
            !Items[Index].IsMissing
        ) {
            Ctx->Flags[Ctx->FlagsCount++] = &Items[Index].Flag;
        }
    }

    return Result;
}

INTERNAL void
FLAPTable(
    FLAPTableParams* Params, 
    r2f32 Rect
) {
    TempArena Scratch = GetScratch(NULL, 0);
    FLVProgram const* Program = Params->Program;
    FLVRenderItem* Items = Params->Items;
    FLVRenderTable const* Table = &Items[Params->HeadEmit].Table;
    FLAPTableCtx TableCtx = {};
    u32 ColumnCount = Table->ColumnCount + 1;

    FLAPTableCtxFromParams(Scratch.MemPool, Params, &TableCtx);

    UIScrollListParameters ListParams = {};
    UIScrollListSignal ListSig = {};
    r1i64 Visible = {};
    v2f32 Mouse = UIMouse();
    v4f32 SelectColour = UIColourFromName("selection"_s8);
    v4f32 CursorColour = UIColourFromName("cursor"_s8);
    v4f32 HoverColour = UIColourFromName("hover"_s8);
    b32 HasCursor = (
        APP_STATE->HoverRegistersSlot == APP_REGISTERS_SLOT_TIME_USECS &&
        AppGetHoverRegisters()->Config == Params->Time
    );
    u64 CursorTimeUSecs = AppGetHoverRegisters()->TimeUSecs;
    r2f32 RowRect = {};
    i64 MouseRow = -1;
    i64 RowMin = 0;
    i64 RowMax = 0;
    i64 ColumnMin = 1;
    i64 ColumnMax = (i64) ColumnCount;

    HoverColour.W *= 0.1f;
    ListParams.Kind = UI_SCROLL_LIST_KIND_ALL;
    ListParams.DimensionsPX = Vec(
        Length(Rect).X,
        Length(Rect).Y - UIHeadPXHeight()
    );
    ListParams.RowHeightPX = UIHeadPXHeight();
    ListParams.CursorRange.Max.X = (i64) ColumnCount;
    ListParams.CursorRange.Max.Y = (i64) Table->RowCount;
    ListParams.ItemRange = Rng((i64) 0, (i64) Table->RowCount);
    ListParams.CursorMinIsEmptySelection[AXIS_2D_X] = TRUE;
    ListParams.CursorMinIsEmptySelection[AXIS_2D_Y] = TRUE;

    UITableFmt(ColumnCount, Params->Percents, "###table_%u", Params->Key) {
        UITag("weak"_s8) {
            UIOmitFlags(UI_BOX_KIND_DRAW_SIDE_LEFT) {
                UITableVector() {
                    for (u32 Index = 0; Index < ColumnCount; ++Index) {
                        b32 IsChar = (
                            Index &&
                            FLAPScalarKindIsChar(
                                Table->Columns[Index - 1].Kind
                            )
                        );

                        UITextAlignment(
                            IsChar
                                ? UI_TEXT_ALIGN_LEFT
                                : UI_TEXT_ALIGN_RIGHT
                        ) {
                            UITableCell() {
                                UILabel(
                                    "%S###h%u",
                                    PRINT_STR(
                                        Index
                                            ? Program->Strings[
                                                Table->Columns[
                                                    Index - 1
                                                ].LabelStringIndex
                                            ]
                                            : "time"_s8
                                    ),
                                    Index
                                );
                            }
                        }
                    }
                }
            }
        }

        UISetNextPreferredWidth(UI_PX(ListParams.DimensionsPX.X, 1.0f));
        UISetNextPreferredHeight(UI_PX(ListParams.DimensionsPX.Y, 1.0f));

        UIBox* ListBox = UIBuildBoxFromStrFmt(
            UI_BOX_KIND_MOUSE_CLICKABLE,
            "###table_rows_%u",
            Params->Key
        );
        b32 IsHot = (UIHotKey() == ListBox->Key);

        UIParent(ListBox) {
            UIScrollList(
                &ListParams,
                Params->Scroll,
                Params->Cursor,
                Params->Mark,
                &Visible,
                &ListSig
            ) {
                RowMin = MAX(
                    MIN(Params->Cursor->Y, Params->Mark->Y),
                    (i64) 1
                );

                if (Params->Cursor->Y) {
                    RowMax = MIN(
                        MAX(Params->Cursor->Y, Params->Mark->Y),
                        (i64) Table->RowCount
                    );
                }

                if (Params->Cursor->X && Params->Mark->X) {
                    ColumnMin = MIN(Params->Cursor->X, Params->Mark->X);
                    ColumnMax = MAX(Params->Cursor->X, Params->Mark->X);
                }

                UIOmitFlags(
                    UI_BOX_KIND_DRAW_SIDE_BOTTOM |
                    UI_BOX_KIND_DRAW_SIDE_LEFT
                ) {
                    AppFont(APP_FONT_SLOT_CODE) {
                        for (
                            i64 Row = Visible.Min;
                            Row <= Visible.Max && Row < (i64) Table->RowCount;
                            ++Row
                        ) {
                            u64 Sample = FLVSeriesSampleIndex(
                                Table->Ranges,
                                Table->RangesCount,
                                FLAPTablePositionFromRow(Table, (u64) Row)
                            );
                            u64 TimeUSecs = FLVTimeAt(
                                &TableCtx.Time,
                                Sample
                            );
                            b32 IsSelectedRow = (
                                RowMin <= Row + 1 &&
                                Row + 1 <= RowMax
                            );
                            u64* RowDraw = ArenaPushArrayZero(
                                UIBuildMemPool(),
                                u64,
                                2
                            );
                            UIBox* RowBox = UITableVectorBegin();

                            RowDraw[0] = FLAPTimeIsFlagged(
                                &TableCtx,
                                TimeUSecs
                            );

                            if (HasCursor && TimeUSecs <= CursorTimeUSecs) {
                                u64 NextTimeUSecs = TimeUSecs + 1;

                                if (Row + 1 < (i64) Table->RowCount) {
                                    NextTimeUSecs = FLVTimeAt(
                                        &TableCtx.Time,
                                        FLVSeriesSampleIndex(
                                            Table->Ranges,
                                            Table->RangesCount,
                                            FLAPTablePositionFromRow(
                                                Table,
                                                (u64) Row + 1
                                            )
                                        )
                                    );
                                }

                                RowDraw[1] = (
                                    CursorTimeUSecs < NextTimeUSecs
                                );
                            }

                            if (RowDraw[0] | RowDraw[1]) {
                                UIBoxEquipCustomDraw(
                                    RowBox,
                                    FLAPTableRowDraw,
                                    RowDraw
                                );
                            }

                            if (
                                Mouse.Y >= RowBox->Rect.Y0 &&
                                Mouse.Y < RowBox->Rect.Y1 &&
                                Mouse.Y >= ListBox->Rect.Y0 &&
                                Mouse.Y < ListBox->Rect.Y1
                            ) {
                                MouseRow = Row;

                                if (IsHot) {
                                    RowBox->Kind |= UI_BOX_KIND_DRAW_BACKGROUND;
                                    RowBox->BackgroundColour = HoverColour;
                                }
                            }

                            RowRect = RowBox->Rect;

                            for (
                                u32 Index = 0;
                                Index < ColumnCount;
                                ++Index
                            ) {
                                b32 IsChar = (
                                    Index &&
                                    FLAPScalarKindIsChar(
                                        Table->Columns[Index - 1].Kind
                                    )
                                );
                                Str8 String = Index
                                    ? FLAPStrFromCell(
                                        UIBuildMemPool(),
                                        &TableCtx,
                                        Index - 1,
                                        (u64) Row,
                                        Sample
                                    )
                                    : FLAPGraphStrFromTime(
                                        UIBuildMemPool(),
                                        TableCtx.Clock,
                                        TimeUSecs,
                                        3,
                                        FALSE
                                    );
                                b32 IsEmpty = (
                                    !IsChar &&
                                    String.Size == 1 &&
                                    String.Str[0] == '-'
                                );
                                UIBoxKind CellFlags = 0;

                                if (
                                    IsSelectedRow &&
                                    ColumnMin <= (i64) Index + 1 &&
                                    (i64) Index + 1 <= ColumnMax
                                ) {
                                    CellFlags |= UI_BOX_KIND_DRAW_BACKGROUND;
                                }

                                if (
                                    Params->Cursor->Y == Row + 1 &&
                                    Params->Cursor->X == (i64) Index + 1
                                ) {
                                    CellFlags |= UI_BOX_KIND_DRAW_BORDER;
                                }

                                UITextAlignment(
                                    IsChar
                                        ? UI_TEXT_ALIGN_LEFT
                                        : UI_TEXT_ALIGN_RIGHT
                                ) {
                                    if (CellFlags) {
                                        UISetNextFlags(CellFlags);
                                        UISetNextBackgroundColour(
                                            SelectColour
                                        );
                                        UISetNextBorderColour(CursorColour);
                                    }

                                    UITag(IsEmpty ? "weak"_s8 : ""_s8) {
                                        UITableCell() {
                                            UILabel(
                                                "%S###c%u",
                                                PRINT_STR(String),
                                                Index
                                            );
                                        }
                                    }
                                }
                            }

                            UITableVectorEnd();
                        }
                    }
                }
            }
        }

        UISignal Sig = UISignalFromBox(ListBox);

        if (UI_RIGHT_CLICKED(Sig)) {
            AppCmd(
                APP_COMMAND_KIND_PUSH_QUERY,
                __Registers.View = Params->SettingsView,
                __Registers.UI = ListBox->Key,
                __Registers.OffsetPX = Vec(
                    UIMouse().X - ListBox->Rect.X0,
                    UIMouse().Y - ListBox->Rect.Y1
                ),
                __Registers.Expression = ArenaPushStrFmt(
                    UIBuildMemPool(),
                    "query:config.$%llx",
                    Params->SettingsView
                ),
                __Registers.DoImplicitRoot = TRUE,
                __Registers.DoSmall = TRUE,
                __Registers.DoLister = TRUE
            );
        }

        if (
            UI_DRAGGING(Sig) &&
            !UI_PRESSED(Sig) &&
            MouseRow < 0 &&
            Table->RowCount
        ) {
            i64 Step = (Mouse.Y < ListBox->Rect.Y0)
                ? -1
                : (Mouse.Y >= ListBox->Rect.Y1)
                    ? 1
                    : 0;

            MouseRow = (Step < 0)
                ? Visible.Min
                : MIN(Visible.Max, (i64) Table->RowCount - 1);

            if (Step) {
                UIScrollPointTargetIndex(
                    Params->Scroll,
                    CLAMP(
                        (i64) 0,
                        Params->Scroll->Index + Step,
                        (i64) Table->RowCount - 1
                    )
                );
                AppRequestFrame();
            }
        }

        if (MouseRow >= 0) {
            f32 Fraction = (Mouse.X - RowRect.X0) / Length(RowRect).X;
            i64 MouseColumn = 0;

            for (
                ;
                MouseColumn + 1 < (i64) ColumnCount &&
                Fraction >= *Params->Percents[MouseColumn];
                ++MouseColumn
            ) {
                Fraction -= *Params->Percents[MouseColumn];
            }

            if (UI_DRAGGING(Sig)) {
                Params->Cursor->X = MouseColumn + 1;
                Params->Cursor->Y = MouseRow + 1;

                if (UI_PRESSED(Sig)) {
                    AppCmd(APP_COMMAND_KIND_FOCUS_PANEL);

                    if (
                        !(Sig.EventKind & INPUT_MOD_KIND_SHIFT) ||
                        !Params->Mark->Y
                    ) {
                        *Params->Mark = *Params->Cursor;
                    }
                }
            }

            if (UI_HOVERING(Sig) && !TableCtx.Time.IsMissing) {
                AppRegistersScope(
                    __Registers.TimeUSecs = FLVTimeAt(
                        &TableCtx.Time,
                        FLVSeriesSampleIndex(
                            Table->Ranges,
                            Table->RangesCount,
                            FLAPTablePositionFromRow(Table, (u64) MouseRow)
                        )
                    ),
                    __Registers.FilePath = ConfigNodeChildFromStr(
                        ConfigNodeFromID(Params->Time),
                        "file"_s8
                    )->Head->String,
                    __Registers.Config = Params->Time,
                    __Registers.UI = {}
                ) {
                    AppSetHoverRegisters(APP_REGISTERS_SLOT_TIME_USECS);
                }
            }
        }

        for (
            UIEvent* Evt = NULL;
            RowMax && UIIsFocusActive() && UINextEvent(&Evt);
        ) {
            if (!(Evt->Flags & UI_EVENT_FLAG_COPY))
                continue;

            Str8List Parts = {};

            for (i64 Row = RowMin - 1; Row < RowMax; ++Row) {
                u64 Sample = FLVSeriesSampleIndex(
                    Table->Ranges,
                    Table->RangesCount,
                    FLAPTablePositionFromRow(Table, (u64) Row)
                );

                for (i64 Column = ColumnMin - 1; Column < ColumnMax; ++Column) {
                    ListPush(
                        Scratch.MemPool,
                        &Parts,
                        Column
                            ? FLAPStrFromCell(
                                Scratch.MemPool,
                                &TableCtx,
                                (u32) Column - 1,
                                (u64) Row,
                                Sample
                            )
                            : FLAPGraphStrFromTime(
                                Scratch.MemPool,
                                TableCtx.Clock,
                                FLVTimeAt(&TableCtx.Time, Sample),
                                3,
                                FALSE
                            )
                    );
                    ListPush(
                        Scratch.MemPool,
                        &Parts,
                        (Column + 1 < ColumnMax)
                            ? "\t"_s8
                            : "\n"_s8
                    );
                }
            }

            SetClipboardText(StrListJoin(Scratch.MemPool, &Parts, NULL));
            UIEatEvent(Evt);
        }
    }

    ReleaseScratch(Scratch);
}

INTERNAL void
FLAPFlagList(
    FLAPFlagListParams* Params,
    r2f32 Rect
) {
    FLVProgram const* Program = Params->Program;
    FLVRenderItem* Items = Params->Items;
    u64 LineCount = 0;
 
    for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
        if (Program->Emits[Index].DisplayKind == TOKEN_KIND_FLAG) {
            LineCount += Items[Index].IsMissing
                ? 1
                : 1 + Items[Index].Flag.Count;
        }
    }
 
    UIScrollListParameters ListParams = {};
    UIScrollListSignal ListSig = {};
    r1i64 Visible = {};
 
    ListParams.Kind = UI_SCROLL_LIST_KIND_ALL;
    ListParams.DimensionsPX = Length(Rect);
    ListParams.RowHeightPX = UIHeadPXHeight();
    ListParams.CursorRange.Max.Y = (i64) LineCount;
    ListParams.ItemRange = Rng((i64) 0, (i64) LineCount);
    ListParams.CursorMinIsEmptySelection[AXIS_2D_Y] = TRUE;
 
    UIScrollList(
        &ListParams,
        Params->Scroll,
        Params->Cursor,
        Params->Mark,
        &Visible,
        &ListSig
    ) {
        for (
            i64 Row = Visible.Min;
            Row <= Visible.Max && Row < (i64) LineCount;
            ++Row
        ) {
            UIWidthFill() {
                UILabel(
                    FLAPFlagLine(
                        UIBuildMemPool(),
                        Params->Clock,
                        Program,
                        Items,
                        (u64) Row
                    )
                );
            }
        }
    }
}

INTERNAL void
FLAPErrorList(FLAPErrorListParams *Params, r2f32 Rect)
{
    UIScrollListParameters ListParams = {};
    UIScrollListSignal ListSig = {};
    r1i64 Visible = {};

    ListParams.Kind = UI_SCROLL_LIST_KIND_ALL;
    ListParams.DimensionsPX = Length(Rect);
    ListParams.RowHeightPX = UIHeadPXHeight();
    ListParams.CursorRange.Max.Y = (i64) Params->Errors->Count;
    ListParams.ItemRange = Rng((i64) 0, (i64) Params->Errors->Count);
    ListParams.CursorMinIsEmptySelection[AXIS_2D_Y] = TRUE;

    UIScrollList(
        &ListParams,
        Params->Scroll,
        Params->Cursor,
        Params->Mark,
        &Visible,
        &ListSig
    ) {
        Str8Node* Node = Params->Errors->Head;

        for (i64 Row = 0; Row < Visible.Min && Node; ++Row)
            Node = Node->Next;

        for (
            i64 Row = Visible.Min;
            Row < Visible.Max && Node;
            ++Row, Node = Node->Next
        ) {
            UIWidthFill() {
                UILabel(Node->String);
            }
        }
    }
}

INTERNAL FLAPGraphMetrics
FLAPGraphMetricsFromFontSize(f32 FontSize)
{
    FLAPGraphMetrics Result = {};

    Result.ColumnsPerUnit = 1;
    Result.Gutter = 9.0f * FontSize;
    Result.ValueTick = 3.0f * FontSize;
    Result.TimeTick = 12.0f * FontSize;
    Result.MarkerSpacing = 8.0f;
    Result.LineWidth = 1.5f;
    Result.SnapRadius = 6.0f;
    Result.Minimap = 3.0f * FontSize;

    return Result;
}

INTERNAL b32
FLAPGraphEmitIsCurve(
    FLVProgram const* Program, 
    FLVRenderItem* Items, 
    u32 Index
) {
    b32 Result = (
        Program->Emits[Index].DisplayKind == TOKEN_KIND_GRAPH &&
        !Items[Index].IsMissing &&
        Items[Index].Kind == FLV_RENDER_KIND_CURVE
    );

    return Result;
}

INTERNAL f32
FLAPGraphTickStep(f32 Range, u32 MaxTicks)
{
    f32 Raw = Range / (f32) MaxTicks;
    f32 Magnitude = PowF32(10.0f, FloorF32(Log10F32(Raw)));
    f32 Norm = Raw / Magnitude;
    f32 Result = Magnitude * (
        (Norm <= 1.0f) 
            ? 1.0f 
            : (Norm <= 2.0f) 
                ? 2.0f 
                : (Norm <= 5.0f) 
                    ? 5.0f 
                    : 10.0f
    );

    return Result;
}

INTERNAL u64
FLAPGraphTickUSecs(u64 SpanUSecs, u32 MaxTicks, b32 IsClock)
{
    readonly local u32 ClockSecs[] = {
           1,    2,     5,    10,    15,    30,
          60,  120,   300,   600,   900,  1800,
        3600, 7200, 10800, 21600, 43200, 86400
    };
    f32 TickStep = FLAPGraphTickStep(
        (f32) SpanUSecs / 1000000.0f,
        MaxTicks
    );
    u64 Result = MAX((u64) (TickStep * 1000000.0f + 0.5f), (u64) 1);

    if (IsClock && Result > MILLION(1)) {
        u64 Raw = SpanUSecs / MaxTicks;
        u64 Day = FLAP_DAY_SECS * MILLION(1);

        Result = ((Raw + Day - 1) / Day) * Day;

        for (u32 Index = 0; Index < ARRAY_COUNT(ClockSecs); ++Index) {
            u64 ClockUSecs = (u64) ClockSecs[Index] * MILLION(1);

            if (Raw <= ClockUSecs) {
                Result = ClockUSecs;
                break;
            }
        }
    }

    return Result;
}

INTERNAL Str8
FLAPGraphStrFromTime(
    Arena* MemPool,
    FLAPGraphClock const* Clock,
    u64 TimeUSecs,
    u32 Digits,
    b32 HasDate
) {
    Str8 Result = {};

    if (!Clock || !Clock->Has) {
        u64 Secs = TimeUSecs / MILLION(1);
        u64 USecs = TimeUSecs % MILLION(1);

        Result = (Digits == 6)
            ? ArenaPushStrFmt(MemPool, "%llu.%06llus", Secs, USecs)
            : (Digits == 3)
                ? ArenaPushStrFmt(
                    MemPool,
                    "%llu.%03llus",
                    Secs,
                    USecs / THOUSAND(1)
                )
                : ArenaPushStrFmt(MemPool, "%llus", Secs);
    } else {
        u64 LocalUSecs = Clock->LocalStartUSecs + TimeUSecs;
        u64 Secs = LocalUSecs / MILLION(1);
        u64 USecs = LocalUSecs % MILLION(1);
        u64 DaySecs = Secs % FLAP_DAY_SECS;
        Str8 Date = ""_s8;
        Str8 Fraction = ""_s8;

        if (HasDate) {
            u64 Days = Secs / FLAP_DAY_SECS + 719468;
            u64 Era = Days / 146097;
            u64 DayOfEra = Days % 146097;
            u64 YearOfEra = (
                DayOfEra - DayOfEra / 1460 + DayOfEra / 36524 - DayOfEra / 146096
            ) / 365;
            u64 DayOfYear = DayOfEra - (
                365 * YearOfEra + YearOfEra / 4 - YearOfEra / 100
            );
            u64 MonthIndex = (5 * DayOfYear + 2) / 153;
            u64 Day = DayOfYear - (153 * MonthIndex + 2) / 5 + 1;
            u64 Month = (MonthIndex < 10)
                ? MonthIndex + 3
                : MonthIndex - 9;
            u64 Year = YearOfEra + Era * 400 + ((Month <= 2) ? 1 : 0);

            Date = ArenaPushStrFmt(
                MemPool,
                "%04llu-%02llu-%02llu ",
                Year,
                Month,
                Day
            );
        }

        if (Digits == 6) {
            Fraction = ArenaPushStrFmt(MemPool, ".%06llu", USecs);
        } else if (Digits == 3) {
            Fraction = ArenaPushStrFmt(
                MemPool,
                ".%03llu",
                USecs / THOUSAND(1)
            );
        }

        Result = ArenaPushStrFmt(
            MemPool,
            "%S%02llu:%02llu:%02llu%S",
            PRINT_STR(Date),
            DaySecs / 3600,
            (DaySecs / 60) % 60,
            DaySecs % 60,
            PRINT_STR(Fraction)
        );
    }

    return Result;
}

INTERNAL void
FLAPGraphText(
    UIBox* Box, 
    v2f32 Position, 
    Str8 String, 
    v4f32 Colour
) {
    FontMetrics Metrics = FontMetricsFromTagSize(Box->Font, Box->FontSize);

    Position.Y = FloorF32(Position.Y + Metrics.Ascent);
    NC_DrawText(
        Box->Font,
        Box->FontSize,
        0.0f,
        Box->TabSize,
        Box->TextRasterKind,
        Position,
        Colour,
        String
    );
}

INTERNAL Str8
FLAPGraphCursorValue(
    Arena* MemPool,
    FLAPGraphColumns const* Columns,
    r1u64 View,
    r1u64 TimeRangeUSecs
) {
    Str8 Result = " -"_s8;
    r1u64 Span = FLAPGraphViewFromTimeRange(
        TimeRangeUSecs,
        Columns->Key.StepUSecs
    );
    f32 Low = 0.0f;
    f32 High = 0.0f;
    b32 HasValue = FALSE;

    Span.Min = MAX(Span.Min, View.Min);
    Span.Max = MIN(Span.Max, View.Max);

    for (u64 Column = Span.Min; Column < Span.Max; ++Column) {
        u64 Slot = 0;

        if (!FLAPGraphColumnHas(Columns, Column, &Slot))
            continue;

        if (!HasValue) {
            Low = Columns->Min[Slot];
            High = Columns->Max[Slot];
            HasValue = TRUE;
        } else {
            Low = MIN(Low, Columns->Min[Slot]);
            High = MAX(High, Columns->Max[Slot]);
        }
    }

    if (HasValue) {
        Result = (Low == High)
            ? ArenaPushStrFmt(MemPool, "=%3.3f", (f64) Low)
            : ArenaPushStrFmt(
                MemPool,
                "=[%3.3f..%3.3f]",
                (f64) Low,
                (f64) High
            );
    }

    return Result;
}

INTERNAL void
FLAPGraphRibbon(
    FLAPRasterMask* Mask,
    v2f32 Top0,
    v2f32 Top1,
    f32 Bottom0,
    f32 Bottom1,
    v4f32 Colour,
    f32 LineWidth
) {
    if (Mask) {
        FLAPRasterRibbon(
            Mask, 
            Top0, 
            Top1, 
            Bottom0, 
            Bottom1, 
            0.5f * LineWidth
        );
    } else {
        DrawCADRibbon(
            Top0, 
            Top1, 
            Bottom0, 
            Bottom1, 
            Colour, 
            LineWidth, 
            1.0f
        );
    }
}

INTERNAL void
FLAPGraphLine(
    FLAPRasterMask* Mask,
    v2f32 From,
    v2f32 To,
    v4f32 Colour,
    f32 LineWidth
) {
    if (Mask) {
        FLAPRasterLine(
            Mask, 
            From, 
            To, 
            0.5f * LineWidth
        );
    } else {
        DrawCADRibbon(
            From, 
            To, 
            From.Y, 
            To.Y, 
            Colour, 
            LineWidth, 
            1.0f
        );
    }
}

INTERNAL void
FLAPGraphDisc(FLAPRasterMask* Mask, v2f32 Centre, f32 Radius, v4f32 Colour)
{
    if (Mask) {
        FLAPRasterDisc(
            Mask, 
            Centre, 
            Radius
        );
    } else {
        DrawCADDisc(
            Centre, 
            Radius, 
            Colour, 
            1.0f
        );
    }
}

INTERNAL void
FLAPGraphEdgeLine(
    FLAPRasterMask* Mask,
    r2f32 Rect,
    f64 FromX,
    f64 FromY,
    f64 ToX,
    f64 ToY,
    v4f32 Colour,
    f32 LineWidth
) {
    if (
        FLAPGraphClipLine(
            Rect,
            2.0 * (f64) LineWidth,
            &FromX,
            &FromY,
            &ToX,
            &ToY
        )
    ) {
        v2f32 From = Vec((f32) FromX, (f32) FromY);
        v2f32 To = Vec((f32) ToX, (f32) ToY);

        if (Mask) {
            FLAPRasterLine(Mask, From, To, 0.5f * LineWidth);
        } else {
            DrawCADLine(
                From,
                To,
                Colour,
                LineWidth,
                1.0f,
                CAD_LINE_CAP_ROUND
            );
        }
    }
}

INTERNAL Str8
FLAPGraphModeName(
    Arena* MemPool,
    FLVModeName const* Names,
    u32 Count,
    u32 Number
) {
    Str8 Result = {};

    for (u32 Index = 0; Index < Count; ++Index) {
        if (Names[Index].Number == Number) {
            Result = Names[Index].Name;
            break;
        }
    }

    if (!Result.Size)
        Result = ArenaPushStrFmt(MemPool, "MODE %u", Number);

    return Result;
}

INTERNAL f32
FLAPGraphPlotY(r2f32 PlotRect, f32 RangeMax, f32 Scale, f32 Value)
{
    f32 Result = PlotRect.Y0 + (RangeMax - Value) * Scale + 0.5f;

    Result = CLAMP(
        PlotRect.Y0 - FLAP_GRAPH_PLOT_PAD_PX,
        Result,
        PlotRect.Y1 + FLAP_GRAPH_PLOT_PAD_PX
    );

    return Result;
}

INTERNAL b32
FLAPGraphZoomValueRange(r1f32 Range, f32 Factor, OUT r1f32* Result)
{
    f32 Middle = 0.5f * (Range.Min + Range.Max);
    f32 Half = 0.5f * (Range.Max - Range.Min) * Factor;
    b32 IsValid = (
        Half * 0.0f == 0.0f &&
        Middle - Half < Middle + Half &&
        (
            Factor >= 1.0f ||
            Half >= AbsF32(Middle) * FLAP_GRAPH_VALUE_ZOOM_MIN
        )
    );

    if (IsValid)
        *Result = Rng(Middle - Half, Middle + Half);

    return IsValid;
}

INTERNAL u64*
FLAPGraphFlagMasks(Arena* MemPool, FLAPGraphDrawData const* Data)
{
    u32 Width = Data->Width;
    r1u64 ViewRange = Data->TimeRangeUSecs;
    f64 PXPerUSec = (f64) Width / (f64) Length(ViewRange);
    u64* Result = ArenaPushArrayZero(MemPool, u64, Width);
    u32 Count = MIN(Data->FlagsCount, (u32) FLAP_GRAPH_FLAGS_MAX);

    for (u32 FlagIndex = 0; FlagIndex < Count; ++FlagIndex) {
        FLVRenderFlag const* Flag = Data->Flags[FlagIndex];
        u64 Bit = 1ULL << FlagIndex;

        for (u64 Index = 0; Index < Flag->Count; ++Index) {
            r1u64 Range = Flag->Ranges[Index];

            if (Range.Max <= ViewRange.Min || Range.Min >= ViewRange.Max)
                continue;

            u32 First = MIN(
                (u32) (
                    (f64) (
                        MAX(Range.Min, ViewRange.Min) - ViewRange.Min
                    ) * PXPerUSec
                ),
                Width - 1
            );
            u32 Last = MIN(
                (u32) (
                    (f64) (
                        MIN(Range.Max, ViewRange.Max) - 1 - ViewRange.Min
                    ) * PXPerUSec
                ),
                Width - 1
            );

            for (u32 Pixel = First; Pixel <= Last; ++Pixel)
                Result[Pixel] |= Bit;
        }
    }

    return Result;
}

INTERNAL void
FLAPGraphCurveDraw(
    FLAPRasterMask* Mask,
    FLAPGraphDrawData const* Data,
    FLAPGraphDrawCurve const* Curve,
    r2f32 PlotRect
) {
    FLAPGraphColumns const* Columns = Curve->Columns;
    FLAPGraphMetrics Metrics = Data->Metrics;
    r1u64 View = Data->View;
    r1u64 ViewRange = Data->TimeRangeUSecs;
    u64 Step = Data->StepUSecs;
    r1f32 Range = Data->ValueRanges[Curve->Axis];
    f32 Scale = (f32) (Data->Height - 1) / (Range.Max - Range.Min);

    if (Scale * 0.0f != 0.0f)
        return;

    f64 PXPerUSec = (f64) Data->Width / (f64) Length(ViewRange);
    f32 ColumnPX = (f32) ((f64) Step * PXPerUSec);
    f32 HalfColumnPX = 0.5f * ColumnPX;
    u64 ColumnMin = View.Min - (View.Min ? 1 : 0);
    u64 ColumnMax = View.Max + 1;
    b32 HasMarkers = (
        Curve->Samples &&
        (f32) Curve->Samples * Metrics.MarkerSpacing <= (f32) Data->Width
    );
    b32 HasPrev = FALSE;
    b32 HasPoint = FALSE;
    b32 IsPrevEdge = FALSE;
    b32 IsPrevRange = FALSE;
    u64 PrevColumn = 0;
    f64 PrevEdgeX = 0.0;
    f32 PrevX = 0.0f;
    f32 PrevTop = 0.0f;
    f32 PrevBottom = 0.0f;
    f32 PrevLast = 0.0f;

    if (Columns->Lead.Has) {
        PrevEdgeX = (f64) PlotRect.X0 + (
            (f64) Columns->Lead.TimeUSecs - (f64) ViewRange.Min
        ) * PXPerUSec;
        PrevLast = FLAPGraphPlotY(
            PlotRect,
            Range.Max,
            Scale,
            Columns->Lead.Value
        );
        HasPrev = TRUE;
        IsPrevEdge = TRUE;
    }

    for (u64 Column = ColumnMin; Column < ColumnMax; ++Column) {
        u64 Slot = 0;

        if (!FLAPGraphColumnHas(Columns, Column, &Slot))
            continue;

        b32 IsRange = (Columns->Samples[Slot] != 1);
        f32 Offset = IsRange
            ? 0.5f
            : Columns->Phase[Slot];
        f32 X = PlotRect.X0 + (f32) (
            (f64) (
                (i64) (Column * Step) - (i64) ViewRange.Min
            ) * PXPerUSec
        ) + Offset * ColumnPX;
        f32 Top = FLAPGraphPlotY(
            PlotRect, 
            Range.Max, 
            Scale, 
            Columns->Max[Slot]
        );
        f32 Bottom = FLAPGraphPlotY(
            PlotRect, 
            Range.Max, 
            Scale, 
            Columns->Min[Slot]
        );
        f32 First = FLAPGraphPlotY(
            PlotRect, 
            Range.Max, 
            Scale, 
            Columns->First[Slot]
        );
        f32 Last = FLAPGraphPlotY(
            PlotRect, 
            Range.Max, 
            Scale, 
            Columns->Last[Slot]
        );
        b32 IsJoined = (
            HasPrev &&
            (Columns->Join[Slot >> 6] & (1ULL << (Slot & 63))) != 0
        );
        b32 IsAdjacent = (
            IsJoined &&
            !IsPrevEdge &&
            Column == PrevColumn + 1
        );

        if (HasPoint && !IsJoined) {
            FLAPGraphDisc(
                Mask,
                Vec(PrevX, PrevTop),
                0.5f * Metrics.LineWidth,
                Curve->Colour
            );
        }

        if (IsPrevRange && !IsAdjacent) {
            FLAPGraphRibbon(
                Mask,
                Vec(PrevX, PrevTop),
                Vec(PrevX + HalfColumnPX, PrevTop),
                PrevBottom,
                PrevBottom,
                Curve->Colour,
                Metrics.LineWidth
            );
        }

        if (IsAdjacent) {
            FLAPGraphRibbon(
                Mask,
                Vec(PrevX, PrevTop),
                Vec(X, Top),
                PrevBottom,
                Bottom,
                Curve->Colour,
                Metrics.LineWidth
            );
        } else if (IsJoined && IsPrevEdge) {
            FLAPGraphEdgeLine(
                Mask,
                PlotRect,
                PrevEdgeX,
                (f64) PrevLast,
                (f64) X,
                (f64) First,
                Curve->Colour,
                Metrics.LineWidth
            );
        } else if (IsJoined) {
            FLAPGraphLine(
                Mask,
                Vec(PrevX, PrevLast),
                Vec(X, First),
                Curve->Colour,
                Metrics.LineWidth
            );
        }

        if (IsRange && !IsAdjacent) {
            FLAPGraphRibbon(
                Mask,
                Vec(X - HalfColumnPX, Top),
                Vec(X, Top),
                Bottom,
                Bottom,
                Curve->Colour,
                Metrics.LineWidth
            );
        }

        if (HasMarkers) {
            FLAPGraphDisc(
                Mask,
                Vec(X, Top),
                2.0f * Metrics.LineWidth,
                Curve->Colour
            );
        }

        HasPoint = (!IsRange && !IsJoined && !HasMarkers);
        HasPrev = TRUE;
        IsPrevEdge = FALSE;
        IsPrevRange = IsRange;
        PrevColumn = Column;
        PrevX = X;
        PrevTop = Top;
        PrevBottom = Bottom;
        PrevLast = Last;
    }

    if (IsPrevRange) {
        FLAPGraphRibbon(
            Mask,
            Vec(PrevX, PrevTop),
            Vec(PrevX + HalfColumnPX, PrevTop),
            PrevBottom,
            PrevBottom,
            Curve->Colour,
            Metrics.LineWidth
        );
    }

    if (HasPrev && Columns->Trail.Has) {
        f64 TrailX = (f64) PlotRect.X0 + (
            (f64) Columns->Trail.TimeUSecs - (f64) ViewRange.Min
        ) * PXPerUSec;
        f32 TrailY = (
            PlotRect.Y0 +
            (Range.Max - Columns->Trail.Value) * Scale +
            0.5f
        );

        FLAPGraphEdgeLine(
            Mask,
            PlotRect,
            IsPrevEdge
                ? PrevEdgeX
                : (f64) PrevX,
            (f64) PrevLast,
            TrailX,
            (f64) TrailY,
            Curve->Colour,
            Metrics.LineWidth
        );
    } else if (HasPoint) {
        FLAPGraphDisc(
            Mask,
            Vec(PrevX, PrevTop),
            0.5f * Metrics.LineWidth,
            Curve->Colour
        );
    }

    if (!Mask && Curve->HasHoverPoint) {
        f32 HoverX = PlotRect.X0 + (f32) (
            (
                (f64) Curve->HoverTimeUSecs - (f64) ViewRange.Min
            ) * PXPerUSec
        );
        f32 HoverY = FLAPGraphPlotY(
            PlotRect,
            Range.Max,
            Scale,
            Curve->HoverValue
        );

        DrawCADCircle(
            Vec(HoverX, HoverY),
            3.0f * Metrics.LineWidth,
            Curve->Colour,
            Metrics.LineWidth,
            1.0f
        );
    }
}

INTERNAL
UI_BOX_CUSTOM_DRAW(FLAPGraphDraw)
{
    FLAPGraphDrawData* Data = (FLAPGraphDrawData*) UserData;
    FLAPGraphMetrics Metrics = Data->Metrics;
    u32 Width = Data->Width;
    u32 Height = Data->Height;

    if (!Width || !Height)
        return;

    TempArena Scratch = GetScratch(NULL, 0);
    i32 X0 = (i32) FloorF32(Box->Rect.X0) + (i32) Data->PlotX;
    i32 Y0 = (i32) FloorF32(Box->Rect.Y0) + (i32) Data->PlotY;
    r2f32 PlotRect = Rng(
        (f32) X0,
        (f32) Y0,
        (f32) (X0 + (i32) Width),
        (f32) (Y0 + (i32) Height)
    );
    r1u64 View = Data->View;
    r1u64 ViewRange = Data->TimeRangeUSecs;
    u64 Step = Data->StepUSecs;

    f64 PXPerUSec = Step
        ? (f64) Width / (f64) Length(ViewRange)
        : 0.0;

    if (Step) {
        for (u32 Index = 0; Index < Data->ModesCount; ++Index) {
            u64 Start = Data->Modes[Index].TimeUSecs;
            u64 End = (Index + 1 < Data->ModesCount)
                ? Data->Modes[Index + 1].TimeUSecs
                : U64_MAX;

            if (End <= ViewRange.Min)
                continue;

            if (Start >= ViewRange.Max)
                break;

            f32 SpanX0 = FloorF32(
                PlotRect.X0 + (f32) (
                    (f64) (MAX(Start, ViewRange.Min) - ViewRange.Min) * PXPerUSec
                )
            );
            f32 SpanX1 = FloorF32(
                PlotRect.X0 + (f32) (
                    (f64) (MIN(End, ViewRange.Max) - ViewRange.Min) * PXPerUSec
                )
            );
            u32 Number = Data->Modes[Index].Mode;
            v4f32 Colour = Data->ModeColours[Number % FLAP_GRAPH_MODE_COLOURS];
            Str8 Name = FLAPGraphModeName(
                Scratch.MemPool,
                Data->ModeNames,
                Data->ModeNamesCount,
                Number
            );
            f32 NameWidth = FontDimensionsFromTagSizeString(
                Box->Font,
                Box->FontSize,
                0.0f,
                Box->TabSize,
                Name
            ).X;

            Colour.W *= 0.15f;
            DrawRect(
                Rng(SpanX0, PlotRect.Y0, SpanX1, PlotRect.Y1),
                Colour,
                0.0f,
                0.0f,
                0.0f
            );

            if (SpanX1 - SpanX0 >= NameWidth + Box->FontSize) {
                FLAPGraphText(
                    Box,
                    Vec(SpanX0 + 0.5f * Box->FontSize, PlotRect.Y0),
                    Name,
                    Data->LabelColour
                );
            }
        }

        if (Data->FlagsCount) {
            u64* Masks = FLAPGraphFlagMasks(Scratch.MemPool, Data);
            f32 RowHeight = Box->Rect.Y1 - PlotRect.Y1;

            for (u32 Pixel = 0; Pixel < Width; ) {
                u64 Mask = Masks[Pixel];
                u32 Start = Pixel;

                for ( ; Pixel < Width && Masks[Pixel] == Mask; ++Pixel);

                if (!Mask)
                    continue;

                f32 Share = RowHeight / (f32) PopCount64(Mask);
                f32 Y = PlotRect.Y1;

                for (u64 Bits = Mask; Bits; Bits &= Bits - 1, Y += Share) {
                    v4f32 Colour = Data->FlagColours[Ctz64(Bits)];

                    Colour.W *= FLAP_GRAPH_FLAG_ALPHA;
                    DrawRect(
                        Rng(
                            PlotRect.X0 + (f32) Start,
                            FloorF32(Y),
                            PlotRect.X0 + (f32) Pixel,
                            FloorF32(Y + Share)
                        ),
                        Colour,
                        0.0f,
                        0.0f,
                        0.0f
                    );
                }
            }
        }

        if (
            Data->HasCursor &&
            ViewRange.Min <= Data->CursorTimeUSecs &&
            Data->CursorTimeUSecs < ViewRange.Max
        ) {
            f32 X = FloorF32(
                PlotRect.X0 + (f32) (
                    (f64) (Data->CursorTimeUSecs - ViewRange.Min) * PXPerUSec
                )
            );

            DrawRect(
                Rng(X, PlotRect.Y0, X + 1.0f, PlotRect.Y1),
                Data->CursorColour,
                0.0f,
                0.0f,
                0.0f
            );
        }
    }

    r2f32 Clip = Intersect(DTopClip(), PlotRect);

    DClipScope(Clip) {
        RendPassCADParams* Pass = DrawCADBegin(
            PlotRect, 
            Mat3(1.0f), 
            Mat3(1.0f)
        );

        Pass->Clip = Clip;

        PROFILE(FLAPGraphDrawCurvesTimer) {
            for (
                u32 CurveIndex = 0;
                Step && CurveIndex < Data->CurvesCount;
                ++CurveIndex
            ) {
                FLAPGraphCurveDraw(
                    NULL,
                    Data,
                    &Data->Curves[CurveIndex],
                    PlotRect
                );
            }
        }
    }

    f32 LegendX = Box->Rect.X0 + Box->FontSize;

    for (
        u32 Index = 0;
        Index < Data->LabelsCount && LegendX < Box->Rect.X1;
        ++Index
    ) {
        FLAPGraphDrawLabel* Label = &Data->Labels[Index];

        FLAPGraphText(
            Box,
            Vec(LegendX, Box->Rect.Y0),
            Label->String,
            Label->Colour
        );
        LegendX += FontDimensionsFromTagSizeString(
            Box->Font,
            Box->FontSize,
            0.0f,
            Box->TabSize,
            Label->String
        ).X + 2.0f * Box->FontSize;
    }

    for (u32 Axis = 0; Axis < 2; ++Axis) {
        if (!Data->HasRange[Axis])
            continue;

        r1f32 Range = Data->ValueRanges[Axis];
        f32 Extent = Range.Max - Range.Min;

        if (!(Extent > 0.0f) || Extent * 0.0f != 0.0f)
            continue;

        f32 Scale = (f32) (Height - 1) / Extent;
        u32 MaxTicks = MAX(
            (u32) ((f32) Height / MAX(Metrics.ValueTick, 1.0f)),
            (u32) 2
        );
        f32 ValueStep = FLAPGraphTickStep(Extent, MaxTicks);
        f32 First = CeilF32(Range.Min / ValueStep);
        char* Fmt = (char*) (
            (ValueStep >= 0.95f)
                ? "%.0f"
                : (ValueStep >= 0.095f)
                    ? "%.1f"
                    : (ValueStep >= 0.0095f)
                        ? "%.2f"
                        : "%.3f"
        );

        for (u32 Tick = 0; Tick <= MaxTicks + 1; ++Tick) {
            f32 Value = (f32) (
                ((f64) First + (f64) Tick) * (f64) ValueStep
            );

            if (Value > Range.Max)
                break;

            Str8 String = ArenaPushStrFmt(Scratch.MemPool, Fmt, (f64) Value);
            f32 TextWidth = FontDimensionsFromTagSizeString(
                Box->Font,
                Box->FontSize,
                0.0f,
                Box->TabSize,
                String
            ).X;
            f32 X = Axis
                ? (f32) PlotRect.X1 + Box->FontSize
                : (f32) PlotRect.X0 - Box->FontSize - TextWidth;
            f32 Y = PlotRect.Y0 + (Range.Max - Value) * Scale - 0.5f * Box->FontSize;

            FLAPGraphText(
                Box,
                Vec(X, Y),
                String,
                Data->LabelColour
            );
        }
    }

    u64 Span = Length(ViewRange);
    FLAPGraphClock const* Clock = Data->Clock;
    b32 IsLocal = (Clock && Clock->Has);
    b32 IsFromCursor = Data->IsTimeFromCursor;

    if (Step && Span && (!IsFromCursor || Data->HasCursor)) {
        u32 MaxTicks = MAX(
            (u32) ((f32) Width / MAX(Metrics.TimeTick, 1.0f)),
            (u32) 1
        );
        u64 TickUSecs = FLAPGraphTickUSecs(
            Span,
            MaxTicks,
            IsLocal && !IsFromCursor
        );
        u32 Digits = (TickUSecs >= MILLION(1))
            ? 0
            : (TickUSecs >= THOUSAND(1))
                ? 3
                : 6;
        u64 CursorUSecs = Data->CursorTimeUSecs;
        u64 Origin = 0;

        if (IsFromCursor)
            Origin = CursorUSecs;
        else if (IsLocal)
            Origin = TickUSecs - (Clock->LocalStartUSecs % TickUSecs);

        u64 Phase = Origin % TickUSecs;
        u64 First = ViewRange.Min - (ViewRange.Min % TickUSecs) + Phase;

        if (First < ViewRange.Min)
            First += TickUSecs;

        for (
            u64 TimeUSecs = First;
            TimeUSecs < ViewRange.Max;
            TimeUSecs += TickUSecs
        ) {
            f32 X = FloorF32(
                PlotRect.X0 + (f32) (
                    (f64) (TimeUSecs - ViewRange.Min) * PXPerUSec
                )
            );
            Str8 String = {};

            if (!IsFromCursor) {
                String = FLAPGraphStrFromTime(
                    Scratch.MemPool,
                    Clock,
                    TimeUSecs,
                    Digits,
                    FALSE
                );
            } else if (TimeUSecs == CursorUSecs) {
                String = FLAPGraphStrFromTime(
                    Scratch.MemPool,
                    Clock,
                    TimeUSecs,
                    MAX(Digits, (u32) 3),
                    FALSE
                );

                f32 TextWidth = FontDimensionsFromTagSizeString(
                    Box->Font,
                    Box->FontSize,
                    0.0f,
                    Box->TabSize,
                    String
                ).X;

                X = CLAMP(
                    PlotRect.X0,
                    FloorF32(X - 0.5f * TextWidth),
                    MAX(PlotRect.X0, PlotRect.X1 - TextWidth)
                );
            } else {
                b32 IsAfter = (TimeUSecs > CursorUSecs);
                u64 Offset = IsAfter
                    ? TimeUSecs - CursorUSecs
                    : CursorUSecs - TimeUSecs;
                char* Fmt = (char*) (IsAfter ? "+%S" : "-%S");

                String = ArenaPushStrFmt(
                    Scratch.MemPool,
                    Fmt,
                    PRINT_STR(
                        FLAPGraphStrFromTime(
                            Scratch.MemPool,
                            NULL,
                            Offset,
                            Digits,
                            FALSE
                        )
                    )
                );
            }

            FLAPGraphText(
                Box,
                Vec((f32) X, PlotRect.Y1),
                String,
                Data->LabelColour
            );
        }
    }

    ReleaseScratch(Scratch);
}

INTERNAL f64
FLAPGraphZoomFactor(i32 Notches)
{
    f64 Result = 1.0;

    for (
        i32 Notch = Notches;
        Notch;
        Notch += (Notch < 0)
            ? 1
            : -1
    ) {
        Result *= (Notch < 0)
            ? 0.9457416090960342
            : 1.0573712634405641;
    }

    return Result;
}

INTERNAL u32
FLAPGraphMinimapPixel(v4f32 Colour)
{
    u32 Red = (u32) (CLAMP(0.0f, Colour.X, 1.0f) * 255.0f + 0.5f);
    u32 Green = (u32) (CLAMP(0.0f, Colour.Y, 1.0f) * 255.0f + 0.5f);
    u32 Blue = (u32) (CLAMP(0.0f, Colour.Z, 1.0f) * 255.0f + 0.5f);
    u32 Result = Red | (Green << 8) | (Blue << 16) | 0xFF000000;

    return Result;
}

INTERNAL void
FLAPGraphMinimapSpan(u32* Pixels, i32 X, i32 FromY, i32 ToY, u32 Pixel)
{
    i32 Top = CLAMP(0, MIN(FromY, ToY), FLAP_GRAPH_MINIMAP_HEIGHT - 1);
    i32 Bottom = CLAMP(0, MAX(FromY, ToY), FLAP_GRAPH_MINIMAP_HEIGHT - 1);

    for (i32 Y = Top; Y <= Bottom; ++Y)
        Pixels[Y * FLAP_GRAPH_MINIMAP_WIDTH + X] = Pixel;
}

OCObject
FLAPGraphMinimapObjectCreate(
    Str8 Key,
    b32* CancelSignal,
    OUT b32* Retry,
    OUT u64* Generation
) {
    UNUSED(CancelSignal);
    UNUSED(Generation);

    OCObject Result = {};
    TempArena Scratch = GetScratch(NULL, 0);
    Access* Acc = AccessOpen();
    FLAPGraphMinimapKey Head = {};
    u64 Offset = 0;

    MemCpy(&Head, Key.Str + Offset, sizeof(Head));
    Offset += sizeof(Head);

    u32* Colours = ArenaPushArray(
        Scratch.MemPool, 
        u32, 
        Head.ColoursCount
    );

    MemCpy(Colours, Key.Str + Offset, sizeof(u32) * Head.ColoursCount);
    Offset += sizeof(u32) * Head.ColoursCount;

    u32* ModeColours = ArenaPushArray(
        Scratch.MemPool,
        u32,
        Head.ModeColoursCount
    );

    MemCpy(
        ModeColours, 
        Key.Str + Offset, 
        sizeof(u32) * Head.ModeColoursCount
    );
    Offset += sizeof(u32) * Head.ModeColoursCount;

    FLVUnit* Unit = FLVUnitFromKey(
        Acc,
        Str(Key.Str + Offset, Key.Size - Offset),
        0
    );
    FLIParsed* FLI = FLIParsedFromKey(Acc, Head.Flight, FALSE, 0);
    FLVRenderItem* Items = NULL;
    b32 IsReady = (Unit && FLI != EMPTY_FLI_PARSED_VALUE);
    b32 IsUsable = (
        IsReady && 
        !Unit->HasError
    );

    if (IsUsable) {
        Items = FLVResultFromUnit(
            Acc,
            Unit,
            NULL,
            0,
            Head.Flight,
            Head.AnalysisIndex,
            0
        );
        IsReady = (Items != NULL);
    }

    if (IsUsable && IsReady) {
        FLVProgram const* Program = &Unit->Lowered.Program[Head.AnalysisIndex];
        r1u64 Fit = Head.TimeRangeUSecs;
        u64 Step = FLAPGraphStepFromSpan(
            Length(Fit), 
            FLAP_GRAPH_MINIMAP_WIDTH
        );
        r1u64 View = FLAPGraphViewFromTimeRange(Fit, Step);
        FLAPGraphColumns* Columns = ArenaPushArrayZero(
            Scratch.MemPool,
            FLAPGraphColumns,
            Program->EmitCount
        );
        r1f32 Ranges[2] = {};
        b32 HasRange[2] = {};

        for (
            u32 Index = 0; 
            Step && IsReady && Index < Program->EmitCount; 
            ++Index
        ) {
            if (!FLAPGraphEmitIsCurve(Program, Items, Index))
                continue;

            FLAPGraphKey ColumnsKey = {};
            u32 Axis = (Items[Index].Curve.Axis == 2);

            ColumnsKey.Curve = &Items[Index].Curve;
            ColumnsKey.UnitHash = Head.UnitHash;
            ColumnsKey.Flight = Head.Flight;
            ColumnsKey.StepUSecs = Step;
            IsReady &= FLAPGraphColumnsFromKey(
                Scratch.MemPool,
                &Columns[Index],
                &ColumnsKey,
                View,
                Acc,
                FLI
            );

            for (u64 Column = View.Min; Column < View.Max; ++Column) {
                u64 Slot = 0;

                if (!FLAPGraphColumnHas(&Columns[Index], Column, &Slot))
                    continue;

                if (!HasRange[Axis]) {
                    Ranges[Axis].Min = Columns[Index].Min[Slot];
                    Ranges[Axis].Max = Columns[Index].Max[Slot];
                    HasRange[Axis] = TRUE;
                } else {
                    Ranges[Axis].Min = MIN(
                        Ranges[Axis].Min, 
                        Columns[Index].Min[Slot]
                    );
                    Ranges[Axis].Max = MAX(
                        Ranges[Axis].Max, 
                        Columns[Index].Max[Slot]
                    );
                }
            }
        }

        if (Step && IsReady) {
            u32* Pixels = ArenaPushArrayZero(
                Scratch.MemPool,
                u32,
                FLAP_GRAPH_MINIMAP_WIDTH * FLAP_GRAPH_MINIMAP_HEIGHT
            );
            f64 TexelsPerUSec = (
                (f64) FLAP_GRAPH_MINIMAP_WIDTH / (f64) Length(Fit)
            );
            u32 CurveIndex = 0;

            if (Head.ModeColoursCount) {
                u64 ModesCount = 0;
                FLIMode* ModeTable = FLITableFromName(
                    FLI,
                    Modes,
                    MODES,
                    &ModesCount
                );

                for (u64 Index = 1; Index < ModesCount; ++Index) {
                    u64 Start = MAX(ModeTable[Index].TimeUSecs, Fit.Min);
                    u64 End = (Index + 1 < ModesCount)
                        ? MIN(ModeTable[Index + 1].TimeUSecs, Fit.Max)
                        : Fit.Max;

                    if (Start >= End)
                        continue;

                    i32 X0 = (i32) ((f64) (Start - Fit.Min) * TexelsPerUSec);
                    i32 X1 = MIN(
                        (i32) ((f64) (End - Fit.Min) * TexelsPerUSec),
                        FLAP_GRAPH_MINIMAP_WIDTH
                    );
                    u32 Pixel = 0x40000000 | (
                        ModeColours[
                            ModeTable[Index].Mode % Head.ModeColoursCount
                        ] & 0x00FFFFFF
                    );

                    for (i32 X = X0; X < X1; ++X) {
                        FLAPGraphMinimapSpan(
                            Pixels,
                            X,
                            0,
                            FLAP_GRAPH_MINIMAP_HEIGHT - 1,
                            Pixel
                        );
                    }
                }
            }

            for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
                if (!FLAPGraphEmitIsCurve(Program, Items, Index))
                    continue;

                FLAPGraphColumns* Curve = &Columns[Index];
                r1f32 Range = Ranges[Items[Index].Curve.Axis == 2];
                f32 Scale = (Range.Max > Range.Min)
                    ? (f32) (FLAP_GRAPH_MINIMAP_HEIGHT - 1) / (Range.Max - Range.Min)
                    : 0.0f;
                u32 Pixel = (CurveIndex < Head.ColoursCount)
                    ? Colours[CurveIndex]
                    : 0xFFFFFFFF;
                b32 HasPrev = FALSE;
                i32 PrevX = 0;
                i32 PrevY = 0;

                ++CurveIndex;

                for (u64 Column = View.Min; Column < View.Max; ++Column) {
                    u64 Slot = 0;

                    if (!FLAPGraphColumnHas(Curve, Column, &Slot))
                        continue;

                    f64 Time = (
                        (f64) (Column * Step) + 0.5 * (f64) Step - (f64) Fit.Min
                    );
                    i32 X = CLAMP(
                        0,
                        (i32) (Time * TexelsPerUSec),
                        FLAP_GRAPH_MINIMAP_WIDTH - 1
                    );
                    i32 Top = (i32) ((Range.Max - Curve->Max[Slot]) * Scale + 0.5f);
                    i32 Bottom = (i32) ((Range.Max - Curve->Min[Slot]) * Scale + 0.5f);
                    i32 First = (i32) ((Range.Max - Curve->First[Slot]) * Scale + 0.5f);
                    i32 Last = (i32) ((Range.Max - Curve->Last[Slot]) * Scale + 0.5f);
                    b32 IsJoined = (
                        HasPrev &&
                        (Curve->Join[Slot >> 6] & (1ULL << (Slot & 63))) != 0
                    );

                    if (IsJoined) {
                        i32 LineY = PrevY;

                        for (i32 Gap = PrevX + 1; Gap <= X; ++Gap) {
                            i32 Y = PrevY + (
                                (First - PrevY) * (Gap - PrevX)
                            ) / (X - PrevX);

                            FLAPGraphMinimapSpan(Pixels, Gap, LineY, Y, Pixel);
                            LineY = Y;
                        }
                    }

                    FLAPGraphMinimapSpan(Pixels, X, Top, Bottom, Pixel);
                    HasPrev = TRUE;
                    PrevX = X;
                    PrevY = Last;
                }
            }

            RendHandle Texture = Tex2DAlloc(
                RESOURCE_KIND_STATIC,
                Vec(
                    (i32) FLAP_GRAPH_MINIMAP_WIDTH,
                    (i32) FLAP_GRAPH_MINIMAP_HEIGHT
                ),
                TEX2D_FMT_RGBA8,
                Pixels
            );

            Result.V[0] = Texture.U64[0];
        }
    }

    if (!IsReady)
        *Retry = TRUE;
    else
        Result.V[1] = 1;

    AccessClose(Acc);
    ReleaseScratch(Scratch);

    return Result;
}

void
FLAPGraphMinimapObjectDestroy(OCObject Object)
{
    RendHandle Texture = {};

    Texture.U64[0] = Object.V[0];

    if (Object.V[0])
        Tex2DRelease(Texture);
}

INTERNAL OCObject
FLAPGraphMinimapObject(
    FLAPGraphParams* Params,
    FLAPGraphDrawData* Data,
    r1u64 Fit,
    v4f32* ModeColours
) {
    TempArena Scratch = GetScratch(NULL, 0);
    FLAPGraphMinimapKey Head = {};
    u32 ModeColoursCount = ModeColours 
        ? FLAP_GRAPH_MODE_COLOURS 
        : 0;
    u32 ColoursCount = Data->CurvesCount + ModeColoursCount;
    u32* Colours = ArenaPushArray(
        Scratch.MemPool, 
        u32, 
        ColoursCount
    );
    u32 Count = 0;
    Str8List Parts = {};

    Head.UnitHash = Params->UnitHash;
    Head.Flight = Params->Flight;
    Head.TimeRangeUSecs = Fit;
    Head.AnalysisIndex = Params->AnalysisIndex;
    Head.ColoursCount = Data->CurvesCount;
    Head.ModeColoursCount = ModeColoursCount;

    for (u32 Index = 0; Index < Data->CurvesCount; ++Index)
        Colours[Count++] = FLAPGraphMinimapPixel(
            Data->Curves[Index].Colour
        );

    for (u32 Index = 0; Index < ModeColoursCount; ++Index) {
        Colours[Count++] = FLAPGraphMinimapPixel(
            ModeColours[Index]
        );
    }

    ListPush(Scratch.MemPool, &Parts, Str8Struct(&Head));
    ListPush(
        Scratch.MemPool,
        &Parts,
        Str((u8*) Colours, sizeof(u32) * ColoursCount)
    );
    ListPush(Scratch.MemPool, &Parts, Params->MinimapSource);

    OCObject Result = OCObjectFromKey(
        Params->Acc,
        StrListJoin(Scratch.MemPool, &Parts, NULL),
        FLAPGraphMinimapObjectCreate,
        FLAPGraphMinimapObjectDestroy,
        0
    );

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL
UI_BOX_CUSTOM_DRAW(FLAPGraphMinimapDraw)
{
    FLAPGraphMinimapDrawData* Data = (FLAPGraphMinimapDrawData*) UserData;

    if (!Data->Width)
        return;

    r1u64 Fit = Data->FitRangeUSecs;
    r1u64 View = Data->TimeRangeUSecs;
    r2f32 Strip = Rng(
        Box->Rect.X0 + (f32) Data->PlotX,
        Box->Rect.Y0,
        Box->Rect.X0 + (f32) (Data->PlotX + Data->Width),
        Box->Rect.Y1
    );

    if (Data->HasTexture) {
        DEFER(
            DPushTex2DSampleKind(TEX2D_SAMPLE_LINEAR), 
            DPopTex2DSampleKind()
        ) {
            DrawImage(
                Strip,
                Rng(
                    0.0f,
                    0.0f,
                    (f32) FLAP_GRAPH_MINIMAP_WIDTH,
                    (f32) FLAP_GRAPH_MINIMAP_HEIGHT
                ),
                Data->Texture,
                Vec(1.0f, 1.0f, 1.0f, 1.0f),
                0.0f,
                0.0f,
                0.0f
            );
        }
    }

    if (Fit.Min < Fit.Max) {
        f64 PXPerUSec = (f64) Data->Width / (f64) Length(Fit);
        f32 X0 = Strip.X0 + (f32) (
            (f64) (CLAMP(Fit.Min, View.Min, Fit.Max) - Fit.Min) * PXPerUSec
        );
        f32 X1 = Strip.X0 + (f32) (
            (f64) (CLAMP(Fit.Min, View.Max, Fit.Max) - Fit.Min) * PXPerUSec
        );

        if (View.Min < Fit.Max && View.Max > Fit.Min)
            X1 = MAX(X1, X0 + 2.0f);

        X0 = FloorF32(X0);
        X1 = MIN(FloorF32(X1), Strip.X1);

        if (X0 > Strip.X0) {
            DrawRect(
                Rng(Strip.X0, Strip.Y0, X0, Strip.Y1),
                Data->DimColour,
                0.0f,
                0.0f,
                0.0f
            );
        }

        if (X1 < Strip.X1) {
            DrawRect(
                Rng(X1, Strip.Y0, Strip.X1, Strip.Y1),
                Data->DimColour,
                0.0f,
                0.0f,
                0.0f
            );
        }

        if (X1 > X0) {
            DrawRect(
                Rng(X0, Strip.Y0, X1, Strip.Y1),
                Data->BorderColour,
                0.0f,
                1.0f,
                0.0f
            );
        }
    }
}

INTERNAL void
FLAPGraph(FLAPGraphParams* Params, r2f32 Rect)
{
    FLVProgram const* Program = Params->Program;
    FLAPGraphMetrics Metrics = Params->Metrics;
    FLVRenderItem* Items = Params->Items;
    FLAPGraphState* State = Params->State;
    FLAPGraphDrawData* Data = ArenaPushArrayZero(
        UIBuildMemPool(),
        FLAPGraphDrawData,
        1
    );
    u32 Width = (u32) Length(Rect).X;
    u32 Height = (u32) Length(Rect).Y;
    b32 HasMinimap = (
        (Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MINIMAP)) &&
        Params->MinimapSource.Size &&
        Height > 2 * (u32) Metrics.Minimap
    );

    if (HasMinimap)
        Height -= (u32) Metrics.Minimap;

    f32 RowHeight = UIHeadPXHeight();
    b32 IsReady = TRUE;
    b32 HasCursor = State->HasCursor;
    FLAPGraphClock const* Clock = (
        Params->TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL
    )
        ? Params->Clock
        : NULL;

    if (!Metrics.ColumnsPerUnit)
        Metrics = FLAPGraphMetricsFromFontSize(UIHeadFontSize());

    u32 Gutter = (u32) Metrics.Gutter;
    u32 Gutters = Gutter;

    for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
        if (
            FLAPGraphEmitIsCurve(Program, Items, Index) &&
            Items[Index].Curve.Axis == 2
        ) {
            Gutters = 2 * Gutter;
            break;
        }
    }

    Data->Curves = ArenaPushArrayZero(
        UIBuildMemPool(),
        FLAPGraphDrawCurve,
        Program->EmitCount
    );
    Data->Labels = ArenaPushArrayZero(
        UIBuildMemPool(),
        FLAPGraphDrawLabel,
        Program->EmitCount + 1
    );
    Data->Metrics = Metrics;
    Data->PlotX = Gutter;
    Data->PlotY = (u32) RowHeight;
    Data->Width = (Width > Gutters) ? Width - Gutters : 0;
    Data->Height = (Height > 2 * (u32) RowHeight) 
        ? Height - 2 * (u32) RowHeight 
        : 0;

    UITag("weak"_s8) {
        Data->LabelColour = UIColourFromName("text"_s8);
    }

    Data->CursorColour = UIColourFromName("selection"_s8);
    Data->HasCursor = State->HasCursor;
    Data->CursorTimeUSecs = State->CursorTimeUSecs;
    Data->Clock = Clock;
    Data->IsTimeFromCursor = !!(
        Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_TIME_FROM_CURSOR)
    );

    b32 HasFlags = !!(
        Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_FLAGS)
    );
    b32 HasModes = !!(
        Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MODES)
    );
    Str8* FlagNames = NULL;
    v4f32* FlagColours = NULL;
    v4f32* ModeColours = NULL;

    if (HasFlags) {
        Data->Flags = ArenaPushArrayZero(
            UIBuildMemPool(),
            FLVRenderFlag const*,
            Program->EmitCount
        );
        FlagNames = ArenaPushArrayZero(
            UIBuildMemPool(),
            Str8,
            Program->EmitCount
        );
        FlagColours = ArenaPushArrayZero(
            UIBuildMemPool(),
            v4f32,
            Program->EmitCount
        );

        for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
            if (
                Program->Emits[Index].DisplayKind != TOKEN_KIND_FLAG ||
                Items[Index].IsMissing
            ) {
                continue;
            }

            Data->Flags[Data->FlagsCount] = &Items[Index].Flag;
            FlagNames[Data->FlagsCount] = Program->Strings[
                Program->Emits[Index].LabelStringIndex
            ];
            FlagColours[Data->FlagsCount] = UIColourFromName(
                ArenaPushStrFmt(
                    UIBuildMemPool(),
                    "curve_%u",
                    7 - (Data->FlagsCount % 8)
                )
            );
            ++Data->FlagsCount;
        }

        Data->FlagColours = FlagColours;
    }

    if (UNLIKELY(HasModes)) {
        ModeColours = ArenaPushArrayZero(
            UIBuildMemPool(),
            v4f32,
            FLAP_GRAPH_MODE_COLOURS
        );

        for (u32 Index = 0; Index < FLAP_GRAPH_MODE_COLOURS; ++Index) {
            ModeColours[Index] = UIColourFromName(
                ArenaPushStrFmt(UIBuildMemPool(), "curve_%u", Index)
            );
        }

        u64 ModesCount = 0;
        u64 InfoCount = 0;
        FLIMode* ModeTable = FLITableFromName(
            Params->FLI,
            Modes,
            MODES,
            &ModesCount
        );
        FLIFileInfo* Infos = FLITableFromName(
            Params->FLI,
            FileInfo,
            FILE_INFO,
            &InfoCount
        );
        FLVVehicleKind VehicleKind = FLV_VEHICLE_KIND_UNKNOWN;

        if (InfoCount) {
            u64 Length = 0;
            u8* Base = FLIStrFromIndex(
                Params->FLI,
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

    if (HasCursor) {
        FLAPGraphDrawLabel* Label = &Data->Labels[Data->LabelsCount++];

        Label->String = FLAPGraphStrFromTime(
            UIBuildMemPool(),
            Clock,
            State->CursorTimeUSecs,
            3,
            TRUE
        );
        Label->Colour = Data->LabelColour;
    }

    u32 Count = Data->Width * Metrics.ColumnsPerUnit;
    u64 Span = Length(State->TimeRangeUSecs);
    u64 Step = FLAPGraphStepFromSpan(Span, Count);
    r1u64 View = FLAPGraphViewFromTimeRange(State->TimeRangeUSecs, Step);
    r1u64 Reduce = Rng(View.Min - (View.Min ? 1 : 0), View.Max + 1);
    u64 HalfPixelUSecs = Data->Width
        ? Span / (2 * (u64) Data->Width)
        : 0;
    r1u64 CursorRange = Rng(
        State->CursorTimeUSecs - MIN(State->CursorTimeUSecs, HalfPixelUSecs),
        State->CursorTimeUSecs + HalfPixelUSecs + 1
    );

    Data->StepUSecs = Step;
    Data->View = View;
    Data->TimeRangeUSecs = State->TimeRangeUSecs;

    for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
        if (Program->Emits[Index].DisplayKind != TOKEN_KIND_GRAPH)
            continue;

        FLAPGraphDrawLabel* Label = &Data->Labels[Data->LabelsCount++];
        Str8 Name = Program->Strings[Program->Emits[Index].LabelStringIndex];

        if (!FLAPGraphEmitIsCurve(Program, Items, Index)) {
            Label->String = ArenaPushStrFmt(
                UIBuildMemPool(),
                "%S (missing)",
                PRINT_STR(Name)
            );
            Label->Colour = Data->LabelColour;
            continue;
        }

        FLAPGraphColumns* Columns = &Params->Columns[Index];
        FLAPGraphDrawCurve* Curve = &Data->Curves[Data->CurvesCount];
        FLAPGraphKey Key = {};

        Key.Curve = &Items[Index].Curve;
        Key.UnitHash = Params->UnitHash;
        Key.Flight = Params->Flight;
        Key.StepUSecs = Step;
        IsReady &= FLAPGraphColumnsFromKey(
            Params->MemPool,
            Columns,
            &Key,
            Step ? Reduce : Rng((u64) 0ULL, (u64) 0ULL),
            Params->Acc,
            Params->FLI
        );

        Curve->Columns = Columns;
        Curve->Name = Name;
        Curve->Axis = (Key.Curve->Axis == 2);
        Curve->Colour = UIColourFromName(
            ArenaPushStrFmt(
                UIBuildMemPool(),
                "curve_%u",
                Data->CurvesCount % 8
            )
        );
        Label->String = ArenaPushStrFmt(
            UIBuildMemPool(),
            "%S%S%S",
            PRINT_STR(Name),
            PRINT_STR(Curve->Axis ? ":2"_s8 : ""_s8),
            PRINT_STR(
                HasCursor
                    ? FLAPGraphCursorValue(
                        UIBuildMemPool(),
                        Columns,
                        View,
                        CursorRange
                    )
                    : ""_s8
            )
        );
        Label->Colour = Curve->Colour;
        Curve->Samples = FLAPGraphFitValueRange(
            Columns,
            View,
            Data->TimeRangeUSecs,
            &Data->ValueRanges[Curve->Axis],
            &Data->HasRange[Curve->Axis]
        );

        ++Data->CurvesCount;
    }

    for (u32 Index = 0; Index < Data->FlagsCount; ++Index) {
        FLAPGraphDrawLabel* Label = &Data->Labels[Data->LabelsCount++];

        Label->String = FlagNames[Index];
        Label->Colour = FlagColours[Index];
    }

    r1f32 AutoRanges[2] = {
        Data->ValueRanges[0],
        Data->ValueRanges[1]
    };
    b32 HasAutoRange[2] = {
        Data->HasRange[0],
        Data->HasRange[1]
    };
    FLAPGraphHold* Hold = Params->Hold;
    b32 IsLockY = !!(
        Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_LOCK_Y)
    );

    for (u32 Axis = 0; Hold && Axis < 2; ++Axis) {
        if (Hold->HasRange[Axis]) {
            Data->ValueRanges[Axis] = Hold->ValueRanges[Axis];
            Data->HasRange[Axis] = TRUE;
        } else if (IsReady && Step && Data->HasRange[Axis]) {
            Hold->ValueRanges[Axis] = Data->ValueRanges[Axis];
            Hold->HasRange[Axis] = TRUE;
        }
    }

    for (u32 Axis = 0; Axis < 2; ++Axis) {
        if (Data->ValueRanges[Axis].Max <= Data->ValueRanges[Axis].Min) {
            Data->ValueRanges[Axis].Min -= 1.0f;
            Data->ValueRanges[Axis].Max += 1.0f;
        }
    }

    if (!IsReady)
        AppRequestFrame();

    UISetNextPreferredSize(AXIS_2D_X, UI_PERCENT(1.0f, 0.0f));
    UISetNextPreferredSize(AXIS_2D_Y, UI_PX((f32) Height, 1.0f));

    UIBox* Box = UIBuildBoxFromStrFmt(
        UI_BOX_KIND_MOUSE_CLICKABLE | UI_BOX_KIND_SCROLL,
        "###graph_%u",
        Params->Key
    );

    UIBoxEquipCustomDraw(Box, FLAPGraphDraw, Data);

    UISignal Sig = UISignalFromBox(Box);

    if (UI_PRESSED(Sig))
        AppCmd(APP_COMMAND_KIND_FOCUS_PANEL);

    if (Count && Step) {
        f64 USecsPerPX = (f64) Span / (f64) Data->Width;
        v2f32 Mouse = UIMouse();
        f32 PlotX0 = Box->Rect.X0 + (f32) Data->PlotX;
        f32 PlotY0 = Box->Rect.Y0 + (f32) Data->PlotY;

        if (
            UI_HOVERING(Sig) &&
            Mouse.X >= PlotX0 &&
            Mouse.X < PlotX0 + (f32) Data->Width &&
            Mouse.Y >= PlotY0 &&
            Mouse.Y < PlotY0 + (f32) Data->Height
        ) {
            f32 Pixel = FloorF32(Mouse.X - PlotX0);
            u64 HoverUSecs = State->TimeRangeUSecs.Min + (u64) (
                ((f64) Pixel + 0.5) * USecsPerPX
            );
            u64 RadiusUSecs = (u64) ((f64) Metrics.SnapRadius * USecsPerPX);
            u64 SnapUSecs = 0;
            u64 Best = U64_MAX;

            for (u32 Index = 0; Index < Data->CurvesCount; ++Index) {
                u64 SampleUSecs = 0;

                if (
                    !FLAPGraphSampleNearTime(
                        Data->Curves[Index].Columns,
                        HoverUSecs,
                        RadiusUSecs,
                        &SampleUSecs
                    )
                ) {
                    continue;
                }

                u64 Distance = (SampleUSecs > HoverUSecs)
                    ? SampleUSecs - HoverUSecs
                    : HoverUSecs - SampleUSecs;

                if (Distance < Best) {
                    Best = Distance;
                    SnapUSecs = SampleUSecs;
                }
            }

            b32 IsSnapped = (Best != U64_MAX);

            if (IsSnapped)
                HoverUSecs = SnapUSecs;

            State->NextCursorTimeUSecs = HoverUSecs;
            State->HasNextCursor = TRUE;

            r1u64 HoverRange = IsSnapped
                ? Rng(HoverUSecs, HoverUSecs + 1)
                : Rng(
                    HoverUSecs - MIN(HoverUSecs, HalfPixelUSecs),
                    HoverUSecs + HalfPixelUSecs + 1
                );

            UITooltip() {
                UIPreferredWidth(UI_TEXT_DIM(10.0f, 1.0f)) {
                    UILabel(
                        "%S###hover_time",
                        PRINT_STR(
                            FLAPGraphStrFromTime(
                                UIBuildMemPool(),
                                Clock,
                                HoverUSecs,
                                IsSnapped ? 6 : 3,
                                TRUE
                            )
                        )
                    );

                    if (Data->ModesCount) {
                        u32 ModeIndex = 0;
                        b32 HasMode = FALSE;

                        for (u32 Index = 0; Index < Data->ModesCount; ++Index) {
                            if (Data->Modes[Index].TimeUSecs > HoverUSecs)
                                break;

                            ModeIndex = Index;
                            HasMode = TRUE;
                        }

                        if (HasMode) {
                            UITag("weak"_s8) {
                                UILabel(
                                    "%S###hover_mode",
                                    PRINT_STR(
                                        FLAPGraphModeName(
                                            UIBuildMemPool(),
                                            Data->ModeNames,
                                            Data->ModeNamesCount,
                                            Data->Modes[ModeIndex].Mode
                                        )
                                    )
                                );
                            }
                        }
                    }

                    for (
                        u32 Index = 0;
                        Index < Data->FlagsCount;
                        ++Index
                    ) {
                        FLVRenderFlag const* Flag = Data->Flags[Index];
                        b32 IsFlagged = FALSE;

                        for (
                            u64 Range = 0;
                            Range < Flag->Count && !IsFlagged;
                            ++Range
                        ) {
                            IsFlagged = (
                                Flag->Ranges[Range].Min < HoverRange.Max &&
                                Flag->Ranges[Range].Max > HoverRange.Min
                            );
                        }

                        if (IsFlagged) {
                            UITextColour(FlagColours[Index]) {
                                UILabel(
                                    "%S###hover_flag_%u",
                                    PRINT_STR(FlagNames[Index]),
                                    Index
                                );
                            }
                        }
                    }

                    for (
                        u32 Index = 0;
                        Index < Data->CurvesCount;
                        ++Index
                    ) {
                        FLAPGraphDrawCurve* Curve = &Data->Curves[Index];
                        FLAPGraphProbe Probe = {};

                        FLAPGraphProbeFromTimeRange(
                            Curve->Columns,
                            HoverRange,
                            &Probe
                        );

                        if (Probe.Count == 1) {
                            Curve->HasHoverPoint = TRUE;
                            Curve->HoverTimeUSecs = Probe.TimeUSecs;
                            Curve->HoverValue = Probe.Low;
                            UITextColour(Curve->Colour) {
                                UILabel(
                                    "%.3f###hover_%u",
                                    (f64) Probe.Low,
                                    Index
                                );
                            }
                        } else if (Probe.Count > 1) {
                            UITextColour(Curve->Colour) {
                                UILabel(
                                    "min %.3f  max %.3f  mean %.3f  n %u###hover_%u",
                                    (f64) Probe.Low,
                                    (f64) Probe.High,
                                    (f64) (Probe.Sum / (f32) Probe.Count),
                                    Probe.Count,
                                    Index
                                );
                            }
                        }
                    }
                }
            }
        }

        if (Sig.Scroll.Y) {
            f64 Factor = FLAPGraphZoomFactor(Sig.Scroll.Y);
            u64 NewSpan = (u64) ((f64) Span * Factor + 0.5);

            if (NewSpan == Span)
                NewSpan = (Factor > 1.0) ? Span + 1 : Span - 1;

            NewSpan = CLAMP(
                (u64) Count,
                NewSpan,
                (u64) FLAP_GRAPH_SPAN_MAX_USECS
            );

            u64 Middle = State->TimeRangeUSecs.Min + Span / 2;
            u64 Half = NewSpan / 2;
            u64 NewMin = (Middle > Half) ? Middle - Half : 0;

            State->TimeRangeUSecs.Min = NewMin;
            State->TimeRangeUSecs.Max = NewMin + NewSpan;

            for (u32 Axis = 0; Hold && !IsLockY && Axis < 2; ++Axis) {
                if (!Data->HasRange[Axis])
                    continue;

                if (
                    FLAPGraphZoomValueRange(
                        Data->ValueRanges[Axis],
                        (f32) Factor,
                        &Hold->ValueRanges[Axis]
                    )
                ) {
                    Hold->HasRange[Axis] = TRUE;
                }
            }

            AppRequestFrame();
        }

        if (Sig.Scroll.X && Hold && !IsLockY) {
            f32 Factor = (f32) FLAPGraphZoomFactor(Sig.Scroll.X);

            for (u32 Axis = 0; Axis < 2; ++Axis) {
                if (!Data->HasRange[Axis])
                    continue;

                if (
                    FLAPGraphZoomValueRange(
                        Data->ValueRanges[Axis],
                        Factor,
                        &Hold->ValueRanges[Axis]
                    )
                ) {
                    Hold->HasRange[Axis] = TRUE;
                }
            }

            AppRequestFrame();
        }

        if (UI_DOUBLE_CLICKED(Sig) && Hold) {
            for (u32 Axis = 0; Axis < 2; ++Axis) {
                if (!HasAutoRange[Axis])
                    continue;

                Hold->ValueRanges[Axis] = AutoRanges[Axis];
                Hold->HasRange[Axis] = TRUE;
                Data->ValueRanges[Axis] = AutoRanges[Axis];
            }

            AppRequestFrame();
        }

        if (UI_PRESSED(Sig)) {
            FLAPGraphDrag Drag = {};

            Drag.TimeRangeUSecs = State->TimeRangeUSecs;
            Drag.ValueRanges[0] = Data->ValueRanges[0];
            Drag.ValueRanges[1] = Data->ValueRanges[1];
            UIStoreDragStruct(&Drag);
        } else if (UI_DRAGGING(Sig)) {
            FLAPGraphDrag Start = *UIGetDragStruct(FLAPGraphDrag);
            v2f32 Shift = UIDragDelta();
            u64 Delta = (u64) ((f64) AbsF32(Shift.X) * USecsPerPX);
            u64 NewMin = Start.TimeRangeUSecs.Min + Delta;

            if (Shift.X > 0.0f) {
                NewMin = (Delta <= Start.TimeRangeUSecs.Min)
                    ? Start.TimeRangeUSecs.Min - Delta
                    : 0;
            }

            State->TimeRangeUSecs.Min = NewMin;
            State->TimeRangeUSecs.Max = NewMin + Length(Start.TimeRangeUSecs);

            if (Hold && !IsLockY && Data->Height > 1) {
                for (u32 Axis = 0; Axis < 2; ++Axis) {
                    if (!Data->HasRange[Axis])
                        continue;

                    r1f32 Range = Start.ValueRanges[Axis];
                    f32 Move = Shift.Y * (
                        (Range.Max - Range.Min) / (f32) (Data->Height - 1)
                    );

                    Hold->ValueRanges[Axis] = Rng(
                        Range.Min + Move,
                        Range.Max + Move
                    );
                    Hold->HasRange[Axis] = TRUE;
                }
            }

            AppRequestFrame();
        }
    }

    if (UI_RIGHT_CLICKED(Sig)) {
        AppCmd(
            APP_COMMAND_KIND_PUSH_QUERY,
            __Registers.View = Params->View,
            __Registers.UI = Box->Key,
            __Registers.OffsetPX = Vec(
                UIMouse().X - Box->Rect.X0,
                UIMouse().Y - Box->Rect.Y1
            ),
            __Registers.Expression = ArenaPushStrFmt(
                UIBuildMemPool(),
                "query:config.$%llx",
                Params->SettingsView
            ),
            __Registers.DoImplicitRoot = TRUE,
            __Registers.DoSmall = TRUE,
            __Registers.DoLister = TRUE
        );
    }

    if (HasMinimap) {
        r1u64 Fit = State->FitRangeUSecs;
        b32 HasFit = (State->IsFitted && Fit.Min < Fit.Max);
        OCObject Object = {};
        FLAPGraphMinimapDrawData* MiniData = ArenaPushArrayZero(
            UIBuildMemPool(),
            FLAPGraphMinimapDrawData,
            1
        );

        if (HasFit) {
            Object = FLAPGraphMinimapObject(
                Params,
                Data,
                Fit,
                ModeColours 
            );

            if (!Object.V[1])
                AppRequestFrame();
        }

        MiniData->Texture.U64[0] = Object.V[0];
        MiniData->HasTexture = (Object.V[0] != 0);
        MiniData->FitRangeUSecs = Fit;
        MiniData->TimeRangeUSecs = State->TimeRangeUSecs;
        MiniData->DimColour = UIColourFromName("background"_s8);
        MiniData->DimColour.W = 0.6f;
        MiniData->BorderColour = UIColourFromName("text"_s8);
        MiniData->PlotX = Data->PlotX;
        MiniData->Width = Data->Width;

        UISetNextPreferredSize(AXIS_2D_X, UI_PERCENT(1.0f, 0.0f));
        UISetNextPreferredSize(AXIS_2D_Y, UI_PX(Metrics.Minimap, 1.0f));

        UIBox* MiniBox = UIBuildBoxFromStrFmt(
            UI_BOX_KIND_MOUSE_CLICKABLE,
            "###graph_minimap_%u",
            Params->Key
        );

        UIBoxEquipCustomDraw(MiniBox, FLAPGraphMinimapDraw, MiniData);

        UISignal MiniSig = UISignalFromBox(MiniBox);

        if (HasFit && Data->Width) {
            f64 USecsPerPX = (f64) Length(Fit) / (f64) Data->Width;
            f32 StripX0 = MiniBox->Rect.X0 + (f32) Data->PlotX;
            r1u64 View = State->TimeRangeUSecs;
            f32 WindowX0 = StripX0 + (f32) (
                ((f64) View.Min - (f64) Fit.Min) / USecsPerPX
            );
            f32 WindowX1 = StripX0 + (f32) (
                ((f64) View.Max - (f64) Fit.Min) / USecsPerPX
            );
            f32 MouseX = UIMouse().X;
            FLAPGraphMinimapDragKind Kind = FLAP_GRAPH_MINIMAP_DRAG_KIND_MOVE;

            if (AbsF32(MouseX - WindowX0) <= Metrics.SnapRadius)
                Kind = FLAP_GRAPH_MINIMAP_DRAG_KIND_RESIZE_MIN;
            else if (AbsF32(MouseX - WindowX1) <= Metrics.SnapRadius)
                Kind = FLAP_GRAPH_MINIMAP_DRAG_KIND_RESIZE_MAX;

            if (UI_HOVERING(MiniSig)) {
                MiniBox->HoverCursor = (Kind == FLAP_GRAPH_MINIMAP_DRAG_KIND_MOVE)
                    ? CURSOR_KIND_HAND_POINT
                    : CURSOR_KIND_LEFT_RIGHT;
            }

            if (UI_PRESSED(MiniSig)) {
                FLAPGraphMinimapDrag Drag = {};

                AppCmd(APP_COMMAND_KIND_FOCUS_PANEL);

                if (
                    Kind == FLAP_GRAPH_MINIMAP_DRAG_KIND_MOVE &&
                    (MouseX < WindowX0 || MouseX > WindowX1)
                ) {
                    u64 ViewSpan = Length(View);
                    f64 NewMin = (f64) Fit.Min + (
                        (f64) (MouseX - StripX0) * USecsPerPX
                    ) - 0.5 * (f64) ViewSpan;

                    View.Min = (NewMin > 0.0) ? (u64) NewMin : 0;
                    View.Max = View.Min + ViewSpan;
                    State->TimeRangeUSecs = View;
                }

                Drag.TimeRangeUSecs = View;
                Drag.Kind = Kind;
                UIStoreDragStruct(&Drag);
                AppRequestFrame();
            } else if (UI_DRAGGING(MiniSig)) {
                FLAPGraphMinimapDrag Drag = *UIGetDragStruct(FLAPGraphMinimapDrag);
                f64 Delta = (f64) UIDragDelta().X * USecsPerPX;
                f64 NewMin = (f64) Drag.TimeRangeUSecs.Min;
                f64 NewMax = (f64) Drag.TimeRangeUSecs.Max;
                f64 MinSpan = (f64) MAX(Count, (u32) 1);

                if (Drag.Kind != FLAP_GRAPH_MINIMAP_DRAG_KIND_RESIZE_MAX)
                    NewMin += Delta;

                if (Drag.Kind != FLAP_GRAPH_MINIMAP_DRAG_KIND_RESIZE_MIN)
                    NewMax += Delta;

                if (Drag.Kind == FLAP_GRAPH_MINIMAP_DRAG_KIND_MOVE && NewMin < 0.0) {
                    NewMax -= NewMin;
                    NewMin = 0.0;
                }

                if (Drag.Kind == FLAP_GRAPH_MINIMAP_DRAG_KIND_RESIZE_MIN)
                    NewMin = MIN(NewMin, NewMax - MinSpan);

                NewMin = MAX(NewMin, 0.0);

                if (Drag.Kind == FLAP_GRAPH_MINIMAP_DRAG_KIND_RESIZE_MAX)
                    NewMax = MAX(NewMax, NewMin + MinSpan);

                State->TimeRangeUSecs.Min = (u64) NewMin;
                State->TimeRangeUSecs.Max = (u64) NewMax;
                AppRequestFrame();
            }
        }
    }
}

global const Str8 FLAP_MAP_SOURCE_TABLE[] = {
    Str8Lit("POS"),
    Str8Lit("GPS")
};

global const Str8 FLAP_MAP_MISSION_TABLE[] = {
    Str8Lit("MISE"),
    Str8Lit("CMD")
};

global const FLAPMapImagery FLAP_MAP_IMAGERY = {
    Str8Lit("google_s"),
    "https://mt%u.google.com/vt/lyrs=s&x=%u&y=%u&z=%u",
    20,
    4
};

global FLAPMapShared* FLAP_MAP_SHARED = NULL;

void*
FLAPMapImageRealloc(void* Ptr, u64 OldSize, u64 NewSize)
{
    void* Result = ArenaPushSize(
        GetTLS()->FLAP_MAP_IMAGE_MEMPOOL,
        NewSize,
        16,
        FALSE
    );

    if (Ptr)
        MemCpy(Result, Ptr, MIN(OldSize, NewSize));

    return Result;
}


void
FLAPMapInit(void)
{
    Arena* MemPool = ArenaAlloc();

    FLAP_MAP_SHARED = ArenaPushArrayZero(MemPool, FLAPMapShared, 1);
    FLAP_MAP_SHARED->MemPool = MemPool;
    FLAP_MAP_SHARED->Mtx = MutexAlloc();
    FLAP_MAP_SHARED->Ring = SafeByteRingAlloc(
        MemPool,
        FLAP_MAP_FETCH_RING_SIZE
    );
    FLAP_MAP_SHARED->CachePath = ArenaPushStrFmt(
        MemPool,
        "%S/%s/map",
        PRINT_STR(GetProcessProperties()->UserProgramDataPath),
        NC_DATA_DIR
    );
    Str8 DataPath = ArenaPushStrFmt(
        MemPool,
        "%S/%s",
        PRINT_STR(GetProcessProperties()->UserProgramDataPath),
        NC_DATA_DIR
    );
 
    SystemCreateDirectory(DataPath);
    SystemCreateDirectory(FLAP_MAP_SHARED->CachePath);
}

INTERNAL Str8
FLAPMapTileName(Arena* MemPool, FLAPMapTileKey const* Key)
{
    Str8 Result = ArenaPushStrFmt(
        MemPool,
        "%S_%u_%u_%u.jpg",
        PRINT_STR(FLAP_MAP_IMAGERY.Name),
        Key->Level,
        Key->X,
        Key->Y
    );

    return Result;
}

INTERNAL Str8
FLAPMapTileURL(Arena* MemPool, FLAPMapTileKey const* Key)
{
    Str8 Result = ArenaPushStrFmt(
        MemPool,
        FLAP_MAP_IMAGERY.URL,
        (Key->X + 2 * Key->Y) % FLAP_MAP_IMAGERY.Servers,
        Key->X,
        Key->Y,
        Key->Level
    );

    return Result;
}

INTERNAL f64
FLAPMapMercatorFromLatitude(f64 Latitude)
{
    f64 Result = 0.5 - LnF64(
        TanF64(0.25 * NC_PI + 0.5 * RADFromDEG(Latitude))
    ) / (2.0 * NC_PI);

    return Result;
}

INTERNAL f64
FLAPMapLatitudeFromMercator(f64 Y)
{
    f64 Result = (
        2.0 * ArcTanF64(ExpF64(NC_PI * (1.0 - 2.0 * Y))) -
        0.5 * NC_PI
    ) * (180.0 / NC_PI);

    return Result;
}


INTERNAL void
FLAPMapFetchDrain(Arena* MemPool)
{
    FLAPMapShared* Shared = FLAP_MAP_SHARED;
    HTTPResponse Response = {};

    for (
        ;
        HTTPPopResponse(MemPool, Shared->Ring, &Response, 0);
        Response = {}
    ) {
        FLAPMapFetch* Fetch = NULL;

        for (u32 Index = 0; Index < FLAP_MAP_FETCH_SLOTS; ++Index) {
            FLAPMapFetch* Slot = &Shared->Fetches[Index];

            if (
                Slot->Status == FLAP_MAP_FETCH_STATUS_PENDING &&
                Slot->ID == Response.ID
            ) {
                Fetch = Slot;
                break;
            }
        }

        if (!Fetch)
            continue;

        b32 IsTile = (
            Response.Code == HTTP_STATUS_CODE_OK &&
            Response.Body.Size > 1 &&
            !Response.HasExtra &&
            (
                !Response.EndOffset ||
                Response.Body.Size == Response.EndOffset
            )
        );
        b32 IsWritten = FALSE;

        if (IsTile || (u32) Response.Code == 404) {
            Str8 Path = ArenaPushStrFmt(
                MemPool,
                "%S/%S",
                PRINT_STR(Shared->CachePath),
                PRINT_STR(Str(Fetch->Name, Fetch->NameSize))
            );
            Str8 TempPath = ArenaPushStrFmt(
                MemPool,
                "%S.tmp",
                PRINT_STR(Path)
            );

            IsWritten = (
                WriteFileContents(
                    TempPath,
                    IsTile
                        ? Response.Body
                        : "0"_s8
                ) &&
                SystemMoveFile(Path, TempPath)
            );
        }

        Fetch->Status = IsWritten
            ? FLAP_MAP_FETCH_STATUS_NULL
            : FLAP_MAP_FETCH_STATUS_FAILED;
    }
}

INTERNAL void
FLAPMapBlocksFromPixels(u8* Blocks, u8 const* Pixels)
{
    u64 RowSize = 4 * FLAP_MAP_TILE_SIZE;

    for (u32 Y = 0; Y < FLAP_MAP_TILE_SIZE; Y += 4) {
        for (u32 X = 0; X < FLAP_MAP_TILE_SIZE; X += 4, Blocks += 8) {
            u8 Block[64];

            for (u32 Row = 0; Row < 4; ++Row) {
                MemCpy(
                    Block + 16 * Row,
                    Pixels + (Y + Row) * RowSize + 4 * X,
                    16
                );
            }

            stb_compress_dxt_block(Blocks, Block, 0, STB_DXT_HIGHQUAL);
        }
    }
}

INTERNAL f64
FLAPMapFetchDistance(FLAPMapShared* Shared, FLAPMapTileKey const* Key)
{
    f64 Count = (f64) (1ULL << Key->Level);
    f64 X = (f64) Key->X + 0.5 - Shared->FocusX * Count;
    f64 Y = (f64) Key->Y + 0.5 - Shared->FocusY * Count;
    f64 Result = X * X + Y * Y;

    if (
        Key->Level > Shared->FocusLevel ||
        Key->Level + FLAP_MAP_TILE_PARENTS < Shared->FocusLevel
    ) {
        Result += FLAP_MAP_FETCH_FAR;
    }

    return Result;
}

OCObject
FLAPMapTileObjectCreate(
    Str8 Key,
    b32* CancelSignal,
    OUT b32* Retry,
    OUT u64* Generation
) {
    OCObject Result = {};
    FLAPMapShared* Shared = FLAP_MAP_SHARED;
    TempArena Scratch = GetScratch(NULL, 0);
    FLAPMapTileKey Head = {};
    b32 IsWaiting = FALSE;

    MemCpy(&Head, Key.Str, sizeof(Head));

    Str8 Name = FLAPMapTileName(Scratch.MemPool, &Head);
    Str8 Path = ArenaPushStrFmt(
        Scratch.MemPool,
        "%S/%S",
        PRINT_STR(Shared->CachePath),
        PRINT_STR(Name)
    );
    Str8 TilePath = ArenaPushStrFmt(
        Scratch.MemPool,
        "%S.bc1",
        PRINT_STR(Path)
    );
    u64 ID = Hash(Name.Str, Name.Size);

    ASSERT_ALWAYS(Name.Size <= FLAP_MAP_TILE_NAME_MAX);

    b32 IsSleeping = FALSE;

    LOCK_SCOPE(Shared->Mtx) {
        FLAPMapFetch* Fetch = NULL;
        FLAPMapFetch* Free = NULL;
        u64 Now = TimeNow();
        u32 PendingCount = 0;
        b32 IsOnDisk = TRUE;

        FLAPMapFetchDrain(Scratch.MemPool);

        for (u32 Index = 0; Index < FLAP_MAP_FETCH_SLOTS; ++Index) {
            FLAPMapFetch* Slot = &Shared->Fetches[Index];

            if (
                Slot->Status == FLAP_MAP_FETCH_STATUS_PENDING &&
                Now >= Slot->EndTimeUSecs
            ) {
                Slot->Status = FLAP_MAP_FETCH_STATUS_FAILED;
            }

            if (
                Slot->Status == FLAP_MAP_FETCH_STATUS_WANTED &&
                Now >= Slot->EndTimeUSecs
            ) {
                Slot->Status = FLAP_MAP_FETCH_STATUS_NULL;
            }

            if (Slot->Status == FLAP_MAP_FETCH_STATUS_PENDING)
                ++PendingCount;

            if (Slot->Status && Slot->ID == ID) {
                Fetch = Slot;
            } else if (
                (
                    Slot->Status == FLAP_MAP_FETCH_STATUS_NULL ||
                    Slot->Status == FLAP_MAP_FETCH_STATUS_FAILED
                ) &&
                (!Free || (Free->Status && !Slot->Status))
            ) {
                Free = Slot;
            }
        }

        if (!Fetch) {
            IsOnDisk = (
                SystemFileExists(TilePath) ||
                SystemFileExists(Path)
            );

            if (!IsOnDisk && Free) {
                Free->ID = ID;
                Free->Key = Head;
                Free->NameSize = Name.Size;
                Free->Status = FLAP_MAP_FETCH_STATUS_WANTED;
                MemCpy(Free->Name, Name.Str, Name.Size);
                Fetch = Free;
            }
        }

        if (Fetch && Fetch->Status == FLAP_MAP_FETCH_STATUS_WANTED)
            Fetch->EndTimeUSecs = Now + FLAP_MAP_FETCH_WANTED_USECS;

        for ( ; PendingCount < FLAP_MAP_FETCH_ACTIVE_MAX; ++PendingCount) {
            FLAPMapFetch* Best = NULL;
            f64 BestDistance = 0.0;

            for (u32 Index = 0; Index < FLAP_MAP_FETCH_SLOTS; ++Index) {
                FLAPMapFetch* Slot = &Shared->Fetches[Index];

                if (Slot->Status != FLAP_MAP_FETCH_STATUS_WANTED)
                    continue;

                f64 Distance = FLAPMapFetchDistance(Shared, &Slot->Key);

                if (!Best || Distance < BestDistance) {
                    Best = Slot;
                    BestDistance = Distance;
                }
            }

            if (!Best)
                break;

            HTTPRequestParams Request = {};

            Request.ID = Best->ID;
            Request.Method = HTTP_METHOD_KIND_GET;
            Request.URL = FLAPMapTileURL(Scratch.MemPool, &Best->Key);
            Request.UserAgent = "FLAP"_s8;

            if (!HTTPPushRequest(Shared->Ring, &Request, 0))
                break;

            Best->EndTimeUSecs = Now + FLAP_MAP_FETCH_TIMEOUT_USECS;
            Best->Status = FLAP_MAP_FETCH_STATUS_PENDING;
        }

        IsWaiting = Fetch
            ? (
                Fetch->Status == FLAP_MAP_FETCH_STATUS_WANTED ||
                Fetch->Status == FLAP_MAP_FETCH_STATUS_PENDING
            )
            : !IsOnDisk;

        if (IsWaiting && Now >= Shared->NextWaitUSecs) {
            Shared->NextWaitUSecs = Now + THOUSAND(1);
            IsSleeping = TRUE;
        }
    }

    if (IsSleeping)
        SleepMSecs(1);

    if (AtomicLoadU32(CancelSignal, MEM_ORDER_SEQ_CST)) {
        *Generation = 1;
    } else if (IsWaiting) {
        *Retry = TRUE;
    } else {
        Str8 Blocks = ReadFileContents(Scratch.MemPool, TilePath);

        if (Blocks.Size && Blocks.Size != FLAP_MAP_TILE_BYTES)
            SystemDeleteFile(TilePath);

        if (Blocks.Size != FLAP_MAP_TILE_BYTES) {
            Str8 File = ReadFileContents(Scratch.MemPool, Path);
            u8* Tile = NULL;
            int TileWidth = 0;
            int TileHeight = 0;
            int Components = 0;

            Blocks = {};

            if (File.Size > 1) {
                GetTLS()->FLAP_MAP_IMAGE_MEMPOOL = Scratch.MemPool;
                Tile = stbi_load_from_memory(
                    File.Str,
                    (int) File.Size,
                    &TileWidth,
                    &TileHeight,
                    &Components,
                    4
                );
                GetTLS()->FLAP_MAP_IMAGE_MEMPOOL = NULL;
            }

            if (
                Tile &&
                TileWidth == FLAP_MAP_TILE_SIZE &&
                TileHeight == FLAP_MAP_TILE_SIZE
            ) {
                Str8 TempPath = ArenaPushStrFmt(
                    Scratch.MemPool,
                    "%S.tmp",
                    PRINT_STR(TilePath)
                );

                Blocks.Str = ArenaPushArray(
                    Scratch.MemPool,
                    u8,
                    FLAP_MAP_TILE_BYTES
                );
                Blocks.Size = FLAP_MAP_TILE_BYTES;
                FLAPMapBlocksFromPixels(Blocks.Str, Tile);

                if (
                    WriteFileContents(TempPath, Blocks) &&
                    SystemMoveFile(TilePath, TempPath)
                ) {
                    SystemDeleteFile(Path);
                }
            } else if (File.Size > 1) {
                SystemDeleteFile(Path);
            }
        }

        if (Blocks.Size == FLAP_MAP_TILE_BYTES) {
            RendHandle Texture = Tex2DAlloc(
                RESOURCE_KIND_STATIC,
                Vec((i32) FLAP_MAP_TILE_SIZE, (i32) FLAP_MAP_TILE_SIZE),
                TEX2D_FMT_BC1,
                Blocks.Str
            );

            Result.V[0] = Texture.U64[0];
        }

        Result.V[1] = 1;
    }

    ReleaseScratch(Scratch);

    return Result;
}

void
FLAPMapTileObjectDestroy(OCObject Object)
{
    RendHandle Texture = {};

    Texture.U64[0] = Object.V[0];

    if (Object.V[0])
        Tex2DRelease(Texture);
}

INTERNAL OCObject
FLAPMapTileObject(Access* Acc, FLAPMapTileKey* Key)
{
    OCObject Result = {};

    Result.V[1] = 1;

    if (FLAP_MAP_SHARED) {
        Result = OCObjectFromKey(
            Acc,
            Str8Struct(Key),
            FLAPMapTileObjectCreate,
            FLAPMapTileObjectDestroy,
            0
        );
    }

    return Result;
}

INTERNAL void
FLAPMapTiles(FLAPMapParams* Params, FLAPMapDrawData* Data, r2f32 Local)
{
    FLAPMapState* State = Params->State;
    u64 InfosCount = 0;
    FLIFileInfo* Infos = FLITableFromName(
        Params->FLI,
        FileInfo,
        FILE_INFO,
        &InfosCount
    );

    if (
        !InfosCount ||
        !State->IsFitted ||
        Infos[InfosCount - 1].OriginKind == FLI_ORIGIN_KIND_NULL
    ) {
        return;
    }

    FLIFileInfo* Info = &Infos[InfosCount - 1];
    f64 NorthPerDegree = RADFromDEG(1.0) * FLAP_MAP_EARTH_RADIUS_METRES;
    f64 EastPerDegree = NorthPerDegree * CosF64(RADFromDEG(Info->OriginLat));
    f64 MetresPerPX = State->MetresPerPX;
    f64 MidX = 0.5 * (f64) (Local.X1 - Local.X0);
    f64 MidY = 0.5 * (f64) (Local.Y1 - Local.Y0);
    f64 West = MAX(
        Info->OriginLng + (
            State->CentreEast - MidX * MetresPerPX
        ) / EastPerDegree,
        -180.0
    );
    f64 East = MIN(
        Info->OriginLng + (
            State->CentreEast + MidX * MetresPerPX
        ) / EastPerDegree,
        180.0
    );
    f64 North = MIN(
        Info->OriginLat + (
            State->CentreNorth + MidY * MetresPerPX
        ) / NorthPerDegree,
        FLAP_MAP_LATITUDE_MAX
    );
    f64 South = MAX(
        Info->OriginLat + (
            State->CentreNorth - MidY * MetresPerPX
        ) / NorthPerDegree,
        -FLAP_MAP_LATITUDE_MAX
    );

    if (West >= East || South >= North)
        return;

    f64 Left = (West + 180.0) / 360.0;
    f64 Right = (East + 180.0) / 360.0;
    f64 Top = FLAPMapMercatorFromLatitude(North);
    f64 Bottom = FLAPMapMercatorFromLatitude(South);
    f64 WorldPX = 360.0 * EastPerDegree / MetresPerPX;
    u32 Level = 0;
    u32 X0 = 0;
    u32 X1 = 0;
    u32 Y0 = 0;
    u32 Y1 = 0;

    for ( ; Level < FLAP_MAP_IMAGERY.Level; ++Level) {
        if (
            WorldPX / (f64) (1ULL << Level) <
            1.41421356 * (f64) FLAP_MAP_TILE_SIZE
        ) {
            break;
        }
    }

    for ( ; ; --Level) {
        f64 Count = (f64) (1ULL << Level);

        X0 = (u32) MIN(Left * Count, Count - 1.0);
        X1 = (u32) MIN(Right * Count, Count - 1.0);
        Y0 = (u32) MIN(Top * Count, Count - 1.0);
        Y1 = (u32) MIN(Bottom * Count, Count - 1.0);

        if (
            !Level ||
            (u64) (X1 - X0 + 1) * (u64) (Y1 - Y0 + 1) <= FLAP_MAP_TILES_MAX
        ) {
            break;
        }
    }

    if (FLAP_MAP_SHARED) {
        FLAP_MAP_SHARED->FocusX = 0.5 * (Left + Right);
        FLAP_MAP_SHARED->FocusY = 0.5 * (Top + Bottom);
        FLAP_MAP_SHARED->FocusLevel = Level;
    }

    f64 Count = (f64) (1ULL << Level);

    Data->Images = ArenaPushArray(
        Params->MemPool,
        FLAPMapImage,
        (u64) (X1 - X0 + 1) * (u64) (Y1 - Y0 + 1)
    );

    for (u32 Y = Y0; Y <= Y1; ++Y) {
        f64 TileNorth = FLAPMapLatitudeFromMercator((f64) Y / Count);
        f64 TileSouth = FLAPMapLatitudeFromMercator((f64) (Y + 1) / Count);
        f32 DstY0 = FloorF32(
            (f32) (
                MidY - (
                    (TileNorth - Info->OriginLat) * NorthPerDegree -
                    State->CentreNorth
                ) / MetresPerPX
            )
        );
        f32 DstY1 = FloorF32(
            (f32) (
                MidY - (
                    (TileSouth - Info->OriginLat) * NorthPerDegree -
                    State->CentreNorth
                ) / MetresPerPX
            )
        );

        for (u32 X = X0; X <= X1; ++X) {
            f64 TileWest = (f64) X / Count * 360.0 - 180.0;
            f64 TileEast = (f64) (X + 1) / Count * 360.0 - 180.0;
            FLAPMapImage* Image = &Data->Images[Data->ImagesCount++];

            *Image = {};
            Image->Dst = Rng(
                FloorF32(
                    (f32) (
                        MidX + (
                            (TileWest - Info->OriginLng) * EastPerDegree -
                            State->CentreEast
                        ) / MetresPerPX
                    )
                ),
                DstY0,
                FloorF32(
                    (f32) (
                        MidX + (
                            (TileEast - Info->OriginLng) * EastPerDegree -
                            State->CentreEast
                        ) / MetresPerPX
                    )
                ),
                DstY1
            );
            Image->Src = Rng(
                0.0f,
                0.0f,
                (f32) FLAP_MAP_TILE_SIZE,
                (f32) FLAP_MAP_TILE_SIZE
            );
            Image->Key.Level = Level;
            Image->Key.X = X;
            Image->Key.Y = Y;
        }
    }
}

INTERNAL void
FLAPMapTileParent(FLAPMapImage* Image)
{
    f32 Half = 0.5f * (f32) FLAP_MAP_TILE_SIZE;
    f32 OffsetX = (f32) (Image->Key.X & 1) * Half;
    f32 OffsetY = (f32) (Image->Key.Y & 1) * Half;

    Image->Src.X0 = 0.5f * Image->Src.X0 + OffsetX;
    Image->Src.X1 = 0.5f * Image->Src.X1 + OffsetX;
    Image->Src.Y0 = 0.5f * Image->Src.Y0 + OffsetY;
    Image->Src.Y1 = 0.5f * Image->Src.Y1 + OffsetY;
    Image->Key.X >>= 1;
    Image->Key.Y >>= 1;
    --Image->Key.Level;
}

INTERNAL void
FLAPMapTilesFetch(
    Arena* MemPool,
    SafeByteRing* Ring,
    FLAPMapDrawData const* Data
) {
    Str8 CachePath = FLAP_MAP_SHARED->CachePath;
    u64 EndTimeUSecs = TimeNow() + FLAP_MAP_FETCH_TIMEOUT_USECS;
    u64 Position = ArenaGetPosition(MemPool);
    u64 Pending = 0;

    for (u64 Index = 0; Index < Data->ImagesCount; ++Index) {
        FLAPMapTileKey const* Key = &Data->Images[Index].Key;
        Str8 Path = ArenaPushStrFmt(
            MemPool,
            "%S/%S",
            PRINT_STR(CachePath),
            PRINT_STR(FLAPMapTileName(MemPool, Key))
        );
        HTTPRequestParams Request = {};

        if (
            SystemFileExists(
                ArenaPushStrFmt(MemPool, "%S.bc1", PRINT_STR(Path))
            ) ||
            SystemFileExists(Path)
        ) {
            continue;
        }

        Request.ID = (
            ((u64) Key->Level << 56) |
            ((u64) Key->X << 28) |
            (u64) Key->Y
        );
        Request.Method = HTTP_METHOD_KIND_GET;
        Request.URL = FLAPMapTileURL(MemPool, Key);
        Request.UserAgent = "FLAP"_s8;
        Pending += !!HTTPPushRequest(Ring, &Request, EndTimeUSecs);
    }

    if (Pending) {
        AtomicExchangeU32(&ASYNC_LOOP_REPEAT, TRUE, MEM_ORDER_SEQ_CST);
        CondVarBroadcast(ASYNC_TICK_BEGIN_COND_VAR);
    }

    for (
        HTTPResponse Response = {};
        (
            ArenaPopTo(MemPool, Position),
            Pending && HTTPPopResponse(MemPool, Ring, &Response, EndTimeUSecs)
        );
        Response = {}, --Pending
    ) {
        FLAPMapTileKey Key = {};
        u8* Pixels = NULL;
        int Width = 0;
        int Height = 0;
        int Components = 0;

        Key.Level = (u32) (Response.ID >> 56);
        Key.X = (u32) ((Response.ID >> 28) & 0xFFFFFFF);
        Key.Y = (u32) (Response.ID & 0xFFFFFFF);

        Str8 Path = ArenaPushStrFmt(
            MemPool,
            "%S/%S",
            PRINT_STR(CachePath),
            PRINT_STR(FLAPMapTileName(MemPool, &Key))
        );

        if (
            Response.Code == HTTP_STATUS_CODE_OK &&
            Response.Body.Size > 1 &&
            !Response.HasExtra &&
            (!Response.EndOffset || Response.Body.Size == Response.EndOffset)
        ) {
            GetTLS()->FLAP_MAP_IMAGE_MEMPOOL = MemPool;
            Pixels = stbi_load_from_memory(
                Response.Body.Str,
                (int) Response.Body.Size,
                &Width,
                &Height,
                &Components,
                4
            );
            GetTLS()->FLAP_MAP_IMAGE_MEMPOOL = NULL;
        }

        if (
            Pixels &&
            Width == FLAP_MAP_TILE_SIZE &&
            Height == FLAP_MAP_TILE_SIZE
        ) {
            Str8 Blocks = Str(
                ArenaPushArray(MemPool, u8, FLAP_MAP_TILE_BYTES),
                FLAP_MAP_TILE_BYTES
            );
            Str8 TempPath = ArenaPushStrFmt(
                MemPool,
                "%S.bc1.%llu.tmp",
                PRINT_STR(Path),
                LaneIndex()
            );

            FLAPMapBlocksFromPixels(Blocks.Str, Pixels);

            if (WriteFileContents(TempPath, Blocks)) {
                SystemMoveFile(
                    ArenaPushStrFmt(MemPool, "%S.bc1", PRINT_STR(Path)),
                    TempPath
                );
            }
        } else if ((u32) Response.Code == 404) {
            WriteFileContents(Path, "0"_s8);
        }
    }
}

INTERNAL r2f32
FLAPMapLabel(
    UIBox* Box,
    v2f32 Position,
    Str8 String,
    v4f32 Colour,
    v4f32 PlateColour,
    r2f32 Avoid
) {
    FontMetrics Metrics = FontMetricsFromTagSize(Box->Font, Box->FontSize);
    f32 Pad = FloorF32(0.25f * Box->FontSize);
    f32 Width = FontDimensionsFromTagSizeString(
        Box->Font,
        Box->FontSize,
        0.0f,
        Box->TabSize,
        String
    ).X;
    r2f32 Result = Rng(
        FloorF32(Position.X) - Pad,
        FloorF32(Position.Y),
        FloorF32(Position.X) + CeilF32(Width) + Pad,
        FloorF32(Position.Y) + CeilF32(FontLineHeightFromMetrics(&Metrics))
    );
    b32 IsOver = (
        Result.X0 < Avoid.X1 &&
        Result.X1 > Avoid.X0 &&
        Result.Y0 < Avoid.Y1 &&
        Result.Y1 > Avoid.Y0
    );

    if (IsOver) {
        Result = Avoid;
    } else {
        DrawRect(Result, PlateColour, 0.0f, 0.0f, 0.0f);
        FLAPGraphText(
            Box,
            Vec(Result.X0 + Pad, Result.Y0),
            String,
            Colour
        );
    }

    return Result;
}

INTERNAL
UI_BOX_CUSTOM_DRAW(FLAPMapDraw)
{
    FLAPMapDrawData* Data = (FLAPMapDrawData*) UserData;

    if (
        !Data->SegmentsCount &&
        !Data->LegsCount &&
        !Data->WaypointsCount &&
        !Data->ImagesCount
    ) {
        return;
    }

    TempArena Scratch = GetScratch(NULL, 0);
    f32 X0 = FloorF32(Box->Rect.X0);
    f32 Y0 = FloorF32(Box->Rect.Y0);
    r2f32 Clip = Intersect(DTopClip(), Box->Rect);

    DClipScope(Clip) {
        DEFER(
            DPushTex2DSampleKind(TEX2D_SAMPLE_LINEAR),
            DPopTex2DSampleKind()
        ) {
            for (u64 Index = 0; Index < Data->ImagesCount; ++Index) {
                FLAPMapImage* Image = &Data->Images[Index];

                DrawImage(
                    Rng(
                        X0 + Image->Dst.X0,
                        Y0 + Image->Dst.Y0,
                        X0 + Image->Dst.X1,
                        Y0 + Image->Dst.Y1
                    ),
                    Image->Src,
                    Image->Texture,
                    Vec(1.0f, 1.0f, 1.0f, 1.0f),
                    0.0f,
                    0.0f,
                    0.0f
                );
            }
        }

        if (Data->HasCursor) {
            f32 X = X0 + FloorF32(Data->Cursor.X);
            f32 Y = Y0 + FloorF32(Data->Cursor.Y);

            DrawRect(
                Rng(X, Box->Rect.Y0, X + 1.0f, Box->Rect.Y1),
                Data->CursorColour,
                0.0f,
                0.0f,
                0.0f
            );
            DrawRect(
                Rng(Box->Rect.X0, Y, Box->Rect.X1, Y + 1.0f),
                Data->CursorColour,
                0.0f,
                0.0f,
                0.0f
            );
        }

        RendPassCADParams* Pass = DrawCADBegin(
            Box->Rect,
            Mat3(1.0f),
            Mat3(1.0f)
        );

        Pass->Clip = Clip;

        for (u64 Index = 0; Index < Data->LegsCount; ++Index) {
            FLAPMapSegment Leg = Data->Legs[Index];

            DrawCADLine(
                Vec(X0 + Leg.From.X, Y0 + Leg.From.Y),
                Vec(X0 + Leg.To.X, Y0 + Leg.To.Y),
                Data->MissionColour,
                Data->LineWidth,
                1.0f,
                CAD_LINE_CAP_ROUND
            );
        }

        for (u64 Index = 0; Index < Data->WaypointsCount; ++Index) {
            v2f32 Waypoint = Data->Waypoints[Index];

            DrawCADCircle(
                Vec(X0 + Waypoint.X, Y0 + Waypoint.Y),
                Data->WaypointRadius,
                Data->MissionColour,
                Data->LineWidth,
                1.0f
            );
        }

        if (Data->SegmentFlags) {
            for (u32 Flag = Data->FlagsCount; Flag--; ) {
                f32 Width = Data->LineWidth * (3.0f + 2.0f * (f32) Flag);

                for (u64 Index = 0; Index < Data->SegmentsCount; ++Index) {
                    if (!(Data->SegmentFlags[Index] & (1 << Flag)))
                        continue;

                    FLAPMapSegment Segment = Data->Segments[Index];

                    DrawCADLine(
                        Vec(X0 + Segment.From.X, Y0 + Segment.From.Y),
                        Vec(X0 + Segment.To.X, Y0 + Segment.To.Y),
                        Data->FlagColours[Flag],
                        Width,
                        1.0f,
                        CAD_LINE_CAP_ROUND
                    );
                }
            }
        }

        for (u64 Index = 0; Index < Data->SegmentsCount; ++Index) {
            FLAPMapSegment Segment = Data->Segments[Index];

            DrawCADLine(
                Vec(X0 + Segment.From.X, Y0 + Segment.From.Y),
                Vec(X0 + Segment.To.X, Y0 + Segment.To.Y),
                Data->SegmentModes
                    ? Data->ModeColours[Data->SegmentModes[Index]]
                    : Data->Colour,
                Data->LineWidth,
                1.0f,
                CAD_LINE_CAP_ROUND
            );
        }

        if (Data->HasRing) {
            DrawCADCircle(
                Vec(X0 + Data->Ring.X, Y0 + Data->Ring.Y),
                4.0f * Data->LineWidth,
                Data->CursorColour,
                Data->LineWidth,
                1.0f
            );
        }

        r2f32 Last = {};
        f32 Offset = (
            Data->WaypointRadius + Data->LineWidth + 0.5f * Box->FontSize
        );

        for (u64 Index = 0; Index < Data->WaypointsCount; ++Index) {
            v2f32 Waypoint = Data->Waypoints[Index];

            Last = FLAPMapLabel(
                Box,
                Vec(
                    X0 + Waypoint.X + Offset,
                    Y0 + Waypoint.Y - 0.5f * Box->FontSize
                ),
                ArenaPushStrFmt(
                    Scratch.MemPool,
                    "%u",
                    Data->WaypointNumbers[Index]
                ),
                Data->LabelColour,
                Data->PlateColour,
                Last
            );
        }

        if (Data->HasCursor) {
            FontMetrics Metrics = FontMetricsFromTagSize(
                Box->Font,
                Box->FontSize
            );
            f32 LineHeight = CeilF32(FontLineHeightFromMetrics(&Metrics));
            f32 Pad = 0.5f * Box->FontSize;
            f32 EastWidth = FontDimensionsFromTagSizeString(
                Box->Font,
                Box->FontSize,
                0.0f,
                Box->TabSize,
                Data->CursorEast
            ).X;
            r2f32 EastPlate = FLAPMapLabel(
                Box,
                Vec(
                    CLAMP(
                        Box->Rect.X0 + Pad,
                        X0 + Data->Cursor.X + Pad,
                        MAX(
                            Box->Rect.X0 + Pad,
                            Box->Rect.X1 - EastWidth - Pad
                        )
                    ),
                    Box->Rect.Y1 - LineHeight
                ),
                Data->CursorEast,
                Data->LabelColour,
                Data->PlateColour,
                Rng(0.0f, 0.0f, 0.0f, 0.0f)
            );

            FLAPMapLabel(
                Box,
                Vec(
                    Box->Rect.X0 + Pad,
                    MAX(
                        Box->Rect.Y0,
                        Y0 + Data->Cursor.Y - LineHeight
                    )
                ),
                Data->CursorNorth,
                Data->LabelColour,
                Data->PlateColour,
                EastPlate
            );
        }
    }

    ReleaseScratch(Scratch);
}

INTERNAL b32
FLAPMapMission(FLAPMapParams* Params, FLAPMapDrawData* Data, r2f32 Local)
{
    FLAPMapState* State = Params->State;
    Arena* BuildMemPool = Params->MemPool;
    Str8 Names[] = {
        "CNum"_s8,
        "CId"_s8,
        "Lat"_s8,
        "Lng"_s8,
        "N"_s8,
        "E"_s8
    };
    FLVColumn Columns[ARRAY_COUNT(Names)] = {};
    FLVColumn const* Numbers = &Columns[0];
    FLVColumn const* IDs = &Columns[1];
    FLVColumn const* Lats = &Columns[2];
    FLVColumn const* Lngs = &Columns[3];
    FLVColumn const* Norths = &Columns[4];
    FLVColumn const* Easts = &Columns[5];
    u64 Count = U64_MAX;
    u32 Source = 0;
    b32 Result = TRUE;

    for ( ; Source < ARRAY_COUNT(FLAP_MAP_MISSION_TABLE); ++Source) {
        if (
            FLIColumnIndexFromNames(
                Params->FLI,
                FLAP_MAP_MISSION_TABLE[Source],
                Names[0]
            )
        ) {
            break;
        }
    }

    b32 HasMission = (Source < ARRAY_COUNT(FLAP_MAP_MISSION_TABLE));
    b32 IsFlown = (Source == 0);

    for (u32 Index = 0; HasMission && Index < ARRAY_COUNT(Names); ++Index) {
        u32 Column = FLIColumnIndexFromNames(
            Params->FLI,
            FLAP_MAP_MISSION_TABLE[Source],
            Names[Index]
        );

        if (!Column) {
            HasMission = FALSE;
            break;
        }

        Result &= FLVColumnInit(
            Params->Acc,
            Params->Flight,
            Params->FLI,
            Column,
            0,
            &Columns[Index]
        );
        Count = MIN(Count, Columns[Index].Count);
    }

    if (!HasMission || !Result || !Count || !State->IsFitted)
        return Result;

    TempArena Scratch = GetScratch(&BuildMemPool, 1);
    u32 MaxNumber = 0;

    for (u64 Index = 0; Index < Count; ++Index) {
        MaxNumber = MAX(
            MaxNumber,
            (u32) FLVColumnF64At(Numbers, Index)
        );
    }

    u64 SlotsCount = (u64) MaxNumber + 1;
    u32* Records = ArenaPushArray(Scratch.MemPool, u32, SlotsCount);
    u32* Order = ArenaPushArray(Scratch.MemPool, u32, Count);
    u8* Seen = ArenaPushArrayZero(Scratch.MemPool, u8, SlotsCount);
    u64 OrderCount = 0;

    MemSet(Records, 0xFF, SlotsCount * sizeof(u32));

    for (u64 Index = 0; Index < Count; ++Index) {
        u32 Number = (u32) FLVColumnF64At(Numbers, Index);
        b32 IsWaypoint = (
            FLVColumnF64At(IDs, Index) <= (f64) FLAP_MAP_CMD_NAV_LAST &&
            (
                FLVColumnF64At(Lats, Index) != 0.0 ||
                FLVColumnF64At(Lngs, Index) != 0.0
            )
        );

        if (!IsFlown) {
            Records[Number] = IsWaypoint
                ? (u32) Index
                : U32_MAX;
        } else if (IsWaypoint) {
            Order[OrderCount++] = (u32) Index;
        }
    }

    for (u64 Number = 0; !IsFlown && Number < SlotsCount; ++Number) {
        if (Records[Number] != U32_MAX)
            Order[OrderCount++] = Records[Number];
    }

    if (OrderCount) {
        f64 PXPerMetre = 1.0 / State->MetresPerPX;
        f64 MidX = 0.5 * (f64) (Local.X1 - Local.X0);
        f64 MidY = 0.5 * (f64) (Local.Y1 - Local.Y0);
        f64 Pad = (f64) (Data->WaypointRadius + Data->LineWidth);
        f64 PrevX = 0.0;
        f64 PrevY = 0.0;
        u32 PrevNumber = 0;
        b32 HasPrev = FALSE;

        Data->Waypoints = ArenaPushArray(BuildMemPool, v2f32, OrderCount);
        Data->WaypointNumbers = ArenaPushArray(BuildMemPool, u32, OrderCount);
        Data->Legs = ArenaPushArray(BuildMemPool, FLAPMapSegment, OrderCount);

        for (u64 Step = 0; Step < OrderCount; ++Step) {
            u32 Record = Order[Step];
            u32 Number = (u32) FLVColumnF64At(Numbers, Record);

            if (HasPrev && Number == PrevNumber)
                continue;

            f64 X = MidX + (
                FLVColumnF64At(Easts, Record) - State->CentreEast
            ) * PXPerMetre;
            f64 Y = MidY - (
                FLVColumnF64At(Norths, Record) - State->CentreNorth
            ) * PXPerMetre;

            if (
                !Seen[Number] &&
                X >= (f64) Local.X0 - Pad &&
                X < (f64) Local.X1 + Pad &&
                Y >= (f64) Local.Y0 - Pad &&
                Y < (f64) Local.Y1 + Pad
            ) {
                Data->Waypoints[Data->WaypointsCount] = Vec(
                    (f32) X,
                    (f32) Y
                );
                Data->WaypointNumbers[Data->WaypointsCount] = Number;
                ++Data->WaypointsCount;
            }

            Seen[Number] = TRUE;

            if (HasPrev) {
                f64 FromX = PrevX;
                f64 FromY = PrevY;
                f64 ToX = X;
                f64 ToY = Y;

                if (
                    FLAPGraphClipLine(
                        Local,
                        Pad,
                        &FromX,
                        &FromY,
                        &ToX,
                        &ToY
                    )
                ) {
                    FLAPMapSegment* Leg = &Data->Legs[Data->LegsCount++];

                    Leg->From = Vec((f32) FromX, (f32) FromY);
                    Leg->To = Vec((f32) ToX, (f32) ToY);
                }
            }

            PrevX = X;
            PrevY = Y;
            PrevNumber = Number;
            HasPrev = TRUE;
        }
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL void
FLAPMapLegend(FLAPMapParams* Params, FLAPMapDrawData* Data)
{
    FLVProgram const* Program = Params->Program;
    FLVRenderItem* Items = Params->Items;
    FLIParsed* FLI = Params->FLI;
    Arena* MemPool = Params->MemPool;

    Data->Labels = ArenaPushArrayZero(
        MemPool,
        FLAPGraphDrawLabel,
        FLAP_MAP_FLAGS_MAX + 64
    );

    if (Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_FLAGS)) {
        Data->Flags = ArenaPushArrayZero(
            MemPool,
            FLVRenderFlag const*,
            FLAP_MAP_FLAGS_MAX
        );
        Data->FlagColours = ArenaPushArrayZero(
            MemPool,
            v4f32,
            FLAP_MAP_FLAGS_MAX
        );

        for (
            u32 Index = 0;
            (
                Index < Program->EmitCount && 
                Data->FlagsCount < FLAP_MAP_FLAGS_MAX
            );
            ++Index
        ) {
            if (
                Program->Emits[Index].DisplayKind != TOKEN_KIND_FLAG ||
                Items[Index].IsMissing
            ) {
                continue;
            }

            FLAPGraphDrawLabel* Label = &Data->Labels[Data->LabelsCount++];

            Data->Flags[Data->FlagsCount] = &Items[Index].Flag;
            Data->FlagColours[Data->FlagsCount] = Params->Colours[
                (FLAP_GRAPH_MODE_COLOURS - 1) -
                (Data->FlagsCount % FLAP_GRAPH_MODE_COLOURS)
            ];
            Label->String = Program->Strings[
                Program->Emits[Index].LabelStringIndex
            ];
            Label->Colour = Data->FlagColours[Data->FlagsCount];
            ++Data->FlagsCount;
        }
    }

    if (Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MODES)) {
        u64 InfoCount = 0;
        FLIFileInfo* Infos = FLITableFromName(
            FLI,
            FileInfo,
            FILE_INFO,
            &InfoCount
        );
        FLVVehicleKind VehicleKind = FLV_VEHICLE_KIND_UNKNOWN;
        u64 Seen = 0;

        Data->Modes = FLITableFromName(FLI, Modes, MODES, &Data->ModesCount);
        Data->ModeColours = Params->Colours;

        if (InfoCount) {
            u64 Size = 0;
            u8* Base = FLIStrFromIndex(
                FLI,
                Infos[InfoCount - 1].VehicleStringIndex,
                &Size
            );

            VehicleKind = FLVVehicleKindFromStr(Str(Base, Size));
        }

        if (VehicleKind < FLV_VEHICLE_KIND_COUNT) {
            Data->ModeNames = FLV_MODE_TABLE[VehicleKind];
            Data->ModeNamesCount = FLV_MODE_TABLE_COUNT[VehicleKind];
        }

        for (u64 Index = 1; Index < Data->ModesCount; ++Index) {
            u64 End = (Index + 1 < Data->ModesCount)
                ? Data->Modes[Index + 1].TimeUSecs
                : U64_MAX;
            u32 Number = Data->Modes[Index].Mode;

            if (
                End <= Params->TimeRangeUSecs.Min ||
                Data->Modes[Index].TimeUSecs >= Params->TimeRangeUSecs.Max ||
                Number >= 64 ||
                (Seen & (1ULL << Number))
            ) {
                continue;
            }

            FLAPGraphDrawLabel* Label = &Data->Labels[Data->LabelsCount++];

            Seen |= 1ULL << Number;
            Label->String = FLAPGraphModeName(
                MemPool,
                Data->ModeNames,
                Data->ModeNamesCount,
                Number
            );
            Label->Colour = Data->ModeColours[
                Number % FLAP_GRAPH_MODE_COLOURS
            ];
        }
    }
}

INTERNAL b32
FLAPMapTrack(FLAPMapParams* Params, FLAPMapDrawData* Data, r2f32 Local)
{
    FLAPMapState* State = Params->State;
    FLVRenderMap const* Map = Params->Map;
    FLIParsed* FLI = Params->FLI;
    Arena* MemPool = Params->MemPool;
    FLVColumn* Time = &Params->Time;
    FLVColumn* North = &Params->North;
    FLVColumn* East = &Params->East;
    r1u64 View = Params->TimeRangeUSecs;
    f64 Width = (f64) (Local.X1 - Local.X0);
    f64 Height = (f64) (Local.Y1 - Local.Y0);
    u32 NorthIndex = 0;
    u32 EastIndex = 0;
    u32 TimeIndex = 0;
    b32 Result = TRUE;

    for (
        u32 Index = 0;
        Index < ARRAY_COUNT(FLAP_MAP_SOURCE_TABLE) && !NorthIndex;
        ++Index
    ) {
        NorthIndex = FLIColumnIndexFromNames(
            FLI,
            FLAP_MAP_SOURCE_TABLE[Index],
            "N"_s8
        );
        EastIndex = FLIColumnIndexFromNames(
            FLI,
            FLAP_MAP_SOURCE_TABLE[Index],
            "E"_s8
        );
    }

    if (NorthIndex && EastIndex) {
        FLIColumn* Record = FLIElementFromNameIndex(
            FLI,
            Columns,
            COLUMNS,
            NorthIndex
        );
        FLIMessageType* Type = FLIElementFromNameIndex(
            FLI,
            MessageTypes,
            MESSAGE_TYPES,
            Record->MessageTypeIndex
        );

        TimeIndex = Type->TimeColumn;
    }

    Params->HasPosition = (NorthIndex && EastIndex && TimeIndex);
    Params->HasTrack = FALSE;

    if (!Params->HasPosition)
        return Result;

    Result &= FLVColumnInit(
        Params->Acc,
        Params->Flight,
        FLI,
        TimeIndex,
        0,
        Time
    );
    Result &= FLVColumnInit(
        Params->Acc,
        Params->Flight,
        FLI,
        NorthIndex,
        0,
        North
    );
    Result &= FLVColumnInit(
        Params->Acc,
        Params->Flight,
        FLI,
        EastIndex,
        0,
        East
    );

    f32 const* Norths = (f32 const*) North->Data;
    f32 const* Easts = (f32 const*) East->Data;
    u64 Count = MIN(Time->Count, MIN(North->Count, East->Count));
    b32 IsTrack = (
        Result &&
        Time->Data &&
        Norths &&
        Easts &&
        North->Kind == FLI_SCALAR_KIND_F32 &&
        East->Kind == FLI_SCALAR_KIND_F32 &&
        North->Encoding == FLI_COLUMN_ENCODING_RAW &&
        East->Encoding == FLI_COLUMN_ENCODING_RAW
    );

    if (!State->IsFitted && Result && Width > 0.0 && Height > 0.0) {
        FLIColumn* NorthRecord = FLIElementFromNameIndex(
            FLI,
            Columns,
            COLUMNS,
            NorthIndex
        );
        FLIColumn* EastRecord = FLIElementFromNameIndex(
            FLI,
            Columns,
            COLUMNS,
            EastIndex
        );
        r1f64 NorthRange = Rng(NorthRecord->Min, NorthRecord->Max);
        r1f64 EastRange = Rng(EastRecord->Min, EastRecord->Max);
        b32 HasShown = FALSE;

        for (u64 Index = 0; IsTrack && Index < Map->Count; ++Index) {
            u64 Min = MAX(Map->Ranges[Index].Min, View.Min);
            u64 Max = MIN(Map->Ranges[Index].Max, View.Max);

            if (Min > Max)
                continue;

            u64 SampleMax = MIN(FLVUpperBoundU64(Time, Max), Count);

            for (
                u64 Sample = FLVLowerBoundU64(Time, Min);
                Sample < SampleMax;
                ++Sample
            ) {
                f64 N = (f64) Norths[Sample];
                f64 E = (f64) Easts[Sample];

                if (N == 0.0 && E == 0.0)
                    continue;

                if (!HasShown) {
                    NorthRange = Rng(N, N);
                    EastRange = Rng(E, E);
                    HasShown = TRUE;
                }

                NorthRange.Min = MIN(NorthRange.Min, N);
                NorthRange.Max = MAX(NorthRange.Max, N);
                EastRange.Min = MIN(EastRange.Min, E);
                EastRange.Max = MAX(EastRange.Max, E);
            }
        }

        f64 Scale = FLAP_MAP_FIT_MARGIN * MAX(
            Length(EastRange) / Width,
            Length(NorthRange) / Height
        );

        State->CentreNorth = Centre(NorthRange);
        State->CentreEast = Centre(EastRange);
        State->MetresPerPX = CLAMP(
            FLAP_MAP_METRES_PER_PX_MIN,
            Scale,
            FLAP_MAP_METRES_PER_PX_MAX
        );
        State->IsFitted = TRUE;
    }

    Params->HasTrack = (IsTrack && State->IsFitted);

    if (Params->HasTrack && Map->Count) {
        TempArena Scratch = GetScratch(&MemPool, 1);
        r1u64* Samples = ArenaPushArrayZero(
            Scratch.MemPool,
            r1u64,
            Map->Count
        );
        f64 PXPerMetre = 1.0 / State->MetresPerPX;
        f64 MidX = 0.5 * Width;
        f64 MidY = 0.5 * Height;
        f64 Pad = (f64) Params->LineWidth * (
            Data->FlagsCount
                ? (f64) (FLAP_MAP_FLAGS_MAX + 2)
                : 2.0
        );
        u64 Capacity = 0;

        for (u64 Index = 0; Index < Map->Count; ++Index) {
            u64 Min = MAX(Map->Ranges[Index].Min, View.Min);
            u64 Max = MIN(Map->Ranges[Index].Max, View.Max);

            if (Min > Max)
                continue;

            Samples[Index].Min = FLVLowerBoundU64(Time, Min);
            Samples[Index].Max = MIN(FLVUpperBoundU64(Time, Max), Count);

            if (Samples[Index].Max > Samples[Index].Min)
                Capacity += Samples[Index].Max - Samples[Index].Min;
        }

        if (Capacity) {
            FLAPMapSegment* Segments = ArenaPushArray(
                Scratch.MemPool,
                FLAPMapSegment,
                Capacity
            );
            u8* SegmentFlags = Data->FlagsCount
                ? ArenaPushArray(Scratch.MemPool, u8, Capacity)
                : NULL;
            u8* SegmentModes = (Data->ModesCount > 1)
                ? ArenaPushArray(Scratch.MemPool, u8, Capacity)
                : NULL;
            u64 SegmentsCount = 0;

            for (u64 Index = 0; Index < Map->Count; ++Index) {
                u64 Cursors[FLAP_MAP_FLAGS_MAX] = {};
                u64 ModeIndex = 0;
                f64 PrevX = 0.0;
                f64 PrevY = 0.0;
                b32 HasPrev = FALSE;
                u8 Mask = 0;

                for (
                    u64 Sample = Samples[Index].Min;
                    Sample < Samples[Index].Max;
                    ++Sample
                ) {
                    f32 N = Norths[Sample];
                    f32 E = Easts[Sample];

                    if (N == 0.0f && E == 0.0f)
                        continue;

                    f64 X = MidX + ((f64) E - State->CentreEast) * PXPerMetre;
                    f64 Y = MidY - ((f64) N - State->CentreNorth) * PXPerMetre;
                    u64 TimeUSecs = (Data->FlagsCount || SegmentModes)
                        ? FLVTimeAt(Time, Sample)
                        : 0;

                    for (
                        ;
                        SegmentModes &&
                        ModeIndex + 1 < Data->ModesCount &&
                        Data->Modes[ModeIndex + 1].TimeUSecs <= TimeUSecs;
                        ++ModeIndex
                    );

                    for (
                        u32 FlagIndex = 0;
                        FlagIndex < Data->FlagsCount;
                        ++FlagIndex
                    ) {
                        FLVRenderFlag const* Flag = Data->Flags[FlagIndex];
                        u64 Cursor = Cursors[FlagIndex];

                        for (
                            ;
                            Cursor < Flag->Count &&
                            Flag->Ranges[Cursor].Max <= TimeUSecs;
                            ++Cursor
                        );

                        if (
                            Cursor < Flag->Count &&
                            Flag->Ranges[Cursor].Min <= TimeUSecs
                        ) {
                            Mask |= (u8) (1 << FlagIndex);
                        }

                        Cursors[FlagIndex] = Cursor;
                    }

                    if (HasPrev) {
                        f64 DeltaX = X - PrevX;
                        f64 DeltaY = Y - PrevY;

                        if (DeltaX * DeltaX < 1.0 && DeltaY * DeltaY < 1.0)
                            continue;

                        f64 FromX = PrevX;
                        f64 FromY = PrevY;
                        f64 ToX = X;
                        f64 ToY = Y;

                        if (
                            FLAPGraphClipLine(
                                Local,
                                Pad,
                                &FromX,
                                &FromY,
                                &ToX,
                                &ToY
                            )
                        ) {
                            if (SegmentFlags)
                                SegmentFlags[SegmentsCount] = Mask;

                            if (SegmentModes) {
                                SegmentModes[SegmentsCount] = (u8) (
                                    Data->Modes[ModeIndex].Mode %
                                    FLAP_GRAPH_MODE_COLOURS
                                );
                            }

                            FLAPMapSegment* Segment = &Segments[SegmentsCount++];

                            Segment->From = Vec((f32) FromX, (f32) FromY);
                            Segment->To = Vec((f32) ToX, (f32) ToY);
                        }
                    }

                    PrevX = X;
                    PrevY = Y;
                    HasPrev = TRUE;
                    Mask = 0;
                }
            }

            Data->Segments = ArenaPushArray(
                MemPool,
                FLAPMapSegment,
                SegmentsCount
            );
            Data->SegmentsCount = SegmentsCount;
            MemCpy(
                Data->Segments,
                Segments,
                SegmentsCount * sizeof(FLAPMapSegment)
            );

            if (SegmentFlags) {
                Data->SegmentFlags = ArenaPushArray(MemPool, u8, SegmentsCount);
                MemCpy(Data->SegmentFlags, SegmentFlags, SegmentsCount);
            }

            if (SegmentModes) {
                Data->SegmentModes = ArenaPushArray(MemPool, u8, SegmentsCount);
                MemCpy(Data->SegmentModes, SegmentModes, SegmentsCount);
            }
        }

        ReleaseScratch(Scratch);
    }

    return Result;
}

INTERNAL void
FLAPMap(FLAPMapParams* Params, r2f32 Rect)
{
    FLAPMapState* State = Params->State;
    FLVRenderMap const* Map = Params->Map;
    FLIParsed* FLI = Params->FLI;
    Arena* BuildMemPool = UIBuildMemPool();
    FLAPMapDrawData* Data = ArenaPushArrayZero(
        BuildMemPool,
        FLAPMapDrawData,
        1
    );
    u32 Width = (u32) Length(Rect).X;
    u32 Height = (u32) Length(Rect).Y;
    f32 RowHeight = UIHeadPXHeight();
    b32 HasTiles = !!(
        Params->Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MAP_TILES)
    );
    b32 HasLegend = !!(
        Params->Settings & (
            (1 << FLAP_GRAPH_SETTING_KIND_SHOW_FLAGS) |
            (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MODES)
        )
    );

    Params->MemPool = BuildMemPool;
    Params->Colours = ArenaPushArrayZero(
        BuildMemPool,
        v4f32,
        FLAP_GRAPH_MODE_COLOURS
    );

    for (u32 Index = 0; HasLegend && Index < FLAP_GRAPH_MODE_COLOURS; ++Index) {
        Params->Colours[Index] = UIColourFromName(
            ArenaPushStrFmt(BuildMemPool, "curve_%u", Index)
        );
    }

    FLAPMapLegend(Params, Data);

    if (Data->LabelsCount && Height > 2 * (u32) RowHeight) {
        Str8 LegendKey = ArenaPushStrFmt(
            BuildMemPool,
            "###map_legend_%u",
            Params->Key
        );

        Height -= (u32) RowHeight;

        UISetNextPreferredSize(AXIS_2D_X, UI_PERCENT(1.0f, 0.0f));
        UISetNextPreferredSize(AXIS_2D_Y, UI_PX(RowHeight, 1.0f));

        UINamedRow(LegendKey) {
            UISpacer(UI_EM(1.0f, 1.0f));

            for (u32 Index = 0; Index < Data->LabelsCount; ++Index) {
                UIPreferredWidth(UI_TEXT_DIM(10.0f, 1.0f)) {
                    UITextColour(Data->Labels[Index].Colour) {
                        UILabel(
                            "%S###map_label_%u",
                            PRINT_STR(Data->Labels[Index].String),
                            Index
                        );
                    }
                }
            }
        }
    }

    r2f32 Local = Rng(0.0f, 0.0f, (f32) Width, (f32) Height);
    b32 IsReady = FLAPMapTrack(Params, Data, Local);

    if (!Params->HasPosition) {
        UITag("weak"_s8) {
            UIWidthFill() {
                UILabel("no position in this flight"_s8);
            }
        }

        return;
    }

    Data->Colour = UIColourFromName("curve_0"_s8);
    Data->LabelColour = UIColourFromName("text"_s8);
    Data->PlateColour = UIColourFromName("background"_s8);
    Data->PlateColour.W = 0.75f;
    Data->CursorColour = UIColourFromName("selection"_s8);
    Data->LineWidth = Params->LineWidth;
    Data->WaypointRadius = 3.0f * Params->LineWidth;
    Data->Width = Width;
    Data->Height = Height;

    UITag("weak"_s8) {
        Data->MissionColour = UIColourFromName("text"_s8);
    }

    IsReady &= FLAPMapMission(Params, Data, Local);

    if (HasTiles)
        FLAPMapTiles(Params, Data, Local);

    for (u64 Index = 0; Index < Data->ImagesCount; ) {
        FLAPMapImage* Image = &Data->Images[Index];

        for (u32 Up = 0; ; ++Up) {
            OCObject Object = FLAPMapTileObject(Params->Acc, &Image->Key);

            if (!Up)
                IsReady &= (Object.V[1] != 0);

            Image->Texture.U64[0] = Object.V[0];

            if (
                Object.V[0] ||
                Up == FLAP_MAP_TILE_PARENTS ||
                !Image->Key.Level
            ) {
                break;
            }

            FLAPMapTileParent(Image);
        }

        if (Image->Texture.U64[0])
            ++Index;
        else
            *Image = Data->Images[--Data->ImagesCount];
    }

    if (Data->ImagesCount)
        Data->MissionColour = Vec(0.0f, 0.0f, 0.0f, 1.0f);

    if (!IsReady)
        State->SettleEndUSecs = TimeNow() + FLAP_MAP_SETTLE_USECS;

    if (TimeNow() < State->SettleEndUSecs)
        AppRequestFrame();

    UISetNextPreferredSize(AXIS_2D_X, UI_PERCENT(1.0f, 0.0f));
    UISetNextPreferredSize(AXIS_2D_Y, UI_PX((f32) Height, 1.0f));

    UIBox* Box = UIBuildBoxFromStrFmt(
        UI_BOX_KIND_MOUSE_CLICKABLE | UI_BOX_KIND_SCROLL,
        "###map_%u",
        Params->Key
    );

    UIBoxEquipCustomDraw(Box, FLAPMapDraw, Data);
    Params->Data = Data;

    UISignal Sig = UISignalFromBox(Box);

    if (UI_PRESSED(Sig))
        AppCmd(APP_COMMAND_KIND_FOCUS_PANEL);

    b32 IsHovering = (UI_HOVERING(Sig) && State->IsFitted);
    FLVColumn const* Time = &Params->Time;
    f32 const* Norths = (f32 const*) Params->North.Data;
    f32 const* Easts = (f32 const*) Params->East.Data;
    u64 Count = Params->HasTrack
        ? MIN(Time->Count, MIN(Params->North.Count, Params->East.Count))
        : 0;
    f64 PXPerMetre = 1.0 / State->MetresPerPX;
    u64 RingSample = U64_MAX;

    if (IsHovering) {
        v2f32 Mouse = UIMouse();
        f64 MouseX = (f64) (Mouse.X - Box->Rect.X0);
        f64 MouseY = (f64) (Mouse.Y - Box->Rect.Y0);
        f64 MouseNorth = State->CentreNorth - (
            MouseY - 0.5 * (f64) Height
        ) * State->MetresPerPX;
        f64 MouseEast = State->CentreEast + (
            MouseX - 0.5 * (f64) Width
        ) * State->MetresPerPX;
        u64 InfosCount = 0;
        FLIFileInfo* Infos = FLITableFromName(
            FLI,
            FileInfo,
            FILE_INFO,
            &InfosCount
        );

        Data->HasCursor = TRUE;
        Data->Cursor = Vec((f32) MouseX, (f32) MouseY);

        if (
            InfosCount &&
            Infos[InfosCount - 1].OriginKind != FLI_ORIGIN_KIND_NULL
        ) {
            FLIFileInfo* Info = &Infos[InfosCount - 1];
            f64 NorthPerDegree = (
                RADFromDEG(1.0) * FLAP_MAP_EARTH_RADIUS_METRES
            );
            f64 EastPerDegree = NorthPerDegree * CosF64(
                RADFromDEG(Info->OriginLat)
            );

            Data->CursorNorth = ArenaPushStrFmt(
                BuildMemPool,
                "%.7f",
                Info->OriginLat + MouseNorth / NorthPerDegree
            );
            Data->CursorEast = ArenaPushStrFmt(
                BuildMemPool,
                "%.7f",
                Info->OriginLng + MouseEast / EastPerDegree
            );
        } else {
            Data->CursorNorth = ArenaPushStrFmt(
                BuildMemPool,
                "N %.1f m",
                MouseNorth
            );
            Data->CursorEast = ArenaPushStrFmt(
                BuildMemPool,
                "E %.1f m",
                MouseEast
            );
        }

        u64 Passes[FLAP_MAP_PASSES_MAX] = {};
        f64 PassDistances[FLAP_MAP_PASSES_MAX] = {};
        u32 PassesCount = 0;
        u32 Best = 0;
        f64 RadiusSq = (f64) Params->SnapRadius * (f64) Params->SnapRadius;

        for (u64 Index = 0; Count && Index < Map->Count; ++Index) {
            u64 Min = MAX(Map->Ranges[Index].Min, Params->TimeRangeUSecs.Min);
            u64 Max = MIN(Map->Ranges[Index].Max, Params->TimeRangeUSecs.Max);
            b32 IsInPass = FALSE;

            if (Min > Max)
                continue;

            u64 SampleMax = MIN(FLVUpperBoundU64(Time, Max), Count);

            for (
                u64 Sample = FLVLowerBoundU64(Time, Min);
                Sample < SampleMax;
                ++Sample
            ) {
                f64 DeltaX = ((f64) Easts[Sample] - MouseEast) * PXPerMetre;
                f64 DeltaY = ((f64) Norths[Sample] - MouseNorth) * PXPerMetre;
                f64 DistanceSq = DeltaX * DeltaX + DeltaY * DeltaY;

                if (
                    DistanceSq > RadiusSq ||
                    (Norths[Sample] == 0.0f && Easts[Sample] == 0.0f)
                ) {
                    IsInPass = FALSE;
                    continue;
                }

                if (!IsInPass && PassesCount < FLAP_MAP_PASSES_MAX) {
                    PassDistances[PassesCount] = DistanceSq;
                    Passes[PassesCount++] = Sample;
                    IsInPass = TRUE;
                } else if (
                    IsInPass &&
                    DistanceSq < PassDistances[PassesCount - 1]
                ) {
                    PassDistances[PassesCount - 1] = DistanceSq;
                    Passes[PassesCount - 1] = Sample;
                }
            }
        }

        for (u32 Pass = 1; Pass < PassesCount; ++Pass) {
            if (PassDistances[Pass] < PassDistances[Best])
                Best = Pass;
        }

        if (PassesCount) {
            u64 HoverUSecs = FLVTimeAt(Time, Passes[Best]);
            u64 ModeIndex = 0;

            RingSample = Passes[Best];

            if (Params->Graph) {
                Params->Graph->NextCursorTimeUSecs = HoverUSecs;
                Params->Graph->HasNextCursor = TRUE;
            }

            for (u64 Index = 1; Index < Data->ModesCount; ++Index) {
                if (Data->Modes[Index].TimeUSecs > HoverUSecs)
                    break;

                ModeIndex = Index;
            }

            UITooltip() {
                UIPreferredWidth(UI_TEXT_DIM(10.0f, 1.0f)) {
                    UILabel(
                        "%S###hover_time",
                        PRINT_STR(
                            FLAPGraphStrFromTime(
                                BuildMemPool,
                                Params->Clock,
                                HoverUSecs,
                                3,
                                TRUE
                            )
                        )
                    );

                    if (ModeIndex) {
                        UITag("weak"_s8) {
                            UILabel(
                                "%S###hover_mode",
                                PRINT_STR(
                                    FLAPGraphModeName(
                                        BuildMemPool,
                                        Data->ModeNames,
                                        Data->ModeNamesCount,
                                        Data->Modes[ModeIndex].Mode
                                    )
                                )
                            );
                        }
                    }

                    for (u32 Index = 0; Index < Data->FlagsCount; ++Index) {
                        FLVRenderFlag const* Flag = Data->Flags[Index];
                        b32 IsFlagged = FALSE;

                        for (
                            u64 Range = 0;
                            Range < Flag->Count && !IsFlagged;
                            ++Range
                        ) {
                            IsFlagged = (
                                Flag->Ranges[Range].Min <= HoverUSecs &&
                                HoverUSecs < Flag->Ranges[Range].Max
                            );
                        }

                        if (IsFlagged) {
                            UITextColour(Data->Labels[Index].Colour) {
                                UILabel(
                                    "%S###hover_flag_%u",
                                    PRINT_STR(Data->Labels[Index].String),
                                    Index
                                );
                            }
                        }
                    }

                    for (u32 Pass = 0; Pass < PassesCount; ++Pass) {
                        if (Pass == Best)
                            continue;

                        UITag("weak"_s8) {
                            UILabel(
                                "also here at %S###hover_pass_%u",
                                PRINT_STR(
                                    FLAPGraphStrFromTime(
                                        BuildMemPool,
                                        Params->Clock,
                                        FLVTimeAt(Time, Passes[Pass]),
                                        3,
                                        FALSE
                                    )
                                ),
                                Pass
                            );
                        }
                    }
                }
            }
        }
    }

    if (
        !IsHovering &&
        Count &&
        Params->Graph &&
        Params->Graph->HasCursor
    ) {
        u64 CursorUSecs = Params->Graph->CursorTimeUSecs;

        for (u64 Index = 0; Index < Map->Count; ++Index) {
            if (
                Map->Ranges[Index].Min <= CursorUSecs &&
                CursorUSecs <= Map->Ranges[Index].Max
            ) {
                RingSample = MIN(
                    FLVLowerBoundU64(Time, CursorUSecs),
                    Count - 1
                );
                break;
            }
        }
    }

    if (
        RingSample != U64_MAX &&
        (Norths[RingSample] != 0.0f || Easts[RingSample] != 0.0f)
    ) {
        f64 X = 0.5 * (f64) Width + (
            (f64) Easts[RingSample] - State->CentreEast
        ) * PXPerMetre;
        f64 Y = 0.5 * (f64) Height - (
            (f64) Norths[RingSample] - State->CentreNorth
        ) * PXPerMetre;

        Data->Ring = Vec((f32) X, (f32) Y);
        Data->HasRing = (
            X >= 0.0 &&
            X < (f64) Width &&
            Y >= 0.0 &&
            Y < (f64) Height
        );
    }

    if (Sig.Scroll.Y && State->IsFitted) {
        f64 Scale = CLAMP(
            FLAP_MAP_METRES_PER_PX_MIN,
            State->MetresPerPX * FLAPGraphZoomFactor(Sig.Scroll.Y),
            FLAP_MAP_METRES_PER_PX_MAX
        );
        f64 OffsetX = (f64) (UIMouse().X - Box->Rect.X0) - 0.5 * (f64) Width;
        f64 OffsetY = (f64) (UIMouse().Y - Box->Rect.Y0) - 0.5 * (f64) Height;

        State->CentreEast += OffsetX * (State->MetresPerPX - Scale);
        State->CentreNorth -= OffsetY * (State->MetresPerPX - Scale);
        State->MetresPerPX = Scale;
        State->SettleEndUSecs = TimeNow() + FLAP_MAP_SETTLE_USECS;
        AppRequestFrame();
    }

    if (UI_RIGHT_CLICKED(Sig)) {
        AppCmd(
            APP_COMMAND_KIND_PUSH_QUERY,
            __Registers.View = Params->SettingsView,
            __Registers.UI = Box->Key,
            __Registers.OffsetPX = Vec(
                UIMouse().X - Box->Rect.X0,
                UIMouse().Y - Box->Rect.Y1
            ),
            __Registers.Expression = ArenaPushStrFmt(
                UIBuildMemPool(),
                "query:config.$%llx",
                Params->SettingsView
            ),
            __Registers.DoImplicitRoot = TRUE,
            __Registers.DoSmall = TRUE,
            __Registers.DoLister = TRUE
        );
    }

    if (UI_DOUBLE_CLICKED(Sig)) {
        State->IsFitted = FALSE;
        UIKillAction();
        AppRequestFrame();
    } else if (UI_PRESSED(Sig)) {
        FLAPMapDrag Drag = {};

        Drag.CentreNorth = State->CentreNorth;
        Drag.CentreEast = State->CentreEast;
        UIStoreDragStruct(&Drag);
    } else if (UI_DRAGGING(Sig)) {
        FLAPMapDrag Start = *UIGetDragStruct(FLAPMapDrag);
        v2f32 Shift = UIDragDelta();

        State->CentreEast = Start.CentreEast - (f64) Shift.X * State->MetresPerPX;
        State->CentreNorth = Start.CentreNorth + (f64) Shift.Y * State->MetresPerPX;
        AppRequestFrame();
    }
}
