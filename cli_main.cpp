#include "nc_arena.h"
#include "nc_atomics.h"
#include "nc_memory.h"
#include "nc_print.h"
#include "nc_sync.h"
#include "nc_simd.h"
#include "nc_sort.h"
#include "fonts/nc_fonts.h"
#include "nc_font_provider.h"

#include "fli.h"
#include "fli_bin.h"
#include "fli_main.h"

#include "flv_bind.h"
#include "flv_compile.h"
#include "flv_run.h"
#include "flv_stdlib.h"
#include "flv_token.h"

#include "cli_main.h"

#include "flap_graph.h"
#include "flap_widgets.h"
#include "flap_export.h"
#include "flap_raster.h"

CLIShared* CLI_SHARED = NULL;

INTERNAL CLIFlight*
CLIFlightFromFLIPath(Str8 FLIPath, b32 AllocIfMissing)
{
    TempArena Scratch = GetScratch(NULL, 0);
    u64 PathHash = Hash(ToLower(Scratch.MemPool, FLIPath));
    u64 SlotIndex = PathHash % CLI_FLIGHT_SLOTS_COUNT;
    CLIFlight* Result = NULL;

    for (
        CLIFlight* Flight = CLI_SHARED->FlightSlots[SlotIndex];
        Flight;
        Flight = Flight->HashNext
    ) {
        if (StrMatch(Flight->FLIPath, FLIPath, PathMatchKindFromSystem())) {
            Result = Flight;
            break;
        }
    }

    if (!Result && AllocIfMissing) {
        Result = ArenaPushArrayZero(
            CLI_SHARED->MemPool,
            CLIFlight,
            1
        );
        Result->FLIPath = ArenaPushStrCpy(
            CLI_SHARED->MemPool,
            FLIPath
        );
        SLL_STACK_PUSH_EX(
            CLI_SHARED->FlightSlots[SlotIndex],
            Result,
            HashNext
        );
        SLL_QUEUE_PUSH(
            CLI_SHARED->HeadFlight, 
            CLI_SHARED->TailFlight, 
            Result
        );
        ++CLI_SHARED->FlightsCount;
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL b32
CLIPushFile(Str8 RawPath, FileProperties Props, b32 AllocIfMissing)
{
    TempArena Scratch = GetScratch(NULL, 0);
    Str8 Path = PathNormalisedFromStr(Scratch.MemPool, RawPath);
    Str8 Ext = StrSkipLastDot(Path);
    b32 Result = TRUE;

    if (StrMatch(Ext, "bin"_s8, STR_MATCH_ALL_CASES)) {
        Str8 FLIPath = PathReplaceFileExtension(
            Scratch.MemPool,
            Path,
            "fli"_s8
        );

        if (CLI_SHARED->FLIOutputPath.Size) {
            FLIPath = PathNormalisedFromStr(
                Scratch.MemPool,
                ArenaPushStrFmt(
                    Scratch.MemPool,
                    "%S/%S",
                    PRINT_STR(CLI_SHARED->FLIOutputPath),
                    PRINT_STR(StrSkipLastSlash(FLIPath))
                )
            );
        }

        CLIFlight* Flight = CLIFlightFromFLIPath(FLIPath, TRUE);

        if (
            Flight->BINPath.Size &&
            !StrMatch(Flight->BINPath, Path, PathMatchKindFromSystem())
        ) {
            PrintErr(
                "%S and %S have the same FLI path, the second is skipped.\n",
                PRINT_STR(Flight->BINPath),
                PRINT_STR(Path)
            );
            ++CLI_SHARED->FailCount;
        } else if (!Flight->BINPath.Size) {
            Flight->BINPath = ArenaPushStrCpy(CLI_SHARED->MemPool, Path);
            Flight->BINSize = Props.Size;
            Flight->BINTime = MAX(Props.Created, Props.Modified);
        }
    } else if (StrMatch(Ext, "fli"_s8, STR_MATCH_ALL_CASES)) {
        CLIFlight* Flight = CLIFlightFromFLIPath(Path, AllocIfMissing);

        if (Flight) {
            Flight->HasFLI = TRUE;
            Flight->FLISize = Props.Size;
            Flight->FLITime = Props.Modified;
        }
    } else if (StrMatch(Ext, "flv"_s8, STR_MATCH_ALL_CASES)) {
        CLIScript* Script = NULL;

        for (
            CLIScript* S = CLI_SHARED->HeadScript;
            S;
            S = S->Next
        ) {
            if (StrMatch(S->Path, Path, PathMatchKindFromSystem())) {
                Script = S;
                break;
            }
        }

        if (!Script && AllocIfMissing) {
            Script = ArenaPushArrayZero(
                CLI_SHARED->MemPool, 
                CLIScript, 
                1
            );
            Script->Path = ArenaPushStrCpy(
                CLI_SHARED->MemPool,
                Path
            );
            Script->Time = Props.Modified;
            SLL_QUEUE_PUSH(
                CLI_SHARED->HeadScript,
                CLI_SHARED->TailScript,
                Script
            );
            ++CLI_SHARED->ScriptsCount;
        }
    } else {
        Result = FALSE;
    }

    ReleaseScratch(Scratch);

    return Result;
}

INTERNAL void
CLIGatherDir(Arena* MemPool, Str8List* Dirs, Str8 Dir, b32 AllocIfMissing)
{
    FileIter* Iter = SystemFileIterBegin(
        MemPool,
        Dir,
        SYS_FILE_ITER_SKIP_HIDDEN
    );

    for (
        FileInfo Info = {};
        SystemFileIterNext(MemPool, Iter, &Info);
    ) {
        Str8 Path = ArenaPushStrFmt(
            MemPool,
            "%S/%S",
            PRINT_STR(Dir),
            PRINT_STR(Info.Name)
        );

        if (Info.Properties.Kind & SYS_FILE_IS_DIR) {
            if (Dirs && CLI_SHARED->IsRecursive)
                ListPush(MemPool, Dirs, Path);
        } else {
            CLIPushFile(Path, Info.Properties, AllocIfMissing);
        }
    }

    SystemFileIterEnd(Iter);
}

// NOTE(nc): the larger flight is first. a BIN with no FLI yet is as large
//         : as its BIN.
INTERNAL i32
CLIFlightCmp(CLIFlight** A, CLIFlight** B)
{
    CLIFlight const* FlightA = *A;
    CLIFlight const* FlightB = *B;
    u64 SizeA = MAX(FlightA->BINSize, FlightA->FLISize);
    u64 SizeB = MAX(FlightB->BINSize, FlightB->FLISize);
    i32 Result = (i32) (SizeA < SizeB) - (i32) (SizeA > SizeB);

    return Result;
}

NC_DEFINE_QUICKSORT(CLIFlights, CLIFlight*, CLIFlightCmp)

INTERNAL void
CLIGather(CommandLine* CLI)
{
    TempArena Scratch = GetScratch(NULL, 0);
    Str8List Dirs = {};

    for (Str8Node* Node = CLI->Inputs.Head; Node; Node = Node->Next) {
        Str8 Path = PathNormalisedFromStr(Scratch.MemPool, Node->String);
        FileProperties Props = SystemGetFileProperties(Path);

        if (Props.Kind & SYS_FILE_IS_DIR) {
            ListPush(Scratch.MemPool, &Dirs, Path);
        } else if (!SystemFileExists(Path)) {
            PrintErr("%S was not found\n", PRINT_STR(Path));
            ++CLI_SHARED->FailCount;
        } else if (!CLIPushFile(Path, Props, TRUE)) {
            PrintErr("%S is not a BIN, FLI or FLV file\n", PRINT_STR(Path));
            ++CLI_SHARED->FailCount;
        }
    }

    for (Str8Node* Node = Dirs.Head; Node; Node = Node->Next)
        CLIGatherDir(Scratch.MemPool, &Dirs, Node->String, TRUE);

    if (CLI_SHARED->FLIOutputPath.Size)
        CLIGatherDir(Scratch.MemPool, NULL, CLI_SHARED->FLIOutputPath, FALSE);

    for (
        CLIFlight* Flight = CLI_SHARED->HeadFlight;
        Flight;
        Flight = Flight->Next
    ){
        if (Flight->BINPath.Size && !Flight->HasFLI) {
            FileProperties Props = SystemGetFileProperties(Flight->FLIPath);

            if (Props.Modified) {
                Flight->HasFLI = TRUE;
                Flight->FLISize = Props.Size;
                Flight->FLITime = Props.Modified;
            }
        }

        Flight->IsFLIStale = (
            Flight->BINPath.Size &&
            (
                CLI_SHARED->IsForced ||
                !Flight->HasFLI ||
                Flight->BINTime >= Flight->FLITime
            )
        );
    }

    CLI_SHARED->Flights = ArenaPushArray(
        CLI_SHARED->MemPool,
        CLIFlight*,
        CLI_SHARED->FlightsCount
    );

    {
        u64 Index = 0;

        for (
            CLIFlight* Flight = CLI_SHARED->HeadFlight;
            Flight;
            Flight = Flight->Next, ++Index
        ) {
            CLI_SHARED->Flights[Index] = Flight;
        }
    }

    QuickSortCLIFlights(CLI_SHARED->Flights, CLI_SHARED->FlightsCount);
    ReleaseScratch(Scratch);
}

INTERNAL void
CLIPrintGathered(void)
{
    u64 StaleCount = 0;

    for (
        CLIFlight* Flight = CLI_SHARED->HeadFlight; 
        Flight; 
        Flight = Flight->Next
    ) {
        StaleCount += !!Flight->IsFLIStale;

        if (!CLI_SHARED->IsDryRun)
            continue;

        PrintOut(
            "flight %S (%s)\n",
            PRINT_STR(Flight->FLIPath),
            Flight->IsFLIStale
                ? "to convert"
                : Flight->BINPath.Size
                    ? "up to date"
                    : "no BIN"
        );
    }

    if (CLI_SHARED->IsDryRun) {
        for (CLIScript* S = CLI_SHARED->HeadScript; S; S = S->Next) {
            PrintOut(
                "flv\t%S\n",
                PRINT_STR(S->Path)
            );
        }
    }

    PrintOut(
        "%llu flights (%llu to convert), %llu flv files\n",
        CLI_SHARED->FlightsCount,
        StaleCount,
        CLI_SHARED->ScriptsCount
    );
}

INTERNAL b32
CLIFLIHeaderIsCurrent(Str8 FLIPath)
{
    b32 Result = FALSE;
    Handle File = SystemOpenFile(
        SYS_ACCESS_READ | SYS_ACCESS_SHARE_READ,
        FLIPath
    );

    if (File != EMPTY_HANDLE_VALUE) {
        FLIHeader Header = {};
        u64 ReadSize = SystemReadStructFromFile(File, 0, &Header);

        Result = (
            ReadSize == sizeof(Header) &&
            Header.Magic == FLI_MAGIC_NUMBER &&
            Header.EncodingVersion == FLI_ENCODING_VERSION
        );
        SystemCloseFile(File);
    }

    return Result;
}

// NOTE(nc): every lane reads the headers of its part of the flights. an FLI
//         : of an old version is made again when it has a BIN.
INTERNAL void
CLICheckFLIHeaders(void)
{
    r1u64 Range = LaneRange(CLI_SHARED->FlightsCount);

    for (u64 Index = Range.Min; Index < Range.Max; ++Index) {
        CLIFlight* Flight = CLI_SHARED->Flights[Index];

        if (
            !Flight->HasFLI ||
            Flight->IsFLIStale ||
            CLIFLIHeaderIsCurrent(Flight->FLIPath)
        ) {
            continue;
        }

        if (Flight->BINPath.Size) {
            Flight->IsFLIStale = TRUE;
        } else {
            Flight->HasFailed = TRUE;
            AtomicIncFetchU64(&CLI_SHARED->FailCount, MEM_ORDER_SEQ_CST);
            PrintErr(
                "%S is not an FLI of this version and has no BIN\n",
                PRINT_STR(Flight->FLIPath)
            );
        }
    }
}

INTERNAL FLIFile*
CLIFileOpen(Arena* MemPool, Str8 Path)
{
    FLIFile* Result = NULL;
    FileProperties Props = SystemGetFileProperties(Path);
    MappedFile Mapped = {};
    Str8 Data = {};

    if (Props.Size > MB(100)) {
        Mapped = MapFileContents(
            SYS_ACCESS_READ | SYS_ACCESS_SHARE_READ,
            Path
        );
        Data = Mapped.Data;
    }

    if (!Data.Size && Props.Size)
        Data = ReadFileContents(MemPool, Path);

    if (Data.Size) {
        Result = ArenaPushArrayZero(MemPool, FLIFile, 1);
        Result->Path = Path;
        Result->Data = Data;
        Result->Mapped = Mapped;
    }

    return Result;
}

// NOTE(nc): all the lanes do one flight at a time. the bake has one shared
//         : state, so two flights are never in it together.
INTERNAL void
CLIConvertFlights(Arena* MemPool)
{
    if (
        !LaneIndex() &&
        CLI_SHARED->FLIOutputPath.Size &&
        !SystemDirExists(CLI_SHARED->FLIOutputPath)
    ) {
        SystemCreateDirectory(CLI_SHARED->FLIOutputPath);
    }

    for (u64 Index = 0; Index < CLI_SHARED->FlightsCount; ++Index) {
        CLIFlight* Flight = CLI_SHARED->Flights[Index];

        if (!Flight->IsFLIStale)
            continue;

        TempArena Scratch = GetScratch(&MemPool, 1);
        u64 Position = ArenaGetPosition(MemPool);
        FLIFile* BINFile = NULL;

        if (!LaneIndex()) {
            PrintOut("converting %S\n", PRINT_STR(Flight->BINPath));
            BINFile = CLIFileOpen(MemPool, Flight->BINPath);

            if (BINFile)
                BINFile->Format = FLI_FILE_FORMAT_KIND_BIN;
        }

        LaneSyncU64(&BINFile, 0);

        if (BINFile) {
            FLIBakeParams BakeParams = {};
            B2FConvertParams ConvertParams = {};

            ConvertParams.InputBINName = BINFile->Path;
            ConvertParams.InputBINData = BINFile->Data;
            BakeParams = B2FConvert(MemPool, &ConvertParams);
            LaneSync();

            FLIBakeResults BakeResults = {};

            BakeResults = FLIBake(MemPool, &BakeParams);
            LaneSync();

            FLISerialisedSectionBundle Bundle = {};

            if (!LaneIndex()) {
                Bundle = FLISerialisedSectionBundleFromBakeResults(
                    MemPool,
                    &BakeResults
                );
            }

            LaneSync();

            if (CLI_SHARED->DoCompress)
                Bundle = FLICompress(MemPool, &Bundle);

            LaneSync();

            if (!LaneIndex()) {
                Str8 TempPath = ArenaPushStrFmt(
                    Scratch.MemPool,
                    "%S.tmp",
                    PRINT_STR(Flight->FLIPath)
                );
                b32 IsWritten = FLIWriteSectionBundle(TempPath, &Bundle);

                if (IsWritten)
                    IsWritten = SystemMoveFile(Flight->FLIPath, TempPath);

                if (IsWritten) {
                    FileProperties Props = SystemGetFileProperties(
                        Flight->FLIPath
                    );

                    Flight->HasFLI = TRUE;
                    Flight->FLISize = Props.Size;
                    Flight->FLITime = Props.Modified;
                    ++CLI_SHARED->ConvertedCount;
                } else {
                    SystemDeleteFile(TempPath);
                    Flight->HasFailed = TRUE;
                    ++CLI_SHARED->FailCount;
                    PrintErr(
                        "failed to write %S\n",
                        PRINT_STR(Flight->FLIPath)
                    );
                }

                UnmapFileContents(BINFile->Mapped);
            }

            LaneSync();
        } else if (!LaneIndex()) {
            Flight->HasFailed = TRUE;
            ++CLI_SHARED->FailCount;
            PrintErr("failed to read %S\n", PRINT_STR(Flight->BINPath));
        }

        ArenaPopTo(MemPool, Position);
        ReleaseScratch(Scratch);
    }
}

// NOTE(nc): every lane maps its part of the flights, as the load of the
//         : app does. the fixed sections are not packed, so a flight that
//         : is mapped is ready for the schema.
INTERNAL void
CLIOpenFlights(void)
{
    r1u64 Range = LaneRange(CLI_SHARED->FlightsCount);

    for (u64 Index = Range.Min; Index < Range.Max; ++Index) {
        CLIFlight* Flight = CLI_SHARED->Flights[Index];

        if (Flight->HasFailed || !Flight->HasFLI)
            continue;

        Flight->Mapped = MapFileContents(
            SYS_ACCESS_READ | SYS_ACCESS_SHARE_READ,
            Flight->FLIPath
        );

        FLIParseStatus Status = FLIParse(
            Flight->Mapped.Data.Str,
            Flight->Mapped.Data.Size,
            &Flight->FLI
        );

        if (Status == FLI_PARSE_STATUS_SUCCESS) {
            Flight->Key.U64[0] = Hash(Flight->FLIPath);
            Flight->Key.U64[1] = Index + 1;
            Flight->IsOpen = TRUE;
        } else {
            Flight->HasFailed = TRUE;
            AtomicIncFetchU64(&CLI_SHARED->FailCount, MEM_ORDER_SEQ_CST);
            PrintErr("failed to open %S\n", PRINT_STR(Flight->FLIPath));
        }
    }
}

// NOTE(nc): a name that one of the names before it is the same as has its
//         : count after it, so no two files of an FLV have one name. the
//         : case is not looked at, since a file system may not. the last
//         : name is done first, so the names before it are as they were
//         : made. a name with no size is not a file.
INTERNAL void
CLINamesMakeUnique(Arena* MemPool, Str8* Names, u32 Count)
{
    for (u32 Index = Count; Index--; ) {
        u32 Same = 1;

        if (!Names[Index].Size)
            continue;

        for (u32 Prev = 0; Prev < Index; ++Prev) {
            Same += !!StrMatch(
                Names[Prev],
                Names[Index],
                STR_MATCH_ALL_CASES
            );
        }

        if (Same > 1) {
            Names[Index] = ArenaPushStrFmt(
                MemPool,
                "%S_%u",
                PRINT_STR(Names[Index]),
                Same
            );
        }
    }
}

// NOTE(nc): the emits of one directive are next to each other, with one
//         : kind and one group. the result is the index after the last.
INTERNAL u32
CLIDirectiveTail(FLVProgram const* P, u32 Head)
{
    u32 Result = Head + 1;

    while (
        Result < P->EmitCount &&
        P->Emits[Result].DisplayKind == P->Emits[Head].DisplayKind &&
        P->Emits[Result].Group == P->Emits[Head].Group
    ) {
        ++Result;
    }

    return Result;
}

INTERNAL b32
CLIDirectiveHasFile(FLVProgram const* P, u32 Head)
{
    b32 Result = (P->Emits[Head].DisplayKind != TOKEN_KIND_WRITE);

    return Result;
}

INTERNAL Str8
CLIFileNameFromLabel(Arena* MemPool, Str8 Label)
{
    Str8 Result = ArenaPushStrCpy(
        MemPool,
        StrPrefix(Label, MIN(Label.Size, 48))
    );

    for (u64 Index = 0; Index < Result.Size; ++Index) {
        u8 Byte = Result.Str[Index];

        if (!IsAlpha(Byte) && !IsDigit(Byte) && Byte != '_' && Byte != '-')
            Result.Str[Index] = '_';
    }

    return Result;
}

INTERNAL void
CLIScriptNames(Arena* MemPool, CLIScript* Script)
{
    FLVUnit const* Unit = Script->Unit;
    FLVLayoutNode const* Layout = Unit->Lowered.Layout;
    u32 ProgramCount = Unit->Lowered.ProgramCount;

    Script->ProgramNames = ArenaPushArrayZero(MemPool, Str8, ProgramCount);
    Script->DirectiveNames = ArenaPushArrayZero(
        MemPool,
        Str8*,
        ProgramCount
    );

    for (u32 Program = 0; Program < ProgramCount; ++Program) {
        Str8 Name = {};

        for (u32 Node = 0; Node < Unit->Lowered.LayoutCount; ++Node) {
            if (Layout[Node].AnalysisIndex != Program)
                continue;

            Name = Unit->LayoutNames[Node].Size
                ? Unit->LayoutNames[Node]
                : ArenaPushStrFmt(MemPool, "%u", Layout[Node].Ordinal);

            break;
        }

        if (!Name.Size)
            Name = ArenaPushStrFmt(MemPool, "%u", Program);

        Script->ProgramNames[Program] = CLIFileNameFromLabel(MemPool, Name);
    }

    CLINamesMakeUnique(MemPool, Script->ProgramNames, ProgramCount);

    for (u32 Program = 0; Program < ProgramCount; ++Program) {
        FLVProgram const* P = &Unit->Lowered.Program[Program];
        u32 Count = 0;
        u32 Ordinal = 0;

        for (
            u32 Head = 0;
            Head < P->EmitCount;
            Head = CLIDirectiveTail(P, Head)
        ) {
            ++Count;
        }

        Str8* Names = ArenaPushArrayZero(MemPool, Str8, Count);

        for (
            u32 Head = 0;
            Head < P->EmitCount;
            Head = CLIDirectiveTail(P, Head), ++Ordinal
        ) {
            u8 Kind = P->Emits[Head].DisplayKind;

            if (!CLIDirectiveHasFile(P, Head))
                continue;

            if (Kind == TOKEN_KIND_TABLE) {
                Names[Ordinal] = "table"_s8;
                continue;
            }

            Str8 Label = CLIFileNameFromLabel(
                MemPool,
                P->Strings[P->Emits[Head].LabelStringIndex]
            );

            Names[Ordinal] = ArenaPushStrFmt(
                MemPool,
                "%s%s%S",
                (Kind == TOKEN_KIND_FLAG)
                    ? "flag"
                    : (Kind == TOKEN_KIND_MAP)
                        ? "map"
                        : "graph",
                Label.Size ? "." : "",
                PRINT_STR(Label)
            );
        }

        CLINamesMakeUnique(MemPool, Names, Count);

        for (Ordinal = 0; Ordinal < Count; ++Ordinal) {
            if (!Names[Ordinal].Size)
                continue;

            Names[Ordinal] = ArenaPushStrFmt(
                MemPool,
                "%S.%S",
                PRINT_STR(Script->ProgramNames[Program]),
                PRINT_STR(Names[Ordinal])
            );
        }

        Script->DirectiveNames[Program] = Names;
    }
}



INTERNAL void
CLICompileScripts(void)
{
    TempArena Scratch = GetScratch(NULL, 0);
    FLIParsed** Flights = ArenaPushArray(
        Scratch.MemPool,
        FLIParsed*,
        CLI_SHARED->FlightsCount
    );
    u32 FlightsCount = 0;

    for (u64 Index = 0; Index < CLI_SHARED->FlightsCount; ++Index) {
        CLIFlight* Flight = CLI_SHARED->Flights[Index];

        if (Flight->IsOpen)
            Flights[FlightsCount++] = &Flight->FLI;
    }

    for (
        CLIScript* S = CLI_SHARED->HeadScript;
        S && FlightsCount;
        S = S->Next
    ) {
        S->Unit = FLVUnitFromFlights(
            S->Path,
            Flights,
            FlightsCount,
            CLI_SHARED->SearchPaths.Data,
            CLI_SHARED->SearchPaths.Count
        );

        if (!S->Unit) {
            ++CLI_SHARED->FailCount;
            PrintErr("failed to read %S\n", PRINT_STR(S->Path));
            continue;
        }

        for (Str8Node* N = S->Unit->Errors.Head; N; N = N->Next)
            PrintErr("%S\n", PRINT_STR(N->String));

        if (S->Unit->HasError) {
            ++CLI_SHARED->FailCount;
            PrintErr("%S has errors and is not run\n", PRINT_STR(S->Path));
        }

        // NOTE(nc): a result is as old as the newest file it is made from
        S->SourceTime = S->Time;

        for (u32 Index = 0; Index < S->Unit->ImportCount; ++Index) {
            FileProperties Props = SystemGetFileProperties(
                S->Unit->ImportPaths[Index]
            );

            S->SourceTime = MAX(S->SourceTime, Props.Modified);
        }

        if (!S->Unit->HasError) {
            CLI_SHARED->ProgramsCount += S->Unit->Lowered.ProgramCount;
            CLIScriptNames(CLI_SHARED->MemPool, S);
        }
    }

    ReleaseScratch(Scratch);
}



INTERNAL Str8
CLIDirectivePath(
    Arena* MemPool,
    CLIFlight* Flight,
    CLIScript* Script,
    u32 Program,
    FLVProgram const* P,
    u32 Head,
    u32 Ordinal
) {
    u8 Kind = P->Emits[Head].DisplayKind;
    Str8 Dir = CLI_SHARED->OutputPath;
    Str8 Ext = (
        Kind == TOKEN_KIND_MAP ||
        (Kind == TOKEN_KIND_GRAPH && !CLI_SHARED->IsGraphCSV)
    ) ? "png"_s8
      : "csv"_s8;

    if (!Dir.Size) {
        Dir = StrChopLastSlash(Flight->FLIPath);

        if (Dir.Size == Flight->FLIPath.Size)
            Dir = "."_s8;
    }

    Str8 Result = ArenaPushStrFmt(
        MemPool,
        "%S/%S.%S.%S.%S",
        PRINT_STR(Dir),
        PRINT_STR(StrChopLastDot(StrSkipLastSlash(Flight->FLIPath))),
        PRINT_STR(StrChopLastDot(StrSkipLastSlash(Script->Path))),
        PRINT_STR(Script->DirectiveNames[Program][Ordinal]),
        PRINT_STR(Ext)
    );

    return Result;
}

INTERNAL b32
CLIProgramHasWrites(FLVProgram const* P)
{
    b32 Result = FALSE;

    for (u32 Index = 0; Index < P->EmitCount; ++Index) {
        if (P->Emits[Index].DisplayKind == TOKEN_KIND_WRITE) {
            Result = TRUE;
            break;
        }
    }

    return Result;
}

// NOTE(nc): all the writes of a program go to one file, so it has the
//         : analysis in its name and no directive.
INTERNAL Str8
CLIWritesPath(
    Arena* MemPool,
    CLIFlight* Flight,
    CLIScript* Script,
    u32 Program
) {
    Str8 Dir = CLI_SHARED->OutputPath;

    if (!Dir.Size) {
        Dir = StrChopLastSlash(Flight->FLIPath);

        if (Dir.Size == Flight->FLIPath.Size)
            Dir = "."_s8;
    }

    Str8 Result = ArenaPushStrFmt(
        MemPool,
        "%S/%S.%S.%S.write.txt",
        PRINT_STR(Dir),
        PRINT_STR(StrChopLastDot(StrSkipLastSlash(Flight->FLIPath))),
        PRINT_STR(StrChopLastDot(StrSkipLastSlash(Script->Path))),
        PRINT_STR(Script->ProgramNames[Program])
    );

    return Result;
}

// NOTE(nc): a program is fresh when all of its files are there and are
//         : newer than the flight and the FLV they are made from.
INTERNAL b32
CLIProgramIsFresh(
    Arena* MemPool,
    CLIFlight* Flight,
    CLIScript* Script,
    u32 Program,
    FLVProgram const* P
) {
    b32 Result = !CLI_SHARED->IsForced;
    u64 Position = ArenaGetPosition(MemPool);
    WallClockTime SourceTime = MAX(Flight->FLITime, Script->SourceTime);
    u32 Ordinal = 0;

    for (
        u32 Head = 0;
        Result && Head < P->EmitCount;
        Head = CLIDirectiveTail(P, Head), ++Ordinal
    ) {
        if (!CLIDirectiveHasFile(P, Head))
            continue;

        FileProperties Props = SystemGetFileProperties(
            CLIDirectivePath(
                MemPool,
                Flight,
                Script,
                Program,
                P,
                Head,
                Ordinal
            )
        );

        Result = (Props.Modified > SourceTime);
    }

    if (Result && CLIProgramHasWrites(P)) {
        FileProperties Props = SystemGetFileProperties(
            CLIWritesPath(MemPool, Flight, Script, Program)
        );

        Result = (Props.Modified > SourceTime);
    }

    ArenaPopTo(MemPool, Position);

    return Result;
}

INTERNAL b32
CLIExportGraph(
    Arena* MemPool,
    FLAPExportWriter* Writer,
    Access* Acc,
    CLIFlight* Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 Head,
    u32 Tail
) {
    FLAPExportWrite(Writer, "curve,time,value\n"_s8);

    for (u32 Index = Head; Index < Tail; ++Index) {
        FLVRenderItem const* Item = &Items[Index];

        if (Item->IsMissing || Item->Kind != FLV_RENDER_KIND_CURVE)
            continue;

        FLVRenderCurve const* Curve = &Item->Curve;
        Str8 Label = P->Strings[P->Emits[Index].LabelStringIndex];
        b32 IsRef = (Curve->ValueColumn != FLV_COLUMN_NONE);
        FLVColumn Time = {};
        FLVColumn Value = {};

        FLVColumnInit(
            Acc,
            Flight->Key,
            FLI,
            Curve->TimeColumn,
            U64_MAX,
            &Time
        );

        if (IsRef) {
            FLVColumnInit(
                Acc,
                Flight->Key,
                FLI,
                Curve->ValueColumn,
                U64_MAX,
                &Value
            );
        }

        if (Time.IsMissing)
            continue;

        b32 IsInteger = (
            IsRef &&
            Value.Scale == 1.0 &&
            Value.Kind != FLI_SCALAR_KIND_F32 &&
            Value.Kind != FLI_SCALAR_KIND_F64
        );
        Str8 Field = FLAPStrFromCSVField(MemPool, Label);
        u64 SeriesPosition = 0;
        u64 ValueIndex = 0;

        // NOTE(nc): the ranges are gone through in order, so the place in
        //         : the series and the place in the values only go up
        for (u64 R = 0; R < Curve->RangesCount; ++R) {
            for (
                u64 Sample = Curve->Ranges[R].Min;
                Sample < Curve->Ranges[R].Max;
                ++Sample, ++SeriesPosition
            ) {
                if (!FLVSeriesBit(Curve->Mask, SeriesPosition))
                    continue;

                u64 TimeUSecs = FLVTimeAt(&Time, Sample);
                f64 V = IsRef
                    ? FLVColumnF64At(&Value, Sample)
                    : (f64) Curve->Values[ValueIndex];
                u8* Ptr = FLAPExportReserve(
                    Writer,
                    Field.Size + FLAP_EXPORT_ROW_SIZE
                );

                ++ValueIndex;
                MemCpy(Ptr, Field.Str, Field.Size);
                Ptr += Field.Size;
                *Ptr++ = ',';
                Ptr = FLAPExportPutTime(Ptr, TimeUSecs);
                *Ptr++ = ',';

                // NOTE(nc): a value that is not a number has an empty
                //         : field. FLAPExportPutF64 writes nothing for it.
                if (IsInteger && V == V)
                    Ptr = FLAPExportPutI64(Ptr, (i64) V);
                else
                    Ptr = FLAPExportPutF64(Ptr, V);

                *Ptr++ = '\n';
                FLAPExportCommit(Writer, Ptr);
            }
        }
    }

    return TRUE;
}

INTERNAL b32
CLIExportFlag(
    Arena* MemPool,
    FLAPExportWriter* Writer,
    FLVRenderItem const* Item
) {
    FLAPExportWrite(Writer, "start,end,duration\n"_s8);

    if (!Item->IsMissing && Item->Kind == FLV_RENDER_KIND_FLAG) {
        u64 RowPosition = ArenaGetPosition(MemPool);

        for (u64 Index = 0; Index < Item->Flag.Count; ++Index) {
            r1u64 Range = Item->Flag.Ranges[Index];
            u64 Duration = Range.Max - Range.Min;

            FLAPExportWrite(
                Writer,
                ArenaPushStrFmt(
                    MemPool,
                    "%llu.%06llu,%llu.%06llu,%llu.%06llu\n",
                    Range.Min / MILLION(1),
                    Range.Min % MILLION(1),
                    Range.Max / MILLION(1),
                    Range.Max % MILLION(1),
                    Duration / MILLION(1),
                    Duration % MILLION(1)
                )
            );
            ArenaPopTo(MemPool, RowPosition);
        }
    }

    return TRUE;
}

// NOTE(nc): the line of the write, as the view shows it. a write that is
//         : missing, or is in a branch that was not taken, has an empty
//         : file, so that its program is still fresh.
INTERNAL b32
CLIExportWrite(FLAPExportWriter* Writer, FLVRenderItem const* Item)
{
    if (!Item->IsMissing && Item->Kind == FLV_RENDER_KIND_TEXT) {
        FLAPExportWrite(Writer, Item->Text);
        FLAPExportWrite(Writer, "\n"_s8);
    }

    return TRUE;
}

// NOTE(nc): the table is written by the export of the app. a table that
//         : is missing has only its line of names.
INTERNAL b32
CLIExportTable(
    Arena* MemPool,
    FLAPExportWriter* Writer,
    Access* Acc,
    CLIFlight* Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 Head,
    u32 Tail
) {
    b32 Result = TRUE;

    if (Items[Head].IsMissing || Items[Head].Kind != FLV_RENDER_KIND_TABLE) {
        FLAPExportWrite(Writer, "time"_s8);

        for (u32 Index = Head; Index < Tail; ++Index) {
            FLAPExportWrite(Writer, ","_s8);
            FLAPExportCSVField(
                Writer,
                P->Strings[P->Emits[Index].LabelStringIndex]
            );
        }

        FLAPExportWrite(Writer, "\n"_s8);
    } else {
        FLAPTableParams Params = {};
        FLAPExportSource Source = {};

        Params.Acc = Acc;
        Params.FLI = FLI;
        Params.Program = P;
        Params.Items = Items;
        Params.Flight = Flight->Key;
        Params.HeadEmit = Head;
        Source.Table = &Params;
        Result = FLAP_EXPORT_FUNC_NAME(CSV)(MemPool, &Source, Writer);
    }

    return Result;
}

// NOTE(nc): the glyphs of the labels, made one time by the first lane
//         : before the lanes draw. the font is the main font of the app,
//         : from its bytes in the binary, or the file that was given.
//         : with no font the graphs are written with no text.
INTERNAL void
CLIGraphFontInit(void)
{
    FontProviderInit();

    // NOTE(nc): the provider keeps the pointer to the bytes, and they are
    //         : in the binary, so they are there for as long as the font
    FPHandle Handle = CLI_SHARED->GraphFontPath.Size
        ? OpenFont(CLI_SHARED->GraphFontPath)
        : FontOpen((Str8*) &APP_DEFAULT_MAIN_FONT_BYTES);

    if (Handle != EMPTY_FPHANDLE_VALUE) {
        CLI_SHARED->GraphFont = FLAPRasterFontFromHandle(
            CLI_SHARED->MemPool,
            Handle,
            FLAP_RASTER_FONT_SIZE
        );
        CloseFont(Handle);
    } else {
        PrintErr("the font was not opened, so the graphs have no text\n");
    }
}

// NOTE(nc): an FLV has a picture of its tab when the graphs are pictures
//         : and it has a layout.
INTERNAL b32
CLIScriptHasTab(CLIScript* Script)
{
    b32 Result = (
        !CLI_SHARED->IsGraphCSV &&
        Script->Unit &&
        Script->Unit->Lowered.LayoutCount
    );

    return Result;
}

// NOTE(nc): the picture of all the analyses of an FLV, so it has the
//         : flight and the FLV in its name and no program.
INTERNAL Str8
CLITabPath(Arena* MemPool, CLIFlight* Flight, CLIScript* Script)
{
    Str8 Dir = CLI_SHARED->OutputPath;

    if (!Dir.Size) {
        Dir = StrChopLastSlash(Flight->FLIPath);

        if (Dir.Size == Flight->FLIPath.Size)
            Dir = "."_s8;
    }

    Str8 Result = ArenaPushStrFmt(
        MemPool,
        "%S/%S.%S.tab.png",
        PRINT_STR(Dir),
        PRINT_STR(StrChopLastDot(StrSkipLastSlash(Flight->FLIPath))),
        PRINT_STR(StrChopLastDot(StrSkipLastSlash(Script->Path)))
    );

    return Result;
}

// NOTE(nc): an FLV with no picture of its tab has nothing to be stale
INTERNAL b32
CLITabIsFresh(Arena* MemPool, CLIFlight* Flight, CLIScript* Script)
{
    b32 Result = TRUE;

    if (CLIScriptHasTab(Script)) {
        u64 Position = ArenaGetPosition(MemPool);
        FileProperties Props = SystemGetFileProperties(
            CLITabPath(MemPool, Flight, Script)
        );

        Result = (
            !CLI_SHARED->IsForced &&
            Props.Modified > MAX(Flight->FLITime, Script->SourceTime)
        );
        ArenaPopTo(MemPool, Position);
    }

    return Result;
}

INTERNAL FLAPRasterOptions
CLIRasterOptions(void)
{
    FLAPRasterOptions Result = {};

    Result.Font = CLI_SHARED->GraphFont;
    Result.HasGrid = CLI_SHARED->HasGraphGrid;
    Result.HasFlags = CLI_SHARED->HasGraphFlags;
    Result.HasModes = CLI_SHARED->HasGraphModes;
    Result.HasTiles = CLI_SHARED->HasMapTiles;
    Result.TileRing = CLI_SHARED->TileRings[LaneIndex()];

    return Result;
}

INTERNAL b32
CLIExportTab(
    Arena* MemPool,
    u8* Chunk,
    FLAPRasterImage* Tab,
    Str8 FilePath
) {
    u64 Position = ArenaGetPosition(MemPool);
    FLAPExportWriter Writer = FLAPExportOpen(MemPool, FilePath, Chunk);
    FLAPExportSource Source = {};

    Source.Pixels = (u8*) Tab->Pixels;
    Source.Size = Vec((i32) Tab->Width, (i32) Tab->Height);

    b32 Result = FLAP_EXPORT_FUNC_NAME(PNG)(MemPool, &Source, &Writer);

    Result = FLAPExportClose(&Writer, Result);
    ArenaPopTo(MemPool, Position);

    return Result;
}
INTERNAL b32
CLIExportGraphImage(
    Arena* MemPool,
    FLAPExportWriter* Writer,
    FLAPRasterCanvas* Canvas,
    Access* Acc,
    CLIFlight* Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 Head,
    u32 Tail
) {
    FLAPExportSource Source = {};
    FLAPRasterOptions Options = CLIRasterOptions();
    b32 Result = FLAPRasterGraphImage(
        MemPool,
        &Options,
        Canvas,
        Acc,
        Flight->Key,
        FLI,
        P,
        Items,
        Head,
        Tail
    );

    Source.Pixels = (u8*) Canvas->Image.Pixels;
    Source.Size = Vec(
        (i32) Canvas->Image.Width,
        (i32) Canvas->Image.Height
    );
    Result = (
        FLAP_EXPORT_FUNC_NAME(PNG)(MemPool, &Source, Writer) &&
        Result
    );

    return Result;
}

// NOTE(nc): the lines of the writes of a program, in the order of the
//         : source. a write that is missing, or is in a branch that was
//         : not taken, has no line.
INTERNAL b32
CLIExportWrites(
    Arena* MemPool,
    u8* Chunk,
    FLVProgram const* P,
    FLVRenderItem const* Items,
    Str8 FilePath
) {
    u64 Position = ArenaGetPosition(MemPool);
    FLAPExportWriter Writer = FLAPExportOpen(MemPool, FilePath, Chunk);

    for (u32 Index = 0; Index < P->EmitCount; ++Index) {
        FLVRenderItem const* Item = &Items[Index];

        if (
            P->Emits[Index].DisplayKind != TOKEN_KIND_WRITE ||
            Item->IsMissing ||
            Item->Kind != FLV_RENDER_KIND_TEXT
        ) {
            continue;
        }

        FLAPExportWrite(&Writer, Item->Text);
        FLAPExportWrite(&Writer, "\n"_s8);
    }

    b32 Result = FLAPExportClose(&Writer, TRUE);

    ArenaPopTo(MemPool, Position);

    return Result;
}

INTERNAL b32
CLIExportDirective(
    Arena* MemPool,
    u8* Chunk,
    FLAPRasterCanvas* Canvas,
    Access* Acc,
    CLIFlight* Flight,
    FLIParsed* FLI,
    FLVProgram const* P,
    FLVRenderItem* Items,
    u32 Head,
    u32 Tail,
    Str8 FilePath
) {
    b32 Result = FALSE;
    u64 Position = ArenaGetPosition(MemPool);
    FLAPExportWriter Writer = FLAPExportOpen(MemPool, FilePath, Chunk);

    switch (P->Emits[Head].DisplayKind) {
        default: {} break;

        case TOKEN_KIND_GRAPH: {
            if (CLI_SHARED->IsGraphCSV) {
                Result = CLIExportGraph(
                    MemPool,
                    &Writer,
                    Acc,
                    Flight,
                    FLI,
                    P,
                    Items,
                    Head,
                    Tail
                );
            } else {
                Result = CLIExportGraphImage(
                    MemPool,
                    &Writer,
                    Canvas,
                    Acc,
                    Flight,
                    FLI,
                    P,
                    Items,
                    Head,
                    Tail
                );
            }
        } break;

        case TOKEN_KIND_MAP: {
            FLAPRasterOptions Options = CLIRasterOptions();
            FLAPRasterImage Image = FLAPRasterMapFromEmit(
                MemPool,
                &Options,
                Acc,
                Flight->Key,
                FLI,
                P,
                Items,
                Head,
                CLI_SHARED->GraphSize
            );
            FLAPExportSource Source = {};

            Source.Pixels = (u8*) Image.Pixels;
            Source.Size = Vec((i32) Image.Width, (i32) Image.Height);
            Result = FLAP_EXPORT_FUNC_NAME(PNG)(MemPool, &Source, &Writer);
        } break;

        case TOKEN_KIND_FLAG: {
            Result = CLIExportFlag(MemPool, &Writer, &Items[Head]);
        } break;

        case TOKEN_KIND_TABLE: {
            Result = CLIExportTable(
                MemPool,
                &Writer,
                Acc,
                Flight,
                FLI,
                P,
                Items,
                Head,
                Tail
            );
        } break;
    }

    Result = FLAPExportClose(&Writer, Result);
    ArenaPopTo(MemPool, Position);

    return Result;
}

INTERNAL void
CLIMarkSections(
    u64* Needed,
    FLIParsed* FLI,
    FLVBoundSlot const* Bound,
    u32 SlotsCount
) {
    for (u32 Index = 0; Index < SlotsCount; ++Index) {
        FLVBoundSlot const* Slot = &Bound[Index];
        u32 Indices[3] = {
            Slot->Column,
            Slot->TimeColumn,
            Slot->InstanceColumn
        };

        if (Slot->IsMissing)
            continue;

        for (u32 I = 0; I < ARRAY_COUNT(Indices); ++I) {
            if (Indices[I] == FLV_COLUMN_NONE)
                continue;

            u64 Section = FLIElementFromNameIndex(
                FLI,
                Columns,
                COLUMNS,
                Indices[I]
            )->SectionIndex;

            if (Section < FLI->SectionsCount)
                Needed[Section >> 6] |= 1ULL << (Section & 63);
        }
    }
}

// NOTE(nc): the flight as it is mapped, with the packed sections that are
//         : needed unpacked into the arena. a section that is not packed
//         : is read from the map, and a packed section that is not needed
//         : has no data.
INTERNAL FLIParsed
CLIFlightUnpack(Arena* MemPool, CLIFlight* Flight, u64 const* Needed)
{
    FLIParsed* Src = &Flight->FLI;
    FLIParsed Result = *Src;

    Result.Unpacked = ArenaPushArrayZero(MemPool, u8*, Src->SectionsCount);

    for (u64 Index = 0; Index < Src->SectionsCount; ++Index) {
        FLISection* S = &Src->Sections[Index];

        if (
            !FLVMaskBit(Needed, Index) ||
            S->Encoding != FLI_SECTION_ENCODING_LZB ||
            !S->EncodedSize
        ) {
            continue;
        }

        u8* Data = (u8*) ArenaPushSize(MemPool, S->UnpackedSize, 8, FALSE);

        rr_lzb_simple_decode(
            Src->RawData + S->Offset,
            S->EncodedSize,
            Data,
            S->UnpackedSize
        );
        Result.Unpacked[Index] = Data;
    }

    return Result;
}

INTERNAL void
CLIRunFlights(Arena* MemPool)
{
    if (!LaneIndex()) {
        CLI_SHARED->RunTasks = ArenaPushArray(
            CLI_SHARED->MemPool,
            CLIRunTask,
            CLI_SHARED->FlightsCount * CLI_SHARED->ScriptsCount
        );

        for (u64 Index = 0; Index < CLI_SHARED->FlightsCount; ++Index) {
            CLIFlight* Flight = CLI_SHARED->Flights[Index];

            if (!Flight->IsOpen)
                continue;

            for (CLIScript* S = CLI_SHARED->HeadScript; S; S = S->Next) {
                if (!S->Unit || S->Unit->HasError)
                    continue;

                CLIRunTask* Task = &CLI_SHARED->RunTasks[
                    CLI_SHARED->RunTasksCount++
                ];

                Task->Flight = Flight;
                Task->Script = S;
                Task->FlightIndex = Index;
            }
        }
    }

    LaneSync();

    // NOTE(nc): the run has its own arena, as it has in the app. the
    //         : results go to the arena of the lane.
    Arena* RunMemPool = ArenaAlloc();
    u8* Chunk = ArenaPushArray(MemPool, u8, FLAP_EXPORT_CHUNK_SIZE);
    FLAPRasterCanvas Canvas = {};
    FLAPRasterImage Tab = {};
    FLAPRasterOptions Options = CLIRasterOptions();

    if (!CLI_SHARED->IsGraphCSV) {
        Canvas = FLAPRasterCanvasAlloc(
            MemPool,
            (u32) CLI_SHARED->GraphSize.X,
            (u32) CLI_SHARED->GraphSize.Y
        );
        Tab = FLAPRasterImageAlloc(
            MemPool,
            (u32) CLI_SHARED->TabSize.X,
            (u32) CLI_SHARED->TabSize.Y
        );
    }

    for (;;) {
        u64 TaskIndex = AtomicIncFetchU64(
            &CLI_SHARED->RunTakeCounter,
            MEM_ORDER_SEQ_CST
        ) - 1;

        if (TaskIndex >= CLI_SHARED->RunTasksCount)
            break;

        CLIRunTask* Task = &CLI_SHARED->RunTasks[TaskIndex];
        CLIFlight* Flight = Task->Flight;
        CLIScript* S = Task->Script;
        FLVUnit* Unit = S->Unit;
        u32 ProgramCount = Unit->Lowered.ProgramCount;
        u64 TaskPosition = ArenaGetPosition(MemPool);
        b32* IsFresh = ArenaPushArrayZero(MemPool, b32, ProgramCount);
        u64 FreshCount = 0;

        // NOTE(nc): the picture of the tab is made from all the programs
        //         : of its FLV, so when it is stale none of them is fresh.
        b32 IsTabStale = !CLITabIsFresh(MemPool, Flight, S);

        for (u32 Program = 0; Program < ProgramCount; ++Program) {
            IsFresh[Program] = !IsTabStale && CLIProgramIsFresh(
                MemPool,
                Flight,
                S,
                Program,
                &Unit->Lowered.Program[Program]
            );
            FreshCount += !!IsFresh[Program];
        }

        AtomicAddFetchU64(
            &CLI_SHARED->FreshCount,
            FreshCount,
            MEM_ORDER_SEQ_CST
        );

        if (FreshCount == ProgramCount) {
            ArenaPopTo(MemPool, TaskPosition);
            continue;
        }

        // NOTE(nc): the slots are bound on the flight as it is mapped. the
        //         : columns they name are the sections to unpack.
        u64* Needed = ArenaPushArrayZero(
            MemPool,
            u64,
            FLVSeriesWordCount(Flight->FLI.SectionsCount)
        );

        for (
            u64 Section = 0;
            Section < MIN(FLI_SECTION_KIND_COUNT, Flight->FLI.SectionsCount);
            ++Section
        ) {
            Needed[Section >> 6] |= 1ULL << (Section & 63);
        }

        FLVBoundSlot* Bound = FLVBindSlots(
            MemPool,
            &Flight->FLI,
            Unit->Slots,
            Unit->SlotNames,
            Unit->SlotsCount
        );

        CLIMarkSections(Needed, &Flight->FLI, Bound, Unit->SlotsCount);

        Str8 const* MapTables[2] = {
            FLAP_MAP_SOURCE_TABLE,
            FLAP_MAP_MISSION_TABLE
        };
        u64 MapTableCounts[2] = {
            ARRAY_COUNT(FLAP_MAP_SOURCE_TABLE),
            ARRAY_COUNT(FLAP_MAP_MISSION_TABLE)
        };
        Str8 MapFields[] = {
            "N"_s8,
            "E"_s8,
            "CNum"_s8,
            "CId"_s8,
            "Lat"_s8,
            "Lng"_s8
        };
        b32 HasMap = FALSE;

        for (u32 Program = 0; Program < ProgramCount; ++Program) {
            FLVProgram const* P = &Unit->Lowered.Program[Program];

            for (u32 Index = 0; Index < P->EmitCount; ++Index) {
                HasMap |= (
                    !IsFresh[Program] &&
                    P->Emits[Index].DisplayKind == TOKEN_KIND_MAP
                );
            }
        }

        for (u32 Table = 0; HasMap && Table < 2; ++Table) {
            for (u64 Name = 0; Name < MapTableCounts[Table]; ++Name) {
                for (u32 Field = 0; Field < ARRAY_COUNT(MapFields); ++Field) {
                    FLVBoundSlot Slot = {};

                    Slot.Column = FLIColumnIndexFromNames(
                        &Flight->FLI,
                        MapTables[Table][Name],
                        MapFields[Field]
                    );

                    if (!Slot.Column)
                        continue;

                    Slot.TimeColumn = FLIElementFromNameIndex(
                        &Flight->FLI,
                        MessageTypes,
                        MESSAGE_TYPES,
                        FLIElementFromNameIndex(
                            &Flight->FLI,
                            Columns,
                            COLUMNS,
                            Slot.Column
                        )->MessageTypeIndex
                    )->TimeColumn;
                    Slot.InstanceColumn = FLV_COLUMN_NONE;
                    CLIMarkSections(Needed, &Flight->FLI, &Slot, 1);
                }
            }
        }

        FLIParsed FLI = CLIFlightUnpack(MemPool, Flight, Needed);
        b32 IsTabReady = TRUE;
        r2i32* TabRects = NULL;

        if (IsTabStale) {
            TabRects = FLAPRasterTabRects(
                MemPool,
                Unit,
                0,
                Vec((i32) Tab.Width, (i32) Tab.Height)
            );
            FLAPRasterFill(
                &Tab,
                Rng(0, 0, (i32) Tab.Width, (i32) Tab.Height),
                FLAPRasterPixelFromColour(FLAP_RASTER_COLOUR_PLOT)
            );
        }

        for (u32 Program = 0; Program < ProgramCount; ++Program) {
            if (IsFresh[Program])
                continue;

            u64 Position = ArenaGetPosition(MemPool);
            Access* Acc = AccessOpen();
            FLVProgram const* P = &Unit->Lowered.Program[Program];
            FLVLane Lane = {};
            u32 Ordinal = 0;

            FLVLaneInit(
                &Lane,
                Acc,
                RunMemPool,
                MemPool,
                P,
                Flight->Key,
                &FLI,
                Bound,
                Unit->SlotsCount,
                (u32) Task->FlightIndex,
                U64_MAX
            );
            FLVLaneRun(&Lane);
            FLVResultTimeRanges(
                Acc,
                Flight->Key,
                &FLI,
                Lane.Items,
                P->EmitCount
            );

            for (u32 Head = 0; Head < P->EmitCount; ++Ordinal) {
                u32 Tail = CLIDirectiveTail(P, Head);

                if (!CLIDirectiveHasFile(P, Head)) {
                    Head = Tail;
                    continue;
                }

                Str8 Path = CLIDirectivePath(
                    MemPool,
                    Flight,
                    S,
                    Program,
                    P,
                    Head,
                    Ordinal
                );
                b32 IsWritten = CLIExportDirective(
                    MemPool,
                    Chunk,
                    &Canvas,
                    Acc,
                    Flight,
                    &FLI,
                    P,
                    Lane.Items,
                    Head,
                    Tail,
                    Path
                );

                if (IsWritten) {
                    AtomicIncFetchU64(
                        &CLI_SHARED->ExportedCount,
                        MEM_ORDER_SEQ_CST
                    );
                } else {
                    AtomicIncFetchU64(
                        &CLI_SHARED->FailCount,
                        MEM_ORDER_SEQ_CST
                    );
                    PrintErr("failed to write %S\n", PRINT_STR(Path));
                }

                Head = Tail;
            }

            if (CLIProgramHasWrites(P)) {
                Str8 Path = CLIWritesPath(MemPool, Flight, S, Program);
                b32 IsWritten = CLIExportWrites(
                    MemPool,
                    Chunk,
                    P,
                    Lane.Items,
                    Path
                );

                if (IsWritten) {
                    AtomicIncFetchU64(
                        &CLI_SHARED->ExportedCount,
                        MEM_ORDER_SEQ_CST
                    );
                } else {
                    AtomicIncFetchU64(
                        &CLI_SHARED->FailCount,
                        MEM_ORDER_SEQ_CST
                    );
                    PrintErr("failed to write %S\n", PRINT_STR(Path));
                }
            }

            for (
                u32 Node = 0;
                IsTabStale && Node < Unit->Lowered.LayoutCount;
                ++Node
            ) {
                if (Unit->Lowered.Layout[Node].AnalysisIndex != Program)
                    continue;

                IsTabReady &= FLAPRasterTabAnalysis(
                    MemPool,
                    &Options,
                    &Tab,
                    Acc,
                    Flight->Key,
                    &FLI,
                    Unit,
                    Node,
                    Lane.Items,
                    TabRects[Node]
                );
            }

            AccessClose(Acc);
            ArenaPopTo(MemPool, Position);
            ArenaClear(RunMemPool);
        }

        if (IsTabStale) {
            Str8 Path = CLITabPath(MemPool, Flight, S);
            b32 IsWritten = (
                IsTabReady &&
                CLIExportTab(MemPool, Chunk, &Tab, Path)
            );

            if (IsWritten) {
                AtomicIncFetchU64(
                    &CLI_SHARED->ExportedCount,
                    MEM_ORDER_SEQ_CST
                );
            } else {
                AtomicIncFetchU64(
                    &CLI_SHARED->FailCount,
                    MEM_ORDER_SEQ_CST
                );
                PrintErr("failed to write %S\n", PRINT_STR(Path));
            }
        }

        ArenaPopTo(MemPool, TaskPosition);
    }

    ArenaRelease(RunMemPool);
}

void
CLIThreadEntryPoint(void* __Params)
{
    CLIThreadParams* Params = (CLIThreadParams*) __Params;
    CommandLine* CLI = Params->CLI;
    LaneContext LaneCtx = Params->LaneCtx;

    ThreadSetName("[CLI_%llu]", LaneCtx.Index);
    SetLaneContext(LaneCtx);

    Arena* MemPool = ArenaAlloc();

    if (!LaneIndex())
        CLIGather(CLI);

    LaneSync();
    CLICheckFLIHeaders();
    LaneSync();

    if (!LaneIndex())
        CLIPrintGathered();

    LaneSync();

    if (!CLI_SHARED->IsDryRun)
        CLIConvertFlights(MemPool);

    LaneSync();

    if (!CLI_SHARED->IsDryRun && CLI_SHARED->ScriptsCount) {
        CLIOpenFlights();
        LaneSync();

        if (!LaneIndex()) {
            CLICompileScripts();
            CLIGraphFontInit();

            if (
                CLI_SHARED->OutputPath.Size &&
                !SystemDirExists(CLI_SHARED->OutputPath)
            ) {
                SystemCreateDirectory(CLI_SHARED->OutputPath);
            }
        }

        LaneSync();
        CLIRunFlights(MemPool);
        LaneSync();
    }

    if (!LaneIndex()) {
        PrintOut(
            "%llu converted, %llu files written, %llu programs fresh, %llu failed\n",
            CLI_SHARED->ConvertedCount,
            CLI_SHARED->ExportedCount,
            CLI_SHARED->FreshCount,
            CLI_SHARED->FailCount
        );
    }

    ArenaRelease(MemPool);
}

void
CLIEntryPoint(CommandLine* CLI)
{
    if (!CLI->Inputs.Count) {
        PrintErr(
            "FLAP CLI tool\n"
            "-------------------------------------------------------------------------------\n\n"_s8
            "USAGE\n"
            "-------------------------------------------------------------------------------\n"_s8
            "flap_cli [options] <files and folders>\n\n"
            "-------------------------------------------------------------------------------\n"_s8
            "ARGUMENTS\n\n"
            "--out:<dir>         Where the results go. They go next to the\n"
            "                    flight when this is not given.\n\n"
            "--fli_out:<dir>     Where the FLI of a BIN goes. It goes next to\n"
            "                    the BIN when this is not given.\n\n"
            "--recursive         Folders inside the given folders are read.\n\n"
            "--force             All the work is done again.\n\n"
            "--dry_run           Lists what was found and stops.\n\n"
            "--thread_count:<n>  The number of worker threads.\n\n"_s8
            "--no_compress       The FLI files are written with no compression.\n\n"
            "--import:<dir>      A folder that FLV imports are looked for in.\n\n"
            "--graph_width:<n>   The width of a graph or map image, in pixels.\n\n"
            "--graph_height:<n>  The height of a graph or map image, in pixels.\n\n"
            "--tab_width:<n>     The width of the image of all the\n"
            "                    analyses of an FLV, in pixels.\n\n"
            "--tab_height:<n>    The height of that image, in pixels. It is\n"
            "                    not written with --graph_csv.\n\n"
            "--graph_csv         A graph is written as CSV and not as PNG.\n\n"
            "--no_map_tiles      A map image has no satellite tiles, and\n"
            "                    none are downloaded.\n\n"
            "--graph_grid        A graph image has a line at each tick.\n\n"
            "--graph_font:<file> The font of the text of a graph image. It\n"
            "                    is the font of the app when this is not given.\n\n"
            "--graph_modes       A graph image has the flight modes as a\n"
            "                    tint of its plot.\n\n"
            "--graph_flags       A graph image has the flags of its program\n"
            "                    as colours on its time scale.\n"
        );

        return;
    }

    TempArena Scratch = GetScratch(NULL, 0);
    Arena* MemPool = ArenaAlloc();
    u64 ThreadsCount = GetSystemProperties()->LogicalProcessorCount;
    Str8 ThreadsCountRaw = CommandLineString(CLI, "thread_count"_s8);

    if (ThreadsCountRaw.Size) {
        u64 ThreadsCountFromCLI = U64FromStr(ThreadsCountRaw);

        if (ThreadsCountFromCLI)
            ThreadsCount = ThreadsCountFromCLI;
    }

    CLI_SHARED = ArenaPushArrayZero(MemPool, CLIShared, 1);
    CLI_SHARED->MemPool = MemPool;
    CLI_SHARED->FlightSlots = ArenaPushArrayZero(
        MemPool,
        CLIFlight*,
        CLI_FLIGHT_SLOTS_COUNT
    );

    Str8 OutputPath = CommandLineString(CLI, "out"_s8);
    Str8 FLIOutputPath = CommandLineString(CLI, "fli_out"_s8);
    Str8List SearchPaths = CommandLineStrings(CLI, "import"_s8);

    if (OutputPath.Size) {
        CLI_SHARED->OutputPath = PathNormalisedFromStr(
            MemPool,
            OutputPath
        );
    }

    if (FLIOutputPath.Size) {
        CLI_SHARED->FLIOutputPath = PathNormalisedFromStr(
            MemPool,
            FLIOutputPath
        );
    }

    CLI_SHARED->SearchPaths = StrArrayFromList(MemPool, &SearchPaths);
    CLI_SHARED->IsRecursive = CommandLineHasFlag(CLI, "recursive"_s8);
    CLI_SHARED->IsForced = CommandLineHasFlag(CLI, "force"_s8);
    CLI_SHARED->IsDryRun = CommandLineHasFlag(CLI, "dry_run"_s8);
    CLI_SHARED->DoCompress = !CommandLineHasFlag(CLI, "no_compress"_s8);
    CLI_SHARED->IsGraphCSV = CommandLineHasFlag(CLI, "graph_csv"_s8);
    CLI_SHARED->HasGraphGrid = CommandLineHasFlag(CLI, "graph_grid"_s8);
    CLI_SHARED->HasGraphModes = CommandLineHasFlag(CLI, "graph_modes"_s8);
    CLI_SHARED->HasGraphFlags = CommandLineHasFlag(CLI, "graph_flags"_s8);
    CLI_SHARED->HasMapTiles = !CommandLineHasFlag(CLI, "no_map_tiles"_s8);
    CLI_SHARED->TileRings = ArenaPushArrayZero(
        MemPool,
        SafeByteRing*,
        ThreadsCount
    );

    for (
        u64 Index = 0;
        CLI_SHARED->HasMapTiles && Index < ThreadsCount;
        ++Index
    ) {
        CLI_SHARED->TileRings[Index] = SafeByteRingAlloc(
            MemPool,
            FLAP_MAP_FETCH_RING_SIZE
        );
    }
    CLI_SHARED->GraphFontPath = CommandLineString(CLI, "graph_font"_s8);
    CLI_SHARED->GraphSize = Vec(
        (i32) FLAP_RASTER_GRAPH_WIDTH,
        (i32) FLAP_RASTER_GRAPH_HEIGHT
    );

    Str8 GraphWidthRaw = CommandLineString(CLI, "graph_width"_s8);
    Str8 GraphHeightRaw = CommandLineString(CLI, "graph_height"_s8);

    if (GraphWidthRaw.Size) {
        CLI_SHARED->GraphSize.X = (i32) CLAMP(
            (u64) CLI_GRAPH_SIZE_MIN,
            U64FromStr(GraphWidthRaw),
            (u64) CLI_GRAPH_SIZE_MAX
        );
    }

    if (GraphHeightRaw.Size) {
        CLI_SHARED->GraphSize.Y = (i32) CLAMP(
            (u64) CLI_GRAPH_SIZE_MIN,
            U64FromStr(GraphHeightRaw),
            (u64) CLI_GRAPH_SIZE_MAX
        );
    }

    CLI_SHARED->TabSize = Vec(
        (i32) FLAP_RASTER_TAB_WIDTH,
        (i32) FLAP_RASTER_TAB_HEIGHT
    );

    Str8 TabWidthRaw = CommandLineString(CLI, "tab_width"_s8);
    Str8 TabHeightRaw = CommandLineString(CLI, "tab_height"_s8);

    if (TabWidthRaw.Size) {
        CLI_SHARED->TabSize.X = (i32) CLAMP(
            (u64) CLI_GRAPH_SIZE_MIN,
            U64FromStr(TabWidthRaw),
            (u64) CLI_GRAPH_SIZE_MAX
        );
    }

    if (TabHeightRaw.Size) {
        CLI_SHARED->TabSize.Y = (i32) CLAMP(
            (u64) CLI_GRAPH_SIZE_MIN,
            U64FromStr(TabHeightRaw),
            (u64) CLI_GRAPH_SIZE_MAX
        );
    }

    Handle* Threads = ArenaPushArrayZero(
        Scratch.MemPool,
        Handle,
        ThreadsCount
    );
    CLIThreadParams* ThreadsParams = ArenaPushArrayZero(
        Scratch.MemPool,
        CLIThreadParams,
        ThreadsCount
    );
    Handle Barrier = BarrierAlloc(ThreadsCount);
    u64 BroadcastValue = 0;

    for (u64 Index = 0; Index < ThreadsCount; ++Index) {
        ThreadsParams[Index].CLI = CLI;
        ThreadsParams[Index].LaneCtx.Index = Index;
        ThreadsParams[Index].LaneCtx.Count = ThreadsCount;
        ThreadsParams[Index].LaneCtx.Barrier = Barrier;
        ThreadsParams[Index].LaneCtx.BroadcastMemory = &BroadcastValue;
        Threads[Index] = ThreadLaunch(
            CLIThreadEntryPoint,
            &ThreadsParams[Index]
        );
    }

    for (u64 Index = 0; Index < ThreadsCount; ++Index)
        ThreadJoin(Threads[Index], U64_MAX);

    ReleaseScratch(Scratch);
}
