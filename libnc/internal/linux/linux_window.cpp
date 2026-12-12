#include "linux_platform.h"

#include "nc_math.h"
#include "nc_window.h"
#include "nc_memory.h"
#include "nc_print.h"

#include <X11/X.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xfixes.h>

#define LINUX_CLIPBOARD_TRANSFER_CAPACITY  8
#define LINUX_MONITOR_CAPACITY            16

struct LinuxWindowClientArea {
    LinuxWindowClientArea* Next;
    r2f32                  Rect;
};

struct LinuxWindow {
    LinuxWindow*           Next;
    LinuxWindow*           Prev;
    Window                 Win;
    XIC                    Xic;
    XID                    CounterXID;
    u64                    CounterValue;
    r2f32                  Rect;
    b32                    IsFullScreen;
    b32                    IsMaximised;
    b32                    IsMinimised;
    b32                    WaitingForResize;
    b32                    CustomBorder;
    f32                    CustomTitleBarThickness;
    f32                    CustomEdgeThickness;
    LinuxWindowClientArea* HeadClientArea;
    LinuxWindowClientArea* TailClientArea;
    CursorKind             EdgeCursor;
    CursorKind             ShownCursor;
};

struct LinuxSimpleWindow {
    LinuxSimpleWindow* Next;
    Window             Win;
    r2f32              Rect;
};

struct LinuxMonitor {
    RRCrtc Crtc;
    r2f32  Rect;
    f32    DPI;
    Str8   Name;
};

// NOTE(nc): an image that is above the size of one request goes to the
//         : requestor in parts (INCR). a transfer is the place in the
//         : image that one requestor is at.
struct LinuxClipboardTransfer {
    Window Requestor;
    Atom   Property;
    u64    Offset;
};

struct GraphicsState {
    Arena*                 MemPool;
    Display*               Disp;
    Window                 __HIDDEN_WINDOW;                                     // NOTE(nc): we need this because X11 is kind of shit and clipboards die when the owning-window does. so we need a window that lives forever
    XIM                    Xim;
    LinuxWindow*           HeadWindow;
    LinuxWindow*           TailWindow;
    LinuxWindow*           FreeWindow;
    LinuxSimpleWindow*     FreeSimpleWindow;
    LinuxSimpleWindow*     HeadSimpleWindow;
    v2f32                  PointerPosition;
    Atom                   DeleteWindowAtom;
    Atom                   SyncRequestAtom;
    Atom                   SyncRequestCounterAtom;
    Atom                   ClipboardAtom;
    Atom                   TargetsAtom;
    Atom                   UTF8StringAtom;
    Atom                   MotifHintsAtom;
    Cursor                 Cursors[CURSOR_KIND_COUNT];
    CursorKind             PrevSetCursor;
    GraphicsProperties     Properties;
    int                    WakeupFD;
    Visual*                WindowVisual;
    int                    WindowDepth;
    Colormap               WindowColourMap;
    LinuxWindowClientArea* FreeClientArea;
    long*                  IconImageData;
    u64                    IconImageDataCount;
    Arena*                 ClipboardMemPool;
    u8*                    ClipboardBuffer;
    u64                    ClipboardBufferSize;
    u64                    KeyDownState[(INPUT_KIND_COUNT + 63) / 64];
    b32                    IsXFixesPresent;
    int                    XFixesSelectionEventCode;
    Window                 PrevTitleBarPressWindow;
    Time                   PrevTitleBarPressTime;
    int                    PrevTitleBarPressX;
    int                    PrevTitleBarPressY;
    Atom                   ImagePNGAtom;
    Atom                   IncrAtom;
    Arena*                 ClipboardImageMemPool;
    u8*                    ClipboardImage;
    u64                    ClipboardImageSize;
    u64                    ClipboardChunkSize;
    LinuxClipboardTransfer ClipboardTransfers[LINUX_CLIPBOARD_TRANSFER_CAPACITY];
    u64                    ClipboardTransferCount;
    u64                    ClipboardXErrorCount;
    Window                 FocusedWindow;
    int                    RREventBase;
    Arena*                 MonitorMemPool;
    LinuxMonitor           Monitors[LINUX_MONITOR_CAPACITY];
    u64                    MonitorCount;
    u64                    PrimaryMonitorIndex;
};

GraphicsState* GRAPHICS_STATE = NULL;

LinuxWindow*
X11WindowToLinuxWindow(Window WindowHandle)
{
    LinuxWindow* Result = NULL;

    for (
        LinuxWindow* Win = GRAPHICS_STATE->HeadWindow; 
        Win; 
        Win = Win->Next
    ) {
        if (Win->Win == WindowHandle) {
            Result = Win;
            break;
        }
    }

    return Result;
}

INTERNAL int
LinuxWindowMoveResizeCodeFromPos(
    LinuxWindow* Win, 
    v2f32 Position, 
    OUT b32* IsInClientArea
) {
    b32 InNonClientArea = FALSE;
    int Result = 0;

    if (Win->CustomBorder) {
        Handle WindowHandle = {
            INT_FROM_PTR(Win)
        };
        r2f32 WindowRect = GetWindowClientRect(WindowHandle);
        r2f32 InsideEdges = Widen(
            WindowRect, 
            -Win->CustomEdgeThickness
        );
        r2f32 InsideEdgesAndTitleBar = InsideEdges;

        InsideEdgesAndTitleBar.Y0 += Win->CustomTitleBarThickness;

        if (!InRange(InsideEdgesAndTitleBar, Position)) {
            InNonClientArea = TRUE;

            for (
                LinuxWindowClientArea* ClientArea = Win->HeadClientArea;
                ClientArea;
                ClientArea = ClientArea->Next
            ) {
                if (InRange(ClientArea->Rect, Position)) {
                    InNonClientArea = FALSE;
                    break;
                }
            }
        }

        if (InNonClientArea) {
            r2f32 TitleBarRect = Rng(
                WindowRect.X0 + Win->CustomEdgeThickness,
                WindowRect.Y0 + Win->CustomEdgeThickness,
                WindowRect.X1 - Win->CustomEdgeThickness,
                WindowRect.Y0 + Win->CustomEdgeThickness + Win->CustomTitleBarThickness
            );

            if (InRange(TitleBarRect, Position)) {
                Result = _NET_WM_MOVERESIZE_MOVE;
            } else if (
                InRange(WindowRect, Position) &&
                !InRange(InsideEdges, Position)
            ) {
                if(
                    Position.X <= InsideEdges.X0 && 
                    Position.Y <= InsideEdges.Y0
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_TOPLEFT;
                } else if(
                    Position.X <= InsideEdges.X0 && 
                    Position.Y >= InsideEdges.Y1
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_BOTTOMLEFT;
                } else if(
                    Position.X >= InsideEdges.X1 && 
                    Position.Y <= InsideEdges.Y0
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_TOPRIGHT;
                } else if(
                    Position.X >= InsideEdges.X1 && 
                    Position.Y >= InsideEdges.Y1
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_BOTTOMRIGHT;
                } else if(
                    Position.X <= InsideEdges.X0
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_LEFT;
                } else if(
                    Position.X >= InsideEdges.X1
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_RIGHT;
                } else if(
                    Position.Y <= InsideEdges.Y0
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_TOP;
                } else if(
                    Position.Y >= InsideEdges.Y1
                ) {
                  Result = _NET_WM_MOVERESIZE_SIZE_BOTTOM;
                } else {
                  InNonClientArea = FALSE;
                }
            }
        }
    }

    *IsInClientArea = !InNonClientArea;

    return Result;
}

INTERNAL InputKind
InputKindFromKeySym(KeySym Key, OUT b32* IsRightSided)
{
    InputKind Result = INPUT_KIND_NULL;
    b32 RightSided = FALSE;

    switch (Key) {
        default: {
            if (Key >= XK_F1 && Key <= XK_F24)
                Result = (InputKind) (INPUT_KIND_FUNC_1 + (Key - XK_F1));
            else if (Key >= '0' && Key <= '9')
                Result = INPUT_KIND_0 + (Key - '0');
        } break;

        case XK_Escape: {
            Result = INPUT_KIND_ESC;
        } break;

        case XK_BackSpace: {
            Result = INPUT_KIND_BACKSPACE;
        } break;

        case XK_Delete: {
            Result = INPUT_KIND_DELETE;
        } break;

        case XK_Return: {
            Result = INPUT_KIND_RETURN;
        } break;

        case XK_Pause: {
            Result = INPUT_KIND_PAUSE;
        } break;

        case XK_Tab: {
            Result = INPUT_KIND_TAB;
        } break;

        case XK_Left: {
            Result = INPUT_KIND_LEFT;
        } break;

        case XK_Right: {
            Result = INPUT_KIND_RIGHT;
        } break;

        case XK_Up: {
            Result = INPUT_KIND_UP;
        } break;

        case XK_Down: {
            Result = INPUT_KIND_DOWN;
        } break;

        case XK_Home: {
            Result = INPUT_KIND_HOME;
        } break;

        case XK_End: {
            Result = INPUT_KIND_END;
        } break;

        case XK_Page_Up: {
            Result = INPUT_KIND_PAGEUP;
        } break;

        case XK_Page_Down: {
            Result = INPUT_KIND_PAGEDOWN;
        } break;

        case XK_Alt_L: {
            Result = INPUT_KIND_ALT;
        } break;

        case XK_Alt_R: {
            Result = INPUT_KIND_ALT;
            RightSided = TRUE;
        } break;

        case XK_Shift_L: {
            Result = INPUT_KIND_SHIFT;
        } break;

        case XK_Shift_R: {
            Result = INPUT_KIND_SHIFT;
            RightSided = TRUE;
        } break;

        case XK_Control_L: {
            Result = INPUT_KIND_CTRL;
        } break;

        case XK_Control_R: {
            Result = INPUT_KIND_CTRL;
            RightSided = TRUE;
        } break;

        case XK_Caps_Lock: {
            Result = INPUT_KIND_CAPSLOCK;
        } break;

        case XK_Menu: {
            Result = INPUT_KIND_SUPER;
        } break;

        case XK_Scroll_Lock: {
            Result = INPUT_KIND_SCROLLLOCK;
        } break;

        case XK_Insert: {
            Result = INPUT_KIND_INSERT;
        } break;

        case XK_Num_Lock: {
            Result = INPUT_KIND_NUMLOCK;
        } break;

        case XK_KP_Divide: {
            Result = INPUT_KIND_NUM_SLASH;
        } break;

        case XK_KP_Multiply: {
            Result = INPUT_KIND_NUM_STAR;
        } break;

        case XK_KP_Subtract: {
            Result = INPUT_KIND_NUM_MINUS;
        } break;

        case XK_KP_Add: {
            Result = INPUT_KIND_NUM_PLUS;
        } break;

        case XK_KP_Decimal: {
            Result = INPUT_KIND_NUM_PERIOD;
        } break;

        case XK_KP_0: {
            Result = INPUT_KIND_NUM_0;
        } break;

        case XK_KP_1: {
            Result = INPUT_KIND_NUM_1;
        } break;

        case XK_KP_2: {
            Result = INPUT_KIND_NUM_2;
        } break;

        case XK_KP_3: {
            Result = INPUT_KIND_NUM_3;
        } break;

        case XK_KP_4: {
            Result = INPUT_KIND_NUM_4;
        } break;

        case XK_KP_5: {
            Result = INPUT_KIND_NUM_5;
        } break;

        case XK_KP_6: {
            Result = INPUT_KIND_NUM_6;
        } break;

        case XK_KP_7: {
            Result = INPUT_KIND_NUM_7;
        } break;

        case XK_KP_8: {
            Result = INPUT_KIND_NUM_8;
        } break;

        case XK_KP_9: {
            Result = INPUT_KIND_NUM_9;
        } break;

        case '-': {
            Result = INPUT_KIND_MINUS;
        } break;

        case '=': {
            Result = INPUT_KIND_EQUAL;
        } break;

        case '[': {
            Result = INPUT_KIND_LEFTBRACKET;
        } break;

        case ']': {
            Result = INPUT_KIND_RIGHTBRACKET;
        } break;

        case ';': {
            Result = INPUT_KIND_SEMICOLON;
        } break;

        case '\'': {
            Result = INPUT_KIND_QUOTE;
        } break;

        case '.': {
            Result = INPUT_KIND_PERIOD;
        } break;

        case ',': {
            Result = INPUT_KIND_COMMA;
        } break;

        case '/': {
            Result = INPUT_KIND_SLASH;
        } break;

        case '\\': {
            Result = INPUT_KIND_BACKSLASH;
        } break;

        case '\t': {
            Result = INPUT_KIND_TAB;
        } break;

        case 'a':
        case 'A': {
            Result = INPUT_KIND_A;
        } break;

        case 'b':
        case 'B': {
            Result = INPUT_KIND_B;
        } break;

        case 'c':
        case 'C': {
            Result = INPUT_KIND_C;
        } break;

        case 'd':
        case 'D': {
            Result = INPUT_KIND_D;
        } break;

        case 'e':
        case 'E': {
            Result = INPUT_KIND_E;
        } break;

        case 'f':
        case 'F': {
            Result = INPUT_KIND_F;
        } break;

        case 'g':
        case 'G': {
            Result = INPUT_KIND_G;
        } break;

        case 'h':
        case 'H': {
            Result = INPUT_KIND_H;
        } break;

        case 'i':
        case 'I': {
            Result = INPUT_KIND_I;
        } break;

        case 'j':
        case 'J': {
            Result = INPUT_KIND_J;
        } break;

        case 'k':
        case 'K': {
            Result = INPUT_KIND_K;
        } break;

        case 'l':
        case 'L': {
            Result = INPUT_KIND_L;
        } break;

        case 'm':
        case 'M': {
            Result = INPUT_KIND_M;
        } break;

        case 'n':
        case 'N': {
            Result = INPUT_KIND_N;
        } break;

        case 'o':
        case 'O': {
            Result = INPUT_KIND_O;
        } break;

        case 'p':
        case 'P': {
            Result = INPUT_KIND_P;
        } break;

        case 'q':
        case 'Q': {
            Result = INPUT_KIND_Q;
        } break;

        case 'r':
        case 'R': {
            Result = INPUT_KIND_R;
        } break;

        case 's':
        case 'S': {
            Result = INPUT_KIND_S;
        } break;

        case 't':
        case 'T': {
            Result = INPUT_KIND_T;
        } break;

        case 'u':
        case 'U': {
            Result = INPUT_KIND_U;
        } break;

        case 'v':
        case 'V': {
            Result = INPUT_KIND_V;
        } break;

        case 'w':
        case 'W': {
            Result = INPUT_KIND_W;
        } break;

        case 'x':
        case 'X': {
            Result = INPUT_KIND_X;
        } break;

        case 'y':
        case 'Y': {
            Result = INPUT_KIND_Y;
        } break;

        case 'z':
        case 'Z': {
            Result = INPUT_KIND_Z;
        } break;

        case ' ': {
            Result = INPUT_KIND_SPACE;
        } break;

        case '`': {
            Result = INPUT_KIND_TILDE;
        } break;
    }

    if (IsRightSided)
        *IsRightSided = RightSided;

    return Result;
}

INTERNAL void
X11SendWindowStateEvent(
    LinuxWindow* SystemWindow,
    b32 ShouldSet,
    Atom AtomA,
    Atom AtomB
) {
    XEvent Event = {};
    Atom WindowStateAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_NET_WM_STATE",
        0
    );

    Event.type = ClientMessage;
    Event.xclient.window = SystemWindow->Win;
    Event.xclient.message_type = WindowStateAtom;
    Event.xclient.format = 32;
    Event.xclient.data.l[0] = !!ShouldSet;
    Event.xclient.data.l[1] = AtomA;
    Event.xclient.data.l[2] = AtomB;
    Event.xclient.data.l[3] = 1;
    XSendEvent(
        GRAPHICS_STATE->Disp,
        DefaultRootWindow(GRAPHICS_STATE->Disp),
        FALSE,
        SubstructureRedirectMask | SubstructureNotifyMask,
        &Event
    );
    XFlush(GRAPHICS_STATE->Disp);
}

INTERNAL void
LinuxMonitorsGather(void)
{
    Display* Disp = GRAPHICS_STATE->Disp;
    Window Root = XDefaultRootWindow(Disp);
    XRRScreenResources* Resources = XRRGetScreenResourcesCurrent(Disp, Root);
    RROutput PrimaryOutput = XRRGetOutputPrimary(Disp, Root);

    ArenaClear(GRAPHICS_STATE->MonitorMemPool);
    GRAPHICS_STATE->MonitorCount = 0;
    GRAPHICS_STATE->PrimaryMonitorIndex = 0;

    for (
        int OutputIndex = 0;
        Resources && OutputIndex < Resources->noutput;
        ++OutputIndex
    ) {
        RROutput Output = Resources->outputs[OutputIndex];
        XRROutputInfo* OutputInfo = XRRGetOutputInfo(Disp, Resources, Output);
        XRRCrtcInfo* CrtcInfo = NULL;
        b32 IsNewCrtc = (
            OutputInfo &&
            OutputInfo->connection == RR_Connected &&
            OutputInfo->crtc != None &&
            GRAPHICS_STATE->MonitorCount < LINUX_MONITOR_CAPACITY
        );

        for (
            u64 Index = 0; 
            IsNewCrtc && Index < GRAPHICS_STATE->MonitorCount; 
            ++Index
        ) {
            IsNewCrtc = (
                GRAPHICS_STATE->Monitors[Index].Crtc != OutputInfo->crtc
            );
        }

        if (IsNewCrtc)
            CrtcInfo = XRRGetCrtcInfo(Disp, Resources, OutputInfo->crtc);

        if (CrtcInfo && CrtcInfo->mode != None) {
            LinuxMonitor* Monitor = &GRAPHICS_STATE->Monitors[
                GRAPHICS_STATE->MonitorCount++
            ];

            Monitor->Crtc = OutputInfo->crtc;
            Monitor->Rect = Rng(
                (f32) CrtcInfo->x,
                (f32) CrtcInfo->y,
                (f32) CrtcInfo->x + (f32) CrtcInfo->width,
                (f32) CrtcInfo->y + (f32) CrtcInfo->height
            );
            Monitor->Name = ArenaPushStrCpy(
                GRAPHICS_STATE->MonitorMemPool,
                Str((u8*) OutputInfo->name, (u64) OutputInfo->nameLen)
            );
            Monitor->DPI = 96.0f;

            if (OutputInfo->mm_width > 0 && OutputInfo->mm_height > 0) {
                Monitor->DPI = 0.5f * (
                    (f32) CrtcInfo->width / ((f32) OutputInfo->mm_width / 25.4f) +
                    (f32) CrtcInfo->height / ((f32) OutputInfo->mm_height / 25.4f)
                );
            }

            if (Output == PrimaryOutput)
                GRAPHICS_STATE->PrimaryMonitorIndex = GRAPHICS_STATE->MonitorCount - 1;

            for (
                int ModeIndex = 0;
                (
                    Output == PrimaryOutput || 
                    GRAPHICS_STATE->MonitorCount == 1
                ) && ModeIndex < Resources->nmode;
                ++ModeIndex
            ) {
                XRRModeInfo* ModeInfo = &Resources->modes[ModeIndex];

                if (
                    ModeInfo->id == CrtcInfo->mode && 
                    ModeInfo->hTotal && 
                    ModeInfo->vTotal
                ) {
                    GRAPHICS_STATE->Properties.DefaultRefreshRate = (
                        (f32) ModeInfo->dotClock /
                        ((f32) ModeInfo->hTotal * (f32) ModeInfo->vTotal)
                    );
                }
            }
        }

        if (CrtcInfo)
            XRRFreeCrtcInfo(CrtcInfo);

        if (OutputInfo)
            XRRFreeOutputInfo(OutputInfo);
    }

    if (Resources)
        XRRFreeScreenResources(Resources);
}

INTERNAL LinuxMonitor*
LinuxMonitorFromHandle(Handle MonitorHandle)
{
    LinuxMonitor* Result = NULL;

    for (u64 Index = 0; Index < GRAPHICS_STATE->MonitorCount; ++Index) {
        if (
            GRAPHICS_STATE->Monitors[Index].Crtc == (RRCrtc) MonitorHandle.V[0]
        ) {
            Result = &GRAPHICS_STATE->Monitors[Index];
            break;
        }
    }

    return Result;
}

void
GraphicsInit(void)
{
    Arena* MemPool = ArenaAlloc();

    GRAPHICS_STATE = ArenaPushArrayZero(MemPool, GraphicsState, 1);
    GRAPHICS_STATE->MemPool = MemPool;
    GRAPHICS_STATE->ClipboardMemPool = ArenaAlloc();
    GRAPHICS_STATE->Disp = XOpenDisplay(NULL);

    if (!GRAPHICS_STATE->Disp) {
        char* DisplayEnv = getenv("DISPLAY");

        PrintErr(
            "[ERROR] XOpenDisplay failed (DISPLAY=%s). Is an X server / WSLg running?\n",
            DisplayEnv 
                ? DisplayEnv 
                : "<unset>"
        );
        GraphicalMessage(
            TRUE,
            "Fatal Error"_s8,
            "Could not connect to the X display."_s8
        );
        Abort(1);
    }

    {
        GRAPHICS_STATE->__HIDDEN_WINDOW = XCreateWindow(
            GRAPHICS_STATE->Disp,
            XDefaultRootWindow(GRAPHICS_STATE->Disp),
            -1,
            -1,
            1,
            1,
            0,
            0,
            0,
            0,
            0,
            0
        );
    }

    GRAPHICS_STATE->DeleteWindowAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "WM_DELETE_WINDOW",
        0
    );
    GRAPHICS_STATE->SyncRequestAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_NET_WM_SYNC_REQUEST",
        0
    );
    GRAPHICS_STATE->SyncRequestCounterAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_NET_WM_SYNC_REQUEST_COUNTER",
        0
    );
    GRAPHICS_STATE->ClipboardAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "CLIPBOARD",
        0
    );
    GRAPHICS_STATE->TargetsAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "TARGETS",
        0
    );
    GRAPHICS_STATE->UTF8StringAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "UTF8_STRING",
        0
    );
    GRAPHICS_STATE->MotifHintsAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_MOTIF_WM_HINTS",
        0
    );
    GRAPHICS_STATE->ImagePNGAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "image/png",
        0
    );
    GRAPHICS_STATE->IncrAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "INCR",
        0
    );
    GRAPHICS_STATE->ClipboardImageMemPool = ArenaAlloc();

    {
        // NOTE(nc): the size is in units of 4 bytes, so a part is a
        //         : quarter of the largest request
        u64 MaxRequestSize = (u64) XExtendedMaxRequestSize(
            GRAPHICS_STATE->Disp
        );

        if (!MaxRequestSize)
            MaxRequestSize = (u64) XMaxRequestSize(GRAPHICS_STATE->Disp);

        GRAPHICS_STATE->ClipboardChunkSize = MIN(MaxRequestSize, KB(256));
    }

    {
        int XFixesVersion = 0;
        int XFixesErr = 0;

        GRAPHICS_STATE->IsXFixesPresent = XQueryExtension(
            GRAPHICS_STATE->Disp,
            "XFIXES",
            &XFixesVersion,
            &GRAPHICS_STATE->XFixesSelectionEventCode,
            &XFixesErr
        );

        if (GRAPHICS_STATE->IsXFixesPresent) {
            XFixesSelectSelectionInput(
                GRAPHICS_STATE->Disp,
                GRAPHICS_STATE->__HIDDEN_WINDOW,
                GRAPHICS_STATE->ClipboardAtom,
                XFixesSetSelectionOwnerNotifyMask
            );
        }
    }

    GRAPHICS_STATE->Xim = XOpenIM(
        GRAPHICS_STATE->Disp,
        NULL,
        NULL,
        NULL
    );

    GRAPHICS_STATE->Properties.DoubleClickTime = 0.5f;
    GRAPHICS_STATE->Properties.CaretBlinkTime = 0.5f;
    GRAPHICS_STATE->Properties.DefaultRefreshRate = 60.0f;
    GRAPHICS_STATE->MonitorMemPool = ArenaAlloc();

    {
        int RRErrorBase = 0;

        if (
            XRRQueryExtension(
                GRAPHICS_STATE->Disp,
                &GRAPHICS_STATE->RREventBase,
                &RRErrorBase
            )
        ) {
            XRRSelectInput(
                GRAPHICS_STATE->Disp,
                XDefaultRootWindow(GRAPHICS_STATE->Disp),
                (
                    RRScreenChangeNotifyMask | 
                    RRCrtcChangeNotifyMask | 
                    RROutputChangeNotifyMask
                )
            );
        } else {
            GRAPHICS_STATE->RREventBase = 0;
        }
    }

    LinuxMonitorsGather();

    {
        struct {
            CursorKind Kind;
            unsigned int ID;
        } Map[] = {
            {
                CURSOR_KIND_POINTER,
                XC_left_ptr
            },
            {
                CURSOR_KIND_I_BAR,
                XC_xterm
            },
            {
                CURSOR_KIND_LEFT_RIGHT,
                XC_sb_h_double_arrow
            },
            {
                CURSOR_KIND_UP_DOWN,
                XC_sb_v_double_arrow
            },
            {
                CURSOR_KIND_DOWN_RIGHT,
                XC_bottom_right_corner
            },
            {
                CURSOR_KIND_UP_RIGHT,
                XC_top_right_corner
            },
            {
                CURSOR_KIND_UP_DOWN_LEFT_RIGHT,
                XC_fleur
            },
            {
                CURSOR_KIND_HAND_POINT,
                XC_hand1
            },
            {
                CURSOR_KIND_DISABLED,
                XC_X_cursor
            },
        };

        for (u64 Index = 0; Index < ARRAY_COUNT(Map); ++Index) {
            GRAPHICS_STATE->Cursors[Map[Index].Kind] = XCreateFontCursor(
                GRAPHICS_STATE->Disp,
                Map[Index].ID
            );
        }
    }

    GRAPHICS_STATE->WakeupFD = eventfd(0, EFD_CLOEXEC);
}

GraphicsProperties*
GetGraphicsProperties(void)
{
    return &GRAPHICS_STATE->Properties;
}

INTERNAL u32
LinuxPNGCRC32(u32 CRC, u8 const* Data, u64 Size)
{
    local u32 Table[256] = {};
    local b32 IsTableReady = FALSE;

    if (!IsTableReady) {
        for (u32 Index = 0; Index < ARRAY_COUNT(Table); ++Index) {
            u32 Value = Index;

            for (u32 Bit = 0; Bit < 8; ++Bit) {
                Value = (Value & 1)
                    ? (0xEDB88320U ^ (Value >> 1))
                    : (Value >> 1);
            }

            Table[Index] = Value;
        }

        IsTableReady = TRUE;
    }

    CRC = ~CRC;

    for (u64 Index = 0; Index < Size; ++Index)
        CRC = Table[(CRC ^ Data[Index]) & 0xFF] ^ (CRC >> 8);

    return ~CRC;
}

INTERNAL u8*
LinuxPNGPushU32(u8* Dst, u32 Value)
{
    Dst[0] = (u8) (Value >> 24);
    Dst[1] = (u8) (Value >> 16);
    Dst[2] = (u8) (Value >> 8);
    Dst[3] = (u8) Value;

    return Dst + 4;
}

// NOTE(nc): a PNG file from RGBA pixels, the top row first. the alpha is
//         : dropped, as it is in the DIB of Windows. there is no encoder:
//         : the deflate stream is stored blocks, so the file is 3 bytes
//         : for each pixel and the cost is one copy and two checksums.
INTERNAL Str8
LinuxPNGFromPixels(Arena* MemPool, v2i32 Size, u8 const* Pixels)
{
    TempArena Scratch = GetScratch(&MemPool, 1);
    u64 RowSize = 1 + (u64) Size.X * 3;
    u64 RawSize = RowSize * (u64) Size.Y;
    u64 BlockCount = (RawSize + 65534) / 65535;
    u64 DeflateSize = 2 + BlockCount * 5 + RawSize + 4;
    u8* Row = ArenaPushArray(Scratch.MemPool, u8, RowSize);
    Str8 Result = {};

    Result.Size = 8 + (12 + 13) + (12 + DeflateSize) + 12;
    Result.Str = ArenaPushArray(MemPool, u8, Result.Size);

    u8* Dst = Result.Str;

    {
        u8 Signature[] = {
            0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'
        };

        MemCpy(Dst, Signature, sizeof(Signature));
        Dst += sizeof(Signature);
    }

    {
        u8* Chunk = Dst + 4;

        Dst = LinuxPNGPushU32(Dst, 13);
        MemCpy(Dst, "IHDR", 4);
        Dst = LinuxPNGPushU32(Dst + 4, (u32) Size.X);
        Dst = LinuxPNGPushU32(Dst, (u32) Size.Y);
        *Dst++ = 8;   // NOTE(nc): the bits of a channel
        *Dst++ = 2;   // NOTE(nc): RGB
        *Dst++ = 0;
        *Dst++ = 0;
        *Dst++ = 0;
        Dst = LinuxPNGPushU32(Dst, LinuxPNGCRC32(0, Chunk, 4 + 13));
    }

    {
        u8* Chunk = Dst + 4;
        u32 AdlerA = 1;
        u32 AdlerB = 0;
        u64 BlockRemaining = 0;
        u64 RawRemaining = RawSize;

        Dst = LinuxPNGPushU32(Dst, (u32) DeflateSize);
        MemCpy(Dst, "IDAT", 4);
        Dst += 4;
        *Dst++ = 0x78;
        *Dst++ = 0x01;

        for (i32 Y = 0; Y < Size.Y; ++Y) {
            u8 const* Src = Pixels + (u64) Y * (u64) Size.X * 4;
            u8* RowDst = Row;

            // NOTE(nc): the first byte of a row is its filter, 0 is none
            *RowDst++ = 0;

            for (i32 X = 0; X < Size.X; ++X, Src += 4, RowDst += 3) {
                RowDst[0] = Src[0];
                RowDst[1] = Src[1];
                RowDst[2] = Src[2];
            }

            // NOTE(nc): 5552 is the most bytes that the sums can take
            //         : with no overflow of 32 bits
            for (u64 Index = 0; Index < RowSize; ) {
                u64 End = MIN(RowSize, Index + 5552);

                for ( ; Index < End; ++Index) {
                    AdlerA += Row[Index];
                    AdlerB += AdlerA;
                }

                AdlerA %= 65521;
                AdlerB %= 65521;
            }

            // NOTE(nc): a stored block holds 65535 bytes at most, and a
            //         : row can go over the end of a block
            for (u64 Offset = 0; Offset < RowSize; ) {
                if (!BlockRemaining) {
                    BlockRemaining = MIN(RawRemaining, 65535);
                    *Dst++ = (BlockRemaining == RawRemaining);
                    *Dst++ = (u8) BlockRemaining;
                    *Dst++ = (u8) (BlockRemaining >> 8);
                    *Dst++ = (u8) ~BlockRemaining;
                    *Dst++ = (u8) (~BlockRemaining >> 8);
                }

                u64 CopySize = MIN(RowSize - Offset, BlockRemaining);

                MemCpy(Dst, Row + Offset, CopySize);
                Dst += CopySize;
                Offset += CopySize;
                BlockRemaining -= CopySize;
                RawRemaining -= CopySize;
            }
        }

        Dst = LinuxPNGPushU32(Dst, (AdlerB << 16) | AdlerA);
        Dst = LinuxPNGPushU32(
            Dst,
            LinuxPNGCRC32(0, Chunk, 4 + DeflateSize)
        );
    }

    {
        u8* Chunk = Dst + 4;

        Dst = LinuxPNGPushU32(Dst, 0);
        MemCpy(Dst, "IEND", 4);
        Dst = LinuxPNGPushU32(Dst + 4, LinuxPNGCRC32(0, Chunk, 4));
    }

    ReleaseScratch(Scratch);

    return Result;
}

// NOTE(nc): a requestor can close its window at any time, and a request
//         : to a window that is not there is an X error, which ends the
//         : process by default. the replies of the clipboard have this
//         : handler around them.
INTERNAL int
LinuxClipboardXError(Display* Disp, XErrorEvent* Error)
{
    ++GRAPHICS_STATE->ClipboardXErrorCount;

    return 0;
}

INTERNAL void
LinuxClipboardDropImage(void)
{
    if (GRAPHICS_STATE->ClipboardImage) {
        ArenaClear(GRAPHICS_STATE->ClipboardImageMemPool);
        GRAPHICS_STATE->ClipboardImage = NULL;
        GRAPHICS_STATE->ClipboardImageSize = 0;
    }

    // NOTE(nc): a transfer reads the image, so it ends with it
    GRAPHICS_STATE->ClipboardTransferCount = 0;
}

INTERNAL void
LinuxClipboardRemoveTransfer(u64 Index)
{
    --GRAPHICS_STATE->ClipboardTransferCount;
    MemMove(
        GRAPHICS_STATE->ClipboardTransfers + Index,
        GRAPHICS_STATE->ClipboardTransfers + Index + 1,
        (
            (GRAPHICS_STATE->ClipboardTransferCount - Index) *
            sizeof(*GRAPHICS_STATE->ClipboardTransfers)
        )
    );
}

INTERNAL void
LinuxClipboardSendImage(XSelectionRequestEvent* Request, Atom Property)
{
    if (
        GRAPHICS_STATE->ClipboardImageSize <= GRAPHICS_STATE->ClipboardChunkSize
    ) {
        XChangeProperty(
            Request->display,
            Request->requestor,
            Property,
            Request->target,
            8,
            PropModeReplace,
            GRAPHICS_STATE->ClipboardImage,
            (int) GRAPHICS_STATE->ClipboardImageSize
        );
    } else {
        // NOTE(nc): a requestor that asks again starts again
        for (
            u64 Index = 0;
            Index < GRAPHICS_STATE->ClipboardTransferCount;
            ++Index
        ) {
            LinuxClipboardTransfer* Transfer = &GRAPHICS_STATE->ClipboardTransfers[Index];

            if (
                Transfer->Requestor == Request->requestor &&
                Transfer->Property == Property
            ) {
                LinuxClipboardRemoveTransfer(Index);
                break;
            }
        }

        // NOTE(nc): a requestor that went away leaves its transfer here,
        //         : so the oldest one gives its place
        if (
            GRAPHICS_STATE->ClipboardTransferCount == LINUX_CLIPBOARD_TRANSFER_CAPACITY
        ) {
            LinuxClipboardRemoveTransfer(0);
        }

        LinuxClipboardTransfer* Transfer = &GRAPHICS_STATE->ClipboardTransfers[
            GRAPHICS_STATE->ClipboardTransferCount++
        ];
        long Size = (long) GRAPHICS_STATE->ClipboardImageSize;

        Transfer->Requestor = Request->requestor;
        Transfer->Property = Property;
        Transfer->Offset = 0;

        // NOTE(nc): the requestor deletes the property when it has read
        //         : it, and that event asks for the next part
        XSelectInput(
            Request->display,
            Request->requestor,
            PropertyChangeMask
        );
        XChangeProperty(
            Request->display,
            Request->requestor,
            Property,
            GRAPHICS_STATE->IncrAtom,
            32,
            PropModeReplace,
            (u8*) &Size,
            1
        );
    }
}

void
SetClipboardText(Str8 String)
{
    LinuxClipboardDropImage();

    if (GRAPHICS_STATE->ClipboardBuffer) {
        ArenaClear(GRAPHICS_STATE->ClipboardMemPool);
        GRAPHICS_STATE->ClipboardBufferSize = 0;
    }

    GRAPHICS_STATE->ClipboardBuffer = ArenaPushArray(
        GRAPHICS_STATE->ClipboardMemPool,
        u8,
        String.Size + 1
    );
    MemCpy(GRAPHICS_STATE->ClipboardBuffer, String.Str, String.Size);
    GRAPHICS_STATE->ClipboardBuffer[String.Size] = 0;
    GRAPHICS_STATE->ClipboardBufferSize = String.Size;
    XSetSelectionOwner(
        GRAPHICS_STATE->Disp,
        GRAPHICS_STATE->ClipboardAtom,
        GRAPHICS_STATE->__HIDDEN_WINDOW,
        CurrentTime
    );
}

void
SetClipboardImage(v2i32 Size, u8* Pixels)
{
    if (Size.X <= 0 || Size.Y <= 0 || !Pixels)
        return;

    LinuxClipboardDropImage();

    if (GRAPHICS_STATE->ClipboardBuffer) {
        ArenaClear(GRAPHICS_STATE->ClipboardMemPool);
        GRAPHICS_STATE->ClipboardBuffer = NULL;
        GRAPHICS_STATE->ClipboardBufferSize = 0;
    }

    Str8 Image = LinuxPNGFromPixels(
        GRAPHICS_STATE->ClipboardImageMemPool,
        Size,
        Pixels
    );

    GRAPHICS_STATE->ClipboardImage = Image.Str;
    GRAPHICS_STATE->ClipboardImageSize = Image.Size;
    XSetSelectionOwner(
        GRAPHICS_STATE->Disp,
        GRAPHICS_STATE->ClipboardAtom,
        GRAPHICS_STATE->__HIDDEN_WINDOW,
        CurrentTime
    );
}

Str8
GetClipboardText(Arena* MemPool)
{
    Str8 Result = {};
    Window OwnerWindow = XGetSelectionOwner(
        GRAPHICS_STATE->Disp,
        GRAPHICS_STATE->ClipboardAtom
    );

    if (OwnerWindow == None)
        return Result;

    // NOTE: if we own the clipboard we can just get the data easily without
    //     : having to fight for ownership
    if (
        OwnerWindow == GRAPHICS_STATE->__HIDDEN_WINDOW ||
        GRAPHICS_STATE->IsXFixesPresent
    ) {
        if (GRAPHICS_STATE->ClipboardBufferSize) {
            Result.Str = ArenaPushArray(
                MemPool, 
                u8, 
                GRAPHICS_STATE->ClipboardBufferSize + 1
            );
            Result.Size = GRAPHICS_STATE->ClipboardBufferSize;
            MemCpy(
                Result.Str, 
                GRAPHICS_STATE->ClipboardBuffer, 
                GRAPHICS_STATE->ClipboardBufferSize
            );
            Result.Str[Result.Size] = 0;
        }

        return Result;
    }

    Atom PropertyAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "NC_CLIPBOARD",
        0
    );

    XConvertSelection(
        GRAPHICS_STATE->Disp,
        GRAPHICS_STATE->ClipboardAtom,
        GRAPHICS_STATE->UTF8StringAtom,
        PropertyAtom,
        GRAPHICS_STATE->__HIDDEN_WINDOW,
        CurrentTime
    );
    XFlush(GRAPHICS_STATE->Disp);

    XEvent Event = {};
    int XFD = ConnectionNumber(GRAPHICS_STATE->Disp);
    pollfd PFD = {};
    b32 GotEvent = FALSE;

    PFD.fd = XFD;
    PFD.events = POLLIN;

    while (poll(&PFD, 1, 1000) > 0) {
        if (
            XCheckTypedWindowEvent(
                GRAPHICS_STATE->Disp,
                GRAPHICS_STATE->__HIDDEN_WINDOW,
                SelectionNotify,
                &Event
            )
        ) {
            GotEvent = TRUE;
            break;
        }
    }

    if (!GotEvent)
        return Result;

    Atom ActualType = 0;
    int ActualFormat = 0;
    unsigned long ItemCount = 0;
    unsigned long BytesRemaining = 0;
    u8* Data = NULL;

    XGetWindowProperty(
        GRAPHICS_STATE->Disp,
        GRAPHICS_STATE->__HIDDEN_WINDOW,
        PropertyAtom,
        0,
        I32_MAX,
        TRUE,
        AnyPropertyType,
        &ActualType,
        &ActualFormat,
        &ItemCount,
        &BytesRemaining,
        &Data
    );

    if (Data && ItemCount) {
        Result.Str = ArenaPushArray(MemPool, u8, ItemCount + 1);
        Result.Size = ItemCount;
        MemCpy(Result.Str, Data, ItemCount);
        Result.Str[Result.Size] = 0;
    }

    if (Data)
        XFree(Data);

    return Result;
}

Handle
WindowOpen(r2f32 Rect, WindowPropertyKind Properties, Str8 Title)
{
    v2f32 Resolution = Length(Rect);

    // NOTE(nc): X11 has BadValue for a width or height of 0
    Resolution.X = MAX(1.0f, Resolution.X);
    Resolution.Y = MAX(1.0f, Resolution.Y);

    LinuxWindow* SystemWindow = GRAPHICS_STATE->FreeWindow;

    if (SystemWindow)
        SLL_STACK_POP(GRAPHICS_STATE->FreeWindow);
    else
        SystemWindow = ArenaPushArray(GRAPHICS_STATE->MemPool, LinuxWindow, 1);

    MemSet(SystemWindow, 0, sizeof(*SystemWindow));
    DLL_PUSH_BACK(
        GRAPHICS_STATE->HeadWindow,
        GRAPHICS_STATE->TailWindow,
        SystemWindow
    );

    Visual* Vis = GRAPHICS_STATE->WindowVisual;
    int Depth = GRAPHICS_STATE->WindowDepth;
    Colormap ColourMap = GRAPHICS_STATE->WindowColourMap;
    unsigned long AttrMask = 0;
    XSetWindowAttributes WindowAttributes = {};

    if (!Vis) {
        Vis = (Visual*) CopyFromParent;
        Depth = CopyFromParent;
    } else {
        WindowAttributes.background_pixmap = None;
        WindowAttributes.border_pixel = 0;
        WindowAttributes.colormap = ColourMap;
        AttrMask = CWBackPixmap | CWBorderPixel | CWColormap;
    }

    SystemWindow->Win = XCreateWindow(
        GRAPHICS_STATE->Disp,
        XDefaultRootWindow(GRAPHICS_STATE->Disp),
        0,
        0,
        Resolution.X,
        Resolution.Y,
        0,
        Depth,
        InputOutput,
        Vis,
        AttrMask,
        &WindowAttributes
    );
    XSelectInput(
        GRAPHICS_STATE->Disp,
        SystemWindow->Win,
        (
            ExposureMask |
            PointerMotionMask |
            ButtonPressMask |
            ButtonReleaseMask |
            KeyPressMask |
            KeyReleaseMask |
            EnterWindowMask |
            LeaveWindowMask |
            StructureNotifyMask |
            FocusChangeMask |
            PropertyChangeMask
        )
    );
    XSetWindowBackgroundPixmap(
        GRAPHICS_STATE->Disp,
        SystemWindow->Win,
        None
    );
    SystemWindow->EdgeCursor = CURSOR_KIND_COUNT;
    SystemWindow->ShownCursor = GRAPHICS_STATE->PrevSetCursor;
    XDefineCursor(
        GRAPHICS_STATE->Disp,
        SystemWindow->Win,
        GRAPHICS_STATE->Cursors[SystemWindow->ShownCursor]
    );
    SystemWindow->Rect = Rng(0.0f, 0.0f, Resolution.X, Resolution.Y);

    Atom Protocols[] = {
        GRAPHICS_STATE->DeleteWindowAtom,
        GRAPHICS_STATE->SyncRequestAtom
    };

    XSetWMProtocols(
        GRAPHICS_STATE->Disp,
        SystemWindow->Win,
        Protocols,
        ARRAY_COUNT(Protocols)
    );

    {
        XSyncValue InitialValue;

        XSyncIntToValue(&InitialValue, 0);
        SystemWindow->CounterXID = XSyncCreateCounter(
            GRAPHICS_STATE->Disp,
            InitialValue
        );
    }

    XChangeProperty(
        GRAPHICS_STATE->Disp,
        SystemWindow->Win,
        GRAPHICS_STATE->SyncRequestCounterAtom,
        XA_CARDINAL,
        32,
        PropModeReplace,
        (u8*) &SystemWindow->CounterXID,
        1
    );

    {
        Atom NetWMIcon = XInternAtom(GRAPHICS_STATE->Disp, "_NET_WM_ICON", 0);

        XChangeProperty(
            GRAPHICS_STATE->Disp,
            SystemWindow->Win,
            NetWMIcon,
            XA_CARDINAL,
            32,
            PropModeReplace,
            (u8*) GRAPHICS_STATE->IconImageData,
            GRAPHICS_STATE->IconImageDataCount
        );
        XFlush(GRAPHICS_STATE->Disp);
    }

    {
        XClassHint* ClassHints = XAllocClassHint();

        ClassHints->res_name = "nc_gui";
        ClassHints->res_class = "NCGUI";
        XSetClassHint(
            GRAPHICS_STATE->Disp,
            SystemWindow->Win,
            ClassHints
        );
        XFree(ClassHints);
    }

    SystemWindow->Xic = XCreateIC(
        GRAPHICS_STATE->Xim,
        XNInputStyle,
        XIMPreeditNothing | XIMStatusNothing,
        XNClientWindow,
        SystemWindow->Win,
        XNFocusWindow,
        SystemWindow->Win,
        NULL
    );

    TempArena Scratch = GetScratch(NULL, 0);
    Str8 TitleCopy = ArenaPushStrCpy(Scratch.MemPool, Title);

    XStoreName(
        GRAPHICS_STATE->Disp, 
        SystemWindow->Win, 
        (char*) TitleCopy.Str
    );
    ReleaseScratch(Scratch);

    if (Properties & WINDOW_KIND_CUSTOM_BORDER) {
        SystemWindow->CustomBorder = TRUE;

        struct Hints {
            u32 Flags;
            u32 Functions;
            u32 Decorations;
            i32 InputMode;
            u32 CurrStatus;
        };

        Hints WindowHints = {};

        WindowHints.Flags = 2;
        WindowHints.Decorations = 0;

        Atom Property = XInternAtom(
            GRAPHICS_STATE->Disp,
            "_MOTIF_WM_HINTS",
            1
        );

        if (Property != None) {
            XChangeProperty(
                GRAPHICS_STATE->Disp,
                SystemWindow->Win,
                Property,
                Property,
                32,
                PropModeReplace,
                (unsigned char*) &WindowHints,
                5
            );
        }
    }

    Handle Result = {
        INT_FROM_PTR(SystemWindow)
    };

    return Result;
}

void
WindowClose(Handle WindowHandle)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(
        WindowHandle.V[0]
    );

    if (GRAPHICS_STATE->FocusedWindow == SystemWindow->Win)
        GRAPHICS_STATE->FocusedWindow = None;

    WindowClearCustomBorderData(WindowHandle);

    if (SystemWindow->Xic)
        XDestroyIC(SystemWindow->Xic);

    XSyncDestroyCounter(GRAPHICS_STATE->Disp, SystemWindow->CounterXID);
    XDestroyWindow(GRAPHICS_STATE->Disp, SystemWindow->Win);
    DLL_REMOVE(
        GRAPHICS_STATE->HeadWindow,
        GRAPHICS_STATE->TailWindow,
        SystemWindow
    );
    SLL_STACK_PUSH(
        GRAPHICS_STATE->FreeWindow,
        SystemWindow
    );
}

void
WindowSetTitle(Handle WindowHandle, Str8 Title)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    TempArena Scratch = GetScratch(NULL, 0);
    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    Str8 TitleCopy = ArenaPushStrCpy(Scratch.MemPool, Title);

    XStoreName(
        GRAPHICS_STATE->Disp,
        SystemWindow->Win,
        (char*) TitleCopy.Str
    );
    ReleaseScratch(Scratch);
}

void
WindowFirstPaint(Handle WindowHandle)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    XMapWindow(GRAPHICS_STATE->Disp, SystemWindow->Win);
    XFlush(GRAPHICS_STATE->Disp);
}

void
WindowFocus(Handle WindowHandle)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    // TODO(nc): sometimes, program may open window before the first frame is drawn
    //         : which means XSetInputFocus is called before XMapWindow and we
    //         : server error
    XSetInputFocus(
        GRAPHICS_STATE->Disp,
        SystemWindow->Win,
        RevertToNone,
        CurrentTime
    );
}

b32
WindowIsFocused(Handle WindowHandle)
{
    b32 Result = FALSE;

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result = (SystemWindow->Win == GRAPHICS_STATE->FocusedWindow);

    return Result;
}

v2f32
WindowClientPositionToScreen(Handle WindowHandle, v2f32 ClientPosition)
{
    v2f32 Result = ClientPosition;

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result.X += SystemWindow->Rect.X0;
    Result.Y += SystemWindow->Rect.Y0;

    return Result;
}

v2f32
WindowScreenPositionToClient(Handle WindowHandle, v2f32 ScreenPosition)
{
    v2f32 Result = ScreenPosition;

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result.X -= SystemWindow->Rect.X0;
    Result.Y -= SystemWindow->Rect.Y0;

    return Result;
}

b32
WindowIsFullScreen(Handle WindowHandle)
{
    b32 Result = FALSE;

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result = SystemWindow->IsFullScreen;

    return Result;
}

void 
WindowSetFullScreen(Handle WindowHandle, b32 FullScreen)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    Atom FullscreenAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_NET_WM_STATE_FULLSCREEN",
        0
    );

    X11SendWindowStateEvent(
        SystemWindow,
        FullScreen,
        FullscreenAtom,
        0
    );
}

b32 
WindowIsMaximised(Handle WindowHandle)
{
    b32 Result = FALSE;

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result = SystemWindow->IsMaximised;

    return Result;
}

void 
WindowSetMaximised(Handle WindowHandle, b32 Maximised)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    Atom MaximisedHorizontalAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_NET_WM_STATE_MAXIMIZED_HORZ",
        0
    );
    Atom MaximisedVerticalAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_NET_WM_STATE_MAXIMIZED_VERT",
        0
    );

    X11SendWindowStateEvent(
        SystemWindow,
        Maximised,
        MaximisedHorizontalAtom,
        MaximisedVerticalAtom
    );
}

b32 
WindowIsMinimised(Handle WindowHandle)
{
    b32 Result = FALSE;

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result = SystemWindow->IsMinimised;

    return Result;
}

void 
WindowSetMinimised(Handle WindowHandle, b32 Minimised)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    if (Minimised) {
        XIconifyWindow(
            GRAPHICS_STATE->Disp,
            SystemWindow->Win,
            DefaultScreen(GRAPHICS_STATE->Disp)
        );
    } else {
        XMapWindow(
            GRAPHICS_STATE->Disp,
            SystemWindow->Win
        );
        XRaiseWindow(
            GRAPHICS_STATE->Disp,
            SystemWindow->Win
        );
    }

    XFlush(GRAPHICS_STATE->Disp);
}

void 
WindowBringToFront(Handle WindowHandle)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    XEvent Event = {};
    Atom BringToFrontAtom = XInternAtom(
        GRAPHICS_STATE->Disp,
        "_NET_ACTIVE_WINDOW",
        0
    );

    Event.type = ClientMessage;
    Event.xclient.window = SystemWindow->Win;
    Event.xclient.message_type = BringToFrontAtom;
    Event.xclient.format = 32;
    Event.xclient.data.l[0] = 1;
    Event.xclient.data.l[1] = CurrentTime;
    Event.xclient.data.l[2] = 0;
    XSendEvent(
        GRAPHICS_STATE->Disp,
        XDefaultRootWindow(GRAPHICS_STATE->Disp),
        FALSE,
        SubstructureRedirectMask | SubstructureNotifyMask,
        &Event
    );
    XFlush(GRAPHICS_STATE->Disp);
}

void 
WindowSetMonitor(Handle WindowHandle, Handle MonitorHandle)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    LinuxMonitor* Monitor = LinuxMonitorFromHandle(MonitorHandle);

    if (Monitor) {
        XMoveWindow(
            GRAPHICS_STATE->Disp,
            SystemWindow->Win,
            (int) Monitor->Rect.X0,
            (int) Monitor->Rect.Y0
        );
        XFlush(GRAPHICS_STATE->Disp);
    }
}

void 
WindowClearCustomBorderData(Handle WindowHandle)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* Win = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    for (
        LinuxWindowClientArea* ClientArea = Win->HeadClientArea, *Next = NULL;
        ClientArea;
        ClientArea = Next
    ) {
        Next = ClientArea->Next;
        SLL_STACK_PUSH(GRAPHICS_STATE->FreeClientArea, ClientArea);
    }

    Win->HeadClientArea = NULL;
    Win->TailClientArea = NULL;
}

void 
WindowPushCustomTitleBar(Handle WindowHandle, f32 Thickness)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* Win = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Win->CustomTitleBarThickness = Thickness;
}

void 
WindowPushCustomEdges(Handle WindowHandle, f32 Thickness)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* Win = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Win->CustomEdgeThickness = Thickness;
}

void 
WindowPushCustomTitleBarClientArea(Handle WindowHandle, r2f32 Rect)
{
    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxWindow* Win = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    LinuxWindowClientArea* ClientArea = GRAPHICS_STATE->FreeClientArea;

    if (ClientArea) {
        SLL_STACK_POP(GRAPHICS_STATE->FreeClientArea);
    } else {
        ClientArea = ArenaPushArrayZero(
            GRAPHICS_STATE->MemPool, 
            LinuxWindowClientArea, 
            1
        );
    }

    ClientArea->Rect = Rect;
    SLL_QUEUE_PUSH(Win->HeadClientArea, Win->TailClientArea, ClientArea);
}

r2f32 
GetWindowRect(Handle WindowHandle)
{
    r2f32 Result = {};

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result = SystemWindow->Rect;

    return Result;
}

r2f32 
GetWindowClientRect(Handle WindowHandle)
{
    r2f32 Result = {};

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    v2f32 Size = Length(SystemWindow->Rect);

    Result = Rng(0.0f, 0.0f, Size.X, Size.Y);

    return Result;
}

f32 
GetWindowDPI(Handle WindowHandle)
{
    return 96.0f;
}

Handle 
SimpleWindowOpen(Handle WindowAbove)
{
    LinuxSimpleWindow* SimpleWindow = GRAPHICS_STATE->FreeSimpleWindow;

    if (SimpleWindow) {
        SLL_STACK_POP(GRAPHICS_STATE->FreeSimpleWindow);
    } else {
        SimpleWindow = ArenaPushArray(
            GRAPHICS_STATE->MemPool,
            LinuxSimpleWindow,
            1
        );
    }

    MemSet(SimpleWindow, 0, sizeof(*SimpleWindow));

    Visual* Vis = GRAPHICS_STATE->WindowVisual;
    int Depth = GRAPHICS_STATE->WindowDepth;
    unsigned long AttrMask = CWOverrideRedirect;
    XSetWindowAttributes WindowAttributes = {};

    WindowAttributes.override_redirect = TRUE;

    if (!Vis) {
        Vis = (Visual*) CopyFromParent;
        Depth = CopyFromParent;
    } else {
        WindowAttributes.background_pixmap = None;
        WindowAttributes.border_pixel = 0;
        WindowAttributes.colormap = GRAPHICS_STATE->WindowColourMap;
        AttrMask |= (CWBackPixmap | CWBorderPixel | CWColormap);
    }

    SimpleWindow->Win = XCreateWindow(
        GRAPHICS_STATE->Disp,
        XDefaultRootWindow(GRAPHICS_STATE->Disp),
        0,
        0,
        1,
        1,
        0,
        Depth,
        InputOutput,
        Vis,
        AttrMask,
        &WindowAttributes
    );

    XSelectInput(
        GRAPHICS_STATE->Disp,
        SimpleWindow->Win,
        (
            PointerMotionMask |
            ButtonPressMask |
            ButtonReleaseMask |
            EnterWindowMask |
            LeaveWindowMask
        )
    );
    XDefineCursor(
        GRAPHICS_STATE->Disp,
        SimpleWindow->Win,
        GRAPHICS_STATE->Cursors[GRAPHICS_STATE->PrevSetCursor]
    );
    SLL_STACK_PUSH(GRAPHICS_STATE->HeadSimpleWindow, SimpleWindow);

    if (WindowAbove != EMPTY_HANDLE_VALUE) {
        LinuxWindow* AboveWindow = (LinuxWindow*) PTR_FROM_INT(WindowAbove.V[0]);

        XSetTransientForHint(
            GRAPHICS_STATE->Disp,
            SimpleWindow->Win,
            AboveWindow->Win
        );
    }

    Handle Result = {
        INT_FROM_PTR(SimpleWindow)
    };

    return Result;
}

void 
SimpleWindowClose(Handle SimpleWindowHandle)
{
    if (SimpleWindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxSimpleWindow* SimpleWindow = (LinuxSimpleWindow*) PTR_FROM_INT(
        SimpleWindowHandle.V[0]
    );

    XDestroyWindow(GRAPHICS_STATE->Disp, SimpleWindow->Win);
    XFlush(GRAPHICS_STATE->Disp);

    for (
        LinuxSimpleWindow** Link = &GRAPHICS_STATE->HeadSimpleWindow;
        *Link;
        Link = &(*Link)->Next
    ) {
        if (*Link == SimpleWindow) {
            *Link = SimpleWindow->Next;
            break;
        }
    }

    SLL_STACK_PUSH(GRAPHICS_STATE->FreeSimpleWindow, SimpleWindow);
}

void 
SimpleWindowSetRect(Handle SimpleWindowHandle, r2f32 ScreenRect)
{
    if (SimpleWindowHandle == EMPTY_HANDLE_VALUE)
        return;

    LinuxSimpleWindow* SimpleWindow = (LinuxSimpleWindow*) PTR_FROM_INT(
        SimpleWindowHandle.V[0]
    );
    v2f32 OldSize = Length(SimpleWindow->Rect);
    v2f32 Size = Length(ScreenRect);
    b32 WasShown = (OldSize.X > 0.0f && OldSize.Y > 0.0f);
    b32 IsShown = (Size.X > 0.0f && Size.Y > 0.0f);

    if (!IsShown)
        MemZero(&ScreenRect, sizeof(ScreenRect));

    if (MemCmpStruct(&SimpleWindow->Rect, &ScreenRect))
        return;

    if (IsShown) {
        XMoveResizeWindow(
            GRAPHICS_STATE->Disp,
            SimpleWindow->Win,
            (int) ScreenRect.X0,
            (int) ScreenRect.Y0,
            (unsigned int) Size.X,
            (unsigned int) Size.Y
        );
    }

    if (IsShown && !WasShown)
        XMapRaised(GRAPHICS_STATE->Disp, SimpleWindow->Win);

    if (!IsShown && WasShown)
        XUnmapWindow(GRAPHICS_STATE->Disp, SimpleWindow->Win);

    SimpleWindow->Rect = ScreenRect;
    XFlush(GRAPHICS_STATE->Disp);
}

r2f32 
GetSimpleWindowRect(Handle SimpleWindowHandle)
{
    r2f32 Result = {};

    if (SimpleWindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxSimpleWindow* SimpleWindow = (LinuxSimpleWindow*) PTR_FROM_INT(
        SimpleWindowHandle.V[0]
    );

    Result = SimpleWindow->Rect;

    return Result;
}

HandleArray 
ArenaPushMonitorArray(Arena* MemPool)
{
    HandleArray Result = {};

    Result.Count = GRAPHICS_STATE->MonitorCount;
    Result.Data = ArenaPushArray(MemPool, Handle, Result.Count);

    for (u64 Index = 0; Index < Result.Count; ++Index)
        Result.Data[Index].V[0] = (u64) GRAPHICS_STATE->Monitors[Index].Crtc;

    return Result;
}

Handle 
GetPrimaryMonitor(void)
{
    Handle Result = EMPTY_HANDLE_VALUE;

    if (GRAPHICS_STATE->MonitorCount) {
        Result.V[0] = (u64) GRAPHICS_STATE->Monitors[
            GRAPHICS_STATE->PrimaryMonitorIndex
        ].Crtc;
    }

    return Result;
}

Handle 
MonitorFromWindow(Handle WindowHandle)
{
    Handle Result = EMPTY_HANDLE_VALUE;

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);
    v2f32 WindowCentre = Centre(SystemWindow->Rect);
    f32 BestOverlap = -1.0f;

    for (u64 Index = 0; Index < GRAPHICS_STATE->MonitorCount; ++Index) {
        LinuxMonitor* Monitor = &GRAPHICS_STATE->Monitors[Index];
        v2f32 Overlap = Length(Intersect(SystemWindow->Rect, Monitor->Rect));
        f32 OverlapArea = MAX(0.0f, Overlap.X) * MAX(0.0f, Overlap.Y);

        if (InRange(Monitor->Rect, WindowCentre)) {
            Result.V[0] = (u64) Monitor->Crtc;
            break;
        }

        if (OverlapArea > BestOverlap) {
            BestOverlap = OverlapArea;
            Result.V[0] = (u64) Monitor->Crtc;
        }
    }

    return Result;
}

Str8 
NameFromMonitor(Arena* MemPool, Handle MonitorHandle)
{
    Str8 Result = {};
    LinuxMonitor* Monitor = LinuxMonitorFromHandle(MonitorHandle);

    if (Monitor)
        Result = ArenaPushStrCpy(MemPool, Monitor->Name);

    return Result;
}

v2f32 
GetMonitorDimensions(Handle MonitorHandle)
{
    v2f32 Result = {};
    LinuxMonitor* Monitor = LinuxMonitorFromHandle(MonitorHandle);

    if (Monitor)
        Result = Length(Monitor->Rect);

    return Result;
}

r2f32
GetMonitorRect(Handle MonitorHandle)
{
    r2f32 Result = {};
    LinuxMonitor* Monitor = LinuxMonitorFromHandle(MonitorHandle);

    if (Monitor)
        Result = Monitor->Rect;

    return Result;
}

f32 
GetMonitorDPI(Handle MonitorHandle)
{
    f32 Result = 96.0f;
    LinuxMonitor* Monitor = LinuxMonitorFromHandle(MonitorHandle);

    if (Monitor)
        Result = Monitor->DPI;

    return Result;
}

void 
SendWakeupEvent(void)
{
    u64 __Temp = 1;
    ssize_t Size = LINUX_RETRY_ON_EINTR(
        write(GRAPHICS_STATE->WakeupFD, &__Temp, sizeof(__Temp))
    );

    ASSERT(Size == sizeof(__Temp));
}

InputEventList 
GetEvents(Arena* MemPool, b32 Wait)
{
    InputEventList Result = {};

    for (;;) {
        if (!XPending(GRAPHICS_STATE->Disp)) {
            struct pollfd PollFDs[2] = {};

            PollFDs[0].fd = ConnectionNumber(GRAPHICS_STATE->Disp);
            PollFDs[0].events = POLLIN;
            PollFDs[1].fd = GRAPHICS_STATE->WakeupFD;
            PollFDs[1].events = POLLIN;

            int Timeout = (Wait && !Result.Count)
                ? -1
                : 0;

            poll(PollFDs, ARRAY_COUNT(PollFDs), Timeout);

            if (PollFDs[1].revents & POLLIN) {
                u64 __Temp = 0;

                LINUX_RETRY_ON_EINTR(
                    read(GRAPHICS_STATE->WakeupFD, &__Temp, sizeof(__Temp))
                );
                Wait = FALSE;
            }
        }

        b32 TryAgain = FALSE;

        while (XPending(GRAPHICS_STATE->Disp)) {
            XEvent Event = {};

            XNextEvent(GRAPHICS_STATE->Disp, &Event);

            LinuxSimpleWindow* SimpleWin = NULL;

            for (
                LinuxSimpleWindow* Simple = GRAPHICS_STATE->HeadSimpleWindow;
                Simple;
                Simple = Simple->Next
            ) {
                if (Simple->Win == Event.xany.window) {
                    SimpleWin = Simple;
                    break;
                }
            }

            switch (Event.type) {
                default: {
                    if (
                        Event.type == GRAPHICS_STATE->XFixesSelectionEventCode &&
                        GRAPHICS_STATE->IsXFixesPresent
                    ) {
                        XFixesSelectionNotifyEvent* Notification = (XFixesSelectionNotifyEvent*) &Event;

                        if (
                            Notification->subtype == XFixesSelectionNotify &&
                            Notification->owner != GRAPHICS_STATE->__HIDDEN_WINDOW
                        ) {
                            ArenaClear(GRAPHICS_STATE->ClipboardMemPool);
                            GRAPHICS_STATE->ClipboardBuffer = NULL;
                            GRAPHICS_STATE->ClipboardBufferSize = 0;
                            XConvertSelection(
                                GRAPHICS_STATE->Disp,
                                GRAPHICS_STATE->ClipboardAtom,
                                GRAPHICS_STATE->UTF8StringAtom,
                                GRAPHICS_STATE->ClipboardAtom,
                                GRAPHICS_STATE->__HIDDEN_WINDOW,
                                CurrentTime
                            );
                        }
                    }

                    if (
                        GRAPHICS_STATE->RREventBase &&
                        (
                            Event.type == GRAPHICS_STATE->RREventBase + RRScreenChangeNotify ||
                            Event.type == GRAPHICS_STATE->RREventBase + RRNotify
                        )
                    ) {
                        XRRUpdateConfiguration(&Event);
                        LinuxMonitorsGather();
                    }
                } break;

                case SelectionRequest: {
                    XSelectionRequestEvent* Request = &Event.xselectionrequest;
                    Atom DstProperty = (Request->property == None)
                        ? Request->target
                        : Request->property;
                    b32 HasImage = !!GRAPHICS_STATE->ClipboardImageSize;
                    b32 IsSupported = TRUE;
                    XErrorHandler PrevHandler = XSetErrorHandler(
                        LinuxClipboardXError
                    );

                    if (Request->target == GRAPHICS_STATE->TargetsAtom) {
                        Atom Formats[] = {
                            GRAPHICS_STATE->UTF8StringAtom,
                            XA_STRING
                        };

                        if (HasImage) {
                            Formats[0] = GRAPHICS_STATE->TargetsAtom;
                            Formats[1] = GRAPHICS_STATE->ImagePNGAtom;
                        }

                        XChangeProperty(
                            Request->display,
                            Request->requestor,
                            DstProperty,
                            XA_ATOM,
                            32,
                            PropModeReplace,
                            (u8*) Formats,
                            ARRAY_COUNT(Formats)
                        );
                    } else if (
                        HasImage &&
                        Request->target == GRAPHICS_STATE->ImagePNGAtom
                    ) {
                        LinuxClipboardSendImage(Request, DstProperty);
                    } else if (
                        !HasImage &&
                        (
                            Request->target == GRAPHICS_STATE->UTF8StringAtom ||
                            Request->target == XA_STRING
                        )
                    ) {
                        XChangeProperty(
                            Request->display,
                            Request->requestor,
                            DstProperty,
                            Request->target,
                            8,
                            PropModeReplace,
                            GRAPHICS_STATE->ClipboardBuffer,
                            GRAPHICS_STATE->ClipboardBufferSize
                        );
                    } else {
                        IsSupported = FALSE;
                    }

                    XEvent Response = {};

                    // NOTE(nc): no property is the answer for a target
                    //         : that the clipboard does not have
                    Response.type = SelectionNotify;
                    Response.xselection.display = Request->display;
                    Response.xselection.requestor = Request->requestor;
                    Response.xselection.selection = Request->selection;
                    Response.xselection.target = Request->target;
                    Response.xselection.time = Request->time;
                    Response.xselection.property = IsSupported
                        ? DstProperty
                        : None;
                    XSendEvent(
                        Request->display,
                        Request->requestor,
                        TRUE,
                        0,
                        &Response
                    );
                    XSync(Request->display, FALSE);
                    XSetErrorHandler(PrevHandler);
                    TryAgain = TRUE;
                } break;

                case SelectionClear: {
                    // NOTE(nc): the event can be older than the last
                    //         : copy, so the server is asked
                    if (
                        Event.xselectionclear.selection == GRAPHICS_STATE->ClipboardAtom &&
                        XGetSelectionOwner(
                            GRAPHICS_STATE->Disp,
                            GRAPHICS_STATE->ClipboardAtom
                        ) != GRAPHICS_STATE->__HIDDEN_WINDOW
                    ) {
                        LinuxClipboardDropImage();
                    }

                    TryAgain = TRUE;
                } break;

                case PropertyNotify: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xproperty.window
                    );

                    if (
                        Win &&
                        Event.xproperty.atom == XInternAtom(
                            GRAPHICS_STATE->Disp,
                            "WM_STATE",
                            0
                        )
                    ) {
                        Atom ActualType = 0;
                        int ActualFormat = 0;
                        unsigned long ItemCount = 0;
                        unsigned long BytesRemaining = 0;
                        u8* Data = NULL;

                        XGetWindowProperty(
                            GRAPHICS_STATE->Disp,
                            Win->Win,
                            Event.xproperty.atom,
                            0,
                            2,
                            FALSE,
                            Event.xproperty.atom,
                            &ActualType,
                            &ActualFormat,
                            &ItemCount,
                            &BytesRemaining,
                            &Data
                        );
                        Win->IsMinimised = (
                            Data &&
                            ItemCount &&
                            ((long*) Data)[0] == IconicState
                        );

                        if (Data)
                            XFree(Data);

                        break;
                    }

                    if (
                        Win &&
                        Event.xproperty.atom == XInternAtom(
                            GRAPHICS_STATE->Disp,
                            "_NET_WM_STATE",
                            0
                        )
                    ) {
                        Atom FullScreenAtom = XInternAtom(
                            GRAPHICS_STATE->Disp, 
                            "_NET_WM_STATE_FULLSCREEN", 
                            0
                        );
                        Atom HorizontalAtom = XInternAtom(
                            GRAPHICS_STATE->Disp, 
                            "_NET_WM_STATE_MAXIMIZED_HORZ", 
                            0
                        );
                        Atom VerticalAtom = XInternAtom(
                            GRAPHICS_STATE->Disp, 
                            "_NET_WM_STATE_MAXIMIZED_VERT", 
                            0
                        );
                        Atom ActualType = 0;
                        int ActualFormat = 0;
                        unsigned long ItemCount = 0;
                        unsigned long BytesRemaining = 0;
                        u8* Data = NULL;
                        b32 IsHorizontal = FALSE;
                        b32 IsVertical = FALSE;

                        Win->IsFullScreen = FALSE;
                        XGetWindowProperty(
                            GRAPHICS_STATE->Disp,
                            Win->Win,
                            Event.xproperty.atom,
                            0,
                            1024,
                            FALSE,
                            XA_ATOM,
                            &ActualType,
                            &ActualFormat,
                            &ItemCount,
                            &BytesRemaining,
                            &Data
                        );

                        for (
                            unsigned long Index = 0; 
                            Data && Index < ItemCount; 
                            ++Index
                        ) {
                            Atom State = ((Atom*) Data)[Index];

                            Win->IsFullScreen |= (State == FullScreenAtom);
                            IsHorizontal |= (State == HorizontalAtom);
                            IsVertical |= (State == VerticalAtom);
                        }

                        Win->IsMaximised = (IsHorizontal && IsVertical);

                        if (Data)
                            XFree(Data);

                        break;
                    }

                    if (Event.xproperty.state != PropertyDelete)
                        break;

                    for (
                        u64 Index = 0;
                        Index < GRAPHICS_STATE->ClipboardTransferCount;
                        ++Index
                    ) {
                        LinuxClipboardTransfer* Transfer = &GRAPHICS_STATE->ClipboardTransfers[Index];

                        if (
                            Transfer->Requestor != Event.xproperty.window ||
                            Transfer->Property != Event.xproperty.atom
                        ) {
                            continue;
                        }

                        // NOTE(nc): a part with no bytes tells the
                        //         : requestor that it has all of them
                        u64 PartSize = MIN(
                            GRAPHICS_STATE->ClipboardChunkSize,
                            GRAPHICS_STATE->ClipboardImageSize - Transfer->Offset
                        );
                        u64 ErrorCount = GRAPHICS_STATE->ClipboardXErrorCount;
                        XErrorHandler PrevHandler = XSetErrorHandler(
                            LinuxClipboardXError
                        );

                        XChangeProperty(
                            GRAPHICS_STATE->Disp,
                            Transfer->Requestor,
                            Transfer->Property,
                            GRAPHICS_STATE->ImagePNGAtom,
                            8,
                            PropModeReplace,
                            GRAPHICS_STATE->ClipboardImage + Transfer->Offset,
                            (int) PartSize
                        );
                        Transfer->Offset += PartSize;

                        if (!PartSize) {
                            XSelectInput(
                                GRAPHICS_STATE->Disp,
                                Transfer->Requestor,
                                NoEventMask
                            );
                        }

                        XSync(GRAPHICS_STATE->Disp, FALSE);
                        XSetErrorHandler(PrevHandler);

                        if (
                            !PartSize ||
                            ErrorCount != GRAPHICS_STATE->ClipboardXErrorCount
                        ) {
                            LinuxClipboardRemoveTransfer(Index);
                        }

                        TryAgain = TRUE;
                        break;
                    }
                } break;

                case SelectionNotify: {
                    Atom Type = 0;
                    int Format = 0;
                    u64 ItemsCount = 0;
                    u64 PostBytes = 0;
                    u8* Data = NULL;
                    int PropertyResult = XGetWindowProperty(
                        GRAPHICS_STATE->Disp,
                        GRAPHICS_STATE->__HIDDEN_WINDOW,
                        GRAPHICS_STATE->ClipboardAtom,
                        0,
                        MB(256),
                        0,
                        GRAPHICS_STATE->UTF8StringAtom,
                        &Type,
                        &Format,
                        &ItemsCount,
                        &PostBytes,
                        &Data
                    );

                    if (PropertyResult == Success && Format == 8 && Data) {
                        ArenaClear(GRAPHICS_STATE->ClipboardMemPool);
                        GRAPHICS_STATE->ClipboardBufferSize = ItemsCount;
                        GRAPHICS_STATE->ClipboardBuffer = ArenaPushArrayZero(
                            GRAPHICS_STATE->ClipboardMemPool,
                            u8,
                            GRAPHICS_STATE->ClipboardBufferSize + 1
                        );
                        MemCpy(
                            GRAPHICS_STATE->ClipboardBuffer,
                            Data,
                            GRAPHICS_STATE->ClipboardBufferSize
                        );
                        XDeleteProperty(
                            GRAPHICS_STATE->Disp,
                            GRAPHICS_STATE->__HIDDEN_WINDOW,
                            GRAPHICS_STATE->ClipboardAtom
                        );
                    }

                    if (Data)
                        XFree(Data);

                    TryAgain = TRUE;
                } break;

                case KeyPress:
                case KeyRelease: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xkey.window
                    );

                    if (!Win)
                        break;

                    InputModifierKind Modifiers = 0;

                    if (Event.xkey.state & ShiftMask)
                        Modifiers |= INPUT_MOD_KIND_SHIFT;

                    if (Event.xkey.state & ControlMask)
                        Modifiers |= INPUT_MOD_KIND_CTRL;

                    if (Event.xkey.state & Mod1Mask)
                        Modifiers |= INPUT_MOD_KIND_ALT;

                    KeySym Key = 0;
                    u8 Text[256] = {};
                    u64 TextSize = Xutf8LookupString(
                        Win->Xic,
                        &Event.xkey,
                        (char*) Text,
                        sizeof(Text),
                        &Key,
                        NULL
                    );
                    b32 IsRightSided = FALSE;
                    InputKind Input = InputKindFromKeySym(Key, &IsRightSided);
                    InputKind StateInput = InputKindFromKeySym(
                        XLookupKeysym(&Event.xkey, 0),
                        NULL
                    );

                    if (Event.type == KeyPress)
                        GRAPHICS_STATE->KeyDownState[StateInput / 64] |= (1ULL << (StateInput % 64));
                    else
                        GRAPHICS_STATE->KeyDownState[StateInput / 64] &= ~(1ULL << (StateInput % 64));

                    // NOTE(nc): the press goes before its text, as on Windows
                    //         : (WM_KEYDOWN, then WM_CHAR). the hotkey code
                    //         : takes the press, then eats the text after it.
                    {
                        InputEvent* Evt = ListPush(
                            MemPool,
                            &Result,
                            (Event.type == KeyPress) 
                                ? EVENT_KIND_PRESS 
                                : EVENT_KIND_RELEASE
                        );

                        Evt->WindowHandle.V[0] = INT_FROM_PTR(Win);
                        Evt->Modifier = Modifiers;
                        Evt->Input = Input;
                        Evt->RightSided = IsRightSided;
                    }

                    // NOTE(nc): no text with Alt held, as on Windows, where
                    //         : Alt and a key is WM_SYSCHAR.
                    if (
                        Event.type == KeyPress && 
                        TextSize &&
                        !(Modifiers & INPUT_MOD_KIND_ALT)
                    ) {
                        for (u64 Offset = 0; Offset < TextSize; ) {
                            UnicodeDecode Decode = UTF8Decode(
                                Text + Offset, 
                                TextSize - Offset
                            );

                            if (
                                Decode.CodePoint && 
                                Decode.CodePoint != 127 && 
                                Decode.CodePoint >= 32
                            ) {
                                InputEvent* Evt = ListPush(
                                    MemPool, 
                                    &Result, 
                                    EVENT_KIND_TEXT
                                );

                                Evt->WindowHandle.V[0] = INT_FROM_PTR(Win);
                                Evt->Character = Decode.CodePoint;
                            }

                            if (!Decode.Inc)
                                break;

                            Offset += Decode.Inc;
                        }
                    }
                } break;

                case ButtonPress:
                case ButtonRelease: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xbutton.window
                    );

                    if (!Win && !SimpleWin)
                        break;

                    u64 EventWindow = Win
                        ? INT_FROM_PTR(Win)
                        : INT_FROM_PTR(SimpleWin);
                    v2f32 Position = Vec(
                        (f32) Event.xbutton.x, 
                        (f32) Event.xbutton.y
                    );

                    GRAPHICS_STATE->PointerPosition = Vec(
                        (f32) Event.xbutton.x_root,
                        (f32) Event.xbutton.y_root
                    );

                    b32 InClientArea = TRUE;
                    int MoveResizeCode = 0;

                    if (Win) {
                        MoveResizeCode = LinuxWindowMoveResizeCodeFromPos(
                            Win, 
                            Position, 
                            &InClientArea
                        );
                    }

                    if (
                        Event.type == ButtonRelease &&
                        !(
                            Event.xbutton.state &
                            (
                                Button1Mask |
                                Button2Mask |
                                Button3Mask |
                                Button4Mask |
                                Button5Mask
                            ) &
                            ~(Button1Mask << (Event.xbutton.button - 1))
                        )
                    ) {
                        XUngrabPointer(
                            GRAPHICS_STATE->Disp,
                            Event.xbutton.time
                        );
                    }

                    if (
                        SimpleWin &&
                        Event.type == ButtonPress &&
                        Event.xbutton.button <= Button3
                    ) {
                        Window WinAbove = None;

                        XGetTransientForHint(
                            GRAPHICS_STATE->Disp,
                            SimpleWin->Win,
                            &WinAbove
                        );

                        if (WinAbove != None) {
                            XGrabPointer(
                                GRAPHICS_STATE->Disp,
                                Above,
                                FALSE,
                                (
                                    ButtonPressMask |
                                    ButtonReleaseMask |
                                    PointerMotionMask
                                ),
                                GrabModeAsync,
                                GrabModeAsync,
                                None,
                                None,
                                Event.xbutton.time
                            );
                        }
                    }

                    if (!InClientArea) {
                        if (
                            Event.type == ButtonPress && 
                            Event.xbutton.button == Button1
                        ) {
                            Time DoubleClickMSecs = (Time) (
                                GRAPHICS_STATE->Properties.DoubleClickTime * 
                                1000.0f
                            );
                            int DeltaX = Event.xbutton.x_root - GRAPHICS_STATE->PrevTitleBarPressX;
                            int DeltaY = Event.xbutton.y_root - GRAPHICS_STATE->PrevTitleBarPressY;
                            b32 IsDoubleClick = (
                                MoveResizeCode == _NET_WM_MOVERESIZE_MOVE &&
                                GRAPHICS_STATE->PrevTitleBarPressWindow == Win->Win &&
                                GRAPHICS_STATE->PrevTitleBarPressTime &&
                                (
                                    Event.xbutton.time - GRAPHICS_STATE->PrevTitleBarPressTime
                                ) <= DoubleClickMSecs &&
                                DeltaX >= -4 &&
                                DeltaX <= 4 &&
                                DeltaY >= -4 &&
                                DeltaY <= 4
                            );

                            if (IsDoubleClick) {
                                Handle WindowHandle = {
                                    INT_FROM_PTR(Win)
                                };

                                GRAPHICS_STATE->PrevTitleBarPressTime = 0;
                                WindowSetMaximised(
                                    WindowHandle,
                                    !WindowIsMaximised(WindowHandle)
                                );
                            } else {
                                if (MoveResizeCode == _NET_WM_MOVERESIZE_MOVE) {
                                    GRAPHICS_STATE->PrevTitleBarPressWindow = Win->Win;
                                    GRAPHICS_STATE->PrevTitleBarPressTime = Event.xbutton.time;
                                    GRAPHICS_STATE->PrevTitleBarPressX = Event.xbutton.x_root;
                                    GRAPHICS_STATE->PrevTitleBarPressY = Event.xbutton.y_root;
                                }

                                XUngrabPointer(
                                    GRAPHICS_STATE->Disp,
                                    Event.xbutton.time
                                );

                                Atom NetWMMoveResize = XInternAtom(
                                    GRAPHICS_STATE->Disp,
                                    "_NET_WM_MOVERESIZE",
                                    0
                                );
                                XEvent XEvt = {};

                                XEvt.xclient.type = ClientMessage;
                                XEvt.xclient.display = GRAPHICS_STATE->Disp;
                                XEvt.xclient.window = Win->Win;
                                XEvt.xclient.message_type = NetWMMoveResize;
                                XEvt.xclient.format = 32;
                                XEvt.xclient.data.l[0] = Event.xbutton.x_root;
                                XEvt.xclient.data.l[1] = Event.xbutton.y_root;
                                XEvt.xclient.data.l[2] = MoveResizeCode;
                                XEvt.xclient.data.l[3] = Button1;
                                XEvt.xclient.data.l[4] = 1;
                                XSendEvent(
                                    GRAPHICS_STATE->Disp,
                                    DefaultRootWindow(GRAPHICS_STATE->Disp),
                                    0,
                                    SubstructureRedirectMask | SubstructureNotifyMask,
                                    &XEvt
                                );
                                XFlush(GRAPHICS_STATE->Disp);
                            }
                        }
                    } else {
                        InputModifierKind Modifiers = 0;

                        if (Event.xbutton.state & ShiftMask)
                            Modifiers |= INPUT_MOD_KIND_SHIFT;

                        if (Event.xbutton.state & ControlMask)
                            Modifiers |= INPUT_MOD_KIND_CTRL;

                        if (Event.xbutton.state & Mod1Mask)
                            Modifiers |= INPUT_MOD_KIND_ALT;

                        InputKind Input = INPUT_KIND_NULL;

                        switch (Event.xbutton.button) {
                            default: {} break;

                            case Button1: {
                                Input = INPUT_KIND_LEFT_MOUSE_BTN;
                            } break;

                            case Button2: {
                                Input = INPUT_KIND_MIDDLE_MOUSE_BTN;
                            } break;

                            case Button3: {
                                Input = INPUT_KIND_RIGHT_MOUSE_BTN;
                            } break;
                        }

                        if (Input != INPUT_KIND_NULL) {
                            InputEvent* Evt = ListPush(
                                MemPool,
                                &Result,
                                (Event.type == ButtonPress) 
                                    ? EVENT_KIND_PRESS 
                                    : EVENT_KIND_RELEASE
                            );

                            Evt->WindowHandle.V[0] = EventWindow;
                            Evt->Modifier = Modifiers;
                            Evt->Input = Input;
                            Evt->Position = Position;

                            if (Event.type == ButtonPress)
                                GRAPHICS_STATE->KeyDownState[Input / 64] |= (1ull << (Input % 64));
                            else
                                GRAPHICS_STATE->KeyDownState[Input / 64] &= ~(1ull << (Input % 64));
                        } else if (
                            Event.type == ButtonPress &&
                            (
                                Event.xbutton.button == Button4 ||
                                Event.xbutton.button == Button5 ||
                                Event.xbutton.button == 6 ||
                                Event.xbutton.button == 7
                            )
                        ) {
                            InputEvent* Evt = ListPush(
                                MemPool, 
                                &Result, 
                                EVENT_KIND_SCROLL
                            );

                            Evt->WindowHandle.V[0] = INT_FROM_PTR(Win);
                            Evt->Modifier = Modifiers;
                            Evt->Input = (Event.xbutton.button == Button4)
                                ? INPUT_KIND_SCROLL_UP
                                : (Event.xbutton.button == Button5)
                                    ? INPUT_KIND_SCROLL_DOWN
                                    : (Event.xbutton.button == 6)
                                        ? INPUT_KIND_SCROLL_LEFT
                                        : INPUT_KIND_SCROLL_RIGHT;
                            Evt->PositionDelta = Vec(
                                (Event.xbutton.button == 6) 
                                    ? -120.0f 
                                    : (Event.xbutton.button == 7) 
                                        ? 120.0f 
                                        : 0.0f,
                                (Event.xbutton.button == Button4) 
                                    ? -120.0f 
                                    : (Event.xbutton.button == Button5) 
                                        ? 120.0f 
                                        : 0.0f
                            );
                            Evt->Position = Position;
                        }
                    }
                } break;

                case MotionNotify: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xmotion.window
                    );

                    if (!Win && !SimpleWin)
                        break;

                    InputEvent* Evt = ListPush(
                        MemPool, 
                        &Result, 
                        EVENT_KIND_MOUSE_MOVE
                    );

                    Evt->WindowHandle.V[0] = Win
                        ? INT_FROM_PTR(Win)
                        : INT_FROM_PTR(SimpleWin);
                    Evt->Position.X = (f32) Event.xmotion.x;
                    Evt->Position.Y = (f32) Event.xmotion.y;
                    GRAPHICS_STATE->PointerPosition = Vec(
                        (f32) Event.xmotion.x_root,
                        (f32) Event.xmotion.y_root
                    );

                    if (!Win)
                        break;

                    Win->EdgeCursor = CURSOR_KIND_COUNT;

                    if (Win->CustomBorder) {
                        b32 InClientArea = FALSE;
                        int MoveResizeCode = LinuxWindowMoveResizeCodeFromPos(
                            Win, 
                            Evt->Position, 
                            &InClientArea
                        );

                        if (!InClientArea) {
                            switch (MoveResizeCode) {
                                default: {} break;

                                case _NET_WM_MOVERESIZE_SIZE_TOPLEFT:
                                case _NET_WM_MOVERESIZE_SIZE_BOTTOMRIGHT: {
                                    Win->EdgeCursor = CURSOR_KIND_DOWN_RIGHT;
                                } break;

                                case _NET_WM_MOVERESIZE_SIZE_TOPRIGHT:
                                case _NET_WM_MOVERESIZE_SIZE_BOTTOMLEFT: {
                                    Win->EdgeCursor = CURSOR_KIND_UP_RIGHT;
                                } break;

                                case _NET_WM_MOVERESIZE_SIZE_LEFT:
                                case _NET_WM_MOVERESIZE_SIZE_RIGHT: {
                                    Win->EdgeCursor = CURSOR_KIND_LEFT_RIGHT;
                                } break;

                                case _NET_WM_MOVERESIZE_SIZE_TOP:
                                case _NET_WM_MOVERESIZE_SIZE_BOTTOM: {
                                    Win->EdgeCursor = CURSOR_KIND_UP_DOWN;
                                } break;
                            }
                        }
                    }

                    CursorKind Cursor = (Win->EdgeCursor < CURSOR_KIND_COUNT)
                        ? Win->EdgeCursor
                        : GRAPHICS_STATE->PrevSetCursor;

                    if (Cursor != Win->ShownCursor) {
                        Win->ShownCursor = Cursor;
                        XDefineCursor(
                            GRAPHICS_STATE->Disp,
                            Win->Win,
                            GRAPHICS_STATE->Cursors[Cursor]
                        );
                    }
                } break;

                case EnterNotify:
                case LeaveNotify: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xcrossing.window
                    );

                    if (!Win && !SimpleWin)
                        break;

                    InputEvent* Evt = ListPush(
                        MemPool, 
                        &Result, 
                        EVENT_KIND_MOUSE_MOVE
                    );

                    Evt->WindowHandle.V[0] = Win
                        ? INT_FROM_PTR(Win)
                        : INT_FROM_PTR(SimpleWin);
                    Evt->Position = Vec(
                        (f32) Event.xcrossing.x,
                        (f32) Event.xcrossing.y
                    );
                    GRAPHICS_STATE->PointerPosition = Vec(
                        (f32) Event.xcrossing.x_root,
                        (f32) Event.xcrossing.y_root
                    );
                } break;

                case FocusIn: {
                    if (
                        Event.xfocus.mode != NotifyGrab &&
                        Event.xfocus.mode != NotifyUngrab &&
                        Event.xfocus.detail != NotifyPointer
                    ) {
                        GRAPHICS_STATE->FocusedWindow = Event.xfocus.window;
                    }
                } break;

                case FocusOut: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xfocus.window
                    );

                    if (!Win)
                        break;

                    if (
                        Event.xfocus.mode != NotifyGrab &&
                        Event.xfocus.mode != NotifyUngrab &&
                        Event.xfocus.detail != NotifyPointer &&
                        GRAPHICS_STATE->FocusedWindow == Win->Win
                    ) {
                        GRAPHICS_STATE->FocusedWindow = None;
                    }

                    MemZero(
                        GRAPHICS_STATE->KeyDownState,
                        sizeof(GRAPHICS_STATE->KeyDownState)
                    );

                    InputEvent* Evt = ListPush(
                        MemPool, 
                        &Result, 
                        EVENT_KIND_WINDOW_LOSE_FOCUS
                    );

                    Evt->WindowHandle.V[0] = INT_FROM_PTR(Win);
                } break;

                case ConfigureNotify: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xconfigure.window
                    );

                    if (!Win)
                        break;

                    int X = Event.xconfigure.x;
                    int Y = Event.xconfigure.y;

                    if (!Event.xconfigure.send_event) {
                        Window Child = 0;

                        XTranslateCoordinates(
                            GRAPHICS_STATE->Disp,
                            Win->Win,
                            XDefaultRootWindow(GRAPHICS_STATE->Disp),
                            0,
                            0,
                            &X,
                            &Y,
                            &Child
                        );
                    }

                    Win->Rect = Rng(
                        (f32) X,
                        (f32) Y,
                        (f32) (X + Event.xconfigure.width),
                        (f32) (Y + Event.xconfigure.height)
                    );
                } break;

                case Expose: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xexpose.window
                    );

                    if (Win && !XPending(GRAPHICS_STATE->Disp)) {
                        Update();

                        if (Win->WaitingForResize) {
                            Win->WaitingForResize = FALSE;

                            XSyncValue SyncValue;

                            XSyncIntsToValue(
                                &SyncValue,
                                (unsigned int) (Win->CounterValue & 0xFFFFFFFFU),
                                (int) (Win->CounterValue >> 32)
                            );
                            XSyncSetCounter(
                                GRAPHICS_STATE->Disp, 
                                Win->CounterXID, 
                                SyncValue
                            );
                            XFlush(GRAPHICS_STATE->Disp);
                        }
                    }
                } break;

                case ClientMessage: {
                    LinuxWindow* Win = X11WindowToLinuxWindow(
                        Event.xclient.window
                    );

                    if (!Win)
                        break;

                    if (
                        (Atom) Event.xclient.data.l[0] == GRAPHICS_STATE->DeleteWindowAtom
                    ) {
                        InputEvent* Evt = ListPush(
                            MemPool, 
                            &Result, 
                            EVENT_KIND_WINDOW_CLOSE
                        );

                        Evt->WindowHandle.V[0] = INT_FROM_PTR(Win);
                    } else if (
                        (Atom) Event.xclient.data.l[0] == GRAPHICS_STATE->SyncRequestAtom
                    ) {
                        u32 CounterLow = (u32) Event.xclient.data.l[2];
                        u32 CounterHigh = (u32) Event.xclient.data.l[3];

                        Win->CounterValue = CounterLow | ((u64) CounterHigh << 32);
                        Win->WaitingForResize = TRUE;
                    }
                } break;
            }
        }

        if (!TryAgain && (Result.Count > 0 || !Wait))
            break;
    }

    return Result;
}

InputModifierKind 
GetModifiers(void)
{
    InputModifierKind Result = 0;

    if (KeyIsDown(INPUT_KIND_SHIFT))
        Result |= INPUT_MOD_KIND_SHIFT;

    if (KeyIsDown(INPUT_KIND_CTRL))
        Result |= INPUT_MOD_KIND_CTRL;

    if (KeyIsDown(INPUT_KIND_ALT))
        Result |= INPUT_MOD_KIND_ALT;

    return Result;
}

b32 
KeyIsDown(InputKind Input)
{
    b32 Result = !!(
        GRAPHICS_STATE->KeyDownState[Input / 64] & (1ULL << (Input % 64))
    );

    return Result;
}

v2f32 
GetMousePosition(Handle WindowHandle)
{
    v2f32 Result = {};

    if (WindowHandle == EMPTY_HANDLE_VALUE)
        return Result;

    LinuxWindow* SystemWindow = (LinuxWindow*) PTR_FROM_INT(WindowHandle.V[0]);

    Result = Vec(
        GRAPHICS_STATE->PointerPosition.X - SystemWindow->Rect.X0,
        GRAPHICS_STATE->PointerPosition.Y - SystemWindow->Rect.Y0
    );

    return Result;
}

void 
SetCursorKind(CursorKind Cursor)
{
    if (Cursor >= CURSOR_KIND_COUNT)
        return;

    if (Cursor != GRAPHICS_STATE->PrevSetCursor) {
        for (
            LinuxSimpleWindow* Simple = GRAPHICS_STATE->HeadSimpleWindow;
            Simple;
            Simple = Simple->Next
        ) {
            XDefineCursor(
                GRAPHICS_STATE->Disp,
                Simple->Win,
                GRAPHICS_STATE->Cursors[Cursor]
            );
        }
    }

    GRAPHICS_STATE->PrevSetCursor = Cursor;

    for (
        LinuxWindow* Win = GRAPHICS_STATE->HeadWindow; 
        Win; 
        Win = Win->Next
    ) {
        CursorKind Shown = (Win->EdgeCursor < CURSOR_KIND_COUNT)
            ? Win->EdgeCursor
            : Cursor;

        if (Shown != Win->ShownCursor) {
            Win->ShownCursor = Shown;
            XDefineCursor(
                GRAPHICS_STATE->Disp, 
                Win->Win, 
                GRAPHICS_STATE->Cursors[Shown]
            );
        }
    }
}

void 
GraphicalMessage(b32 IsError, Str8 Title, Str8 Message)
{
    TempArena Scratch = GetScratch(NULL, 0);
    Str8 TitleCopy = ArenaPushStrCpy(Scratch.MemPool, Title);
    Str8 MessageCopy = ArenaPushStrCpy(Scratch.MemPool, Message);
    Display* DisplayHandle = XOpenDisplay(NULL);

    if (!DisplayHandle)
        return;

    Window MessageBoxHandle = XCreateSimpleWindow(
        DisplayHandle,
        DefaultRootWindow(DisplayHandle),
        100,
        100,
        400,
        200,
        1,
        BlackPixel(DisplayHandle, 0),
        WhitePixel(DisplayHandle, 0)
    );
    XStoreName(DisplayHandle, MessageBoxHandle, (char*) TitleCopy.Str);
    XSelectInput(DisplayHandle, MessageBoxHandle, ExposureMask | KeyPressMask);
    XMapWindow(DisplayHandle, MessageBoxHandle);

    GC GraphicsCtx = XCreateGC(DisplayHandle, MessageBoxHandle, 0, NULL);
    XEvent Event;

    for (;;) {
        XNextEvent(DisplayHandle, &Event);

        if (Event.type == Expose) {
            XDrawString(
                DisplayHandle,
                MessageBoxHandle,
                GraphicsCtx,
                20,
                50,
                (char*) MessageCopy.Str,
                MessageCopy.Size
            );
        } else if (Event.type == KeyPress) {
            break;
        }
    }

    XCloseDisplay(DisplayHandle);
}

// TODO(nc): add bare X11 dialogue boxes or call to zenity
Str8 
GraphicalFilePicker(Arena* MemPool, Str8 InitialPath)
{
    Str8 Result = ""_s8;

    return Result;
}

INTERNAL void
LinuxSpawnDetached(char* Program, char* Arg)
{
    pid_t PID = fork();

    if (PID == 0) {
        if (fork() == 0) {
            execlp(Program, Program, Arg, (char*) NULL);
            _exit(127);
        }

        _exit(0);
    } else if (PID > 0) {
        int Stat = 0;

        LINUX_RETRY_ON_EINTR(waitpid(PID, &Stat, 0));
    }
}

void 
ShowInFileExplorer(Str8 Path)
{
    TempArena Scratch = GetScratch(NULL, 0);
    Str8 Dir = ArenaPushStrCpy(Scratch.MemPool, StrChopLastSlash(Path));

    LinuxSpawnDetached("xdg-open", (char*) Dir.Str);
    ReleaseScratch(Scratch);
}

void 
OpenInBrowser(Str8 URL)
{
    TempArena Scratch = GetScratch(NULL, 0);
    Str8 URLCopy = ArenaPushStrCpy(Scratch.MemPool, URL);

    LinuxSpawnDetached("xdg-open", (char*) URLCopy.Str);
    ReleaseScratch(Scratch);
}
