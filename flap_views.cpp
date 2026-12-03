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

// NOTE(nc): a flight that is not checked is never the active flight,
//         : so making a flight the active flight also checks it. the
//         : flight register has the new flight in the next frame.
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

// NOTE(nc): the flight that an evaluation is in is made the active one
void
AppFlightActivate(EvalEval Eval)
{
    FLIKey Key = {};

    Key.U64[0] = Eval.Space.U64s[0];
    Key.U64[1] = Eval.Space.U64s[1];

    ConfigNode* File = (Eval.Space.Kind == APP_EVAL_SPACE_KIND_FLIGHT)
        ? FLAPFlightConfigFromKey(Key)
        : EMPTY_CFG_NODE_VALUE;

    if (File != EMPTY_CFG_NODE_VALUE)
        FLAPFlightActivate(File);
}

// NOTE(nc): the range with the same span, and the time in its middle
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

// NOTE(nc): the flights of the session: the config of each one, and its
//         : key, in the order of the list. which one a tab shows is not
//         : here: it is the flight register.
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

// NOTE(nc): the active flight, as its place in the list of the flights:
//         : the transient flight if it is checked, or else the first
//         : checked flight. it is the default of the flight register,
//         : and this is the only place that has the rule.
u32
AppActiveFlightIndex(void)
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
    u32 Result = U32_MAX;
    u32 Index = 0;

    for (ConfigNodePtrNode* N = FileList.Head; N; N = N->Next, ++Index) {
        if (!FLAPFlightIsChecked(N->V))
            continue;

        if (Result == U32_MAX)
            Result = Index;

        if (
            ActivePath.Size &&
            PathMatchNormalised(N->V->Head->String, ActivePath)
        ) {
            Result = Index;
            break;
        }
    }

    ReleaseScratch(Scratch);

    return Result;
}

// NOTE(nc): the widths of the columns of a table are in its config, one
//         : child for each column, in the order of the columns. a table
//         : with another count of columns than its config has equal
//         : widths.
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

// NOTE(nc): the widths are stored only when the build of the table moved
//         : one of them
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

// NOTE(nc): <folder of the FLV>/<name of the FLV>_<name of the analysis>_
//         : <timestamp>.<extension of the kind>
INTERNAL Str8
FLAPExportPath(
    Arena* MemPool,
    FLAPViewTabCtx* Ctx,
    u32 NodeIndex,
    FLAPExportKind Kind
) {
    Str8 Folder = StrChopLastSlash(Ctx->Path);
    Str8 Name = StrSkipLastSlash(Ctx->Path);
    Str8 Title = Ctx->Unit->LayoutNames[NodeIndex];

    // NOTE(nc): the name of the FLV file with no extension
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
            Ctx->Unit->Lowered.Layout[NodeIndex].Ordinal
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

// NOTE(nc): <folder of the FLV>/<name of the FLV>_<timestamp>.png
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

// NOTE(nc): the glyphs of the text of an image, made one time, from the
//         : main font of the app. with no font an image has no text.
INTERNAL FLAPRasterOptions
FLAPRasterOptionsFromCtx(FLAPViewTabCtx* Ctx)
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
    Result.TimeRangeUSecs = Ctx->State->Graph.TimeRangeUSecs;
    Result.HasFlags = !!(
        Ctx->GraphSettings & (1 << FLAP_GRAPH_SETTING_KIND_SHOW_FLAGS)
    );
    Result.HasModes = !!(
        Ctx->GraphSettings & (
            1 << FLAP_GRAPH_SETTING_KIND_SHOW_MODES_ON_GRAPH
        )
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

// NOTE(nc): the picture of the scope that the tab shows, as the CLI makes
//         : it. an analysis whose result is not made yet is empty.
INTERNAL void
FLAPTabImageExport(FLAPViewTabCtx* Ctx, FLAPGraphCaptureKind Kind)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLVUnit const* Unit = Ctx->Unit;
    FLIKey Flight = Ctx->Keys[Ctx->Flight];
    FLAPRasterOptions Options = FLAPRasterOptionsFromCtx(Ctx);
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
        Ctx->Root,
        Size
    );

    FLAPRasterFill(
        &Tab,
        Rng(0, 0, Size.X, Size.Y),
        FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_PLOT)
    );

    for (u32 Node = 0; Node < Unit->Lowered.LayoutCount; ++Node) {
        u32 Program = Unit->Lowered.Layout[Node].AnalysisIndex;

        if (Program == U32_MAX || Rects[Node].X1 <= Rects[Node].X0)
            continue;

        FLVRenderItem* Items = Ctx->NodeItems[Node];

        if (!Items)
            continue;

        FLAPRasterTabAnalysis(
            Scratch.MemPool,
            &Options,
            &Tab,
            Ctx->Acc,
            Flight,
            Ctx->FLI,
            Unit,
            Node,
            Items,
            Rects[Node]
        );
    }

    FLAPImageExport(
        Kind,
        &Tab,
        FLAPTabExportPath(Scratch.MemPool, Ctx->Path)
    );
    ReleaseScratch(Scratch);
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

// NOTE(nc): what a graph and a map are fitted to is in their configs.
//         : the configs with this name under a scope are made empty, so
//         : each is fitted again the next time that it is built.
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

// NOTE(nc): only an axis that the build of the graph moved is stored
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

// NOTE(nc): what a scope is found by: its name, or for a scope with no
//         : name, its place in its parent. a name stays when a scope is
//         : added next to it, and a place does not.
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

// NOTE(nc): the config of a child scope, by its key. it is made when
//         : there is none.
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

// NOTE(nc): a new tab, next to the view, that shows one scope of the
//         : layout. it is a copy of the view, so it has its settings, its
//         : ranges and its cameras. its scope is the path to the scope:
//         : the key of each scope from the top of the layout, with a
//         : slash between two of them.
INTERNAL void
FLAPScopeOpenTab(FLAPViewTabCtx* Ctx, u32 NodeIndex)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLVLayoutNode const* Layout = Ctx->Unit->Lowered.Layout;
    ConfigNode* Tab = ConfigNodeCpy(APP_STATE->Config, Ctx->View);
    Str8 Path = {};

    for (u32 Index = NodeIndex; Index != 0; Index = Layout[Index].Parent) {
        Str8 Key = FLAPScopeKey(Scratch.MemPool, Ctx->Unit, Index);

        Path = Path.Size
            ? ArenaPushStrFmt(
                Scratch.MemPool,
                "%S/%S",
                PRINT_STR(Key),
                PRINT_STR(Path)
            )
            : Key;
    }

    ConfigNodeNewReplace(
        APP_STATE->Config,
        ConfigNodeChildFromStrOrAlloc(APP_STATE->Config, Tab, "scope"_s8),
        Path
    );
    ConfigNodeInsertChild(
        APP_STATE->Config,
        Ctx->View->Parent,
        Ctx->View,
        Tab
    );
    AppCmd(APP_COMMAND_KIND_FOCUS_TAB, __Registers.Tab = Tab->ID);
    ReleaseScratch(Scratch);
}

FLAP_CHILD_FUNC_SIG(Graph)
{
    FLAPGraphViewState* State = GetAppViewState(FLAPGraphViewState);
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLVLayoutNode const* Node = &Ctx->Unit->Lowered.Layout[Ctx->Node];
    FLVProgram const* Program = &Ctx->Unit->Lowered.Program[
        Node->AnalysisIndex
    ];
    FLAPGraphParams Params = {};
    FLAPGraphHold Hold = FLAPGraphHoldFromConfig(Config);
    FLAPGraphHold Stored = Hold;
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

    Params.Acc = Ctx->Acc;
    Params.FLI = Ctx->FLI;
    Params.Program = Program;
    Params.Items = Ctx->Items;
    Params.State = &Ctx->State->Graph;
    Params.Columns = State->Columns;
    Params.Hold = &Hold;
    Params.Clock = &Ctx->State->GraphClock;
    Params.TimeKind = Ctx->GraphTimeKind;
    Params.MinimapSource = Ctx->MinimapSource;
    Params.AnalysisIndex = Node->AnalysisIndex;
    Params.MemPool = State->ColumnsMemPool;
    Params.UnitHash = Ctx->Unit->Hash;
    Params.Flight = Ctx->Keys[Ctx->Flight];
    Params.View = Config->ID;
    Params.SettingsView = Ctx->View->ID;
    Params.Key = Ctx->Node;
    Params.Settings = Ctx->GraphSettings;
    Params.Metrics = FLAPGraphMetricsFromFontSize(UIHeadFontSize());
    FLAPGraph(&Params, Rect);
    FLAPGraphHoldStore(Config, &Stored, &Hold);


    // NOTE(nc): the image is all the curves of the analysis, at the time
    //         : and the values that the graph has after this frame.
    if (Export) {
        TempArena Scratch = GetScratch(NULL, 0);
        FLAPRasterOptions Options = FLAPRasterOptionsFromCtx(Ctx);
        FLAPRasterCanvas Canvas = FLAPRasterCanvasAlloc(
            Scratch.MemPool,
            FLAP_RASTER_GRAPH_WIDTH,
            FLAP_RASTER_GRAPH_HEIGHT
        );

        Options.Hold = &Hold;
        FLAPRasterGraphImage(
            Scratch.MemPool,
            &Options,
            &Canvas,
            Ctx->Acc,
            Ctx->Keys[Ctx->Flight],
            Ctx->FLI,
            Program,
            Ctx->Items,
            0,
            Program->EmitCount
        );
        FLAPImageExport(
            Export,
            &Canvas.Image,
            FLAPExportPath(
                Scratch.MemPool,
                Ctx,
                Ctx->Node,
                FLAP_EXPORT_KIND_PNG
            )
        );
        ReleaseScratch(Scratch);
    }
}


FLAP_CHILD_FUNC_SIG(Map)
{
    FLAPMapViewState* State = GetAppViewState(FLAPMapViewState);
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLVLayoutNode const* Node = &Ctx->Unit->Lowered.Layout[Ctx->Node];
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

    // NOTE(nc): the camera is in the config of the map. it is read here
    //         : and stored after the map is built. a map with no camera
    //         : there is fitted.
    if (North.Size && East.Size && Scale.Size) {
        Map.CentreNorth = F64FromStr(North);
        Map.CentreEast = F64FromStr(East);
        Map.MetresPerPX = F64FromStr(Scale);
        Map.IsFitted = (Map.MetresPerPX > 0.0);
    }

    Map.SettleEndUSecs = State->SettleEndUSecs;

    FLAPMapState Stored = Map;

    Params.Acc = Ctx->Acc;
    Params.FLI = Ctx->FLI;
    Params.Program = &Ctx->Unit->Lowered.Program[Node->AnalysisIndex];
    Params.Items = Ctx->Items;
    Params.Map = &Ctx->Items[Ctx->Emit].Map;

    // NOTE(nc): a tab with no graph has no fit, and its map has all the
    //         : time of its ranges
    Params.TimeRangeUSecs = Ctx->State->Graph.IsFitted
        ? Ctx->State->Graph.TimeRangeUSecs
        : Rng((u64) 0, U64_MAX);
    Params.State = &Map;
    Params.UnitHash = Ctx->Unit->Hash;
    Params.Flight = Ctx->Keys[Ctx->Flight];
    Params.SettingsView = Ctx->View->ID;
    Params.Key = Ctx->Node;
    Params.Settings = Ctx->GraphSettings;
    Params.LineWidth = FLAPGraphMetricsFromFontSize(
        UIHeadFontSize()
    ).LineWidth;
    FLAPMap(&Params, Rect);
    State->SettleEndUSecs = Map.SettleEndUSecs;

    // NOTE(nc): a double click takes the camera away, so the next build
    //         : fits it
    if (!Map.IsFitted) {
        if (Stored.IsFitted)
            ConfigNodeReleaseAllChildren(APP_STATE->Config, Config);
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

FLAP_CHILD_FUNC_SIG(Table)
{
    FLAPTableViewState* State = GetAppViewState(FLAPTableViewState);
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    FLVLayoutNode const* Node = &Ctx->Unit->Lowered.Layout[Ctx->Node];
    UIScrollPoint2D ScrollPosition = AppViewScrollPosition();
    FLAPTableParams Params = {};
    ConfigNode* Columns = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        Config,
        "columns"_s8
    );
    u32 ColumnsCount = Ctx->Items[Ctx->Emit].Table.ColumnCount + 1;
    f32* Percents = FLAPTablePercentsFromConfig(Columns, ColumnsCount);
    f32* Stored = ArenaPushArray(UIBuildMemPool(), f32, ColumnsCount);
    f32** PercentPtrs = ArenaPushArray(
        UIBuildMemPool(),
        f32*,
        ColumnsCount
    );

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

    for (u32 Index = 0; Index < ColumnsCount; ++Index) {
        Stored[Index] = Percents[Index];
        PercentPtrs[Index] = &Percents[Index];
    }

    Params.Acc = Ctx->Acc;
    Params.FLI = Ctx->FLI;
    Params.Program = &Ctx->Unit->Lowered.Program[Node->AnalysisIndex];
    Params.Items = Ctx->Items;
    Params.Percents = PercentPtrs;
    Params.Scroll = &ScrollPosition.Y;
    Params.Cursor = &State->Cursor;
    Params.Mark = &State->Mark;
    Params.Flight = Ctx->Keys[Ctx->Flight];
    Params.HeadEmit = Ctx->Emit;
    Params.Key = Ctx->Node;

    // NOTE(nc): the export reads all the rows, so all the columns must
    //         : be loaded. if one is not, the export waits for the next
    //         : frame.
    if (State->ExportKind) {
        TempArena Scratch = GetScratch(NULL, 0);
        FLAPTableCtx TableCtx = {};

        if (FLAPTableCtxFromParams(Scratch.MemPool, &Params, &TableCtx)) {
            FLAPExportSource Source = {};

            Source.Table = &Params;
            FLAPExport(
                State->ExportKind,
                &Source,
                FLAPExportPath(
                    Scratch.MemPool,
                    Ctx,
                    Ctx->Node,
                    State->ExportKind
                )
            );
            State->ExportKind = FLAP_EXPORT_KIND_NULL;
        } else {
            AppRequestFrame();
        }

        ReleaseScratch(Scratch);
    }

    FLAPTable(&Params, Rect);
    FLAPTablePercentsStore(Columns, Stored, Percents, ColumnsCount);
    AppStoreViewScrollPosition(ScrollPosition);
}

FLAP_CHILD_FUNC_SIG(Flags)
{
    FLAPFlagsViewState* State = GetAppViewState(FLAPFlagsViewState);
    FLVLayoutNode const* Node = &Ctx->Unit->Lowered.Layout[Ctx->Node];
    UIScrollPoint2D ScrollPosition = AppViewScrollPosition();
    FLAPFlagListParams Params = {};

    Params.Program = &Ctx->Unit->Lowered.Program[Node->AnalysisIndex];
    Params.Items = Ctx->Items;
    Params.Scroll = &ScrollPosition.Y;
    Params.Cursor = &State->Cursor;
    Params.Mark = &State->Mark;
    FLAPFlagList(&Params, Rect);
    AppStoreViewScrollPosition(ScrollPosition);
}

// NOTE(nc): a child of a scope: a graph, a map, a table or a list of
//         : flags. it is a function of the tab and not a view of its
//         : own, since all that it shows comes from the tab. it has a
//         : config under the config of its scope, and it is built with
//         : that config as the view, so its state, its memory, its
//         : scroll and its commands are its own. the child that the
//         : mouse is over is the focus child of the tab.
INTERNAL void
FLAPChildView(
    FLAPViewTabCtx* Ctx,
    ConfigNode* Scope,
    Str8 Name,
    FLAPChildFuncType* Func,
    u32 Emit,
    r2f32 Rect
) {
    ConfigNode* Child = ConfigNodeChildFromStrOrAlloc(
        APP_STATE->Config,
        Scope,
        Name
    );

    if (InRange(Rect, UIMouse()))
        Ctx->State->FocusChild = Child->ID;

    Ctx->Emit = Emit;

    AppRegistersScope(__Registers.View = Child->ID) {
        Func(Ctx, Rect);
    }
}

// NOTE(nc): the focus child of the tab, if it has this name
INTERNAL ConfigID
FLAPFocusChildFromName(FLAPViewTabState* State, Str8 Name)
{
    ConfigNode* Focus = ConfigNodeFromID(State->FocusChild);
    ConfigID Result = StrMatch(Focus->String, Name, 0) ? Focus->ID : 0;

    return Result;
}

INTERNAL void
FLAPAnalysisUI(
    FLAPViewTabCtx* Ctx,
    u32 NodeIndex,
    ConfigNode* Scope,
    r2f32 Rect
) {
    FLVLayoutNode const* Node = &Ctx->Unit->Lowered.Layout[NodeIndex];
    FLVProgram const* Program = &Ctx->Unit->Lowered.Program[
        Node->AnalysisIndex
    ];
    FLAPViewTabState* State = Ctx->State;
    Str8 Title = Ctx->Unit->LayoutNames[NodeIndex];
    FLVRenderItem* Items = Ctx->NodeItems[NodeIndex];
    u32 TableEmit = U32_MAX;
    u32 MapEmit = U32_MAX;
    u32 FlagCount = 0;
    u32 CurveCount = 0;

    Ctx->Node = NodeIndex;
    Ctx->Items = Items;

    if (!Title.Size)
        Title = ArenaPushStrFmt(UIBuildMemPool(), "%u", Node->Ordinal);

    // NOTE(nc): what the analysis shows is known before the title row, so
    //         : that the row has the buttons for it.
    if (Items) {
        for (u32 Index = 0; Index < Program->EmitCount; ++Index) {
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
    }

    // NOTE(nc): the child views of the analysis. a graph and a map can
    //         : be together. a table is alone, and the flags are a list
    //         : only when there is nothing else.
    b32 IsGraph = (CurveCount != 0);
    b32 IsMap = (MapEmit != U32_MAX);
    b32 IsTable = (!IsGraph && !IsMap && TableEmit != U32_MAX);
    b32 IsFlags = (!IsGraph && !IsMap && !IsTable && FlagCount != 0);

    UISetNextChildLayoutAxis(AXIS_2D_Y);

    UIBox* Box = UIBuildBoxFromStrFmt(
        UI_BOX_KIND_CLIP,
        "###analysis_%u",
        NodeIndex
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
                            Scope,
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

                        if (!Ctx->FirstGraph)
                            Ctx->FirstGraph = GraphView->ID;

                        // NOTE(nc): the fit is for all the graphs of the
                        //         : tab, so the view starts it at the top
                        //         : of the next frame.
                        if (FitClicked) {
                            State->IsFitRequested = TRUE;
                            AppRequestFrame();
                        }

                        // NOTE(nc): the image is a command for the view
                        //         : of the graph of this row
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
                            Scope,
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

                        if (!Ctx->FirstTable)
                            Ctx->FirstTable = TableView->ID;

                        // NOTE(nc): the export is a command for the view
                        //         : of the table of this row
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

                    // NOTE(nc): a view that shows only this analysis has
                    //         : no button to pull it out
                    if (NodeIndex != Ctx->Root) {
                        b32 PullOutClicked = FLAPToolButton(
                            APP_ICON_KIND_WINDOW,
                            "###pull_out"_s8,
                            "Open in a new tab"_s8,
                            ""_s8
                        );

                        if (PullOutClicked)
                            FLAPScopeOpenTab(Ctx, NodeIndex);
                    }

                    UISpacer(UI_EM(0.5f, 1.0f));
                }
            }
        }

        Rect.Y0 += RowHeight;

        // NOTE(nc): the lines of the write directives, above what the
        //         : analysis shows. a write that did not run has no line.
        //         : a write with ranges has a line for each range, with a
        //         : line break between two of them. a label draws one
        //         : line, so each line is a label of its own.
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

                // NOTE(nc): no room for more lines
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

        // NOTE(nc): a map has the lower half of an analysis that has a
        //         : graph, and all of one that has none
        r2f32 MapRect = Rect;

        if (IsMap && IsGraph) {
            MapRect.Y0 = FloorF32(0.5f * (Rect.Y0 + Rect.Y1));
            Rect.Y1 = MapRect.Y0;
        }

        if (!Items) {
            UITag("weak"_s8) {
                UIWidthFill() {
                    UILabel("running..."_s8);
                }
            }

            AppRequestFrame();
        } else {
            if (IsGraph) {
                FLAPChildView(
                    Ctx,
                    Scope,
                    "flv_graph"_s8,
                    FLAP_CHILD_FUNC_NAME(Graph),
                    0,
                    Rect
                );
            }

            if (IsMap) {
                FLAPChildView(
                    Ctx,
                    Scope,
                    "flv_map"_s8,
                    FLAP_CHILD_FUNC_NAME(Map),
                    MapEmit,
                    MapRect
                );
            }

            if (IsTable) {
                FLAPChildView(
                    Ctx,
                    Scope,
                    "flv_table"_s8,
                    FLAP_CHILD_FUNC_NAME(Table),
                    TableEmit,
                    Rect
                );
            }

            if (IsFlags) {
                FLAPChildView(
                    Ctx,
                    Scope,
                    "flv_flags"_s8,
                    FLAP_CHILD_FUNC_NAME(Flags),
                    0,
                    Rect
                );
            }
        }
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
FLAPLayoutUI(FLAPViewTabCtx* Ctx, r2f32 Rect) {
    TempArena Scratch = GetScratch(NULL, 0);
    FLVLayoutNode const* Layout = Ctx->Unit->Lowered.Layout;
    FLAPLayoutTask* Tasks = ArenaPushArrayZero(
        Scratch.MemPool,
        FLAPLayoutTask,
        Ctx->Unit->Lowered.LayoutCount
    );

    Tasks[Ctx->Root].Rect = Rect;
    Tasks[Ctx->Root].PercentOfParent = 1.0f;
    Tasks[Ctx->Root].Config = Ctx->RootConfig;

    f32 Boundary = UIHeadFontSize();
    f32 PaneMin = 3.0f * Boundary;

    for (u32 Index = Ctx->Root; Index != U32_MAX; ) {
        FLVLayoutNode const* Node = &Layout[Index];
        FLAPLayoutTask* Task = &Tasks[Index];
        FLAPLayoutRecord Rec = FLAPLayoutRecDepthFirstPre(
            Layout,
            Ctx->Root,
            Index
        );

        if (Index != Ctx->Root) {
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
            FLAPAnalysisUI(Ctx, Index, Task->Config, Task->Rect);
        } else {
            Axis2D Axis = (Node->Depth & 1) ? AXIS_2D_X : AXIS_2D_Y;
            u32 Count = Node->ChildCount;
            f32 Sum = 0.0f;
            f32 Offset = 0.0f;
            u32 FreeCount = 0;

            Task->ChildrenSize = Length(Task->Rect).V[Axis];

            if (Count)
                Task->ChildrenSize -= (f32) (Count - 1) * Boundary;

            // NOTE(nc): a scope with no size takes an equal share, and
            //         : then all the sizes are scaled so that they fill
            //         : the parent. so a scope that is added gets room
            //         : from the others, and a scope that is taken away
            //         : gives its room to them.
            for (u32 Child = 0; Child < Count; ++Child) {
                u32 ChildIndex = Node->HeadChild + Child;
                FLAPLayoutTask* ChildTask = &Tasks[ChildIndex];

                ChildTask->Config = FLAPScopeChildConfig(
                    Task->Config,
                    FLAPScopeKey(Scratch.MemPool, Ctx->Unit, ChildIndex)
                );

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

            // NOTE(nc): the scaled sizes are stored, so that a drag of a
            //         : boundary moves only its two scopes. a parent with
            //         : no size in it stores none.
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

// NOTE(nc): the wall clock of the flight is in the file info of its FLI.
//         : the offset of the local time is asked for one time for each
//         : flight, so a graph only adds a number to a time.
INTERNAL void
FLAPGraphClockResolve(FLAPViewTabCtx* Ctx)
{
    FLAPGraphClock* Clock = &Ctx->State->GraphClock;
    FLIKey Flight = Ctx->Keys[Ctx->Flight];

    if (Clock->IsResolved && Clock->Flight == Flight)
        return;

    u64 InfoCount = 0;
    FLIFileInfo* Infos = FLITableFromName(
        Ctx->FLI,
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

// NOTE(nc): one bit for each setting of the table. the view reads it one
//         : time in a frame, for all its graphs.
INTERNAL u32
FLAPGraphSettingsFromView(void)
{
    u32 Result = 0;

    for (u32 Kind = 0; Kind < FLAP_GRAPH_SETTING_KIND_COUNT; ++Kind) {
        if (
            AppViewSettingFromNameb32(
                FLAP_GRAPH_SETTING_INFO_TABLE[Kind].Name
            )
        ) {
            Result |= (1 << Kind);
        }
    }

    return Result;
}

// NOTE(nc): the time range that the linked tabs of an FLV file share. it
//         : is one config of the session, found by the file, so a tab
//         : in any window reads and writes the same range. it is made
//         : when there is none.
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

// NOTE(nc): a time range has the same two children in the config of a
//         : link and in the config of a tab, so it is read and stored
//         : here only. a config with no range gives an empty one.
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

// NOTE(nc): one column of a flight as a graph, with no script: the lens
//         : of the plot of a field. the eval is at the column, in the
//         : table of the columns of its flight. the curve is all the
//         : samples of the column over the time of its message type,
//         : made here as an item of a result is, so the graph is the
//         : graph of an analysis.
APP_VIEW_UI_FUNC_DEF(FlightColumn)
{
    FLAPColumnViewState* State = GetAppViewState(FLAPColumnViewState);
    Access* Acc = APP_STATE->FrameAccess;
    ConfigNode* Config = ConfigNodeFromID(Registers()->View);
    u32 ColumnIndex = (u32) (Eval.Value.U64 / sizeof(FLIColumn));
    FLIKey Flight = {};
    u64 ColumnsCount = 0;
    Str8 Message = {};

    Flight.U64[0] = Eval.Space.U64s[0];
    Flight.U64[1] = Eval.Space.U64s[1];

    FLIParsed* FLI = FLIParsedFromKey(Acc, Flight, FALSE, 0);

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
        FLVRenderCurve* Curve = &State->Item.Curve;
        FLVColumn Time = {};
        FLVProgram Program = {};
        FLVEmit Emit = {};
        FLAPGraphParams Params = {};
        FLAPGraphHold Hold = FLAPGraphHoldFromConfig(Config);
        FLAPGraphHold Stored = Hold;
        Str8 Label = FLAPFlightRowName(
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

            Label = ArenaPushStrFmt(
                UIBuildMemPool(),
                "%S.%S",
                PRINT_STR(Label),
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

        if (!State->ColumnsMemPool)
            State->ColumnsMemPool = AppPushViewMemPool();

        // NOTE(nc): the view shows another column, so nothing that it
        //         : has is for it
        if (State->Flight != Flight || State->Column != ColumnIndex) {
            ArenaClear(State->ColumnsMemPool);
            MemZero(&State->Columns, sizeof(State->Columns));
            MemZero(&State->Graph, sizeof(State->Graph));
            MemZero(&State->Item, sizeof(State->Item));
            State->Flight = Flight;
            State->Column = ColumnIndex;
        }

        // NOTE(nc): the column is not waited for. the graph is empty
        //         : until its time is loaded, and then it is fitted.
        b32 IsReady = (
            Type->TimeColumn &&
            FLVColumnInit(Acc, Flight, FLI, Type->TimeColumn, 0, &Time)
        );
        u64 Count = MIN(Column->Count, Time.Count);

        State->Range = Rng((u64) 0, Count);
        State->Item.Kind = FLV_RENDER_KIND_CURVE;
        State->Item.Flight = Flight;
        Curve->Ranges = &State->Range;
        Curve->RangesCount = 1;
        Curve->SampleCount = Count;
        Curve->Count = Count;
        Curve->TimeColumn = Type->TimeColumn;
        Curve->ValueColumn = ColumnIndex;
        Curve->Axis = 1;

        if (IsReady && !Time.IsMissing && Count) {
            Curve->TimeRangeUSecs = Rng(
                FLVTimeAt(&Time, 0),
                FLVTimeAt(&Time, Count - 1) + 1
            );
            State->Graph.FitRangeUSecs = Curve->TimeRangeUSecs;
            State->Graph.IsFitted = TRUE;

            if (
                State->Graph.TimeRangeUSecs.Min >=
                State->Graph.TimeRangeUSecs.Max
            ) {
                State->Graph.TimeRangeUSecs = Curve->TimeRangeUSecs;
            }
        } else if (!IsReady) {
            AppRequestFrame();
        }

        Emit.DisplayKind = TOKEN_KIND_GRAPH;
        Emit.Axis = 1;
        Program.Emits = &Emit;
        Program.Strings = &Label;
        Program.EmitCount = 1;
        Program.StringCount = 1;
        Params.MemPool = State->ColumnsMemPool;
        Params.Acc = Acc;
        Params.FLI = FLI;
        Params.Program = &Program;
        Params.Items = &State->Item;
        Params.State = &State->Graph;
        Params.Columns = &State->Columns;
        Params.Hold = &Hold;
        Params.Flight = Flight;
        Params.View = Config->ID;
        Params.SettingsView = Config->ID;
        Params.Metrics = FLAPGraphMetricsFromFontSize(UIHeadFontSize());
        FLAPGraph(&Params, Rect);
        FLAPGraphHoldStore(Config, &Stored, &Hold);

        // NOTE(nc): the cursor is its own, as it is in a tab whose time
        //         : is not linked
        State->Graph.HasCursor = State->Graph.HasNextCursor;
        State->Graph.CursorTimeUSecs = State->Graph.NextCursorTimeUSecs;
        State->Graph.HasNextCursor = FALSE;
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
    Str8 Path = AppFilePathFromEval(Scratch.MemPool, Eval);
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

    for (u64 Index = 0; Index < SearchPathNodes.Count; ++Index)
        SearchPaths[Index] = SearchPathNodes.V[Index]->Head->String;

    FLVUnit* Unit = FLVUnitFromPath(
        Acc,
        Path,
        Flights.Keys.V,
        Flights.Keys.Count,
        SearchPaths,
        SearchPathNodes.Count,
        0
    );
    Str8 Message = ""_s8;

    // NOTE(nc): the flight of the tab is the flight register, whose
    //         : default is the active flight. a tab with a flight
    //         : setting is pinned to that flight, checked or not.
    Str8 PinnedPath = ConfigNodeChildFromStr(
        ConfigNodeFromID(Registers()->View),
        "flight"_s8
    )->Head->String;
    u32 FlightIndex = Registers()->FlightIndex;

    if (PinnedPath.Size) {
        FlightIndex = U32_MAX;

        for (u64 Index = 0; Index < Flights.Files.Count; ++Index) {
            if (
                PathMatchNormalised(
                    Flights.Files.V[Index]->Head->String,
                    PinnedPath
                )
            ) {
                FlightIndex = (u32) Index;
                break;
            }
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
    } else if (PinnedPath.Size && FlightIndex == U32_MAX) {
        Message = ArenaPushStrFmt(
            Scratch.MemPool,
            "The pinned flight \"%S\" is not in the list.",
            PRINT_STR(StrSkipLastSlash(PinnedPath))
        );
    } else if (FlightIndex >= Flights.Keys.Count) {
        Message = "No flight is selected."_s8;
    } else {
        FLIParsed* FLI = FLIParsedFromKey(
            Acc,
            Flights.Keys.V[FlightIndex],
            FALSE,
            0
        );
 
        if (FLI == EMPTY_FLI_PARSED_VALUE) {
            Message = "loading flight..."_s8;
            AppRequestFrame();
        } else {
            FLAPViewTabCtx Ctx = {};
            ConfigNode* View = ConfigNodeFromID(Registers()->View);

            // NOTE(nc): what a graph and a map are fitted to is the data
            //         : of one unit and one flight. with another unit or
            //         : another flight they are fitted again. a view that
            //         : is loaded has no unit and no flight before it, so
            //         : it keeps what its config has.
            FLIKey Flight = Flights.Keys.V[FlightIndex];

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
            Ctx.Acc = Acc;
            Ctx.Unit = Unit;
            Ctx.Keys = Flights.Keys.V;
            Ctx.KeysCount = Flights.Keys.Count;
            Ctx.Flight = FlightIndex;
            Ctx.FLI = FLI;
            Ctx.State = State;
            Ctx.View = View;
            Ctx.Path = Path;
            // Ctx.Eval = Eval;

            // NOTE(nc): the scope that the view shows. it is all the
            //         : layout, or the scope at the end of the path in
            //         : the scope setting of the view. each scope has a
            //         : config under the config of its parent scope,
            //         : found by its key, and the first scope is under
            //         : the view. a step that the layout does not have
            //         : ends the path.
            Ctx.RootConfig = ConfigNodeChildFromStrOrAlloc(
                APP_STATE->Config,
                View,
                "flv_scope"_s8
            );

            Str8 ScopePath = ArenaPushStrCpy(
                Scratch.MemPool,
                ConfigNodeChildFromStr(View, "scope"_s8)->Head->String
            );

            for (u64 Start = 0; Start < ScopePath.Size; ) {
                FLVLayoutNode const* Node = &Unit->Lowered.Layout[Ctx.Root];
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

                Ctx.Root = Next;
                Ctx.RootConfig = FLAPScopeChildConfig(Ctx.RootConfig, Key);
                Start = End + 1;
            }

            // NOTE(nc): the results of the analyses that the view shows,
            //         : asked for one time in a frame, and the fit of
            //         : the tab: the time that their curves have samples
            //         : in. a curve has its time in its result, so the
            //         : fit reads no column. there is a fit when all the
            //         : results are made and one of them has a curve.
            r1u64 Fit = {};
            b32 IsFitWhole = TRUE;

            Fit.Min = U64_MAX;
            Ctx.NodeItems = ArenaPushArrayZero(
                Scratch.MemPool,
                FLVRenderItem*,
                Unit->Lowered.LayoutCount
            );

            for (
                u32 Index = Ctx.Root;
                Index != U32_MAX;
                Index = FLAPLayoutRecDepthFirstPre(
                    Unit->Lowered.Layout,
                    Ctx.Root,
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
                    Flights.Keys.V,
                    Flights.Keys.Count,
                    Flight,
                    Analysis,
                    0
                );

                Ctx.NodeItems[Index] = Items;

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

            State->Graph.IsFitted = (IsFitWhole && Fit.Min < Fit.Max);
            State->Graph.FitRangeUSecs = {};

            if (State->Graph.IsFitted)
                State->Graph.FitRangeUSecs = Fit;

            // NOTE(nc): the time range is in the config of the link of
            //         : the file, or for a tab whose time is unlinked,
            //         : in the config of the tab. a tab whose own config
            //         : has no range starts from the other one, so the
            //         : time stays when the link is turned on or off.
            b32 IsLinked = !AppViewSettingFromNameb32("unlink_time"_s8);
            ConfigNode* LinkConfig = FLAPTimeConfigFromPath(Path);
            ConfigNode* TimeConfig = IsLinked ? LinkConfig : View;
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
                TimeRange = State->Graph.FitRangeUSecs;

            State->Graph.TimeRangeUSecs = TimeRange;

            // NOTE(nc): the cursor of the linked tabs of a file is the
            //         : hover register that the graph under the mouse
            //         : set in the frame before. a tab whose time is
            //         : unlinked has its own cursor.
            if (IsLinked) {
                AppRegisters* Hover = AppGetHoverRegisters();

                State->Graph.HasCursor = (
                    APP_STATE->HoverRegistersSlot == APP_REGISTERS_SLOT_TIME_USECS &&
                    PathMatchNormalised(Hover->FilePath, Path)
                );

                if (State->Graph.HasCursor)
                    State->Graph.CursorTimeUSecs = Hover->TimeUSecs;
            }

            Ctx.GraphSettings = FLAPGraphSettingsFromView();

            // NOTE(nc): when the time from the cursor is turned on, the
            //         : time is set to the local time. the first frame of
            //         : a view has no settings before it, so a view that
            //         : is loaded with it on keeps its time.
            u32 CursorBit = (1 << FLAP_GRAPH_SETTING_KIND_TIME_FROM_CURSOR);

            if (
                State->HasPrevGraphSettings &&
                (Ctx.GraphSettings & CursorBit) &&
                !(State->PrevGraphSettings & CursorBit)
            ) {
                ConfigNode* TimeMode = ConfigNodeChildFromStrOrAlloc(
                    APP_STATE->Config,
                    View,
                    "time_mode"_s8
                );

                ConfigNodeNewReplace(
                    APP_STATE->Config,
                    TimeMode,
                    "%u",
                    FLAP_GRAPH_TIME_KIND_LOCAL
                );
            }

            State->PrevGraphSettings = Ctx.GraphSettings;
            State->HasPrevGraphSettings = TRUE;
            Ctx.GraphTimeKind = (FLAPGraphTimeKind) AppViewSettingFromNameU64(
                "time_mode"_s8
            );

            // NOTE(nc): the wall clock of the flight is looked up only
            //         : when the time is the local time.
            if (Ctx.GraphTimeKind == FLAP_GRAPH_TIME_KIND_LOCAL)
                FLAPGraphClockResolve(&Ctx);

            Ctx.MinimapSource = Unit->Key;

            for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
                AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);

                switch (Kind) {
                    default: {} break;

                    // NOTE(nc): the time is in seconds, as the time axis
                    //         : of the graphs shows it. the view keeps its
                    //         : span and the time goes to its middle.
                    case APP_COMMAND_KIND_GOTO_TIME: {
                        Str8 Input = Cmd->Regs->String;
                        f64 Seconds = F64FromStr(Input);

                        if (
                            Input.Size &&
                            Length(State->Graph.TimeRangeUSecs) &&
                            Seconds >= 0.0
                        ) {
                            State->Graph.TimeRangeUSecs = FLAPTimeRangeCentre(
                                State->Graph.TimeRangeUSecs,
                                (u64) (Seconds * 1000000.0 + 0.5)
                            );
                            AppRequestFrame();
                        }
                    } break;

                    // NOTE(nc): the message that the lister found: its
                    //         : time goes to the middle of the view.
                    case APP_COMMAND_KIND_FIND_MESSAGE: {
                        EvalEval Found = EvalEvalFromStr(Cmd->Regs->Expression);
                        FLIKey Key = {};
                        u64 Count = 0;
                        u64 Row = Found.Value.U64 / sizeof(FLIMessage);

                        Key.U64[0] = Found.Space.U64s[0];
                        Key.U64[1] = Found.Space.U64s[1];

                        FLIParsed* Parsed = FLIParsedFromKey(
                            APP_STATE->FrameAccess,
                            Key,
                            FALSE,
                            0
                        );

                        FLISectionRawTableFromKind(
                            Parsed,
                            FLI_SECTION_KIND_MESSAGES,
                            &Count
                        );

                        if (
                            Found.Space.Kind == APP_EVAL_SPACE_KIND_FLIGHT &&
                            Found.Space.U64s[2] == FLI_SECTION_KIND_MESSAGES &&
                            Row >= 1 &&
                            Row < Count &&
                            Length(State->Graph.TimeRangeUSecs)
                        ) {
                            State->Graph.TimeRangeUSecs = FLAPTimeRangeCentre(
                                State->Graph.TimeRangeUSecs,
                                FLIElementFromNameIndex(
                                    Parsed,
                                    Messages,
                                    MESSAGES,
                                    (u32) Row
                                )->TimeUSecs
                            );
                            AppRequestFrame();
                        }
                    } break;
                }
            }

            UIFocus(UI_FOCUS_KIND_ON) {
                if (UIIsFocusActive() && UIText('z'))
                    State->IsFitRequested = TRUE;
            }

            // NOTE(nc): a fit that the user asks for gives the time
            //         : range the fit, and takes the value ranges away
            //         : so that each graph fits them again. with no fit
            //         : yet, it waits for one.
            if (State->IsFitRequested && State->Graph.IsFitted) {
                State->Graph.TimeRangeUSecs = State->Graph.FitRangeUSecs;
                State->IsFitRequested = FALSE;
                FLAPScopeConfigsRelease(
                    ConfigNodeChildFromStr(View, "flv_scope"_s8),
                    "flv_graph"_s8
                );
            }
 
            UISetNextPreferredSize(AXIS_2D_X, UI_PERCENT(1.0f, 0.0f));
            UISetNextPreferredSize(AXIS_2D_Y, UI_PERCENT(1.0f, 0.0f));

            AppRegistersScope(__Registers.FlightIndex = Ctx.Flight) {
                FLAPLayoutUI(&Ctx, Rect);
            }

            // NOTE(nc): an export that came to the tab is for the child
            //         : that the mouse was last over, or with none, for
            //         : the first child of its kind. the children are
            //         : known after the layout, so the command is passed
            //         : on here. the image of the tab is made here too,
            //         : with the time that the graphs have now.
            for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
                AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);
                ConfigID Target = 0;

                switch (Kind) {
                    default: {} break;

                    case APP_COMMAND_KIND_EXPORT_TABLE_CSV:
                    case APP_COMMAND_KIND_EXPORT_TABLE_TXT: {
                        Target = FLAPFocusChildFromName(
                            State,
                            "flv_table"_s8
                        );

                        if (!Target)
                            Target = Ctx.FirstTable;
                    } break;

                    case APP_COMMAND_KIND_EXPORT_GRAPH_PNG:
                    case APP_COMMAND_KIND_COPY_GRAPH_IMAGE: {
                        Target = FLAPFocusChildFromName(
                            State,
                            "flv_graph"_s8
                        );

                        if (!Target)
                            Target = Ctx.FirstGraph;
                    } break;

                    case APP_COMMAND_KIND_EXPORT_TAB_PNG: {
                        FLAPTabImageExport(
                            &Ctx,
                            FLAP_GRAPH_CAPTURE_KIND_FILE
                        );
                    } break;

                    case APP_COMMAND_KIND_COPY_TAB_IMAGE: {
                        FLAPTabImageExport(
                            &Ctx,
                            FLAP_GRAPH_CAPTURE_KIND_CLIPBOARD
                        );
                    } break;
                }

                if (Target)
                    AppCmd(Kind, __Registers.View = Target);
            }

            // NOTE(nc): a graph of this tab has the mouse. a linked tab
            //         : gives the time to the hover register, for all
            //         : the linked tabs in the next frame. only the tab
            //         : with the mouse asks for that frame, and for one
            //         : more when the mouse leaves, so a tab that only
            //         : shows the cursor asks for none.
            b32 IsCursorMoved = State->Graph.HasNextCursor
                ? (
                    !State->Graph.HasCursor ||
                    State->Graph.CursorTimeUSecs != State->Graph.NextCursorTimeUSecs
                )
                : State->IsCursorSource;

            if (IsCursorMoved)
                AppRequestFrame();

            if (IsLinked && State->Graph.HasNextCursor) {
                AppRegistersScope(
                    __Registers.TimeUSecs = State->Graph.NextCursorTimeUSecs,
                    __Registers.FilePath = Path,
                    __Registers.UI = {}
                ) {
                    AppSetHoverRegisters(APP_REGISTERS_SLOT_TIME_USECS);
                }
            }

            if (!IsLinked) {
                State->Graph.HasCursor = State->Graph.HasNextCursor;
                State->Graph.CursorTimeUSecs = State->Graph.NextCursorTimeUSecs;
            }

            State->IsCursorSource = State->Graph.HasNextCursor;
            State->Graph.HasNextCursor = FALSE;

            // NOTE(nc): an empty range is one that waits for its fit, so
            //         : it is not stored: the linked tabs keep theirs
            //         : until the fit is done.
            r1u64 NewTimeRange = State->Graph.TimeRangeUSecs;

            if (
                NewTimeRange.Min < NewTimeRange.Max &&
                (
                    NewTimeRange.Min != StoredTimeRange.Min ||
                    NewTimeRange.Max != StoredTimeRange.Max
                )
            ) {
                FLAPTimeRangeStore(TimeConfig, NewTimeRange);

                if (IsLinked)
                    AppRequestFrame();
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

    // NOTE(nc): a list whose files are all in one folder does not get a
    //         : folder row. the files sit directly under the header.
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

    // NOTE(nc): the active flight is the default of the flight register
    ConfigNode* ActiveFlight = (Registers()->FlightIndex < Flights.Count)
        ? Flights.V[Registers()->FlightIndex]
        : NULL;

    // NOTE(nc): two headers, and a list has no more folders than files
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

    // NOTE(nc): the view container that this function is called inside of
    //         : lays its children out along X. everything goes in one column
    //         : that is the size of the view.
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
            // NOTE(nc): toolbar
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
                // NOTE(nc): empty state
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
                // NOTE(nc): list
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
                                Row->Files[0] == ActiveFlight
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

                            // NOTE(nc): a hairline between the two sections
                            if (IsHeader && !Row->IsFlights)
                                RowFlags |= UI_BOX_KIND_DRAW_SIDE_TOP;

                            // NOTE(nc): only the cursor row is focus hot, so
                            //         : only the cursor row gets the focus
                            //         : overlay. the same as the watch rows.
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

                            // NOTE(nc): the rect is from the last frame. the
                            //         : hot key is not used for this, since
                            //         : the mouse on the remove button would
                            //         : make the row not hot, and that would
                            //         : take the remove button away.
                            b32 ShowRemove = (
                                !IsHeader &&
                                !AnyContextMenuIsOpen &&
                                InRange(RowBox->Rect, UIMouse())
                            );

                            UIParent(RowBox) {
                                // NOTE(nc): nothing inside a row is focus
                                //         : hot. the row is the selection.
                                UIFocus(UI_FOCUS_KIND_OFF) {
                                    UITextPadding(0.0f) {
                                        UISpacer(
                                            UI_EM(
                                                0.5f + 1.5f * (f32) Row->Depth,
                                                1.0f
                                            )
                                        );

                                        // NOTE(nc): expander slot. a file
                                        //         : keeps the slot so that
                                        //         : it sits under its folder.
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

                                        // NOTE(nc): checkbox slot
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

                                        // NOTE(nc): label. folders, and
                                        //         : flights that are not
                                        //         : checked, are weak.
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

                                        // NOTE(nc): status, on the right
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

                                        // NOTE(nc): remove slot. every row
                                        //         : keeps the slot so that
                                        //         : the status does not move
                                        //         : when the button shows.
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

                            // NOTE(nc): a flight under the mouse shows its
                            //         : file info, as the hover of an
                            //         : expression does.
                            if (
                                UI_HOVERING(RowSig) &&
                                IsFile &&
                                Row->IsFlights &&
                                !AnyContextMenuIsOpen
                            ) {
                                AppSetHoverEval(
                                    UIMouse(),
                                    ArenaPushStrFmt(
                                        Scratch.MemPool,
                                        "flight:\"%S\".info",
                                        PRINT_STR(
                                            EVEscapedFromRawStr(
                                                Scratch.MemPool,
                                                Row->Files[0]->Head->String
                                            )
                                        )
                                    )
                                );
                            }

                            // NOTE(nc): the context menu is for the cursor
                            //         : row, so a right click moves the
                            //         : cursor. it does not change the active
                            //         : flight.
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

                            // NOTE(nc): hover. the row has no background
                            //         : unless the mouse is on it.
                            if (UI_HOVERING(RowSig) && !IsCursor) {
                                RowBox->Kind |= (
                                    UI_BOX_KIND_DRAW_BACKGROUND |
                                    UI_BOX_KIND_DRAW_HOT_EFFECTS
                                );
                            }

                            if (UI_PRESSED(RowSig)) {
                                State->Cursor.Y = Index + 1;
                                State->Mark = State->Cursor;

                                // NOTE(nc): a click on a flight makes it the
                                //         : active flight.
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

    // NOTE(nc): context menu, for the cursor row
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

    // NOTE(nc): the cursor row's file is the file for the commands. moving
    //         : the cursor does not change the active flight.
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

    // NOTE(nc): this takes the files out of the list. it does not delete
    //         : anything on disk, and it does not close a View's tab. the
    //         : command runs after this function, so the rows stay good for
    //         : the rest of this frame.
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
