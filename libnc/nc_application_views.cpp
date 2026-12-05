#include "nc_application.h"
#include "nc_application_views.h"
#include "nc_profile.h"
#include "nc_ui.h"
#include "nc_file.h"
#include "nc_ui_components.h"
#include "nc_file_stream.h"

// NOTE(nc): the text of a file, as a list of its lines. it is read only:
//         : the file is edited in an editor, and the file layer gives the
//         : new text when it is saved. the eval is the file, as it is for
//         : every view of a file.
APP_VIEW_UI_FUNC_DEF(Text)
{
    AppTextViewState* State = GetAppViewState(AppTextViewState);
    Access* Acc = APP_STATE->FrameAccess;
    Str8 Path = AppFilePathFromEval(AppFrameMemPool(), Eval);
    u128 TextHash = FSHashFromPathRange(Path, Rng((u64) 0, U64_MAX), 0);
    Str8 Data = CDataFromHash(Acc, TextHash);
    b32 FileIsMissing = (
        !Path.Size ||
        !SystemGetFileProperties(Path).Modified
    );
    b32 IsLoading = (!FileIsMissing && TextHash == u128{});
    Str8 Message = ""_s8;

    Registers()->FilePath = Path;

    // NOTE(nc): the lines are counted one time for each text, and not in
    //         : each frame.
    if (State->Hash != TextHash) {
        u64 Count = Data.Size ? 1 : 0;

        for (u64 Index = 0; Index < Data.Size; ++Index)
            Count += (Data.Str[Index] == '\n');

        State->Hash = TextHash;
        State->LinesCount = Count;
    }

    if (FileIsMissing) {
        Message = ArenaPushStrFmt(
            AppFrameMemPool(),
            "Could not find \"%S\".",
            PRINT_STR(Path)
        );
    } else if (IsLoading) {
        Message = "loading..."_s8;
        AppRequestFrame();
    } else {
        UIScrollListParameters ListParams = {};
        UIScrollListSignal ListSig = {};
        UIScrollPoint2D ScrollPosition = AppViewScrollPosition();
        r1i64 Visible = {};

        ListParams.Kind = UI_SCROLL_LIST_KIND_ALL;
        ListParams.DimensionsPX = Length(Rect);
        ListParams.RowHeightPX = UIHeadPXHeight();
        ListParams.CursorRange.Max.Y = (i64) State->LinesCount;
        ListParams.ItemRange = Rng((i64) 0, (i64) State->LinesCount);
        ListParams.CursorMinIsEmptySelection[AXIS_2D_Y] = TRUE;

        AppFont(APP_FONT_SLOT_CODE) {
            UIScrollList(
                &ListParams,
                &ScrollPosition.Y,
                &State->Cursor,
                &State->Mark,
                &Visible,
                &ListSig
            ) {
                u64 Start = 0;

                // NOTE(nc): the start of the first line in view
                for (
                    i64 Row = 0;
                    Row < Visible.Min && Start < Data.Size;
                    ++Start
                ) {
                    Row += (Data.Str[Start] == '\n');
                }

                for (
                    i64 Row = Visible.Min;
                    Row <= Visible.Max && Row < (i64) State->LinesCount;
                    ++Row
                ) {
                    u64 End = Start;

                    for ( ; End < Data.Size && Data.Str[End] != '\n'; ++End);

                    u64 LineEnd = End;

                    if (LineEnd > Start && Data.Str[LineEnd - 1] == '\r')
                        --LineEnd;

                    UIWidthFill() {
                        UILabel(
                            "%5lld  %S###line_%lld",
                            Row + 1,
                            PRINT_STR(StrSub(Data, Rng(Start, LineEnd))),
                            Row
                        );
                    }

                    Start = End + 1;
                }
            }
        }

        AppStoreViewScrollPosition(ScrollPosition);
    }

    AppStoreViewLoadingInfo(IsLoading, 0, 0);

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
}

// APP_VIEW_UI_FUNC_DEF(Text)
// {
//     TempArena Scratch = GetScratch(NULL, 0);
//     Access* Acc = AccessOpen();
//     f32 MainFontSize = UITailFontSize();
//     r2f32 TextAreaRect = Rect;
// 
//     PROFILE(ProcessTextFileCommandsTimer) {
//         for (AppCommand* Cmd = NULL; AppNextViewCommand(&Cmd); ) {
//             AppCommandKind Kind = AppCommandKindFromStr(Cmd->Name);
// 
//             switch (Kind) {
//                 default: {} break;
// 
//                 case APP_COMMAND_KIND_PICK_FILE: {
//                     Str8 Src = Registers()->FilePath;
//                     Str8 Dst = Cmd->Regs->FilePath;
// 
//                     if (Src.Size && Dst.Size) {
//                         AppStoreViewExprStr(
//                             AppEvalStrFromFilePath(Scratch.MemPool, Dst)
//                         );
//                     }
//                 } break;
//             }
//         }
// 
//         Registers()->FilePath = AppFilePathFromEval(
//             AppFrameMemPool(), 
//             Eval
//         );
//         Registers()->Cursor.Line = AppViewSettingValueFromName("cursor_line"_s8).I64;
//         Registers()->Cursor.Column = AppViewSettingValueFromName("cursor_column"_s8).I64;
//         Registers()->Mark.Line = AppViewSettingValueFromName("mark_line"_s8).I64;
//         Registers()->Mark.Column = AppViewSettingValueFromName("mark_column"_s8).I64;
// 
//         if (!Registers()->Cursor.Line)
//             Registers()->Cursor.Line = 1;
// 
//         if (!Registers()->Cursor.Column)
//             Registers()->Cursor.Column = 1;
// 
//         if (!Registers()->Mark.Line)
//             Registers()->Mark.Line = 1;
// 
//         if (!Registers()->Mark.Column)
//             Registers()->Mark.Column = 1;
// 
//         Str8List Overrides = AppPossibleOverridesFromFilePath(
//             Scratch.MemPool,
//             Registers()->FilePath
//         );
//         r1u64 Range = AppSpaceRangeFromEval(Eval);
// 
//         Registers()->TextKey = AppKeyFromEvalSpaceRange(
//             Eval.Space, 
//             Range, 
//             TRUE
//         );
// 
//         u128 TextHash = BigHash(Str8Struct(&Registers()->TextKey));
//         Str8 Data = CDataFromHash(Acc, TextHash);
//         b32 FileIsMissing = (
//             Registers()->FilePath.Size &&
//             !SystemGetFileProperties(Registers()->FilePath).Modified
//         );
//         b32 TextHashHasData = TextHash != u128{};
// 
//         if (FileIsMissing) {
//             UIWidthFill() {
//                 UIHeightFill() {
//                     UIColumn() {
//                         UIPadding(UI_PERCENT(1, 0)) {
//                             TempArena Scratch = GetScratch(NULL, 0);
// 
//                             UIPreferredWidth(UI_SUM_OF_CHILDREN(1)) {
//                                 UIPreferredHeight(UI_EM(3, 1)) {
//                                     UIRow() {
//                                         UIPadding(UI_PERCENT(1, 0)) {
//                                             UIPreferredWidth(UI_TEXT_DIM(1, 1)) {
//                                                 UITag("weak"_s8) {
//                                                     AppFont(APP_FONT_SLOT_ICONS) {
//                                                         UILabel(APP_ICON_KIND_TEXT_TABLE[APP_ICON_KIND_WARNING_BIG]);
//                                                         UILabel(
//                                                             "Could not find \"%S\".",
//                                                             PRINT_STR(Registers()->FilePath)
//                                                         );
//                                                     }
//                                                 }
//                                             }
//                                         }
//                                     }
//                                 }
//                             }
// 
//                             UIPreferredHeight(UI_EM(3, 1)) {
//                                 UIRow() {
//                                     UIPadding(UI_PERCENT(1, 0)) {
//                                         UIPreferredWidth(UI_TEXT_DIM(10, 1)) {
//                                             UICornerRadius(UIHeadFontSize() / 3) {
//                                                 UIPreferredWidth(UI_TEXT_DIM(10, 1)) {
//                                                     UIFocus(UI_FOCUS_KIND_ON) {
//                                                         UITextAlignment(UI_TEXT_ALIGN_CENTRE) {
//                                                             UITag("pop"_s8) {
//                                                                 if (UI_CLICKED(UIButton("Find alternative..."_s8))) {
//                                                                     AppCmd(
//                                                                         APP_COMMAND_KIND_RUN_COMMAND,
//                                                                         __Registers.CommandName = APP_COMMAND_KIND_INFO_TABLE[APP_COMMAND_KIND_PICK_FILE].String
//                                                                     );
//                                                                 }
//                                                             }
//                                                         }
//                                                     }
//                                                 }
//                                             }
//                                         }
//                                     }
//                                 }
//                             }
// 
//                             ReleaseScratch(Scratch);
//                         }
//                     }
// 
//                     if (
//                         !FileIsMissing && 
//                         Eval.Msgs.MaxKind == EVAL_MSG_KIND_NULL
//                     ) {
//                         AppStoreViewLoadingInfo(
//                             1,
//                             0,
//                             Data.Size
//                         );
//                     }
//                 }
//             }
//         }
//     }
// 
//     AppStoreViewParameterI64("cursor_line"_s8, Registers()->Cursor.Line);
//     AppStoreViewParameterI64("cursor_column"_s8, Registers()->Cursor.Column);
//     AppStoreViewParameterI64("mark_line"_s8, Registers()->Mark.Line);
//     AppStoreViewParameterI64("mark_column"_s8, Registers()->Mark.Column);
//     AccessClose(Acc);
//     ReleaseScratch(Scratch);
// }
