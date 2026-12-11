#include "nc_text.h"
#include "nc_arena.h"
#include "nc_memory.h"
#include "nc_atomics.h"

#include "flv_symbol_table.h"
#include "flv_lexer.h"
#include "flv_compiler.h"

TEXTScopeNode        __EMPTY_TEXT_SCOPE_NODE_VALUE;
TEXTScopeNode* const EMPTY_TEXT_SCOPE_NODE_VALUE              = &__EMPTY_TEXT_SCOPE_NODE_VALUE;
r1u64                __EMPTY_TEXT_TEXT_INFO_LINE_RANGE_VALUE;
r1u64* const         EMPTY_TEXT_TEXT_INFO_LINE_RANGE_VALUE    = &__EMPTY_TEXT_TEXT_INFO_LINE_RANGE_VALUE;
TEXTTextInfo         __EMPTY_TEXT_TEXT_INFO_VALUE;
TEXTTextInfo* const  EMPTY_TEXT_TEXT_INFO_VALUE               = &__EMPTY_TEXT_TEXT_INFO_VALUE;

void 
TextInit(void)
{
    EMPTY_TEXT_TEXT_INFO_VALUE->LinesCount = 1;
    EMPTY_TEXT_TEXT_INFO_VALUE->LinesRanges = EMPTY_TEXT_TEXT_INFO_LINE_RANGE_VALUE;
    EMPTY_TEXT_TEXT_INFO_VALUE->LinesMaxSize = 0,
    EMPTY_TEXT_TEXT_INFO_VALUE->LineEndKind = TEXT_LINE_END_KIND_NULL;
}

void 
ListPush(
    Arena* MemPool, 
    TEXTPatchList* List, 
    r1u64 Range, 
    Str8 Replacement
) {
    TEXTPatchNode* Node = ArenaPushArrayZero(
        MemPool,
        TEXTPatchNode,
        1
    );

    Node->V.Range = Range;
    Node->V.Replacement = Replacement;
    DLL_PUSH_BACK(List->Head, List->Tail, Node);
    ++List->Count;
}

void 
MapPush(
    Arena* MemPool, 
    TEXTLineMap* Map, 
    r1u64 NumberRange, 
    r1u64* Ranges, 
    i64 Delta
) {
    TEXTLineMapRangeNode* Node = ArenaPushArrayZero(
        MemPool,
        TEXTLineMapRangeNode,
        1
    );

    Node->NumberRange = NumberRange;
    Node->Ranges = Ranges;
    Node->Delta = Delta;
    SLL_QUEUE_PUSH(Map->HeadRange, Map->TailRange, Node);
    Map->TotalLineCount += Length(NumberRange);
}

u64 
TEXTLineNumberFromOffset(TEXTLineMap* Map, u64 Offset)
{
    u64 Result = 0;
    u64 ResultMin = 0;

    for (
        TEXTLineMapRangeNode* Node = Map->HeadRange;
        Node;
        Node = Node->Next
    ) {
        u64 Count = Length(Node->NumberRange);

        if (
            !Count ||
            (u64) (
                (i64) Node->Ranges[0].Min + Node->Delta
            ) > Offset
        ) {
            continue;
        }

        u64 Low = 0;
        u64 High = Count;

        for ( ; High - Low > 1; ) {
            u64 Mid = Low + (High - Low) / 2;

            if ((u64) ((i64) Node->Ranges[Mid].Min + Node->Delta) <= Offset)
                Low = Mid;
            else
                High = Mid;
        }

        u64 Min = (u64) (
            (i64) Node->Ranges[Low].Min + Node->Delta
        );

        if (!Result || Min >= ResultMin) {
            Result = Node->NumberRange.Min + Low;
            ResultMin = Min;
        }
    }

    return Result;
}

r1u64 
TEXTRangeFromLineNumber(TEXTLineMap* Map, u64 Number)
{
    r1u64 Result = {};

    for (
        TEXTLineMapRangeNode* Node = Map->HeadRange;
        Node;
        Node = Node->Next
    ) {
        if (InRange(Node->NumberRange, Number)) {
            Result = Node->Ranges[Number - Node->NumberRange.Min];
            Result.Min = (u64) ((i64) Result.Min + Node->Delta);
            Result.Max = (u64) ((i64) Result.Max + Node->Delta);
        }
    }

    return Result;
}

void 
MapPush(
    Arena* MemPool, 
    TEXTTokenPointMap* Map, 
    r1u64 NumberRange, 
    TokenPoint* Points, 
    i64 Delta
) {
    TEXTTokenPointMapRangeNode* Node = ArenaPushArrayZero(
        MemPool,
        TEXTTokenPointMapRangeNode,
        1
    );

    SLL_QUEUE_PUSH(Map->HeadRange, Map->TailRange, Node);
    Node->NumberRange = NumberRange;
    Node->Points = Points;
    Node->Delta = Delta;
    Map->TotalPointCount += Length(NumberRange);
}

u64 
TEXTTokenPointNumberFromOffset(TEXTTokenPointMap* Map, u64 Offset)
{
    u64 Result = 0;

    for (
        TEXTTokenPointMapRangeNode* Node = Map->HeadRange;
        Node;
        Node = Node->Next
    ) {
        u64 NumPoints = Length(Node->NumberRange);

        if (NumPoints) {
            u64 HeadOffset = Node->Points[0].Offset + Node->Delta;
            u64 TailOffset = Node->Points[NumPoints - 1].Offset + Node->Delta;

            if (Offset > HeadOffset && Offset <= TailOffset) {
                u64 FoundIndex = 0;
                u64 HeadIndex = 0;
                u64 TailIndex = NumPoints - 1;

                for ( ; HeadIndex <= TailIndex; ) {
                    u64 MidIndex = (TailIndex + HeadIndex) / 2;
                    u64 MidOffset = Node->Points[MidIndex].Offset + Node->Delta;

                    if (Offset < MidOffset) {
                        TailIndex = MidIndex - 1;
                    } else if (MidOffset < Offset) {
                        FoundIndex = MidIndex;
                        HeadIndex = MidIndex + 1;
                    } else if (Offset == MidOffset) {
                        FoundIndex = MidIndex;
                        break;
                    }
                }

                Result = Node->NumberRange.Min + FoundIndex;
                break;
            }
        }
    }

    return Result;
}

TokenPoint 
TEXTTokenPointFromNumber(TEXTTokenPointMap* Map, u64 Number)
{
    TokenPoint Result = {
        TOKEN_KIND_EOF
    };

    if (Number) {
        for (
            TEXTTokenPointMapRangeNode* Node = Map->HeadRange;
            Node;
            Node = Node->Next
        ) {
            if (InRange(Node->NumberRange, Number)) {
                Result = Node->Points[Number - Node->NumberRange.Min];
                Result.Offset += Node->Delta;
                break;
            }
        }
    }

    return Result;
}

TEXTPatched 
TEXTPatchedFromInfoDataPatches(
    Arena* MemPool, 
    TEXTTextInfo* Info, 
    Str8 Data, 
    TEXTPatchList* Patches
) {
    TempArena Scratch = GetScratch(&MemPool, 1);
    MemMap PrevMemoryMap = {};
    u64 PrevSize = Data.Size;
    TEXTLineMap PrevLineMap = {};
    TEXTTokenPointMap PrevTokenPointMap = {};

    MemMapPush(
        Scratch.MemPool,
        &PrevMemoryMap,
        Rng((u64) 0ULL, Data.Size),
        Data.Str
    );
    MapPush(
        Scratch.MemPool,
        &PrevLineMap,
        Rng((u64) 1ULL, Info->LinesCount + 1),
        Info->LinesRanges,
        0
    );
    MapPush(
        Scratch.MemPool,
        &PrevTokenPointMap,
        Rng((u64) 1ULL, Info->LargeTokenPointsCount + 1),
        Info->LargeTokenPoints,
        0
    );

    for (
        TEXTPatchNode* Node = Patches->Head;
        Node;
        Node = Node->Next
    ) {
        MemMap NextMemoryMap = {};
        TEXTLineMap NextLineMap = {};
        TEXTTokenPointMap NextTokenPointMap = {};
        r1u64 PreReplacementRange = Rng((u64) 0ULL, Node->V.Range.Min);
        r1u64 PostReplacementRange = Rng(Node->V.Range.Max, PrevSize);
        r1u64 ReplacementLineNumberRange = {};

        ReplacementLineNumberRange.Min = TEXTLineNumberFromOffset(
            &PrevLineMap,
            Node->V.Range.Min
        );
        ReplacementLineNumberRange.Max = TEXTLineNumberFromOffset(
            &PrevLineMap,
            Node->V.Range.Max
        );

        r1u64 PreReplacementLineNumberRange = Rng(
            (u64) 1ULL,
            ReplacementLineNumberRange.Min
        );
        r1u64 PostReplacementLineNumberRange = Rng(
            ReplacementLineNumberRange.Max + 1,
            PrevLineMap.TotalLineCount + 1
        );
        r1u64 ReplacementTokenPointRange = {};

        ReplacementTokenPointRange.Min = TEXTTokenPointNumberFromOffset(
            &PrevTokenPointMap,
            Node->V.Range.Min
        );
        ReplacementTokenPointRange.Max = TEXTTokenPointNumberFromOffset(
            &PrevTokenPointMap,
            Node->V.Range.Max
        );

        i64 SizeDelta = (
            (i64) Node->V.Replacement.Size - (i64) Length(Node->V.Range)
        );
        u64 NextSize = (u64) ((i64) PrevSize + SizeDelta);
        i64 LineDelta = 0;
        r1u64List ReplacementLineRanges = {};

        {
            u64 PrevLineHeadOffset = 0;

            LineDelta -= (i64) Length(ReplacementLineNumberRange);

            for (
                u64 Index = 0;
                Index < Node->V.Replacement.Size;
                ++Index
            ) {
                if (Node->V.Replacement.Str[Index] == '\n') {
                    ++LineDelta;

                    r1u64 LineRange = Rng(
                        PrevLineHeadOffset,
                        Index
                    );

                    if (Index && Node->V.Replacement.Str[Index - 1] == '\r')
                        --LineRange.Max;

                    ListPush(
                        Scratch.MemPool, 
                        &ReplacementLineRanges, 
                        LineRange
                    );
                    PrevLineHeadOffset = Index + 1;
                }
            }

            ListPush(
                Scratch.MemPool,
                &ReplacementLineRanges,
                Rng(PrevLineHeadOffset, Node->V.Replacement.Size)
            );
        }

        for (
            MemMapRangeNode* MemNode = PrevMemoryMap.HeadRange;
            MemNode;
            MemNode = MemNode->Next
        ) {
            r1u64 RangeXPre = Intersect(
                PreReplacementRange, 
                MemNode->V.AddressRange
            );
            r1u64 RangeXPost = Intersect(
                PostReplacementRange,
                MemNode->V.AddressRange
            );

            if (RangeXPre.Max > RangeXPre.Min) {
                MemMapPush(
                    Scratch.MemPool,
                    &NextMemoryMap,
                    RangeXPre,
                    (u8*) MemNode->V.Base + (
                        RangeXPre.Min - MemNode->V.AddressRange.Min
                    )
                );
            }

            if (RangeXPost.Max > RangeXPost.Min) {
                r1u64 RangeXPostShifted = RangeXPost;

                RangeXPostShifted.Min = (u64) (
                    (i64) RangeXPostShifted.Min + SizeDelta
                );
                RangeXPostShifted.Max = (u64) (
                    (i64) RangeXPostShifted.Max + SizeDelta
                );
                MemMapPush(
                    Scratch.MemPool,
                    &NextMemoryMap,
                    RangeXPostShifted,
                    (u8*) MemNode->V.Base + (
                        RangeXPost.Min - MemNode->V.AddressRange.Min
                    )
                );
            }
        }

        if (Node->V.Replacement.Size) {
            MemMapPush(
                Scratch.MemPool,
                &NextMemoryMap,
                Rng(
                    Node->V.Range.Min,
                    Node->V.Range.Min + Node->V.Replacement.Size
                ),
                Node->V.Replacement.Str
            );
        }

        for (
            TEXTLineMapRangeNode* N = PrevLineMap.HeadRange;
            N;
            N = N->Next
        ) {
            r1u64 NumberRange = N->NumberRange;
            r1u64 RangeXPre = Intersect(
                PreReplacementLineNumberRange,
                NumberRange
            );
            r1u64 RangeXPost = Intersect(
                PostReplacementLineNumberRange,
                NumberRange
            );

            if (RangeXPre.Max > RangeXPre.Min) {
                MapPush(
                    Scratch.MemPool,
                    &NextLineMap,
                    RangeXPre,
                    N->Ranges + (RangeXPre.Min - NumberRange.Min),
                    N->Delta
                );
            }

            if (RangeXPost.Max > RangeXPost.Min) {
                r1u64 RangeXPostShifted = RangeXPost;

                RangeXPostShifted.Min = (u64) (
                    (i64) RangeXPostShifted.Min + LineDelta
                );
                RangeXPostShifted.Max = (u64) (
                    (i64) RangeXPostShifted.Max + LineDelta
                );
                MapPush(
                    Scratch.MemPool,
                    &NextLineMap,
                    RangeXPostShifted,
                    N->Ranges + (RangeXPost.Min - NumberRange.Min),
                    N->Delta + SizeDelta
                );
            }
        }

        u64 AffectedLineCount = ReplacementLineRanges.Count;
        r1u64* AffectedLineRanges = ArenaPushArrayZero(
            MemPool,
            r1u64,
            AffectedLineCount
        );

        {
            r1u64Node* ReplacementLineRangeNode = ReplacementLineRanges.Head;

            for (
                u64 LineIndex = 0;
                LineIndex < AffectedLineCount;
                ++LineIndex
            ) {
                r1u64 AffectedLineRange = {};

                if (ReplacementLineRangeNode) {
                    r1u64 ReplacementLineRange = ReplacementLineRangeNode->V;

                    AffectedLineRange = Rng(
                        ReplacementLineRange.Min + Node->V.Range.Min,
                        ReplacementLineRange.Max + Node->V.Range.Min
                    );
                    ReplacementLineRangeNode = ReplacementLineRangeNode->Next;
                }

                if (!LineIndex) {
                    r1u64 OriginalLineRange = TEXTRangeFromLineNumber(
                        &PrevLineMap,
                        ReplacementLineNumberRange.Min + LineIndex
                    );

                    AffectedLineRange.Min = OriginalLineRange.Min;
                }

                if (
                    LineIndex == AffectedLineCount - 1 &&
                    (i64) LineIndex >= MAX((i64) 0, LineDelta)
                ) {
                    r1u64 OriginalLineRange = TEXTRangeFromLineNumber(
                        &PrevLineMap,
                        ReplacementLineNumberRange.Max
                    );

                    if (OriginalLineRange.Max > Node->V.Range.Max) {
                        AffectedLineRange.Max += (
                            OriginalLineRange.Max - Node->V.Range.Max
                        );
                    }
                }

                AffectedLineRanges[LineIndex] = AffectedLineRange;
            }
        }

        MapPush(
            Scratch.MemPool,
            &NextLineMap,
            Rng(
                ReplacementLineNumberRange.Min,
                ReplacementLineNumberRange.Min + AffectedLineCount
            ),
            AffectedLineRanges,
            0
        );

        i64 TokenPointDelta = 0;
        r1u64 PreReplacementTokenPointRange = Rng(
            (u64) 1ULL,
            ReplacementTokenPointRange.Min
        );
        r1u64 PostReplacementTokenPointRange = Rng(
            ReplacementTokenPointRange.Max,
            PrevTokenPointMap.TotalPointCount + 1
        );
        TokenPoint* NewTokenPoints = NULL;
        u64 NewTokenPointsCount = 0;

        {
            u64 LexHeadOffset = Node->V.Range.Min;

            if (ReplacementTokenPointRange.Min) {
                TokenPoint Starter = TEXTTokenPointFromNumber(
                    &PrevTokenPointMap,
                    ReplacementTokenPointRange.Min
                );

                if (
                    InRange(
                        Rng(Starter.Offset, Starter.Offset + 4),
                        Node->V.Range.Min
                    )
                ) {
                    --TokenPointDelta;
                    LexHeadOffset = Starter.Offset
                        ? Starter.Offset - 1
                        : Starter.Offset;

                    if (
                        ReplacementTokenPointRange.Min == 
                        ReplacementTokenPointRange.Max
                    ) {
                        ++PostReplacementTokenPointRange.Min;
                    }
                } else {
                    ++PreReplacementTokenPointRange.Max;
                }
            }

            if (
                ReplacementTokenPointRange.Max &&
                ReplacementTokenPointRange.Max != ReplacementTokenPointRange.Min
            ) {
                TokenPoint Ender = TEXTTokenPointFromNumber(
                    &PrevTokenPointMap,
                    ReplacementTokenPointRange.Min + 1
                );

                if (Node->V.Range.Max > Ender.Offset) {
                    --TokenPointDelta;
                    ++PostReplacementTokenPointRange.Min;
                }
            }

            TokenPoint CtxTokenPoint = TEXTTokenPointFromNumber(
                &PrevTokenPointMap,
                TEXTTokenPointNumberFromOffset(
                    &PrevTokenPointMap,
                    LexHeadOffset
                )
            );
            r1u64 RelexRange = Rng(
                LexHeadOffset,
                Node->V.Range.Min + Node->V.Replacement.Size
            );
            Str8 RelexData = MemMapStrFromRng(
                Scratch.MemPool,
                &NextMemoryMap,
                RelexRange
            );

            NewTokenPointsCount = LexTokenPoints(
                RelexData,
                CtxTokenPoint.Kind,
                RelexRange.Min,
                NULL
            );

            if (NewTokenPointsCount) {
                TokenPointDelta += (i64) NewTokenPointsCount;
                NewTokenPoints = ArenaPushArray(
                    MemPool,
                    TokenPoint,
                    NewTokenPointsCount
                );
                LexTokenPoints(
                    RelexData,
                    CtxTokenPoint.Kind,
                    RelexRange.Min,
                    NewTokenPoints
                );
            }
        }

        for (
            TEXTTokenPointMapRangeNode* N = PrevTokenPointMap.HeadRange;
            N;
            N = N->Next
        ) {
            r1u64 NumberRange = N->NumberRange;
            r1u64 RangeXPre = Intersect(
                PreReplacementTokenPointRange,
                NumberRange
            );
            r1u64 RangeXPost = Intersect(
                PostReplacementTokenPointRange,
                NumberRange
            );

            if (RangeXPre.Max > RangeXPre.Min) {
                MapPush(
                    Scratch.MemPool,
                    &NextTokenPointMap,
                    RangeXPre,
                    N->Points + (RangeXPre.Min - NumberRange.Min),
                    N->Delta
                );
            }

            if (RangeXPost.Max > RangeXPost.Min) {
                r1u64 RangeXPostShifted = RangeXPost;

                RangeXPostShifted.Min = (u64) (
                    (i64) RangeXPostShifted.Min + TokenPointDelta
                );
                RangeXPostShifted.Max = (u64) (
                    (i64) RangeXPostShifted.Max + TokenPointDelta
                );
                MapPush(
                    Scratch.MemPool,
                    &NextTokenPointMap,
                    RangeXPostShifted,
                    N->Points + (RangeXPost.Min - NumberRange.Min),
                    N->Delta + SizeDelta
                );
            }
        }

        if (NewTokenPointsCount) {
            MapPush(
                Scratch.MemPool,
                &NextTokenPointMap,
                Rng(
                    PreReplacementTokenPointRange.Max,
                    PreReplacementTokenPointRange.Max + NewTokenPointsCount
                ),
                NewTokenPoints,
                0
            );
        }

        PrevMemoryMap = NextMemoryMap;
        PrevSize = NextSize;
        PrevLineMap = NextLineMap;
        PrevTokenPointMap = NextTokenPointMap;
    }

    TEXTPatched Result = {};

    for (
        MemMapRangeNode* N = PrevMemoryMap.HeadRange;
        N;
        N = N->Next
    ) {
        MemMapPush(MemPool, &Result.MemoryMap, N->V.AddressRange, N->V.Base);
    }

    Result.Size = PrevSize;

    for (
        TEXTLineMapRangeNode* N = PrevLineMap.HeadRange;
        N;
        N = N->Next
    ) {
        MapPush(MemPool, &Result.LineMap, N->NumberRange, N->Ranges, N->Delta);
    }

    for (
        TEXTTokenPointMapRangeNode* N = PrevTokenPointMap.HeadRange;
        N;
        N = N->Next
    ) {
        MapPush(
            MemPool,
            &Result.TokenPointMap,
            N->NumberRange,
            N->Points,
            N->Delta
        );
    }

    ReleaseScratch(Scratch);

    return Result;
}

u64 
TEXTOffsetFromPoint(
    TEXTTextInfo* Info, 
    TEXTPatchList* Patches, 
    TextPoint Point
) {
    u64 Result = 0;

    if (
        Point.Line >= 1 && 
        Point.Line <= Info->LinesCount
    ) {
        r1u64 LineRange = Info->LinesRanges[Point.Line - 1];

        Result = LineRange.Min + (Point.Column - 1);
    }

    return Result;
}

TextPoint 
TEXTTextPointFromOffset(
    TEXTTextInfo* Info, 
    TEXTPatchList* Patches, 
    u64 Offset
) {
    TextPoint Result = {};
    u64 Low = 0;
    u64 High = Info->LinesCount;

    for ( ; High - Low > 1; ) {
        u64 Mid = Low + (High - Low) / 2;

        if (Info->LinesRanges[Mid].Min <= Offset)
            Low = Mid;
        else
            High = Mid;
    }

    if (Info->LinesCount) {
        Result.Line = (i64) Low + 1;
        Result.Column = (i64) (Offset - Info->LinesRanges[Low].Min) + 1;
    }

    return Result;
}

TokenArray 
TEXTTokenArrFromInfoLineNumberLinearScan(
    TEXTTextInfo *Info, 
    i64 LineNumber
) {
    TokenArray Result = {};

    if (1 <= LineNumber && LineNumber <= (i64) Info->LinesCount) {
        r1u64 LineRange = Info->LinesRanges[LineNumber - 1];

        for (
            u32 TokenIndex = 0;
            TokenIndex < Info->Tokens.TokensCount;
            ++TokenIndex
        ) {
            Token* Tok = &Info->Tokens.Tokens[TokenIndex];
            r1u64 TokenXLine = Intersect(
                Rng((u64) Tok->Offset, (u64) Tok->Offset + Tok->Count),
                LineRange
            );

            if (TokenXLine.Max > TokenXLine.Min) {
                if (!Result.Tokens) {
                    Result.Tokens = Tok;

                    if (Info->Tokens.Names)
                        Result.Names = Info->Tokens.Names + TokenIndex;
                }

                ++Result.TokensCount;
            } else if (Result.Tokens) {
                break;
            }
        }

        Result.TokensCapacity = Result.TokensCount;
    }

    return Result;
}

r1u64 
TEXTExprOffsetRngFromLineOffsetRngStrTokens(
    u64 Offset, 
    r1u64 LineRange, 
    Str8 LineText, 
    TokenArray *LineTokens
) {
    r1u64 Result = {};
    Token* Tokens = LineTokens->Tokens;
    i64 Count = (i64) LineTokens->TokensCount;
    i64 PointIndex = -1;

    for (i64 Index = 0; Index < Count; ++Index) {
        Token* Tok = &Tokens[Index];

        if (
            Offset >= Tok->Offset &&
            Offset < (u64) Tok->Offset + Tok->Count
        ) {
            if (
                Tok->Kind == TOKEN_KIND_CLOSE_SQ_BRACK ||
                Tok->Kind == TOKEN_KIND_IDENT ||
                Tok->Kind == TOKEN_KIND_NUMBER ||
                (
                    Tok->Kind >= TOKEN_KIND_VAR &&
                    Tok->Kind <= TOKEN_KIND_MAP
                )
            ) {
                PointIndex = Index;
            }

            break;
        }
    }

    if (PointIndex >= 0) {
        for (
            i64 Index = PointIndex + 1;
            Index < Count && Tokens[Index].Kind == TOKEN_KIND_CLOSE_SQ_BRACK;
            ++Index
        ) {
            PointIndex = Index;
        }

        Token* PointToken = &Tokens[PointIndex];
        i32 Nest = 0;

        Result = Rng(
            (u64) PointToken->Offset,
            (u64) PointToken->Offset + PointToken->Count
        );

        for (i64 Index = PointIndex; Index >= 0; --Index) {
            Token* Tok = &Tokens[Index];

            Nest -= (Tok->Kind == TOKEN_KIND_OPEN_SQ_BRACK);
            Nest += (Tok->Kind == TOKEN_KIND_CLOSE_SQ_BRACK);

            if (
                Tok->Kind == TOKEN_KIND_PERIOD ||
                Tok->Kind == TOKEN_KIND_ARROW ||
                Tok->Kind == TOKEN_KIND_OPEN_SQ_BRACK ||
                Tok->Kind == TOKEN_KIND_CLOSE_SQ_BRACK ||
                Tok->Kind == TOKEN_KIND_IDENT ||
                Tok->Kind == TOKEN_KIND_NUMBER
            ) {
                Result.Min = MIN(Result.Min, (u64) Tok->Offset);
            } else if (!Nest) {
                break;
            }
        }

        if (
            PointToken->Kind == TOKEN_KIND_NUMBER &&
            Result.Min == PointToken->Offset &&
            Result.Max == (u64) PointToken->Offset + PointToken->Count
        ) {
            Result = r1u64{};
        }
    }

    return Result;
}

r1u64 
TEXTExprOffsetRngFromInfoDataPoint(
    TEXTTextInfo *Info, 
    Str8 Data, 
    TextPoint Point
) {
    r1u64 Result = {};
    TempArena Scratch = GetScratch(NULL, 0);

    if (1 <= Point.Line && Point.Line <= (i64) Info->LinesCount) {
        r1u64 LineRange = Info->LinesRanges[Point.Line - 1];
        TokenArray* LineTokens = TEXTLineTokensSliceFromInfoDataLineRng(
            Scratch.MemPool,
            Info,
            Data,
            Rng((i64) Point.Line, (i64) Point.Line)
        );

        Result = TEXTExprOffsetRngFromLineOffsetRngStrTokens(
            LineRange.Min + (u64) (Point.Column - 1),
            LineRange,
            StrSub(Data, LineRange),
            LineTokens
        );
    }

    ReleaseScratch(Scratch);

    return Result;
}

Str8 
TEXTStrFromInfoDataTextRng(
    TEXTTextInfo *Info, 
    Str8 Data, 
    TEXTPatchList *Patches, 
    TextRange Range
) {
    Str8 Result = StrSub(
        Data,
        Rng(
            TEXTOffsetFromPoint(Info, Patches, Range.Min),
            TEXTOffsetFromPoint(Info, Patches, Range.Max)
        )
    );

    return Result;
}

Str8 
TEXTStrFromInfoDataLineNumber(
    TEXTTextInfo *Info, 
    Str8 Data, 
    i64 LineNumber
) {
    Str8 Result = {};

    if (1 <= LineNumber && LineNumber <= (i64) Info->LinesCount)
        Result = StrSub(Data, Info->LinesRanges[LineNumber - 1]);

    return Result;
}

TokenArray*
TEXTLineTokensSliceFromInfoDataLineRng(
    Arena *MemPool, 
    TEXTTextInfo *Info, 
    Str8 Data, 
    r1i64 LineRange
) {
    TokenArray* Result = NULL;

    if (Info->LinesCount) {
        r1i64 Clamped = Rng(
            CLAMP(1, LineRange.Min, (i64) Info->LinesCount),
            CLAMP(1, LineRange.Max, (i64) Info->LinesCount)
        );
        u64 LineCount = (u64) (Clamped.Max - Clamped.Min) + 1;
        u64 SliceMin = Info->LinesRanges[Clamped.Min - 1].Min;
        Token* Tokens = Info->Tokens.Tokens;
        u32 TokensCount = Info->Tokens.TokensCount;
        u32 Low = 0;
        u32 High = TokensCount;

        Result = ArenaPushArrayZero(MemPool, TokenArray, LineCount);

        for ( ; Low < High; ) {
            u32 Mid = Low + (High - Low) / 2;

            if ((u64) Tokens[Mid].Offset + Tokens[Mid].Count > SliceMin)
                High = Mid;
            else
                Low = Mid + 1;
        }

        u64 LineIndex = 0;

        for (
            u32 TokenIndex = Low;
            TokenIndex < TokensCount && LineIndex < LineCount;
        ) {
            Token* Tok = &Tokens[TokenIndex];
            u64 TokenMin = Tok->Offset;
            u64 TokenMax = TokenMin + Tok->Count;
            r1u64 Line = Info->LinesRanges[LineIndex + Clamped.Min - 1];

            if (TokenMin < Line.Max) {
                if (TokenMax > Line.Min) {
                    TokenArray* Slice = &Result[LineIndex];

                    if (!Slice->Tokens) {
                        Slice->Tokens = Tok;

                        if (Info->Tokens.Names)
                            Slice->Names = Info->Tokens.Names + TokenIndex;
                    }

                    ++Slice->TokensCount;
                    Slice->TokensCapacity = Slice->TokensCount;
                }

                b32 NeedLineAdvance = (TokenMax >= Line.Max);
                b32 NeedTokenAdvance = (TokenMax <= Line.Max);

                LineIndex += NeedLineAdvance;
                TokenIndex += NeedTokenAdvance;
            } else {
                ++LineIndex;
            }
        }
    }

    return Result;
}

TEXTScopeNode* 
TEXTScopeNodeFromInfoNumber(TEXTTextInfo *Info, u64 Number)
{
    TEXTScopeNode* Result = EMPTY_TEXT_SCOPE_NODE_VALUE;

    if (Number >= 1 && Number <= Info->ScopeNodes.Count)
        Result = &Info->ScopeNodes.V[Number - 1];

    return Result;
}

TEXTScopeNode* 
TEXTScopeNodeFromInfoOffset(TEXTTextInfo *Info, u64 Offset)
{
    TEXTScopeNode* Result = EMPTY_TEXT_SCOPE_NODE_VALUE;

    if (Info->ScopePoints.Count) {
        Token* Tokens = Info->Tokens.Tokens;
        u64 Head = 0;
        u64 Tail = Info->ScopePoints.Count;

        for (;;) {
            u64 Mid = (Head + Tail) / 2;
            u64 MidOffset = Tokens[Info->ScopePoints.V[Mid].TokenIndex].Offset;

            if (MidOffset < Offset) {
                Head = Mid;
            } else if (Offset < MidOffset) {
                Tail = Mid;
            } else {
                Head = Mid;
                break;
            }

            if (Tail - Head <= 1)
                break;
        }

        for (
            TEXTScopeNode* Scope = TEXTScopeNodeFromInfoNumber(
                Info,
                Info->ScopePoints.V[Head].ScopeNumber
            );
            Scope != EMPTY_TEXT_SCOPE_NODE_VALUE;
            Scope = TEXTScopeNodeFromInfoNumber(Info, Scope->ParentNumber)
        ) {
            Token* HeadToken = &Tokens[Scope->TokenIndexRange.Min];
            Token* TailToken = &Tokens[Scope->TokenIndexRange.Max];

            if (
                HeadToken->Offset <= Offset &&
                Offset < (u64) TailToken->Offset + TailToken->Count
            ) {
                Result = Scope;
                break;
            }
        }
    }

    return Result;
}

TEXTScopeNode* 
TEXTScopeNodeFromInfoPoint(
    TEXTTextInfo *Info, 
    TEXTPatchList *Patches, 
    TextPoint Point
) {
    u64 Offset = TEXTOffsetFromPoint(Info, Patches, Point);
    TEXTScopeNode* Result = TEXTScopeNodeFromInfoOffset(Info, Offset);

    return Result;
}

struct TEXTObject {
    Arena*       MemPool;
    u128         DataHash;
    TEXTTextInfo Info;
};

OCObject 
TEXTObjectCreate(
    Str8 Key, 
    b32* CancelSignal, 
    OUT b32* Retry, 
    OUT u64* Generation
) {
    OCObject Result = {};
    TempArena Scratch = GetScratch(NULL, 0);
    Access* Acc = AccessOpen();
    u128 DataHash = {};

    SerialPopStruct(Key, 0, &DataHash);

    Str8 Data = CDataFromHash(Acc, DataHash);

    if (DataHash != u128{}) {
        Arena* MemPool = ArenaAlloc();
        TEXTObject* Object = ArenaPushArrayZero(MemPool, TEXTObject, 1);
        TEXTTextInfo* Info = &Object->Info;
        u64 CRCount = 0;

        Object->MemPool = MemPool;
        Object->DataHash = DataHash;
        Info->LinesCount = 1;

        for (u64 Index = 0; Index < Data.Size; ++Index)
            Info->LinesCount += (Data.Str[Index] == '\n');

        Info->LinesRanges = ArenaPushArray(
            MemPool,
            r1u64,
            Info->LinesCount
        );

        {
            u64 LineIndex = 0;
            u64 LineHeadOffset = 0;

            for (u64 Index = 0; Index <= Data.Size; ++Index) {
                if (Index < Data.Size && Data.Str[Index] != '\n')
                    continue;

                r1u64 LineRange = Rng(LineHeadOffset, Index);

                if (
                    Index &&
                    Data.Str[Index - 1] == '\r' &&
                    LineRange.Max > LineRange.Min
                ) {
                    ++CRCount;
                    --LineRange.Max;
                }

                Info->LinesRanges[LineIndex++] = LineRange;
                Info->LinesMaxSize = MAX(
                    Info->LinesMaxSize,
                    Length(LineRange)
                );
                LineHeadOffset = Index + 1;
            }
        }

        Info->LineEndKind = (CRCount && CRCount > Info->LinesCount / 4)
            ? TEXT_LINE_END_KIND_CRLF
            : TEXT_LINE_END_KIND_LF;
        Info->LargeTokenPointsCount = LexTokenPoints(
            Data,
            TOKEN_KIND_EOF,
            0,
            NULL
        );
        Info->LargeTokenPoints = ArenaPushArray(
            MemPool,
            TokenPoint,
            Info->LargeTokenPointsCount
        );
        LexTokenPoints(Data, TOKEN_KIND_EOF, 0, Info->LargeTokenPoints);

        {
            Str8 Source = {};

            Source.Size = Data.Size;
            Source.Str = ArenaPushArrayZero(
                Scratch.MemPool,
                u8,
                Data.Size + 64
            );
            MemCpy(Source.Str, Data.Str, Data.Size);
            Info->Tokens = LexString(
                MemPool,
                Source,
                NULL,
                TOKEN_KIND_EOF,
                0
            );
        }

        Token* Tokens = Info->Tokens.Tokens;
        u32 TokensCount = Info->Tokens.TokensCount;

        for (u32 Index = 0; Index < TokensCount; ++Index) {
            TokenKind Kind = Tokens[Index].Kind;
            b32 IsOpener = (
                Kind == TOKEN_KIND_OPEN_BRACK ||
                Kind == TOKEN_KIND_OPEN_PAREN ||
                Kind == TOKEN_KIND_OPEN_SQ_BRACK
            );
            b32 IsCloser = (
                Kind == TOKEN_KIND_CLOSE_BRACK ||
                Kind == TOKEN_KIND_ClOSE_PAREN ||
                Kind == TOKEN_KIND_CLOSE_SQ_BRACK
            );

            Info->ScopeNodes.Count += IsOpener;
            Info->ScopePoints.Count += (IsOpener || IsCloser);
        }

        Info->ScopeNodes.V = ArenaPushArrayZero(
            MemPool,
            TEXTScopeNode,
            Info->ScopeNodes.Count
        );
        Info->ScopePoints.V = ArenaPushArrayZero(
            MemPool,
            TEXTScopePoint,
            Info->ScopePoints.Count
        );

        {
            TEXTScopeNode* Scopes = Info->ScopeNodes.V;
            u64 TopNumber = 0;
            u64 ScopeIndex = 0;
            u64 PointIndex = 0;

            for (u32 Index = 0; Index < TokensCount; ++Index) {
                TokenKind Kind = Tokens[Index].Kind;
                b32 IsOpener = (
                    Kind == TOKEN_KIND_OPEN_BRACK ||
                    Kind == TOKEN_KIND_OPEN_PAREN ||
                    Kind == TOKEN_KIND_OPEN_SQ_BRACK
                );
                b32 IsCloser = (
                    Kind == TOKEN_KIND_CLOSE_BRACK ||
                    Kind == TOKEN_KIND_ClOSE_PAREN ||
                    Kind == TOKEN_KIND_CLOSE_SQ_BRACK
                );

                if (IsOpener) {
                    TEXTScopeNode* Scope = &Scopes[ScopeIndex];
                    u64 Number = ScopeIndex + 1;

                    Scope->TokenIndexRange.Min = Index;
                    Scope->TokenIndexRange.Max = TokensCount - 1;

                    if (TopNumber) {
                        TEXTScopeNode* Parent = &Scopes[TopNumber - 1];

                        if (!Parent->HeadNumber)
                            Parent->HeadNumber = Number;

                        if (Parent->TailNumber)
                            Scopes[Parent->TailNumber - 1].NextNumber = Number;

                        Parent->TailNumber = Number;
                        Scope->ParentNumber = TopNumber;
                    }

                    TopNumber = Number;
                    ++ScopeIndex;
                }

                if (TopNumber && (IsOpener || IsCloser)) {
                    Info->ScopePoints.V[PointIndex].TokenIndex = Index;
                    Info->ScopePoints.V[PointIndex].ScopeNumber = TopNumber;
                    ++PointIndex;
                }

                if (IsCloser && TopNumber) {
                    TEXTScopeNode* Scope = &Scopes[TopNumber - 1];

                    Scope->TokenIndexRange.Max = Index;
                    TopNumber = Scope->ParentNumber;
                }
            }

            Info->ScopePoints.Count = PointIndex;
        }

        if (AtomicLoadU32(CancelSignal, MEM_ORDER_SEQ_CST)) {
            ArenaRelease(MemPool);
        } else {
            CHashDownstreamInc(DataHash);
            Result.V[0] = INT_FROM_PTR(Object);
        }
    }

    AccessClose(Acc);
    ReleaseScratch(Scratch);

    return Result;
}

void 
TEXTObjectDestroy(OCObject Object)
{
    TEXTObject* Text = (TEXTObject*) PTR_FROM_INT(Object.V[0]);

    if (Text) {
        CHashDownstreamDec(Text->DataHash);
        ArenaRelease(Text->MemPool);
    }
}

TEXTTextInfo 
TEXTTextInfoFromHash(Access* Acc, u128 Hash)
{
    Str8 HashString = Str8Struct(&Hash);
    b32 IsStale = FALSE;
    OCObject Object = OCObjectFromKey(
        Acc,
        HashString,
        TEXTObjectCreate,
        TEXTObjectDestroy,
        0,
        __Params.Stale = &IsStale
    );
    TEXTObject* TextObject = (TEXTObject*) PTR_FROM_INT(Object.V[0]);
    TEXTTextInfo Result = {};

    if (TextObject)
        Result = TextObject->Info;
    else if (!IsStale)
        Result = *EMPTY_TEXT_TEXT_INFO_VALUE;

    return Result;
}

TEXTTextInfo 
TEXTTextInfoFromKey(Access* Acc, CKey Key, OUT u128* Hash)
{
    TEXTTextInfo Result = {};

    for (
        u64 RewindIndex = 0;
        RewindIndex < C_KEY_HASH_HISTORY_COUNT;
        ++RewindIndex
    ) {
        u128 DataHash = CHashFromKey(Key, RewindIndex);

        if (DataHash != u128{})
            Result = TEXTTextInfoFromHash(Acc, DataHash);

        if (Result.LinesCount) {
            if (Hash)
                *Hash = DataHash;

            break;
        }
    }

    return Result;
}
