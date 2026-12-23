#include "nc_application.h"
#include "nc_arena.h"
#include "nc_config.h"
#include "nc_render.h"
#include "nc_ui_components.h"
#include "nc_window.h"

#include "flv_token.h"
#include "flv_run.h"

#include "flap_export.h"
#include "flap_raster.h"
#include "flap_views.h"
#include "flap_widgets.h"
#include "flap_eval.h"

global FLAPRasterFont* FLAP_VIEW_RASTER_FONT = NULL;

global readonly Str8 FLAP_GRAPH_HOLD_NAME_TABLE[2][2] = {
    {
        Str8Lit("y_min"),
        Str8Lit("y_max")
    },
    {
        Str8Lit("y2_min"),
        Str8Lit("y2_max")
    }
};

void
AppFlightActivate(EvalEval Eval)
{
    ConfigNode* File = FLAPFlightConfigFromKey(
        FLAPFlightExtFromSpace(Eval.Space, 0).Key
    );

    if (File != EMPTY_CFG_NODE_VALUE)
        FLAPFlightActivate(File);
}

Str8 
AppViewFilePath(void)
{
    ConfigNode* View = ConfigNodeFromID(Registers()->View);
    ConfigNode* File = ConfigNodeChildFromStr(View, "file"_s8);
    Str8 String = File->Head->String;

    return String;
}

INTERNAL b32
FLAPFlightIsChecked(ConfigNode* File)
{
    Str8 Value = ConfigNodeChildFromStr(File, "enabled"_s8)->Head->String;
    b32 Result = (!Value.Size || U64FromStr(Value) != 0);

    return Result;
}

INTERNAL void
FLAPFlightCheckStore(ConfigNode* File, b32 IsChecked)
{
    ConfigNode* Enabled = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        File,
        "enabled"_s8
    );

    ConfigNodeNewReplace(
        APP_STATE->Config,
        Enabled,
        IsChecked 
            ? "1"_s8 
            : "0"_s8
    );
}

INTERNAL void
FLAPFlightActivate(ConfigNode* File)
{
    Str8 Path = File->Head->String;
    ConfigNode* Transient = ConfigNodeChildFromStr(
        ConfigNodeRoot(),
        "transient"_s8
    );
    ConfigNode* Flight = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        Transient,
        "flight"_s8
    );

    if (!StrMatch(Flight->Head->String, Path, 0))
        ConfigNodeNewReplace(APP_STATE->Config, Flight, Path);

    if (!FLAPFlightIsChecked(File))
        FLAPFlightCheckStore(File, TRUE);

    AppRequestFrame();
}

INTERNAL r1u64
FLAPTimeRangeCentre(r1u64 Range, u64 TimeUSecs)
{
    u64 Span = Length(Range);
    u64 Half = Span / 2;
    u64 Min = (TimeUSecs > Half)
        ? TimeUSecs - Half
        : 0;
    r1u64 Result = Rng(Min, Min + Span);

    return Result;
}

internal FLAPFlightSet
FLAPFlightSetFromConfig(Arena* MemPool)
{
    TempArena Scratch = GetScratch(&MemPool, 1);
    ConfigNodePtrList FileList = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "file"_s8
    );
    FLAPFlightSet Result = {};

    Result.Files = ConfigNodePtrArrayFromList(MemPool, &FileList);
    Result.Keys.Count = Result.Files.Count;
    Result.Keys.V = ArenaPushArrayZero(MemPool, FLIKey, Result.Keys.Count);

    for (u64 Index = 0; Index < Result.Files.Count; ++Index) {
        Result.Keys.V[Index] = FLIKeyFromPathTimeStamp(
            Result.Files.V[Index]->Head->String,
            0
        );
    }

    ReleaseScratch(Scratch);

    return Result;
}

u128
AppActiveFlight(void)
{
    TempArena Scratch = GetScratch(NULL, 0);
    ConfigNodePtrList FileList = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "file"_s8
    );
    Str8 ActivePath = ConfigNodeChildFromStr(
        ConfigNodeChildFromStr(ConfigNodeRoot(), "transient"_s8),
        "flight"_s8
    )->Head->String;
    ConfigNode* Active = EMPTY_CFG_NODE_VALUE;
    u128 Result = {};

    for (ConfigNodePtrNode* N = FileList.Head; N; N = N->Next) {
        if (!FLAPFlightIsChecked(N->V))
            continue;

        if (Active == EMPTY_CFG_NODE_VALUE)
            Active = N->V;

        if (
            ActivePath.Size &&
            PathMatchNormalised(N->V->Head->String, ActivePath)
        ) {
            Active = N->V;
            break;
        }
    }

    if (Active != EMPTY_CFG_NODE_VALUE) {
        FLIKey Key = FLIKeyFromPathTimeStamp(Active->Head->String, 0);

        MemCpy(&Result, &Key, sizeof(Key));
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL f32*
FLAPTablePercentsFromConfig(ConfigNode* Columns, u32 Count)
{
    f32* Result = ArenaPushArray(UIBuildMemPool(), f32, Count);
    u32 StoredCount = 0;

    for (
        ConfigNode* Child = Columns->Head;
        Child != EMPTY_CFG_NODE_VALUE;
        Child = Child->Next
    ) {
        if (StoredCount < Count)
            Result[StoredCount] = (f32) F64FromStr(Child->String);

        ++StoredCount;
    }

    if (StoredCount != Count) {
        for (u32 Index = 0; Index < Count; ++Index)
            Result[Index] = 1.0f / (f32) Count;
    }

    return Result;
}

INTERNAL void
FLAPTablePercentsStore(
    ConfigNode* Columns,
    f32 const* Stored,
    f32 const* Percents,
    u32 Count
) {
    b32 IsMoved = FALSE;

    for (u32 Index = 0; Index < Count && !IsMoved; ++Index)
        IsMoved = (Percents[Index] != Stored[Index]);

    if (IsMoved) {
        ConfigNodeReleaseAllChildren(APP_STATE->Config, Columns);

        for (u32 Index = 0; Index < Count; ++Index)
            ConfigNodeNew(APP_STATE->Config, Columns, "%f", Percents[Index]);
    }
}

INTERNAL Str8
FLAPExportPath(
    Arena* MemPool,
    Str8 Path,
    FLVUnit const* Unit,
    u32 NodeIndex,
    FLAPExportKind Kind
) {
    Str8 Folder = StrChopLastSlash(Path);
    Str8 Name = StrSkipLastSlash(Path);
    Str8 Title = Unit->LayoutNames[NodeIndex];

    for (u64 Index = Name.Size; Index--; ) {
        if (Name.Str[Index] == '.') {
            Name.Size = Index;
            break;
        }
    }

    if (!Title.Size) {
        Title = ArenaPushStrFmt(
            MemPool,
            "%u",
            Unit->Lowered.Layout[NodeIndex].Ordinal
        );
    }

    Str8 Result = ArenaPushStrFmt(
        MemPool,
        "%S/%S_%S_%llu.%S",
        PRINT_STR(Folder),
        PRINT_STR(Name),
        PRINT_STR(Title),
        TimeGetTimestamp(),
        PRINT_STR(FLAP_EXPORT_KIND_EXTENSION_TABLE[Kind])
    );

    return Result;
}

INTERNAL Str8
FLAPTabExportPath(Arena* MemPool, Str8 Path)
{
    Str8 Result = ArenaPushStrFmt(
        MemPool,
        "%S/%S_%llu.%S",
        PRINT_STR(StrChopLastSlash(Path)),
        PRINT_STR(StrChopLastDot(StrSkipLastSlash(Path))),
        TimeGetTimestamp(),
        PRINT_STR(FLAP_EXPORT_KIND_EXTENSION_TABLE[FLAP_EXPORT_KIND_PNG])
    );

    return Result;
}

INTERNAL FLAPRasterOptions
FLAPRasterOptionsFromSettings(r1u64 TimeRangeUSecs, u32 Settings)
{
    FLAPRasterOptions Result = {};

    if (!FLAP_VIEW_RASTER_FONT) {
        FPHandle Handle = FontOpen((Str8*) &APP_DEFAULT_MAIN_FONT_BYTES);

        if (Handle != EMPTY_FPHANDLE_VALUE) {
            FLAP_VIEW_RASTER_FONT = FLAPRasterFontFromHandle(
                APP_STATE->MemPool,
                Handle,
                FLAP_RASTER_FONT_SIZE
            );
            CloseFont(Handle);
        }
    }

    Result.Font = FLAP_VIEW_RASTER_FONT;
    Result.TimeRangeUSecs = TimeRangeUSecs;
    Result.HasFlags = !!(
        Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_FLAGS)
    );
    Result.HasModes = !!(
        Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MODES)
    );
    Result.HasTiles = !!(
        Settings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_MAP_TILES)
    );

    return Result;
}

INTERNAL void
FLAPImageExport(
    FLAPGraphCaptureKind Kind,
    FLAPRasterImage const* Image,
    Str8 FilePath
) {
    v2i32 Size = Vec((i32) Image->Width, (i32) Image->Height);

    if (Kind == FLAP_GRAPH_CAPTURE_KIND_CLIPBOARD) {
        SetClipboardImage(Size, (u8*) Image->Pixels);
    } else {
        FLAPExportSource Source = {};

        Source.Pixels = (u8*) Image->Pixels;
        Source.Size = Size;
        FLAPExport(FLAP_EXPORT_KIND_PNG, &Source, FilePath);
    }
}

INTERNAL b32
FLAPToolButton(
    AppIconKind Icon,
    Str8 Key,
    Str8 Tip,
    Str8 CommandName
){
    UISignal Sig = {};

    UIPreferredWidth(UI_EM(2.5f, 1.0f)) {
        Sig = AppIconButton(Icon, NULL, Key);
    }

    b32 Result = UI_CLICKED(Sig);

    if (Tip.Size && !Result && UI_HOVERING(Sig)) {
        UITooltip() {
            UISetNextPreferredWidth(UI_SUM_OF_CHILDREN(1.0f));

            UIRow() {
                UIPreferredWidth(UI_TEXT_DIM(10.0f, 1.0f)) {
                    UILabel(Tip);
                }

                if (CommandName.Size) {
                    UISpacer(UI_EM(1.0f, 1.0f));
                    AppCommandBindingButtons(
                        CommandName,
                        ""_s8,
                        1,
                        APP_COMMAND_BINDING_BTN_FLAG_NO_EDIT
                    );
                }
            }
        }
    }

    return Result;
}

INTERNAL void
FLAPConfigValueStore(ConfigNode* Config, Str8 Name, f64 Value)
{
    ConfigNode* Node = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        Config,
        Name
    );

    ConfigNodeNewReplace(APP_STATE->Config, Node, "%.9f", Value);
}

INTERNAL void
FLAPScopeConfigsRelease(ConfigNode* Root, Str8 Name)
{
    for (
        ConfigNode* Node = Root;
        Node != EMPTY_CFG_NODE_VALUE;
        Node = ConfigNodeRecDepthFirst(Root, Node).Next
    ) {
        if (StrMatch(Node->String, Name, 0))
            ConfigNodeReleaseAllChildren(APP_STATE->Config, Node);
    }
}

INTERNAL FLAPGraphHold
FLAPGraphHoldFromConfig(ConfigNode* Config)
{
    FLAPGraphHold Result = {};

    for (u32 Axis = 0; Axis < 2; ++Axis) {
        Str8 Min = ConfigNodeChildFromStr(
            Config,
            FLAP_GRAPH_HOLD_NAME_TABLE[Axis][0]
        )->Head->String;
        Str8 Max = ConfigNodeChildFromStr(
            Config,
            FLAP_GRAPH_HOLD_NAME_TABLE[Axis][1]
        )->Head->String;

        if (Min.Size && Max.Size) {
            Result.ValueRanges[Axis] = Rng(
                (f32) F64FromStr(Min),
                (f32) F64FromStr(Max)
            );
            Result.HasRange[Axis] = TRUE;
        }
    }

    return Result;
}

INTERNAL void
FLAPGraphHoldStore(
    ConfigNode* Config,
    FLAPGraphHold const* Stored,
    FLAPGraphHold const* Hold
) {
    for (u32 Axis = 0; Axis < 2; ++Axis) {
        r1f32 Range = Hold->ValueRanges[Axis];
        b32 IsMoved = (
            Hold->HasRange[Axis] &&
            (
                !Stored->HasRange[Axis] ||
                Range.Min != Stored->ValueRanges[Axis].Min ||
                Range.Max != Stored->ValueRanges[Axis].Max
            )
        );

        if (IsMoved) {
            FLAPConfigValueStore(
                Config,
                FLAP_GRAPH_HOLD_NAME_TABLE[Axis][0],
                (f64) Range.Min
            );
            FLAPConfigValueStore(
                Config,
                FLAP_GRAPH_HOLD_NAME_TABLE[Axis][1],
                (f64) Range.Max
            );
        }
    }
}

INTERNAL Str8
FLAPScopeKey(Arena* MemPool, FLVUnit const* Unit, u32 NodeIndex)
{
    Str8 Result = Unit->LayoutNames[NodeIndex];

    if (!Result.Size) {
        Result = ArenaPushStrFmt(
            MemPool,
            "%u",
            Unit->Lowered.Layout[NodeIndex].Ordinal
        );
    }

    return Result;
}

INTERNAL ConfigNode*
FLAPScopeChildConfig(ConfigNode* Parent, Str8 Key)
{
    ConfigNode* Result = EMPTY_CFG_NODE_VALUE;

    for (
        ConfigNode* Child = Parent->Head;
        Child != EMPTY_CFG_NODE_VALUE;
        Child = Child->Next
    ) {
        if (
            StrMatch(Child->String, "flv_scope"_s8, 0) &&
            StrMatch(
                ConfigNodeChildFromStr(Child, "name"_s8)->Head->String,
                Key,
                0
            )
        ) {
            Result = Child;
            break;
        }
    }

    if (Result == EMPTY_CFG_NODE_VALUE) {
        Result = ConfigNodeNew(APP_STATE->Config, Parent, "flv_scope"_s8);
        ConfigNodeNew(
            APP_STATE->Config,
            ConfigNodeNew(APP_STATE->Config, Result, "name"_s8),
            Key
        );
    }

    return Result;
}

INTERNAL void
FLAPChildView(
    EvalEval Eval,
    ConfigNode* Parent,
    Str8 Name,
    Str8 Scope,
    r2f32 Rect
) {
    ConfigNode* Child = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        Parent,
        Name
    );
    ConfigNode* ChildScope = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        Child,
        "scope"_s8
    );

    if (!StrMatch(ChildScope->Head->String, Scope, 0))
        ConfigNodeNewReplace(APP_STATE->Config, ChildScope, Scope);

    AppRegistersScope(__Registers.View = Child->ID) {
        AppViewUIRuleFromStr(Name)->ViewUIFunc(Eval, Rect);
    }
}

INTERNAL void
FLAPScopeSizeStore(ConfigNode* Scope, f32 PercentOfParent)
{
    ConfigNode* Size = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        Scope,
        "size"_s8
    );

    ConfigNodeNewReplace(APP_STATE->Config, Size, "%f", PercentOfParent);
}

INTERNAL FLAPLayoutRecord
FLAPLayoutRecDepthFirstPre(
    FLVLayoutNode const* Layout,
    u32 Root,
    u32 NodeIndex
) {
    FLAPLayoutRecord Result = {};
    FLVLayoutNode const* Node = &Layout[NodeIndex];

    Result.Next = U32_MAX;

    if (Node->AnalysisIndex == U32_MAX && Node->ChildCount) {
        Result.Next = Node->HeadChild;
        ++Result.PushCount;
    } else {
        for (
            u32 P = NodeIndex; 
            P != Root; 
            P = Layout[P].Parent, ++Result.PopCount
        ) {
            FLVLayoutNode const* Parent = &Layout[Layout[P].Parent];

            if (P + 1 < Parent->HeadChild + Parent->ChildCount) {
                Result.Next = P + 1;
                break;
            }
        }
    }

    return Result;
}

internal void
FLAPLayoutUI(
    EvalEval Eval,
    FLVUnit const* Unit,
    u32 Root,
    ConfigNode* RootConfig,
    Str8 RootScope,
    FLAPViewTabState* State,
    r2f32 Rect
) {
    TempArena Scratch = GetScratch(NULL, 0);
    FLVLayoutNode const* Layout = Unit->Lowered.Layout;
    FLAPLayoutTask* Tasks = ArenaPushArrayZero(
        Scratch.MemPool,
        FLAPLayoutTask,
        Unit->Lowered.LayoutCount
    );

    Tasks[Root].Rect = Rect;
    Tasks[Root].PercentOfParent = 1.0f;
    Tasks[Root].Config = RootConfig;
    Tasks[Root].Scope = RootScope;

    f32 Boundary = UIHeadFontSize();
    f32 PaneMin = 3.0f * Boundary;

    for (u32 Index = Root; Index != U32_MAX; ) {
        FLVLayoutNode const* Node = &Layout[Index];
        FLAPLayoutTask* Task = &Tasks[Index];
        FLAPLayoutRecord Rec = FLAPLayoutRecDepthFirstPre(
            Layout,
            Root,
            Index
        );

        if (Index != Root) {
            FLVLayoutNode const* Parent = &Layout[Node->Parent];
            FLAPLayoutTask* ParentTask = &Tasks[Node->Parent];
            Axis2D ParentAxis = (Parent->Depth & 1) 
                ? AXIS_2D_X 
                : AXIS_2D_Y;

            if (Index != Parent->HeadChild) {
                FLAPLayoutTask* PrevTask = Task - 1;
                f32 TotalSize = ParentTask->ChildrenSize;
                UIBox* BoundaryBox = EMPTY_UI_BOX_VALUE;

                UITag("menu_bar"_s8) {
                    UISetNextPreferredSize(
                        ParentAxis, 
                        UI_PX(Boundary, 1.0f)
                    );
                    UISetNextPreferredSize(
                        FLIP_AXIS(ParentAxis),
                        UI_PERCENT(1.0f, 0.0f)
                    );
                    UISetNextHoverCursor(
                        (ParentAxis == AXIS_2D_X)
                            ? CURSOR_KIND_LEFT_RIGHT
                            : CURSOR_KIND_UP_DOWN
                    );
                    BoundaryBox = UIBuildBoxFromStrFmt(
                        (
                            UI_BOX_KIND_MOUSE_CLICKABLE |
                            UI_BOX_KIND_DRAW_BACKGROUND |
                            UI_BOX_KIND_DRAW_HOT_EFFECTS |
                            UI_BOX_KIND_DRAW_ACTIVE_EFFECTS
                        ),
                        "###layout_boundary_%u",
                        Index
                    );
                }

                UISignal Sig = UISignalFromBox(BoundaryBox);

                if (UI_PRESSED(Sig)) {
                    v2f32 Percents = Vec(
                        PrevTask->PercentOfParent, 
                        Task->PercentOfParent
                    );

                    UIStoreDragStruct(&Percents);
                } else if (UI_DRAGGING(Sig)) {
                    v2f32 Percents = *UIGetDragStruct(v2f32);
                    f32 BothSize = (Percents.X + Percents.Y) * TotalSize;

                    if (BothSize >= 2.0f * PaneMin) {
                        f32 MinSize = CLAMP(
                            PaneMin,
                            Percents.X * TotalSize + UIDragDelta().V[ParentAxis],
                            BothSize - PaneMin
                        );

                        FLAPScopeSizeStore(
                            PrevTask->Config,
                            MinSize / TotalSize
                        );
                        FLAPScopeSizeStore(
                            Task->Config,
                            (BothSize - MinSize) / TotalSize
                        );
                    }
                }
            }

            UISetNextPreferredSize(
                ParentAxis,
                UI_PX(Length(Task->Rect).V[ParentAxis], 0.0f)
            );
            UISetNextPreferredSize(
                FLIP_AXIS(ParentAxis),
                UI_PERCENT(1.0f, 0.0f)
            );
        }

        if (Node->AnalysisIndex != U32_MAX) {
            if (InRange(Task->Rect, UIMouse())) {
                State->FocusChild = ConfigNodeChildFromStrOrAlloc(
                    APP_STATE->Config,
                    Task->Config,
                    "flv_analysis"_s8
                )->ID;
            }

            FLAPChildView(
                Eval,
                Task->Config,
                "flv_analysis"_s8,
                Task->Scope,
                Task->Rect
            );
        } else {
            Axis2D Axis = (Node->Depth & 1) ? AXIS_2D_X : AXIS_2D_Y;
            u32 Count = Node->ChildCount;
            f32 Sum = 0.0f;
            f32 Offset = 0.0f;
            u32 FreeCount = 0;

            Task->ChildrenSize = Length(Task->Rect).V[Axis];

            if (Count)
                Task->ChildrenSize -= (f32) (Count - 1) * Boundary;

            for (u32 Child = 0; Child < Count; ++Child) {
                u32 ChildIndex = Node->HeadChild + Child;
                FLAPLayoutTask* ChildTask = &Tasks[ChildIndex];
                Str8 Key = FLAPScopeKey(Scratch.MemPool, Unit, ChildIndex);

                ChildTask->Config = FLAPScopeChildConfig(Task->Config, Key);
                ChildTask->Scope = Task->Scope.Size
                    ? ArenaPushStrFmt(
                        Scratch.MemPool,
                        "%S/%S",
                        PRINT_STR(Task->Scope),
                        PRINT_STR(Key)
                    )
                    : Key;

                Str8 Value = ConfigNodeChildFromStr(
                    ChildTask->Config,
                    "size"_s8
                )->Head->String;

                if (Value.Size)
                    ChildTask->PercentOfParent = (f32) F64FromStr(Value);

                if (!(ChildTask->PercentOfParent > 0.0f)) {
                    ChildTask->PercentOfParent = 1.0f / (f32) Count;
                    ++FreeCount;
                }

                Sum += ChildTask->PercentOfParent;
            }

            b32 IsStored = (
                FreeCount != Count &&
                (FreeCount || AbsF32(Sum - 1.0f) > 0.001f)
            );

            for (u32 Child = 0; Child < Count; ++Child) {
                FLAPLayoutTask* ChildTask = &Tasks[Node->HeadChild + Child];

                ChildTask->PercentOfParent /= Sum;

                if (IsStored) {
                    FLAPScopeSizeStore(
                        ChildTask->Config,
                        ChildTask->PercentOfParent
                    );
                }

                ChildTask->Rect = Task->Rect;
                ChildTask->Rect.Point0.V[Axis] = RoundF32(
                    Task->Rect.Point0.V[Axis] + Offset
                );
                Offset += ChildTask->PercentOfParent * Task->ChildrenSize;
                ChildTask->Rect.Point1.V[Axis] = RoundF32(
                    Task->Rect.Point0.V[Axis] + Offset
                );
                Offset += Boundary;
            }

            UISetNextChildLayoutAxis(Axis);

            UIBox* Box = UIBuildBoxFromStrFmt(0, "###layout_%u", Index);

            if (Rec.PushCount)
                UIPushParent(Box);
        }

        for (i32 Pop = 0; Pop < Rec.PopCount; ++Pop)
            UIPopParent();

        Index = Rec.Next;
    }

    ReleaseScratch(Scratch);
}

INTERNAL u64
FLAPRawU64At(FLVColumn const* Column, u64 Index)
{
    f64 Value = FLVColumnF64At(Column, Index);
    u64 Result = 0;

    if (Value == Value && Value > 0.0 && Column->Scale != 0.0)
        Result = (u64) (Value / Column->Scale + 0.5);

    return Result;
}

INTERNAL void
FLAPGraphClockResolve(FLAPGraphClock* Clock, FLIKey Flight, FLIParsed* FLI)
{
    if (Clock->IsResolved && Clock->Flight == Flight)
        return;

    u64 InfoCount = 0;
    FLIFileInfo* Infos = FLITableFromName(
        FLI,
        FileInfo,
        FILE_INFO,
        &InfoCount
    );

    Clock->Flight = Flight;
    Clock->IsResolved = TRUE;
    Clock->Has = FALSE;

    if (InfoCount && Infos[InfoCount - 1].StartUnixUSecs) {
        u64 StartUSecs = Infos[InfoCount - 1].StartUnixUSecs;
        i64 OffsetSecs = TimeLocalOffsetSecs(StartUSecs / MILLION(1));

        Clock->LocalStartUSecs = (u64) (
            (i64) StartUSecs + OffsetSecs * (i64) MILLION(1)
        );
        Clock->Has = TRUE;
    }
}

INTERNAL u32
FLAPGraphSettingsFromView(void)
{
    u32 Result = 0;

    for (u32 Kind = 0; Kind < FLAP_GRAPH_SETTING_KIND_COUNT; ++Kind) {
        if (
            AppSettingFromNameB32(
                FLAP_GRAPH_SETTING_INFO_TABLE[Kind].Name
            )
        ) {
            Result |= (1 << Kind);
        }
    }

    return Result;
}

INTERNAL ConfigNode*
FLAPTimeConfigFromPath(Str8 Path)
{
    ConfigNode* Session = ConfigNodeChildFromStr(
        ConfigNodeRoot(),
        "session"_s8
    );
    ConfigNode* Result = EMPTY_CFG_NODE_VALUE;

    for (
        ConfigNode* Child = Session->Head;
        Child != EMPTY_CFG_NODE_VALUE;
        Child = Child->Next
    ) {
        if (
            StrMatch(Child->String, "flv_time"_s8, 0) &&
            PathMatchNormalised(
                ConfigNodeChildFromStr(Child, "file"_s8)->Head->String,
                Path
            )
        ) {
            Result = Child;
            break;
        }
    }

    if (Result == EMPTY_CFG_NODE_VALUE) {
        Result = ConfigNodeNew(APP_STATE->Config, Session, "flv_time"_s8);
        ConfigNodeNew(
            APP_STATE->Config,
            ConfigNodeNew(APP_STATE->Config, Result, "file"_s8),
            Path
        );
    }

    return Result;
}

INTERNAL r1u64
FLAPTimeRangeFromConfig(ConfigNode* Config)
{
    Str8 Min = ConfigNodeChildFromStr(Config, "time_min"_s8)->Head->String;
    Str8 Max = ConfigNodeChildFromStr(Config, "time_max"_s8)->Head->String;
    r1u64 Result = {};

    if (Min.Size && Max.Size)
        Result = Rng(U64FromStr(Min), U64FromStr(Max));

    return Result;
}

INTERNAL void
FLAPTimeRangeStore(ConfigNode* Config, r1u64 Range)
{
    ConfigNodeNewReplace(
        APP_STATE->Config,
        ConfigNodeChildFromStrOrAlloc(
            APP_STATE->Config,
            Config,
            "time_min"_s8
        ),
        "%llu",
        Range.Min
    );
    ConfigNodeNewReplace(
        APP_STATE->Config,
        ConfigNodeChildFromStrOrAlloc(
            APP_STATE->Config,
            Config,
            "time_max"_s8
        ),
        "%llu",
        Range.Max
    );
}

INTERNAL FLVUnit*
FLAPUnitFromEval(Arena* MemPool, EvalEval Eval, OUT Str8* Path)
{
    TempArena Scratch = GetScratch(&MemPool, 1);
    Access* Acc = APP_STATE->FrameAccess;
    FLAPFlightSet Flights = FLAPFlightSetFromConfig(Scratch.MemPool);
    ConfigNodePtrList SearchPathList = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "flv_search_path"_s8
    );
    ConfigNodePtrArray SearchPathNodes = ConfigNodePtrArrayFromList(
        Scratch.MemPool,
        &SearchPathList
    );
    Str8* SearchPaths = ArenaPushArray(
        Scratch.MemPool,
        Str8,
        SearchPathNodes.Count
    );
    FLVUnit* Result = NULL;

    for (u64 Index = 0; Index < SearchPathNodes.Count; ++Index)
        SearchPaths[Index] = SearchPathNodes.V[Index]->Head->String;

    *Path = AppFilePathFromEval(MemPool, Eval);

    if (Path->Size) {
        Result = FLVUnitFromPath(
            Acc,
            *Path,
            Flights.Keys.V,
            Flights.Keys.Count,
            SearchPaths,
            SearchPathNodes.Count,
            0
        );
    } else {
        Result = FLVUnitFromRoot(
            Acc,
            AppSettingFromNameStr8("request"_s8),
            u128{},
            Flights.Keys.V,
            Flights.Keys.Count,
            SearchPaths,
            SearchPathNodes.Count,
            0
        );
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL FLAPLeaf
FLAPLeafFromEval(Arena* MemPool, EvalEval Eval)
{
    FLAPLeaf Result = {};
    Access* Acc = APP_STATE->FrameAccess;
    ConfigNode* View = ConfigNodeFromID(Registers()->View);
    Str8 Scope = ConfigNodeChildFromStr(View, "scope"_s8)->Head->String;

    Result.Unit = FLAPUnitFromEval(MemPool, Eval, &Result.Path);
    Result.Flight = FLAPFlightExtFromSpace(Eval.Space, 0).Key;
    Result.FLI = EMPTY_FLI_PARSED_VALUE;
    Result.Tab = View;

    if (Result.Flight == FLIKey{})
        MemCpy(&Result.Flight, &Registers()->Flight, sizeof(Result.Flight));

    if (Result.Flight != FLIKey{})
        Result.FLI = FLIParsedFromKey(Acc, Result.Flight, FALSE, 0);

    for (
        ConfigNode* Parent = View->Parent;
        Parent != EMPTY_CFG_NODE_VALUE;
        Parent = Parent->Parent
    ) {
        if (StrMatch(Parent->String, "flv_view"_s8, 0)) {
            Result.Tab = Parent;
            break;
        }
    }

    Result.Time = Result.Tab;

    if (Result.Path.Size && !AppSettingFromNameB32("unlink_time"_s8))
        Result.Time = FLAPTimeConfigFromPath(Result.Path);

    if (!Result.Unit) {
        Result.Message = "compiling..."_s8;
        AppRequestFrame();
    } else if (Result.Unit->HasError) {
        Result.Message = Result.Unit->Errors.Count
            ? Result.Unit->Errors.Head->String
            : "The request has an error."_s8;
    } else if (Result.Flight == FLIKey{}) {
        Result.Message = "No flight is selected."_s8;
    } else if (Result.FLI == EMPTY_FLI_PARSED_VALUE) {
        Result.Message = "loading flight..."_s8;
        AppRequestFrame();
    } else if (!Result.Unit->Lowered.LayoutCount) {
        Result.Message = "There is no analysis here."_s8;
    } else {
        FLVLayoutNode const* Layout = Result.Unit->Lowered.Layout;

        for (u64 Start = 0; Start < Scope.Size; ) {
            FLVLayoutNode const* Node = &Layout[Result.Node];
            u64 End = Start;
            u32 Next = U32_MAX;

            for ( ; End < Scope.Size && Scope.Str[End] != '/'; ++End);

            Str8 Key = StrSub(Scope, Rng(Start, End));

            for (
                u32 Child = 0;
                Node->AnalysisIndex == U32_MAX && Child < Node->ChildCount;
                ++Child
            ) {
                Str8 ChildKey = FLAPScopeKey(
                    MemPool,
                    Result.Unit,
                    Node->HeadChild + Child
                );

                if (StrMatch(ChildKey, Key, 0)) {
                    Next = Node->HeadChild + Child;
                    break;
                }
            }

            if (Next == U32_MAX)
                break;

            Result.Node = Next;
            Start = End + 1;
        }

        u32 Analysis = Layout[Result.Node].AnalysisIndex;

        if (Analysis == U32_MAX) {
            Result.Message = "There is no analysis here."_s8;
        } else {
            Result.Program = &Result.Unit->Lowered.Program[Analysis];
            Result.Items = FLVResultFromUnit(
                Acc,
                Result.Unit,
                NULL,
                0,
                Result.Flight,
                Analysis,
                0
            );

            if (!Result.Items) {
                Result.Message = "running..."_s8;
                AppRequestFrame();
            }
        }
    }

    if (Result.Items) {
        FLAPGraphState* Graph = &Result.Graph;
        r1u64 Fit = FLAPTimeRangeFromConfig(
            ConfigNodeChildFromStr(Result.Tab, "fit"_s8)
        );

        if (Result.Tab == View) {
            Fit.Min = U64_MAX;
            Fit.Max = 0;

            for (u32 Index = 0; Index < Result.Program->EmitCount; ++Index) {
                if (!FLAPGraphEmitIsCurve(Result.Program, Result.Items, Index))
                    continue;

                r1u64 Range = Result.Items[Index].Curve.TimeRangeUSecs;

                if (Range.Min < Range.Max) {
                    Fit.Min = MIN(Fit.Min, Range.Min);
                    Fit.Max = MAX(Fit.Max, Range.Max);
                }
            }
        }

        Graph->TimeRangeUSecs = FLAPTimeRangeFromConfig(Result.Time);

        if (Fit.Min < Fit.Max) {
            Graph->FitRangeUSecs = Fit;
            Graph->IsFitted = TRUE;
        }

        if (Graph->TimeRangeUSecs.Min >= Graph->TimeRangeUSecs.Max)
            Graph->TimeRangeUSecs = Graph->FitRangeUSecs;

        Graph->HasCursor = (
            APP_STATE->HoverRegistersSlot == APP_REGISTERS_SLOT_TIME_USECS &&
            AppGetHoverRegisters()->Config == Result.Time->ID
        );

        if (Graph->HasCursor)
            Graph->CursorTimeUSecs = AppGetHoverRegisters()->TimeUSecs;

        Result.Settings = FLAPGraphSettingsFromView();
        Result.TimeKind = (FLAPGraphTimeKind) AppSettingFromNameU64(
            "time_mode"_s8
        );
    }

    return Result;
}

INTERNAL void
FLAPLeafTimeStore(FLAPLeaf* Leaf)
{
    FLAPGraphState* Graph = &Leaf->Graph;
    r1u64 Stored = FLAPTimeRangeFromConfig(Leaf->Time);
    r1u64 Range = Graph->TimeRangeUSecs;

    if (
        Range.Min < Range.Max &&
        (Range.Min != Stored.Min || Range.Max != Stored.Max)
    ) {
        FLAPTimeRangeStore(Leaf->Time, Range);
        AppRequestFrame();
    }

    if (Graph->HasNextCursor) {
        AppRegistersScope(
            __Registers.TimeUSecs = Graph->NextCursorTimeUSecs,
            __Registers.FilePath = Leaf->Path,
            __Registers.Config = Leaf->Time->ID,
            __Registers.UI = {}
        ) {
            AppSetHoverRegisters(APP_REGISTERS_SLOT_TIME_USECS);
        }
    }
}

APP_VIEW_UI_FUNC_DEF(FLVGraph)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLAPGraphViewState* State = GetAppViewState(FLAPGraphViewState);
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLAPLeaf Leaf = FLAPLeafFromEval(Scratch.MemPool, Eval);
    FLAPGraphCaptureKind Export = FLAP_GRAPH_CAPTURE_KIND_NULL;

    for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
        AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);

        switch (Kind) {
            default: {} break;

            case APP_COMMAND_KIND_EXPORT_GRAPH_PNG: {
                Export = FLAP_GRAPH_CAPTURE_KIND_FILE;
            } break;

            case APP_COMMAND_KIND_COPY_GRAPH_IMAGE: {
                Export = FLAP_GRAPH_CAPTURE_KIND_CLIPBOARD;
            } break;
        }
    }

    if (Leaf.Message.Size) {
        UITag("weak"_s8) {
            UIWidthFill() {
                UILabel(Leaf.Message);
            }
        }
    } else {
        FLVProgram const* Program = Leaf.Program;
        FLAPGraphParams Params = {};
        FLAPGraphHold Hold = FLAPGraphHoldFromConfig(Config);
        FLAPGraphHold Stored = Hold;

        if (!State->ColumnsMemPool)
            State->ColumnsMemPool = AppPushViewMemPool();

        if (State->ColumnsCount != Program->EmitCount) {
            ArenaClear(State->ColumnsMemPool);
            State->Columns = ArenaPushArrayZero(
                State->ColumnsMemPool,
                FLAPGraphColumns,
                Program->EmitCount
            );
            State->ColumnsCount = Program->EmitCount;
        }

        if (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
            FLAPGraphClockResolve(&State->Clock, Leaf.Flight, Leaf.FLI);

        Params.Acc = APP_STATE->FrameAccess;
        Params.FLI = Leaf.FLI;
        Params.Program = Program;
        Params.Items = Leaf.Items;
        Params.State = &Leaf.Graph;
        Params.Columns = State->Columns;
        Params.Hold = &Hold;
        Params.Clock = &State->Clock;
        Params.TimeKind = Leaf.TimeKind;
        Params.MinimapSource = Leaf.Unit->Key;
        Params.AnalysisIndex = Program->AnalysisIndex;
        Params.MemPool = State->ColumnsMemPool;
        Params.UnitHash = Leaf.Unit->Hash;
        Params.Flight = Leaf.Flight;
        Params.View = Config->ID;
        Params.SettingsView = Leaf.Tab->ID;
        Params.Key = Leaf.Node;
        Params.Settings = Leaf.Settings;
        Params.Metrics = FLAPGraphMetricsFromFontSize(UIHeadFontSize());
        FLAPGraph(&Params, Rect);
        FLAPGraphHoldStore(Config, &Stored, &Hold);
        FLAPLeafTimeStore(&Leaf);

        if (Export) {
            FLAPRasterOptions Options = FLAPRasterOptionsFromSettings(
                Leaf.Graph.TimeRangeUSecs,
                Leaf.Settings
            );
            FLAPRasterCanvas Canvas = FLAPRasterCanvasAlloc(
                Scratch.MemPool,
                FLAP_RASTER_GRAPH_WIDTH,
                FLAP_RASTER_GRAPH_HEIGHT
            );

            Options.Hold = &Hold;
            Options.Clock = (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
                ? &State->Clock
                : NULL;
            FLAPRasterGraphImage(
                Scratch.MemPool,
                &Options,
                &Canvas,
                APP_STATE->FrameAccess,
                Leaf.Flight,
                Leaf.FLI,
                Program,
                Leaf.Items,
                0,
                Program->EmitCount
            );
            FLAPImageExport(
                Export,
                &Canvas.Image,
                FLAPExportPath(
                    Scratch.MemPool,
                    Leaf.Path,
                    Leaf.Unit,
                    Leaf.Node,
                    FLAP_EXPORT_KIND_PNG
                )
            );
        }
    }

    ReleaseScratch(Scratch);
}

APP_VIEW_UI_FUNC_DEF(FLVMap)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLAPMapViewState* State = GetAppViewState(FLAPMapViewState);
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLAPLeaf Leaf = FLAPLeafFromEval(Scratch.MemPool, Eval);
    FLAPGraphCaptureKind Export = FLAP_GRAPH_CAPTURE_KIND_NULL;
    u32 Emit = U32_MAX;

    for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
        AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);

        switch (Kind) {
            default: {} break;

            case APP_COMMAND_KIND_EXPORT_GRAPH_PNG: {
                Export = FLAP_GRAPH_CAPTURE_KIND_FILE;
            } break;

            case APP_COMMAND_KIND_COPY_GRAPH_IMAGE: {
                Export = FLAP_GRAPH_CAPTURE_KIND_CLIPBOARD;
            } break;
        }
    }

    for (
        u32 Index = 0;
        Leaf.Items && Emit == U32_MAX && Index < Leaf.Program->EmitCount;
        ++Index
    ) {
        if (
            Leaf.Program->Emits[Index].DisplayKind == TOKEN_KIND_MAP &&
            !Leaf.Items[Index].IsMissing &&
            Leaf.Items[Index].Kind == FLV_RENDER_KIND_MAP
        ) {
            Emit = Index;
        }
    }

    if (!Leaf.Message.Size && Emit == U32_MAX)
        Leaf.Message = "There is no map here."_s8;

    if (Leaf.Message.Size) {
        UITag("weak"_s8) {
            UIWidthFill() {
                UILabel(Leaf.Message);
            }
        }
    } else {
        Str8 North = ConfigNodeChildFromStr(
            Config,
            "centre_north"_s8
        )->Head->String;
        Str8 East = ConfigNodeChildFromStr(
            Config,
            "centre_east"_s8
        )->Head->String;
        Str8 Scale = ConfigNodeChildFromStr(
            Config,
            "metres_per_px"_s8
        )->Head->String;
        FLAPMapState Map = {};
        FLAPMapParams Params = {};

        if (North.Size && East.Size && Scale.Size) {
            Map.CentreNorth = F64FromStr(North);
            Map.CentreEast = F64FromStr(East);
            Map.MetresPerPX = F64FromStr(Scale);
            Map.IsFitted = (Map.MetresPerPX > 0.0);
        }

        Map.SettleEndUSecs = State->SettleEndUSecs;

        FLAPMapState Stored = Map;

        if (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
            FLAPGraphClockResolve(&State->Clock, Leaf.Flight, Leaf.FLI);

        Params.Acc = APP_STATE->FrameAccess;
        Params.FLI = Leaf.FLI;
        Params.Program = Leaf.Program;
        Params.Items = Leaf.Items;
        Params.Map = &Leaf.Items[Emit].Map;
        Params.TimeRangeUSecs = Leaf.Graph.IsFitted
            ? Leaf.Graph.TimeRangeUSecs
            : Rng((u64) 0, U64_MAX);
        Params.State = &Map;
        Params.Graph = &Leaf.Graph;
        Params.Clock = (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
            ? &State->Clock
            : NULL;
        Params.UnitHash = Leaf.Unit->Hash;
        Params.Flight = Leaf.Flight;
        Params.SettingsView = Leaf.Tab->ID;
        Params.Key = Leaf.Node;
        Params.Settings = Leaf.Settings;
        Params.LineWidth = FLAPGraphMetricsFromFontSize(
            UIHeadFontSize()
        ).LineWidth;
        Params.SnapRadius = FLAPGraphMetricsFromFontSize(
            UIHeadFontSize()
        ).SnapRadius;
        FLAPMap(&Params, Rect);
        State->SettleEndUSecs = Map.SettleEndUSecs;
        FLAPLeafTimeStore(&Leaf);

        if (Export && Params.Data && Params.Data->Width && Params.Data->Height) {
            FLAPRasterImage Image = FLAPRasterMapImage(
                Scratch.MemPool,
                FLAPRasterOptionsFromSettings(
                    Leaf.Graph.TimeRangeUSecs,
                    Leaf.Settings
                ).Font,
                Params.Data
            );

            FLAPImageExport(
                Export,
                &Image,
                FLAPExportPath(
                    Scratch.MemPool,
                    Leaf.Path,
                    Leaf.Unit,
                    Leaf.Node,
                    FLAP_EXPORT_KIND_PNG
                )
            );
        }

        if (!Map.IsFitted) {
            if (Stored.IsFitted) {
                ConfigNodeRelease(
                    APP_STATE->Config,
                    ConfigNodeChildFromStr(Config, "centre_north"_s8)
                );
                ConfigNodeRelease(
                    APP_STATE->Config,
                    ConfigNodeChildFromStr(Config, "centre_east"_s8)
                );
                ConfigNodeRelease(
                    APP_STATE->Config,
                    ConfigNodeChildFromStr(Config, "metres_per_px"_s8)
                );
            }
        } else if (
            !Stored.IsFitted ||
            Map.CentreNorth != Stored.CentreNorth ||
            Map.CentreEast != Stored.CentreEast ||
            Map.MetresPerPX != Stored.MetresPerPX
        ) {
            FLAPConfigValueStore(Config, "centre_north"_s8, Map.CentreNorth);
            FLAPConfigValueStore(Config, "centre_east"_s8, Map.CentreEast);
            FLAPConfigValueStore(Config, "metres_per_px"_s8, Map.MetresPerPX);
        }
    }

    ReleaseScratch(Scratch);
}

APP_VIEW_UI_FUNC_DEF(FLVTable)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLAPTableViewState* State = GetAppViewState(FLAPTableViewState);
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLAPLeaf Leaf = FLAPLeafFromEval(Scratch.MemPool, Eval);
    u32 Emit = U32_MAX;

    for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
        AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);

        switch (Kind) {
            default: {} break;

            case APP_COMMAND_KIND_EXPORT_TABLE_CSV: {
                State->ExportKind = FLAP_EXPORT_KIND_CSV;
            } break;

            case APP_COMMAND_KIND_EXPORT_TABLE_TXT: {
                State->ExportKind = FLAP_EXPORT_KIND_TXT;
            } break;
        }
    }

    for (
        u32 Index = 0;
        Leaf.Items && Emit == U32_MAX && Index < Leaf.Program->EmitCount;
        ++Index
    ) {
        if (
            Leaf.Program->Emits[Index].DisplayKind == TOKEN_KIND_TABLE &&
            !Leaf.Items[Index].IsMissing &&
            Leaf.Items[Index].Kind == FLV_RENDER_KIND_TABLE
        ) {
            Emit = Index;
        }
    }

    if (!Leaf.Message.Size && Emit == U32_MAX)
        Leaf.Message = "There is no table here."_s8;

    if (Leaf.Message.Size) {
        UITag("weak"_s8) {
            UIWidthFill() {
                UILabel(Leaf.Message);
            }
        }
    } else {
        UIScrollPoint2D ScrollPosition = AppViewScrollPosition();
        FLAPTableParams Params = {};
        ConfigNode* Columns = ConfigNodeChildFromStrOrAlloc(
            APP_STATE->Config,
            Config,
            "columns"_s8
        );
        u32 ColumnsCount = Leaf.Items[Emit].Table.ColumnCount + 1;
        f32* Percents = FLAPTablePercentsFromConfig(Columns, ColumnsCount);
        f32* Stored = ArenaPushArray(UIBuildMemPool(), f32, ColumnsCount);
        f32** PercentPtrs = ArenaPushArray(
            UIBuildMemPool(),
            f32*,
            ColumnsCount
        );

        for (u32 Index = 0; Index < ColumnsCount; ++Index) {
            Stored[Index] = Percents[Index];
            PercentPtrs[Index] = &Percents[Index];
        }

        if (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
            FLAPGraphClockResolve(&State->Clock, Leaf.Flight, Leaf.FLI);

        Params.Acc = APP_STATE->FrameAccess;
        Params.FLI = Leaf.FLI;
        Params.Program = Leaf.Program;
        Params.Items = Leaf.Items;
        Params.Percents = PercentPtrs;
        Params.Scroll = &ScrollPosition.Y;
        Params.Cursor = &State->Cursor;
        Params.Mark = &State->Mark;
        Params.Clock = (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
            ? &State->Clock
            : NULL;
        Params.Flight = Leaf.Flight;
        Params.Time = Leaf.Time->ID;
        Params.SettingsView = Leaf.Tab->ID;
        Params.HeadEmit = Emit;
        Params.Key = Leaf.Node;

        if (State->ExportKind) {
            FLAPTableCtx TableCtx = {};

            if (FLAPTableCtxFromParams(Scratch.MemPool, &Params, &TableCtx)) {
                FLAPExportSource Source = {};

                Source.Table = &Params;
                FLAPExport(
                    State->ExportKind,
                    &Source,
                    FLAPExportPath(
                        Scratch.MemPool,
                        Leaf.Path,
                        Leaf.Unit,
                        Leaf.Node,
                        State->ExportKind
                    )
                );
                State->ExportKind = FLAP_EXPORT_KIND_NULL;
            } else {
                AppRequestFrame();
            }
        }

        FLAPTable(&Params, Rect);
        FLAPTablePercentsStore(Columns, Stored, Percents, ColumnsCount);
        AppStoreViewScrollPosition(ScrollPosition);
    }

    ReleaseScratch(Scratch);
}

APP_VIEW_UI_FUNC_DEF(FLVFlags)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLAPFlagsViewState* State = GetAppViewState(FLAPFlagsViewState);
    FLAPLeaf Leaf = FLAPLeafFromEval(Scratch.MemPool, Eval);

    if (Leaf.Message.Size) {
        UITag("weak"_s8) {
            UIWidthFill() {
                UILabel(Leaf.Message);
            }
        }
    } else {
        UIScrollPoint2D ScrollPosition = AppViewScrollPosition();
        FLAPFlagListParams Params = {};

        if (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
            FLAPGraphClockResolve(&State->Clock, Leaf.Flight, Leaf.FLI);

        Params.Program = Leaf.Program;
        Params.Items = Leaf.Items;
        Params.Scroll = &ScrollPosition.Y;
        Params.Cursor = &State->Cursor;
        Params.Mark = &State->Mark;
        Params.Clock = (Leaf.TimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
            ? &State->Clock
            : NULL;
        FLAPFlagList(&Params, Rect);
        AppStoreViewScrollPosition(ScrollPosition);
    }

    ReleaseScratch(Scratch);
}

APP_VIEW_UI_FUNC_DEF(FLVAnalysis)
{
    TempArena Scratch = GetScratch(NULL, 0);
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLAPLeaf Leaf = FLAPLeafFromEval(Scratch.MemPool, Eval);

    if (!Leaf.Program) {
        UITag("weak"_s8) {
            UIWidthFill() {
                UILabel(Leaf.Message);
            }
        }
    } else {
        FLVProgram const* Program = Leaf.Program;
        FLVRenderItem* Items = Leaf.Items;
        Str8 Scope = ArenaPushStrCpy(
            Scratch.MemPool,
            ConfigNodeChildFromStr(Config, "scope"_s8)->Head->String
        );
        Str8 Title = Leaf.Unit->LayoutNames[Leaf.Node];
        u32 TableEmit = U32_MAX;
        u32 MapEmit = U32_MAX;
        u32 FlagCount = 0;
        u32 CurveCount = 0;

        if (!Title.Size) {
            Title = ArenaPushStrFmt(
                UIBuildMemPool(),
                "%u",
                Leaf.Unit->Lowered.Layout[Leaf.Node].Ordinal
            );
        }

        for (u32 Index = 0; Items && Index < Program->EmitCount; ++Index) {
            u8 Kind = Program->Emits[Index].DisplayKind;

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

            if (
                Kind == TOKEN_KIND_GRAPH &&
                !Items[Index].IsMissing &&
                Items[Index].Kind == FLV_RENDER_KIND_CURVE
            ) {
                ++CurveCount;
            }
        }

        b32 IsGraph = (CurveCount != 0);
        b32 IsMap = (MapEmit != U32_MAX);
        b32 IsTable = (!IsGraph && !IsMap && TableEmit != U32_MAX);
        b32 IsFlags = (!IsGraph && !IsMap && !IsTable && FlagCount != 0);
        Str8 Names[4] = {
            "flv_graph"_s8,
            "flv_map"_s8,
            "flv_table"_s8,
            "flv_flags"_s8
        };
        b32 IsHosted[4] = {
            IsGraph,
            IsMap,
            IsTable,
            IsFlags
        };

        for (u32 Index = 0; Items && Index < ARRAY_COUNT(Names); ++Index) {
            ConfigNode* Stale = ConfigNodeChildFromStr(Config, Names[Index]);

            if (!IsHosted[Index] && Stale != EMPTY_CFG_NODE_VALUE)
                ConfigNodeRelease(APP_STATE->Config, Stale);
        }

        UISetNextChildLayoutAxis(AXIS_2D_Y);

        UIBox* Box = UIBuildBoxFromStrFmt(
            UI_BOX_KIND_CLIP,
            "###analysis_%u",
            Leaf.Node
        );

        UIParent(Box) {
            f32 RowHeight = UIHeadPXHeight();

            UITag("menu_bar"_s8) {
                UIWidthFill() {
                    UISetNextPreferredHeight(UI_PX(RowHeight, 1.0f));
                    UISetNextFlags(UI_BOX_KIND_DRAW_BACKGROUND);

                    UINamedRow("###analysis_toolbar"_s8) {
                        UILabel(Title);

                        if (IsGraph) {
                            ConfigNode* GraphView = ConfigNodeChildFromStrOrAlloc(
                                APP_STATE->Config,
                                Config,
                                "flv_graph"_s8
                            );
                            b32 FitClicked = FLAPToolButton(
                                APP_ICON_KIND_REFRESH,
                                "###fit"_s8,
                                "Fit to data (Z)"_s8,
                                ""_s8
                            );
                            b32 CopyClicked = FLAPToolButton(
                                APP_ICON_KIND_CLIPBOARD,
                                "###copy_image"_s8,
                                "Copy graph as image"_s8,
                                APP_COMMAND_KIND_INFO_TABLE[
                                    APP_COMMAND_KIND_COPY_GRAPH_IMAGE
                                ].String
                            );
                            b32 PNGClicked = FLAPToolButton(
                                APP_ICON_KIND_BITMAP,
                                "###export_png"_s8,
                                "Export graph as PNG"_s8,
                                APP_COMMAND_KIND_INFO_TABLE[
                                    APP_COMMAND_KIND_EXPORT_GRAPH_PNG
                                ].String
                            );

                            if (FitClicked && Leaf.Graph.IsFitted) {
                                FLAPTimeRangeStore(
                                    Leaf.Time,
                                    Leaf.Graph.FitRangeUSecs
                                );
                                FLAPScopeConfigsRelease(
                                    Leaf.Tab,
                                    "flv_graph"_s8
                                );
                                AppRequestFrame();
                            }

                            if (CopyClicked) {
                                AppCmd(
                                    APP_COMMAND_KIND_COPY_GRAPH_IMAGE,
                                    __Registers.View = GraphView->ID
                                );
                            } else if (PNGClicked) {
                                AppCmd(
                                    APP_COMMAND_KIND_EXPORT_GRAPH_PNG,
                                    __Registers.View = GraphView->ID
                                );
                            }
                        } else if (IsTable) {
                            ConfigNode* TableView = ConfigNodeChildFromStrOrAlloc(
                                APP_STATE->Config,
                                Config,
                                "flv_table"_s8
                            );
                            b32 CSVClicked = FLAPToolButton(
                                APP_ICON_KIND_GRID,
                                "###export_csv"_s8,
                                "Export table as CSV"_s8,
                                APP_COMMAND_KIND_INFO_TABLE[
                                    APP_COMMAND_KIND_EXPORT_TABLE_CSV
                                ].String
                            );
                            b32 TXTClicked = FLAPToolButton(
                                APP_ICON_KIND_LIST,
                                "###export_txt"_s8,
                                "Export table as text"_s8,
                                APP_COMMAND_KIND_INFO_TABLE[
                                    APP_COMMAND_KIND_EXPORT_TABLE_TXT
                                ].String
                            );

                            if (CSVClicked) {
                                AppCmd(
                                    APP_COMMAND_KIND_EXPORT_TABLE_CSV,
                                    __Registers.View = TableView->ID
                                );
                            } else if (TXTClicked) {
                                AppCmd(
                                    APP_COMMAND_KIND_EXPORT_TABLE_TXT,
                                    __Registers.View = TableView->ID
                                );
                            }
                        }

                        if (IsMap) {
                            ConfigNode* MapView = ConfigNodeChildFromStrOrAlloc(
                                APP_STATE->Config,
                                Config,
                                "flv_map"_s8
                            );

                            if (IsGraph)
                                UISpacer(UI_EM(1.0f, 1.0f));

                            b32 CopyClicked = FLAPToolButton(
                                APP_ICON_KIND_CLIPBOARD,
                                "###copy_map_image"_s8,
                                "Copy map as image"_s8,
                                APP_COMMAND_KIND_INFO_TABLE[
                                    APP_COMMAND_KIND_COPY_GRAPH_IMAGE
                                ].String
                            );
                            b32 PNGClicked = FLAPToolButton(
                                APP_ICON_KIND_BITMAP,
                                "###export_map_png"_s8,
                                "Export map as PNG"_s8,
                                APP_COMMAND_KIND_INFO_TABLE[
                                    APP_COMMAND_KIND_EXPORT_GRAPH_PNG
                                ].String
                            );

                            if (CopyClicked) {
                                AppCmd(
                                    APP_COMMAND_KIND_COPY_GRAPH_IMAGE,
                                    __Registers.View = MapView->ID
                                );
                            } else if (PNGClicked) {
                                AppCmd(
                                    APP_COMMAND_KIND_EXPORT_GRAPH_PNG,
                                    __Registers.View = MapView->ID
                                );
                            }
                        }

                        if (
                            Leaf.Tab != Config &&
                            !StrMatch(
                                Scope,
                                ConfigNodeChildFromStr(
                                    Leaf.Tab,
                                    "scope"_s8
                                )->Head->String,
                                0
                            )
                        ) {
                            b32 PullOutClicked = FLAPToolButton(
                                APP_ICON_KIND_WINDOW,
                                "###pull_out"_s8,
                                "Open in a new tab"_s8,
                                ""_s8
                            );

                            if (PullOutClicked) {
                                ConfigNode* Tab = ConfigNodeCpy(
                                    APP_STATE->Config,
                                    Leaf.Tab
                                );

                                ConfigNodeNewReplace(
                                    APP_STATE->Config,
                                    ConfigNodeChildFromStrOrAlloc(
                                        APP_STATE->Config,
                                        Tab,
                                        "scope"_s8
                                    ),
                                    Scope
                                );
                                ConfigNodeInsertChild(
                                    APP_STATE->Config,
                                    Leaf.Tab->Parent,
                                    Leaf.Tab,
                                    Tab
                                );
                                AppCmd(
                                    APP_COMMAND_KIND_FOCUS_TAB,
                                    __Registers.Tab = Tab->ID
                                );
                            }
                        }

                        UISpacer(UI_EM(0.5f, 1.0f));
                    }
                }
            }

            Rect.Y0 += RowHeight;

            for (
                u32 Index = 0;
                Items && Index < Program->EmitCount;
                ++Index
            ) {
                if (
                    Program->Emits[Index].DisplayKind != TOKEN_KIND_WRITE ||
                    Items[Index].Kind != FLV_RENDER_KIND_TEXT
                ) {
                    continue;
                }

                Str8 Text = Items[Index].Text;
                u32 Line = 0;

                for (u64 Start = 0; Start <= Text.Size; ++Line) {
                    u64 End = Start;

                    for ( ; End < Text.Size && Text.Str[End] != '\n'; ++End);

                    if (Length(Rect).Y < 2.0f * RowHeight)
                        break;

                    UIWidthFill() {
                        UILabel(
                            "%S###write_%u_%u",
                            PRINT_STR(StrSub(Text, Rng(Start, End))),
                            Index,
                            Line
                        );
                    }

                    Rect.Y0 += RowHeight;
                    Start = End + 1;
                }
            }

            r2f32 Rects[4] = {
                Rect,
                Rect,
                Rect,
                Rect
            };

            if (IsMap && IsGraph) {
                Rects[1].Y0 = FloorF32(0.5f * (Rect.Y0 + Rect.Y1));
                Rects[0].Y1 = Rects[1].Y0;
            }

            if (!Items) {
                UITag("weak"_s8) {
                    UIWidthFill() {
                        UILabel(Leaf.Message);
                    }
                }
            }

            for (u32 Index = 0; Items && Index < ARRAY_COUNT(Names); ++Index) {
                if (IsHosted[Index]) {
                    FLAPChildView(
                        Eval,
                        Config,
                        Names[Index],
                        Scope,
                        Rects[Index]
                    );
                }
            }
        }
    }

    ReleaseScratch(Scratch);
}

APP_VIEW_UI_FUNC_DEF(FlightColumn)
{
    FLAPColumnViewState* State = GetAppViewState(FLAPColumnViewState);
    Access* Acc = APP_STATE->FrameAccess;
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLAPFlightIRExt Place = FLAPFlightExtFromSpace(
        Eval.Space,
        Eval.Value.U64
    );
    u32 ColumnIndex = (Place.Section == FLI_SECTION_KIND_COLUMNS)
        ? Place.Row
        : 0;
    FLIKey Flight = Place.Key;
    FLIParsed* FLI = Place.FLI;
    u64 ColumnsCount = 0;
    Str8 Message = {};

    FLISectionRawTableFromKind(FLI, FLI_SECTION_KIND_COLUMNS, &ColumnsCount);

    if (FLI == EMPTY_FLI_PARSED_VALUE) {
        Message = "loading flight..."_s8;
        AppRequestFrame();
    } else if (!ColumnIndex || ColumnIndex >= ColumnsCount) {
        Message = "There is no column here."_s8;
    } else {
        FLIColumn* Column = FLIElementFromNameIndex(
            FLI,
            Columns,
            COLUMNS,
            ColumnIndex
        );
        FLIMessageType* Type = FLIElementFromNameIndex(
            FLI,
            MessageTypes,
            MESSAGE_TYPES,
            Column->MessageTypeIndex
        );
        Str8 Request = FLAPFlightRowName(
            FLI,
            FLI_SECTION_KIND_MESSAGE_TYPES,
            OFFSETOF(FLIMessageType, NameStringIndex),
            Column->MessageTypeIndex
        );

        for (u32 Index = 0; Index < Type->FieldCount; ++Index) {
            u32 Field = Type->HeadField + Index;

            if (
                FLIElementFromNameIndex(
                    FLI,
                    Fields,
                    FIELDS,
                    Field
                )->ColumnIndex != ColumnIndex
            ) {
                continue;
            }

            Request = ArenaPushStrFmt(
                UIBuildMemPool(),
                "%S.%S",
                PRINT_STR(Request),
                PRINT_STR(
                    FLAPFlightRowName(
                        FLI,
                        FLI_SECTION_KIND_FIELDS,
                        OFFSETOF(FLIField, NameStringIndex),
                        Field
                    )
                )
            );

            break;
        }

        FLVUnit* Unit = FLVUnitFromRoot(
            Acc,
            Request,
            u128{},
            &Flight,
            1,
            NULL,
            0,
            0
        );
        FLVRenderItem* Items = NULL;

        if (Unit && !Unit->HasError && Unit->Lowered.ProgramCount) {
            Items = FLVResultFromUnit(
                Acc,
                Unit,
                &Flight,
                1,
                Flight,
                0,
                0
            );
        }

        if (!Unit) {
            Message = "compiling..."_s8;
            AppRequestFrame();
        } else if (Unit->HasError || !Unit->Lowered.ProgramCount) {
            Message = Unit->Errors.Count
                ? Unit->Errors.Head->String
                : "This column cannot be plotted."_s8;
        } else if (!Items) {
            Message = "running..."_s8;
            AppRequestFrame();
        } else {
            FLVProgram const* Program = &Unit->Lowered.Program[0];
            FLAPGraphParams Params = {};
            FLAPGraphHold Hold = FLAPGraphHoldFromConfig(Config);
            FLAPGraphHold Stored = Hold;

            if (!State->ColumnsMemPool)
                State->ColumnsMemPool = AppPushViewMemPool();

            if (State->UnitHash != Unit->Hash || State->Flight != Flight) {
                ArenaClear(State->ColumnsMemPool);
                State->Columns = ArenaPushArrayZero(
                    State->ColumnsMemPool,
                    FLAPGraphColumns,
                    Program->EmitCount
                );
                MemZero(&State->Graph, sizeof(State->Graph));
                State->UnitHash = Unit->Hash;
                State->Flight = Flight;
            }

            if (
                Program->EmitCount &&
                FLAPGraphEmitIsCurve(Program, Items, 0) &&
                Items[0].Curve.TimeRangeUSecs.Min < Items[0].Curve.TimeRangeUSecs.Max
            ) {
                State->Graph.FitRangeUSecs = Items[0].Curve.TimeRangeUSecs;
                State->Graph.IsFitted = TRUE;

                if (
                    State->Graph.TimeRangeUSecs.Min >=
                    State->Graph.TimeRangeUSecs.Max
                ) {
                    State->Graph.TimeRangeUSecs = State->Graph.FitRangeUSecs;
                }
            }

            Params.MemPool = State->ColumnsMemPool;
            Params.Acc = Acc;
            Params.FLI = FLI;
            Params.Program = Program;
            Params.Items = Items;
            Params.State = &State->Graph;
            Params.Columns = State->Columns;
            Params.Hold = &Hold;
            Params.UnitHash = Unit->Hash;
            Params.Flight = Flight;
            Params.View = Config->ID;
            Params.SettingsView = Config->ID;
            Params.Metrics = FLAPGraphMetricsFromFontSize(UIHeadFontSize());
            FLAPGraph(&Params, Rect);
            FLAPGraphHoldStore(Config, &Stored, &Hold);
            State->Graph.HasCursor = State->Graph.HasNextCursor;
            State->Graph.CursorTimeUSecs = State->Graph.NextCursorTimeUSecs;
            State->Graph.HasNextCursor = FALSE;
        }
    }

    if (Message.Size) {
        UITag("weak"_s8) {
            UIWidthFill() {
                UILabel(Message);
            }
        }
    }
}

APP_VIEW_UI_FUNC_DEF(FLVView)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLAPViewTabState* State = GetAppViewState(FLAPViewTabState);
    Access* Acc = APP_STATE->FrameAccess;
    Str8 Path = ""_s8;
    FLVUnit* Unit = FLAPUnitFromEval(Scratch.MemPool, Eval, &Path);
    FLAPFlightSet Flights = FLAPFlightSetFromConfig(Scratch.MemPool);
    Str8 Message = ""_s8;
    ConfigNode* View = ConfigNodeFromID(Registers()->View);
    Str8 PinnedPath = ConfigNodeChildFromStr(View, "flight"_s8)->Head->String;
    Str8 FlightPath = ""_s8;
    FLIKey Active = {};
    FLIKey Flight = {};

    MemCpy(&Active, &Registers()->Flight, sizeof(Active));

    for (u64 Index = 0; Index < Flights.Files.Count; ++Index) {
        Str8 FilePath = Flights.Files.V[Index]->Head->String;
        b32 IsShown = PinnedPath.Size
            ? PathMatchNormalised(FilePath, PinnedPath)
            : (Flights.Keys.V[Index] == Active);

        if (IsShown) {
            Flight = Flights.Keys.V[Index];
            FlightPath = FilePath;
            break;
        }
    }

    for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
        if (AppCommandKindFromStr(Cmd->Name) != APP_COMMAND_KIND_PIN_FLIGHT)
            continue;

        if (PinnedPath.Size) {
            ConfigNodeRelease(
                APP_STATE->Config,
                ConfigNodeChildFromStr(View, "flight"_s8)
            );
        } else if (FlightPath.Size) {
            ConfigNodeNewReplace(
                APP_STATE->Config,
                ConfigNodeChildFromStrOrAlloc(
                    APP_STATE->Config,
                    View,
                    "flight"_s8
                ),
                FlightPath
            );
        } else {
            LogError("there is no active flight to pin");
        }
    }

    if (!Unit) {
        Message = "compiling..."_s8;
        AppRequestFrame();
    } else if (Unit->HasError) {
        FLAPErrorListParams Params = {};
        UIScrollPoint2D ScrollPosition = AppViewScrollPosition();

        Params.Errors = &Unit->Errors;
        Params.Scroll = &ScrollPosition.Y;
        Params.Cursor = &State->ErrorCursor;
        Params.Mark = &State->ErrorMark;
        FLAPErrorList(&Params, Rect);
        AppStoreViewScrollPosition(ScrollPosition);
    } else if (!Flights.Keys.Count) {
        Message = "There are no flights in the list."_s8;
    } else if (PinnedPath.Size && Flight == FLIKey{}) {
        Message = ArenaPushStrFmt(
            Scratch.MemPool,
            "The pinned flight \"%S\" is not in the list.",
            PRINT_STR(StrSkipLastSlash(PinnedPath))
        );
    } else if (Flight == FLIKey{}) {
        Message = "No flight is selected."_s8;
    } else {
        FLIParsed* FLI = FLIParsedFromKey(Acc, Flight, FALSE, 0);

        if (FLI == EMPTY_FLI_PARSED_VALUE) {
            Message = "loading flight..."_s8;
            AppRequestFrame();
        } else {
            ConfigNode* RootConfig = ConfigNodeChildFromStrOrAlloc(
                APP_STATE->Config,
                View,
                "flv_scope"_s8
            );
            FLVRenderItem** NodeItems = ArenaPushArrayZero(
                Scratch.MemPool,
                FLVRenderItem*,
                Unit->Lowered.LayoutCount
            );
            u32 Root = 0;
            u64 RootScopeSize = 0;
            b32 IsLinked = !AppViewSettingFromNameb32("unlink_time"_s8);
            ConfigNode* LinkConfig = FLAPTimeConfigFromPath(Path);
            ConfigNode* TimeConfig = IsLinked ? LinkConfig : View;
            ConfigNode* FitConfig = ConfigNodeChildFromStrOrAlloc(
                APP_STATE->Config,
                View,
                "fit"_s8
            );
            u32 GraphSettings = FLAPGraphSettingsFromView();
            u32 CursorBit = (1 << FLAP_GRAPH_SETTING_KIND_TIME_FROM_CURSOR);

            if (
                (State->UnitHash && State->UnitHash != Unit->Hash) ||
                (State->HasFlight && State->Flight != Flight)
            ) {
                ConfigNode* Scope = ConfigNodeChildFromStr(
                    View,
                    "flv_scope"_s8
                );

                FLAPScopeConfigsRelease(Scope, "flv_graph"_s8);
                FLAPScopeConfigsRelease(Scope, "flv_map"_s8);
            }

            State->Flight = Flight;
            State->HasFlight = TRUE;
            State->UnitHash = Unit->Hash;

            Str8 ScopePath = ArenaPushStrCpy(
                Scratch.MemPool,
                ConfigNodeChildFromStr(View, "scope"_s8)->Head->String
            );

            for (u64 Start = 0; Start < ScopePath.Size; ) {
                FLVLayoutNode const* Node = &Unit->Lowered.Layout[Root];
                u64 End = Start;
                u32 Next = U32_MAX;

                for (
                    ;
                    End < ScopePath.Size && ScopePath.Str[End] != '/';
                    ++End
                );

                Str8 Key = StrSub(ScopePath, Rng(Start, End));

                for (
                    u32 Child = 0;
                    Node->AnalysisIndex == U32_MAX && Child < Node->ChildCount;
                    ++Child
                ) {
                    Str8 ChildKey = FLAPScopeKey(
                        Scratch.MemPool,
                        Unit,
                        Node->HeadChild + Child
                    );

                    if (StrMatch(ChildKey, Key, 0)) {
                        Next = Node->HeadChild + Child;
                        break;
                    }
                }

                if (Next == U32_MAX)
                    break;

                Root = Next;
                RootConfig = FLAPScopeChildConfig(RootConfig, Key);
                RootScopeSize = End;
                Start = End + 1;
            }

            r1u64 Fit = {};
            b32 IsFitWhole = TRUE;

            Fit.Min = U64_MAX;

            for (
                u32 Index = Root;
                Index != U32_MAX;
                Index = FLAPLayoutRecDepthFirstPre(
                    Unit->Lowered.Layout,
                    Root,
                    Index
                ).Next
            ) {
                u32 Analysis = Unit->Lowered.Layout[Index].AnalysisIndex;

                if (Analysis == U32_MAX)
                    continue;

                FLVProgram const* Program = &Unit->Lowered.Program[Analysis];
                FLVRenderItem* Items = FLVResultFromUnit(
                    Acc,
                    Unit,
                    NULL,
                    0,
                    Flight,
                    Analysis,
                    0
                );

                NodeItems[Index] = Items;

                if (!Items) {
                    IsFitWhole = FALSE;
                    continue;
                }

                for (u32 Emit = 0; Emit < Program->EmitCount; ++Emit) {
                    if (!FLAPGraphEmitIsCurve(Program, Items, Emit))
                        continue;

                    r1u64 Range = Items[Emit].Curve.TimeRangeUSecs;

                    if (Range.Min < Range.Max) {
                        Fit.Min = MIN(Fit.Min, Range.Min);
                        Fit.Max = MAX(Fit.Max, Range.Max);
                    }
                }
            }

            b32 IsFitted = (IsFitWhole && Fit.Min < Fit.Max);
            r1u64 StoredFit = FLAPTimeRangeFromConfig(FitConfig);

            if (!IsFitted)
                Fit = {};

            if (Fit.Min != StoredFit.Min || Fit.Max != StoredFit.Max) {
                if (IsFitted)
                    FLAPTimeRangeStore(FitConfig, Fit);
                else
                    ConfigNodeReleaseAllChildren(APP_STATE->Config, FitConfig);
            }

            r1u64 StoredTimeRange = FLAPTimeRangeFromConfig(TimeConfig);
            r1u64 TimeRange = StoredTimeRange;

            if (TimeRange.Min >= TimeRange.Max) {
                TimeRange = FLAPTimeRangeFromConfig(
                    IsLinked
                        ? View
                        : LinkConfig
                );
            }

            if (TimeRange.Min >= TimeRange.Max)
                TimeRange = Fit;

            if (
                State->HasPrevGraphSettings &&
                (GraphSettings & CursorBit) &&
                !(State->PrevGraphSettings & CursorBit)
            ) {
                ConfigNode* TimeMode = ConfigNodeChildFromStrOrAlloc(
                    APP_STATE->Config,
                    ConfigNodeChildFromStrOrAlloc(
                        APP_STATE->Config,
                        ConfigNodeChildFromStr(ConfigNodeRoot(), "session"_s8),
                        "settings"_s8
                    ),
                    "time_mode"_s8
                );

                ConfigNodeNewReplace(
                    APP_STATE->Config,
                    TimeMode,
                    "%u",
                    FLAP_GRAPH_TIME_KIND_LOCAL
                );
            }

            State->PrevGraphSettings = GraphSettings;
            State->HasPrevGraphSettings = TRUE;

            for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
                AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);

                switch (Kind) {
                    default: {} break;

                    case APP_COMMAND_KIND_GOTO_TIME: {
                        Str8 Input = Cmd->Regs->String;
                        f64 Seconds = F64FromStr(Input);

                        if (
                            Input.Size &&
                            Length(TimeRange) &&
                            Seconds >= 0.0
                        ) {
                            TimeRange = FLAPTimeRangeCentre(
                                TimeRange,
                                (u64) (Seconds * 1000000.0 + 0.5)
                            );
                        }
                    } break;

                    case APP_COMMAND_KIND_FIND_MESSAGE: {
                        EvalEval Found = EvalEvalFromStr(Cmd->Regs->Expression);
                        FLAPFlightIRExt Place = FLAPFlightExtFromSpace(
                            Found.Space,
                            Found.Value.U64
                        );

                        if (
                            Place.Section == FLI_SECTION_KIND_MESSAGES &&
                            Place.Row &&
                            FLAPFlightRowFromExt(&Place) &&
                            Length(TimeRange)
                        ) {
                            TimeRange = FLAPTimeRangeCentre(
                                TimeRange,
                                FLIElementFromNameIndex(
                                    Place.FLI,
                                    Messages,
                                    MESSAGES,
                                    Place.Row
                                )->TimeUSecs
                            );
                        }
                    } break;
                }
            }

            UIFocus(UI_FOCUS_KIND_ON) {
                if (UIIsFocusActive() && UIText('z'))
                    State->IsFitRequested = TRUE;
            }

            if (State->IsFitRequested && IsFitted) {
                TimeRange = Fit;
                State->IsFitRequested = FALSE;
                FLAPScopeConfigsRelease(
                    ConfigNodeChildFromStr(View, "flv_scope"_s8),
                    "flv_graph"_s8
                );
            }

            if (
                TimeRange.Min < TimeRange.Max &&
                (
                    TimeRange.Min != StoredTimeRange.Min ||
                    TimeRange.Max != StoredTimeRange.Max
                )
            ) {
                FLAPTimeRangeStore(TimeConfig, TimeRange);
                AppRequestFrame();
            }

            UISetNextPreferredSize(AXIS_2D_X, UI_PERCENT(1.0f, 0.0f));
            UISetNextPreferredSize(AXIS_2D_Y, UI_PERCENT(1.0f, 0.0f));

            u128 FlightRegister = {};

            MemCpy(&FlightRegister, &Flight, sizeof(Flight));

            AppRegistersScope(__Registers.Flight = FlightRegister) {
                FLAPLayoutUI(
                    Eval,
                    Unit,
                    Root,
                    RootConfig,
                    StrPrefix(ScopePath, RootScopeSize),
                    State,
                    Rect
                );
            }

            for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
                AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);
                ConfigNode* Focus = ConfigNodeFromID(State->FocusChild);
                Str8 Names[2] = {
                    ""_s8,
                    ""_s8
                };
                ConfigID Target = 0;

                switch (Kind) {
                    default: {} break;

                    case APP_COMMAND_KIND_EXPORT_TABLE_CSV:
                    case APP_COMMAND_KIND_EXPORT_TABLE_TXT: {
                        Names[0] = "flv_table"_s8;
                    } break;

                    case APP_COMMAND_KIND_EXPORT_GRAPH_PNG:
                    case APP_COMMAND_KIND_COPY_GRAPH_IMAGE: {
                        Names[0] = "flv_graph"_s8;
                        Names[1] = "flv_map"_s8;
                    } break;

                    case APP_COMMAND_KIND_EXPORT_TAB_PNG:
                    case APP_COMMAND_KIND_COPY_TAB_IMAGE: {
                        FLAPRasterOptions Options = FLAPRasterOptionsFromSettings(
                            FLAPTimeRangeFromConfig(TimeConfig),
                            GraphSettings
                        );
                        FLAPGraphClock Clock = {};

                        if (
                            AppSettingFromNameU64(
                                "time_mode"_s8
                            ) == FLAP_GRAPH_TIME_KIND_LOCAL
                        ) {
                            FLAPGraphClockResolve(&Clock, Flight, FLI);
                            Options.Clock = &Clock;
                        }
                        v2i32 Size = Vec(
                            (i32) FLAP_RASTER_TAB_WIDTH,
                            (i32) FLAP_RASTER_TAB_HEIGHT
                        );
                        FLAPRasterImage Tab = FLAPRasterImageAlloc(
                            Scratch.MemPool,
                            (u32) Size.X,
                            (u32) Size.Y
                        );
                        r2i32* Rects = FLAPRasterTabRects(
                            Scratch.MemPool,
                            Unit,
                            Root,
                            Size
                        );

                        FLAPRasterFill(
                            &Tab,
                            Rng(0, 0, Size.X, Size.Y),
                            FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_PLOT)
                        );

                        for (
                            u32 Node = 0;
                            Node < Unit->Lowered.LayoutCount;
                            ++Node
                        ) {
                            if (
                                Unit->Lowered.Layout[Node].AnalysisIndex == U32_MAX ||
                                Rects[Node].X1 <= Rects[Node].X0 ||
                                !NodeItems[Node]
                            ) {
                                continue;
                            }

                            FLAPRasterTabAnalysis(
                                Scratch.MemPool,
                                &Options,
                                &Tab,
                                Acc,
                                Flight,
                                FLI,
                                Unit,
                                Node,
                                NodeItems[Node],
                                Rects[Node]
                            );
                        }

                        FLAPImageExport(
                            (Kind == APP_COMMAND_KIND_EXPORT_TAB_PNG)
                                ? FLAP_GRAPH_CAPTURE_KIND_FILE
                                : FLAP_GRAPH_CAPTURE_KIND_CLIPBOARD,
                            &Tab,
                            FLAPTabExportPath(Scratch.MemPool, Path)
                        );
                    } break;
                }

                for (u32 Index = 0; !Target && Index < 2; ++Index) {
                    ConfigNode* Child = ConfigNodeChildFromStr(
                        Focus,
                        Names[Index]
                    );

                    if (Names[Index].Size && Child != EMPTY_CFG_NODE_VALUE)
                        Target = Child->ID;
                }

                for (u32 Index = 0; !Target && Index < 2; ++Index) {
                    for (
                        ConfigNode* Node = RootConfig;
                        Names[Index].Size &&
                        !Target &&
                        Node != EMPTY_CFG_NODE_VALUE;
                        Node = ConfigNodeRecDepthFirst(RootConfig, Node).Next
                    ) {
                        if (StrMatch(Node->String, Names[Index], 0))
                            Target = Node->ID;
                    }
                }

                if (Target)
                    AppCmd(Kind, __Registers.View = Target);
            }
        }
    }

    AppStoreViewLoadingInfo(!Unit, 0, 0);

    if (Message.Size) {
        UIPadding(UI_PERCENT(1.0f, 0.0f)) {
            UIWidthFill() {
                UITextAlignment(UI_TEXT_ALIGN_CENTRE) {
                    UITag("weak"_s8) {
                        UILabel(Message);
                    }
                }
            }
        }
    }

    ReleaseScratch(Scratch);
}

INTERNAL void
FLAPExplorerCollapseStore(ConfigNode* View, Str8 Key, b32 IsCollapsed)
{
    ConfigNode* Collapsed = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        View,
        "collapsed"_s8
    );
    ConfigNode* Node = ConfigNodeChildFromStr(Collapsed, Key);

    if (IsCollapsed && Node == EMPTY_CFG_NODE_VALUE)
        ConfigNodeNew(APP_STATE->Config, Collapsed, Key);
    else if (!IsCollapsed && Node != EMPTY_CFG_NODE_VALUE)
        ConfigNodeRelease(APP_STATE->Config, Node);
}

INTERNAL void
FLAPExplorerCollapseToggle(ConfigNode* View, Str8 Key)
{
    ConfigNode* Collapsed = ConfigNodeChildFromStr(View, "collapsed"_s8);
    ConfigNode* Node = ConfigNodeChildFromStr(Collapsed, Key);

    FLAPExplorerCollapseStore(View, Key, Node == EMPTY_CFG_NODE_VALUE);
}

INTERNAL void
FLAPExplorerPushList(
    Arena* MemPool,
    FLAPExplorerRowArray* Rows,
    ConfigNode* Collapsed,
    ConfigNodePtrArray All,
    Str8 ListName,
    Str8 Label,
    Str8 Filter,
    b32 IsFlights
) {
    ConfigNode** Files = ArenaPushArray(MemPool, ConfigNode*, All.Count);
    ConfigNode** Sorted = ArenaPushArray(MemPool, ConfigNode*, All.Count);
    u32* FolderOf = ArenaPushArray(MemPool, u32, All.Count);
    FLAPExplorerFolder* Folders = ArenaPushArrayZero(
        MemPool,
        FLAPExplorerFolder,
        All.Count
    );
    u32 Count = 0;
    u32 FoldersCount = 0;
    u32 Last = 0;
    u32 Offset = 0;
    u32 Checked = 0;

    for (u64 Index = 0; Index < All.Count; ++Index) {
        Str8 Path = All.V[Index]->Head->String;

        if (Filter.Size) {
            FMRangeList Matches = FuzzyFind(
                MemPool,
                Filter,
                IsFlights
                    ? FLAPFlightFilterText(MemPool, Path)
                    : Path
            );

            if (Matches.Count != Matches.StrPartCount)
                continue;
        }

        Str8 Folder = StrChopLastSlash(Path);
        u32 FolderIndex = Last;

        if (!FoldersCount || !StrMatch(Folders[Last].Path, Folder, 0)) {
            for (FolderIndex = 0; FolderIndex < FoldersCount; ++FolderIndex) {
                if (StrMatch(Folders[FolderIndex].Path, Folder, 0))
                    break;
            }

            if (FolderIndex == FoldersCount)
                Folders[FoldersCount++].Path = Folder;
        }

        Last = FolderIndex;
        ++Folders[FolderIndex].Count;
        Files[Count] = All.V[Index];
        FolderOf[Count] = FolderIndex;
        ++Count;
    }

    for (u32 Index = 0; Index < FoldersCount; ++Index) {
        Folders[Index].First = Offset;
        Offset += Folders[Index].Count;
        Folders[Index].Count = 0;
    }

    for (u32 Index = 0; Index < Count; ++Index) {
        FLAPExplorerFolder* Folder = &Folders[FolderOf[Index]];
        b32 IsChecked = IsFlights && FLAPFlightIsChecked(Files[Index]);

        Sorted[Folder->First + Folder->Count++] = Files[Index];
        Folder->Checked += IsChecked;
        Checked += IsChecked;
    }

    FLAPExplorerRow* Root = &Rows->V[Rows->Count++];

    Root->Files = Sorted;
    Root->Label = Label;
    Root->CollapseKey = ListName;
    Root->FilesCount = Count;
    Root->CheckedCount = Checked;
    Root->Kind = FLAP_EXPLORER_ROW_KIND_ROOT;
    Root->Depth = 0;
    Root->IsFlights = IsFlights;
    Root->IsExpanded = (
        Filter.Size ||
        ConfigNodeChildFromStr(Collapsed, ListName) == EMPTY_CFG_NODE_VALUE
    );

    if (!Root->IsExpanded)
        return;

    b32 HasFolderRows = (FoldersCount > 1);

    for (u32 Index = 0; Index < FoldersCount; ++Index) {
        FLAPExplorerFolder* Folder = &Folders[Index];

        if (HasFolderRows) {
            FLAPExplorerRow* Row = &Rows->V[Rows->Count++];

            Row->Files = Sorted + Folder->First;
            Row->Label = StrSkipLastSlash(Folder->Path);
            Row->CollapseKey = ArenaPushStrFmt(
                MemPool,
                "%S:%S",
                PRINT_STR(ListName),
                PRINT_STR(Folder->Path)
            );
            Row->FilesCount = Folder->Count;
            Row->CheckedCount = Folder->Checked;
            Row->Kind = FLAP_EXPLORER_ROW_KIND_FOLDER;
            Row->Depth = 1;
            Row->IsFlights = IsFlights;
            Row->IsExpanded = (
                Filter.Size ||
                ConfigNodeChildFromStr(
                    Collapsed,
                    Row->CollapseKey
                ) == EMPTY_CFG_NODE_VALUE
            );

            if (!Row->IsExpanded)
                continue;
        }

        for (u32 File = 0; File < Folder->Count; ++File) {
            FLAPExplorerRow* FileRow = &Rows->V[Rows->Count++];

            FileRow->Files = Sorted + Folder->First + File;
            FileRow->Label = StrSkipLastSlash(
                FileRow->Files[0]->Head->String
            );
            FileRow->FilesCount = 1;
            FileRow->CheckedCount = (
                IsFlights && FLAPFlightIsChecked(FileRow->Files[0])
            );
            FileRow->Kind = FLAP_EXPLORER_ROW_KIND_FILE;
            FileRow->Depth = HasFolderRows ? 2 : 1;
            FileRow->IsFlights = IsFlights;
        }
    }
}

APP_VIEW_UI_FUNC_DEF(Explorer)
{
    UNUSED(Eval);

    TempArena Scratch = GetScratch(NULL, 0);
    ConfigNode* View = ConfigNodeFromID(Registers()->View);
    AppViewState* VS = AppViewStateFromConfig(View);
    ConfigNode* QueryRoot = ConfigNodeChildFromStr(View, "query"_s8);
    ConfigNode* CmdRoot = ConfigNodeChildFromStr(QueryRoot, "cmd"_s8);
    ConfigNode* Collapsed = ConfigNodeChildFromStr(View, "collapsed"_s8);
    FLAPExplorerViewState* State = GetAppViewState(FLAPExplorerViewState);
    ConfigNodePtrList FlightList = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "file"_s8
    );
    ConfigNodePtrList ViewList = ConfigNodeTopLevelListFromStr(
        Scratch.MemPool,
        "flv_file"_s8
    );
    ConfigNodePtrArray Flights = ConfigNodePtrArrayFromList(
        Scratch.MemPool,
        &FlightList
    );
    ConfigNodePtrArray Views = ConfigNodePtrArrayFromList(
        Scratch.MemPool,
        &ViewList
    );
    FLAPExplorerRowArray Rows = {};
    FLAPExplorerRow* ToggleExpand = NULL;
    FLAPExplorerRow* ToggleCheck = NULL;
    FLAPExplorerRow* Accepted = NULL;
    FLAPExplorerRow* Activated = NULL;
    FLAPExplorerRow* Removed = NULL;
    Str8 ShowPath = {};
    UIKey ContextMenuKey = UIKeyFromStrFmt(
        EMPTY_UI_KEY_VALUE,
        "###explorer_context_menu_%p",
        View
    );
    b32 AnyContextMenuIsOpen = UIAnyContextMenuIsOpen();
    UIScrollPoint2D ScrollPosition = AppViewScrollPosition();
    Str8 OpenCommandName = APP_COMMAND_KIND_INFO_TABLE[
        APP_COMMAND_KIND_OPEN
    ].String;
    Str8 FilterCommandName = APP_COMMAND_KIND_INFO_TABLE[
        APP_COMMAND_KIND_FILTER
    ].String;
    Str8 Filter = {};
    b32 AddClicked = FALSE;
    b32 FilterClicked = FALSE;
    b32 CollapseClicked = FALSE;

    if (
        VS->QueryIsOpen &&
        StrMatch(CmdRoot->Head->String, FilterCommandName, 0)
    ) {
        Filter = Str(VS->QueryBuffer, VS->QueryStringSize);
    }

    FLIKey ActiveFlight = {};

    MemCpy(&ActiveFlight, &Registers()->Flight, sizeof(ActiveFlight));

    Rows.V = ArenaPushArrayZero(
        Scratch.MemPool,
        FLAPExplorerRow,
        2 * (Flights.Count + Views.Count) + 2
    );
    FLAPExplorerPushList(
        Scratch.MemPool,
        &Rows,
        Collapsed,
        Flights,
        "file"_s8,
        "Flights"_s8,
        Filter,
        TRUE
    );

    u64 ViewsRootIndex = Rows.Count;

    FLAPExplorerPushList(
        Scratch.MemPool,
        &Rows,
        Collapsed,
        Views,
        "flv_file"_s8,
        "Views"_s8,
        Filter,
        FALSE
    );

    b32 AnyRootExpanded = (
        Rows.V[0].IsExpanded ||
        Rows.V[ViewsRootIndex].IsExpanded
    );

    State->Cursor.Y = MIN(State->Cursor.Y, (i64) Rows.Count);
    State->Mark = State->Cursor;

    f32 ToolbarHeightPX = UIHeadPXHeight();
    f32 RowHeightPX = UIHeadPXHeight();
    v2f32 ListDimensionsPX = Length(Rect);

    ListDimensionsPX.Y = CLAMP_BOT(0.0f, ListDimensionsPX.Y - ToolbarHeightPX);

    UISetNextPreferredWidth(UI_PX(Length(Rect).X, 1.0f));
    UISetNextPreferredHeight(UI_PX(Length(Rect).Y, 1.0f));
    UISetNextChildLayoutAxis(AXIS_2D_Y);

    UIBox* ColumnBox = UIBuildBoxFromStr(0, "###explorer_column"_s8);

    UIParent(ColumnBox) {
        UIWidthFill() {
            UISetNextPreferredHeight(UI_PX(ToolbarHeightPX, 1.0f));
            UISetNextFlags(UI_BOX_KIND_DRAW_SIDE_BOTTOM);

            UINamedRow("###explorer_toolbar"_s8) {
                UISpacer(UI_EM(0.5f, 1.0f));

                AddClicked = FLAPToolButton(
                    APP_ICON_KIND_ADD,
                    "###add_file"_s8,
                    "Add file or folder"_s8,
                    OpenCommandName
                );
                FilterClicked = FLAPToolButton(
                    APP_ICON_KIND_FIND,
                    "###filter"_s8,
                    "Filter"_s8,
                    FilterCommandName
                );
                CollapseClicked = FLAPToolButton(
                    AnyRootExpanded
                        ? APP_ICON_KIND_UP_CARET
                        : APP_ICON_KIND_DOWN_CARET,
                    "###collapse_all"_s8,
                    AnyRootExpanded ? "Collapse all"_s8 : "Expand all"_s8,
                    ""_s8
                );
            }

            if (!Flights.Count && !Views.Count) {
                UIPadding(UI_PERCENT(1.0f, 0.0f)) {
                    UITextAlignment(UI_TEXT_ALIGN_CENTRE) {
                        UITag("weak"_s8) {
                            UILabel("No flights or views are loaded."_s8);
                        }

                        UIRow() {
                            UIPadding(UI_PERCENT(1.0f, 0.0f)) {
                                UIPreferredWidth(UI_TEXT_DIM(20.0f, 1.0f)) {
                                    UISignal EmptyAddSig = UIButton(
                                        "Add file or folder###empty_add"_s8
                                    );

                                    if (UI_CLICKED(EmptyAddSig))
                                        AddClicked = TRUE;
                                }
                            }
                        }
                    }
                }
            } else {
                UIScrollListParameters Params = {};
                UIScrollListSignal ListSig = {};
                r1i64 Visible = {};

                Params.Kind = UI_SCROLL_LIST_KIND_ALL;
                Params.DimensionsPX = ListDimensionsPX;
                Params.RowHeightPX = RowHeightPX;
                Params.CursorRange.Max.Y = (i64) Rows.Count;
                Params.ItemRange = Rng((i64) 0, (i64) Rows.Count);
                Params.CursorMinIsEmptySelection[AXIS_2D_Y] = TRUE;

                UIFocus(UI_FOCUS_KIND_ON) {
                    UIScrollList(
                        &Params,
                        &ScrollPosition.Y,
                        &State->Cursor,
                        &State->Mark,
                        &Visible,
                        &ListSig
                    ) {
                        for (
                            i64 Index = Visible.Min;
                            Index <= Visible.Max && Index < (i64) Rows.Count;
                            ++Index
                        ) {
                            FLAPExplorerRow* Row = &Rows.V[Index];
                            b32 IsFile = (
                                Row->Kind == FLAP_EXPLORER_ROW_KIND_FILE
                            );
                            b32 IsHeader = (
                                Row->Kind == FLAP_EXPLORER_ROW_KIND_ROOT
                            );
                            b32 IsCursor = (State->Cursor.Y == Index + 1);
                            b32 IsActive = (
                                IsFile &&
                                Row->IsFlights &&
                                FLIKeyFromPathTimeStamp(
                                    Row->Files[0]->Head->String,
                                    0
                                ) == ActiveFlight
                            );
                            b32 IsOpen = FALSE;
                            UIBoxKind RowFlags = (
                                UI_BOX_KIND_MOUSE_CLICKABLE |
                                UI_BOX_KIND_DISABLE_FOCUS_BORDER
                            );

                            if (IsFile && !Row->IsFlights) {
                                for (
                                    Str8Node* N = APP_STATE->TabFilePaths.Head;
                                    N && !IsOpen;
                                    N = N->Next
                                ) {
                                    IsOpen = PathMatchNormalised(
                                        N->String,
                                        Row->Files[0]->Head->String
                                    );
                                }
                            }

                            if (IsHeader && !Row->IsFlights)
                                RowFlags |= UI_BOX_KIND_DRAW_SIDE_TOP;

                            UISetNextFocusHot(
                                IsCursor
                                    ? UI_FOCUS_KIND_ON
                                    : UI_FOCUS_KIND_OFF
                            );
                            UISetNextChildLayoutAxis(AXIS_2D_X);

                            UIBox* RowBox = UIBuildBoxFromStrFmt(
                                RowFlags,
                                "###explorer_row_%u_%u_%p",
                                Row->Kind,
                                Row->IsFlights,
                                Row->FilesCount ? Row->Files[0] : NULL
                            );
                            b32 ShowRemove = (
                                !IsHeader &&
                                !AnyContextMenuIsOpen &&
                                InRange(RowBox->Rect, UIMouse())
                            );

                            UIParent(RowBox) {
                                UIFocus(UI_FOCUS_KIND_OFF) {
                                    UITextPadding(0.0f) {
                                        UISpacer(
                                            UI_EM(
                                                0.5f + 1.5f * (f32) Row->Depth,
                                                1.0f
                                            )
                                        );

                                        if (!IsFile) {
                                            UIPreferredWidth(
                                                UI_EM(1.5f, 1.0f)
                                            ) {
                                                UISignal ExpanderSig = UIExpander(
                                                    Row->IsExpanded,
                                                    "###expander"_s8
                                                );

                                                if (UI_PRESSED(ExpanderSig))
                                                    ToggleExpand = Row;
                                            }
                                        } else {
                                            UISpacer(UI_EM(1.5f, 1.0f));
                                        }

                                        if (Row->IsFlights) {
                                            AppIconKind Icon = !Row->CheckedCount
                                                ? APP_ICON_KIND_CHECK_HOLLOW
                                                : (Row->CheckedCount == Row->FilesCount)
                                                    ? APP_ICON_KIND_CHECK_FILLED
                                                    : APP_ICON_KIND_CHECK_PARTIAL;
                                            UIBox* CheckBox = EMPTY_UI_BOX_VALUE;

                                            UIPreferredWidth(
                                                UI_EM(2.0f, 1.0f)
                                            ) {
                                                UISetNextHoverCursor(
                                                    CURSOR_KIND_HAND_POINT
                                                );
                                                UISetNextTextAlignment(
                                                    UI_TEXT_ALIGN_CENTRE
                                                );

                                                AppFont(APP_FONT_SLOT_ICONS) {
                                                    CheckBox = UIBuildBoxFromStr(
                                                        (
                                                            UI_BOX_KIND_MOUSE_CLICKABLE |
                                                            UI_BOX_KIND_DRAW_TEXT
                                                        ),
                                                        "###check"_s8
                                                    );
                                                }
                                            }

                                            UIBoxEquipDisplayStr(
                                                CheckBox,
                                                APP_ICON_KIND_TEXT_TABLE[Icon]
                                            );

                                            UISignal CheckSig = UISignalFromBox(
                                                CheckBox
                                            );

                                            if (UI_PRESSED(CheckSig))
                                                ToggleCheck = Row;

                                            UISpacer(UI_EM(0.25f, 1.0f));
                                        }

                                        b32 IsWeak = (
                                            Row->Kind == FLAP_EXPLORER_ROW_KIND_FOLDER ||
                                            (
                                                IsFile &&
                                                Row->IsFlights &&
                                                !Row->CheckedCount
                                            )
                                        );

                                        UITag(IsWeak ? "weak"_s8 : ""_s8) {
                                            UIWidthFill() {
                                                UIBox* LabelBox = UILabel(
                                                    Row->Label
                                                ).Box;

                                                if (Filter.Size && IsFile) {
                                                    FMRangeList Matches = FuzzyFind(
                                                        Scratch.MemPool,
                                                        Filter,
                                                        Row->Label
                                                    );

                                                    UIBoxEquipFuzzyMatchRanges(
                                                        LabelBox,
                                                        &Matches
                                                    );
                                                }
                                            }
                                        }

                                        Str8 Status = {};

                                        if (IsHeader && Row->IsFlights) {
                                            Status = ArenaPushStrFmt(
                                                Scratch.MemPool,
                                                "%u of %u",
                                                Row->CheckedCount,
                                                Row->FilesCount
                                            );
                                        } else if (IsHeader) {
                                            Status = ArenaPushStrFmt(
                                                Scratch.MemPool,
                                                "%u",
                                                Row->FilesCount
                                            );
                                        } else if (IsActive) {
                                            Status = "active"_s8;
                                        } else if (IsOpen) {
                                            Status = "open"_s8;
                                        }

                                        if (Status.Size) {
                                            UITag("weak"_s8) {
                                                UIPreferredWidth(
                                                    UI_TEXT_DIM(0.0f, 1.0f)
                                                ) {
                                                    UILabel(Status);
                                                }
                                            }
                                        }

                                        UISpacer(UI_EM(0.25f, 1.0f));

                                        if (ShowRemove) {
                                            UIBox* RemoveBox = EMPTY_UI_BOX_VALUE;

                                            UIPreferredWidth(
                                                UI_EM(2.0f, 1.0f)
                                            ) {
                                                UISetNextHoverCursor(
                                                    CURSOR_KIND_HAND_POINT
                                                );
                                                UISetNextTextAlignment(
                                                    UI_TEXT_ALIGN_CENTRE
                                                );

                                                UITag("weak"_s8) {
                                                    AppFont(APP_FONT_SLOT_ICONS) {
                                                        RemoveBox = UIBuildBoxFromStr(
                                                            (
                                                                UI_BOX_KIND_MOUSE_CLICKABLE |
                                                                UI_BOX_KIND_DRAW_TEXT
                                                            ),
                                                            "###remove"_s8
                                                        );
                                                    }
                                                }
                                            }

                                            UIBoxEquipDisplayStr(
                                                RemoveBox,
                                                APP_ICON_KIND_TEXT_TABLE[APP_ICON_KIND_X]
                                            );

                                            UISignal RemoveSig = UISignalFromBox(
                                                RemoveBox
                                            );

                                            if (UI_CLICKED(RemoveSig))
                                                Removed = Row;
                                        } else {
                                            UISpacer(UI_EM(2.0f, 1.0f));
                                        }

                                        UISpacer(UI_EM(0.25f, 1.0f));
                                    }
                                }
                            }

                            UISignal RowSig = UISignalFromBox(RowBox);

                            if (
                                UI_HOVERING(RowSig) &&
                                IsFile &&
                                Row->IsFlights &&
                                !AnyContextMenuIsOpen
                            ) {
                                AppSetHoverEval(
                                    UIMouse(),
                                    FLAPFlightInfoExprFromPath(
                                        Scratch.MemPool,
                                        Row->Files[0]->Head->String
                                    )
                                );
                            }

                            if (UI_RIGHT_CLICKED(RowSig)) {
                                State->Cursor.Y = Index + 1;
                                State->Mark = State->Cursor;
                                UIContextMenuOpen(
                                    ContextMenuKey,
                                    RowBox->Key,
                                    Vec(
                                        UIMouse().X - RowBox->Rect.X0,
                                        UIMouse().Y - RowBox->Rect.Y0
                                    )
                                );
                            }

                            if (UI_HOVERING(RowSig) && !IsCursor) {
                                RowBox->Kind |= (
                                    UI_BOX_KIND_DRAW_BACKGROUND |
                                    UI_BOX_KIND_DRAW_HOT_EFFECTS
                                );
                            }

                            if (UI_PRESSED(RowSig)) {
                                State->Cursor.Y = Index + 1;
                                State->Mark = State->Cursor;

                                if (IsFile && Row->IsFlights)
                                    Activated = Row;
                            }

                            if (UI_DOUBLE_CLICKED(RowSig))
                                Accepted = Row;
                        }
                    }

                    if (
                        UIIsFocusActive() &&
                        State->Cursor.Y > 0 &&
                        UISlotPress(UI_EVENT_ACTION_SLOT_ACCEPT)
                    ) {
                        Accepted = &Rows.V[State->Cursor.Y - 1];
                    }
                }
            }
        }
    }

    UIContextMenu(ContextMenuKey) {
        if (State->Cursor.Y <= 0) {
            UIContextMenuClose();
        } else {
            FLAPExplorerRow* Row = &Rows.V[State->Cursor.Y - 1];
            b32 IsFile = (Row->Kind == FLAP_EXPLORER_ROW_KIND_FILE);
            b32 IsHeader = (Row->Kind == FLAP_EXPLORER_ROW_KIND_ROOT);
            b32 Done = FALSE;

            UIPreferredWidth(UI_EM(22.0f, 1.0f)) {
                if (IsFile) {
                    UISignal AcceptSig = AppIconButton(
                        Row->IsFlights
                            ? APP_ICON_KIND_CHECK
                            : APP_ICON_KIND_FILE_OUTLINE,
                        NULL,
                        Row->IsFlights
                            ? "Make active###accept"_s8
                            : "Open###accept"_s8
                    );

                    if (UI_CLICKED(AcceptSig)) {
                        Accepted = Row;
                        Done = TRUE;
                    }
                }

                if (!IsHeader && Row->FilesCount) {
                    UISignal ShowSig = AppIconButton(
                        APP_ICON_KIND_FOLDER_OPEN_OUTLINE,
                        NULL,
                        "Show in file explorer###show"_s8
                    );

                    if (UI_CLICKED(ShowSig)) {
                        ShowPath = Row->Files[0]->Head->String;

                        if (!IsFile)
                            ShowPath = StrChopLastSlash(ShowPath);

                        Done = TRUE;
                    }
                }

                if (Row->FilesCount) {
                    UISignal RemoveSig = AppIconButton(
                        APP_ICON_KIND_X,
                        NULL,
                        IsFile
                            ? "Remove###remove"_s8
                            : IsHeader
                                ? "Remove all###remove"_s8
                                : "Remove folder###remove"_s8
                    );

                    if (UI_CLICKED(RemoveSig)) {
                        Removed = Row;
                        Done = TRUE;
                    }
                }
            }

            if (Done)
                UIContextMenuClose();
        }
    }

    if (State->Cursor.Y > 0) {
        FLAPExplorerRow* Row = &Rows.V[State->Cursor.Y - 1];

        if (Row->Kind == FLAP_EXPLORER_ROW_KIND_FILE) {
            Registers()->FilePath = ArenaPushStrCpy(
                AppFrameMemPool(),
                Row->Files[0]->Head->String
            );
        }
    }

    if (Accepted) {
        if (Accepted->Kind != FLAP_EXPLORER_ROW_KIND_FILE) {
            ToggleExpand = Accepted;
        } else if (Accepted->IsFlights) {
            Activated = Accepted;
        } else {
            AppCmd(
                APP_COMMAND_KIND_BUILD_TAB,
                __Registers.String = "flv_view"_s8,
                __Registers.FilePath = Accepted->Files[0]->Head->String
            );
        }
    }

    if (Activated)
        FLAPFlightActivate(Activated->Files[0]);

    if (ToggleExpand && !Filter.Size)
        FLAPExplorerCollapseToggle(View, ToggleExpand->CollapseKey);

    if (ToggleCheck) {
        b32 IsChecked = (ToggleCheck->CheckedCount != ToggleCheck->FilesCount);

        for (u32 Index = 0; Index < ToggleCheck->FilesCount; ++Index)
            FLAPFlightCheckStore(ToggleCheck->Files[Index], IsChecked);
    }

    if (ShowPath.Size) {
        AppCmd(
            APP_COMMAND_KIND_SHOW_FILE_IN_EXPLORER,
            __Registers.FilePath = ShowPath
        );
    }

    if (Removed) {
        for (u32 Index = 0; Index < Removed->FilesCount; ++Index) {
            AppCmd(
                APP_COMMAND_KIND_REMOVE_CONFIG,
                __Registers.Config = Removed->Files[Index]->ID
            );
        }
    }

    if (CollapseClicked && !Filter.Size) {
        FLAPExplorerCollapseStore(View, "file"_s8, AnyRootExpanded);
        FLAPExplorerCollapseStore(View, "flv_file"_s8, AnyRootExpanded);
    }

    if (AddClicked) {
        AppCmd(
            APP_COMMAND_KIND_RUN_COMMAND,
            __Registers.CommandName = OpenCommandName
        );
    }

    if (FilterClicked) {
        AppCmd(
            APP_COMMAND_KIND_RUN_COMMAND,
            __Registers.CommandName = FilterCommandName
        );
    }

    AppStoreViewScrollPosition(ScrollPosition);
    ReleaseScratch(Scratch);
}
