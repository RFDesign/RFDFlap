#if !defined(__NC_TEXT_H__)
#define __NC_TEXT_H__

#include "nc_types.h"
#include "nc_math.h"
#include "nc_memory_map.h"
#include "nc_object_cache.h"
#include "nc_content.h"

#include "flv_token.h"

// @defines____________________________________________________________________
enum TEXTLineEndKind {
    TEXT_LINE_END_KIND_NULL,
    TEXT_LINE_END_KIND_LF,
    TEXT_LINE_END_KIND_CRLF,
    TEXT_LINE_END_KIND_COUNT
};

// @types______________________________________________________________________
struct TEXTScopeNode {
    u64   HeadNumber;
    u64   TailNumber;
    u64   NextNumber;
    u64   ParentNumber;
    r1u64 TokenIndexRange;
};

struct TEXTScopeNodeArray {
    TEXTScopeNode* V;
    u64            Count;
};

struct TEXTScopePoint {
    u64 TokenIndex;
    u64 ScopeNumber;
};

struct TEXTScopePointArray {
    TEXTScopePoint* V;
    u64             Count;
};

struct TEXTTextInfo {
    u64                 LinesCount;
    r1u64*              LinesRanges;
    u64                 LinesMaxSize;
    TEXTLineEndKind     LineEndKind;
    u64                 LargeTokenPointsCount;
    TokenPoint*         LargeTokenPoints;
    TokenArray          Tokens;
    TEXTScopePointArray ScopePoints;
    TEXTScopeNodeArray  ScopeNodes;
    u64                 BytesProcessed;
    u64                 BytesRemaining;
};

struct TEXTPatch {
    r1u64 Range;
    Str8  Replacement;
    u128  Hash;
};

struct TEXTPatchNode {
    TEXTPatchNode* Next;
    TEXTPatchNode* Prev;
    TEXTPatch      V;
};

struct TEXTPatchList {
    TEXTPatchNode* Head;
    TEXTPatchNode* Tail;
    u64            Count;
};

struct TEXTLineMapRangeNode {
    TEXTLineMapRangeNode* Next;
    r1u64                 NumberRange;
    r1u64*                Ranges;
    i64                   Delta;
};

struct TEXTLineMap {
    TEXTLineMapRangeNode* HeadRange;
    TEXTLineMapRangeNode* TailRange;
    u64                   TotalLineCount;
};

struct TEXTTokenPointMapRangeNode {
    TEXTTokenPointMapRangeNode* Next;
    r1u64                       NumberRange;
    TokenPoint*                 Points;
    i64                         Delta;
};

struct TEXTTokenPointMap {
    TEXTTokenPointMapRangeNode* HeadRange;
    TEXTTokenPointMapRangeNode* TailRange;
    u64                         TotalPointCount;
};

struct TEXTPatched {
    MemMap            MemoryMap;
    u64               Size;
    TEXTLineMap       LineMap;
    TEXTTokenPointMap TokenPointMap;
};

// @runtime____________________________________________________________________
extern TEXTScopeNode* const EMPTY_TEXT_SCOPE_NODE_VALUE;
extern r1u64* const EMPTY_TEXT_TEXT_INFO_LINE_RANGE_VALUE;
extern TEXTTextInfo* const EMPTY_TEXT_TEXT_INFO_VALUE;

// @functions__________________________________________________________________
void TextInit(void);
void ListPush(Arena* MemPool, TEXTPatchList* List, r1u64 Range, Str8 Replacement);
void MapPush(Arena* MemPool, TEXTLineMap* Map, r1u64 NumberRange, r1u64* Ranges, i64 Delta);
u64 TEXTLineNumberFromOffset(TEXTLineMap* Map, u64 Offset);
r1u64 TEXTRangeFromLineNumber(TEXTLineMap* Map, u64 Number);
void MapPush(Arena* MemPool, TEXTTokenPointMap* Map, r1u64 NumberRange, TokenPoint* Points, i64 Delta);
u64 TEXTTokenPointNumberFromOffset(TEXTTokenPointMap* Map, u64 Offset);
TokenPoint TEXTTokenPointFromNumber(TEXTTokenPointMap* Map, u64 Number);
TEXTPatched TEXTPatchedFromInfoDataPatches(Arena* MemPool, TEXTTextInfo* Info, Str8 Data, TEXTPatchList* Patches);
u64 TEXTOffsetFromPoint(TEXTTextInfo* Info, TEXTPatchList* Patches, TextPoint Point);
TextPoint TEXTTextPointFromOffsetLinearScan(TEXTTextInfo* Info, TEXTPatchList* Patches, u64 Offset);
TokenArray TEXTTokenArrFromInfoLineNumberLinearScan(TEXTTextInfo *Info, i64 LineNumber);
r1u64 TEXTExprOffsetRngFromLineOffsetRngStrTokens(u64 Offset, r1u64 LineRange, Str8 LineText, TokenArray *LineTokens);
r1u64 TEXTExprOffsetRngFromInfoDataPoint(TEXTTextInfo *Info, Str8 Data, TextPoint Point);
Str8 TEXTStrFromInfoDataTextRng(TEXTTextInfo *Info, Str8 Data, TEXTPatchList *Patches, TextRange Range);
Str8 TEXTStrFromInfoDataLineNumber(TEXTTextInfo *Info, Str8 Data, i64 LineNumber);
TokenArray* TEXTLineTokensSliceFromInfoDataLineRng(Arena *MemPool, TEXTTextInfo *Info, Str8 Data, r1i64 LineRange);
TEXTScopeNode *TEXTScopeNodeFromInfoNumber(TEXTTextInfo *Info, u64 Number);
TEXTScopeNode *TEXTScopeNodeFromInfoOffset(TEXTTextInfo *Info, u64 Offset);
TEXTScopeNode *TEXTScopeNodeFromInfoPoint(TEXTTextInfo *Info, TEXTPatchList *Patches, TextPoint Point);
OCObject TEXTObjectCreate(Str8 Key, b32* CancelSignal, OUT b32* Retry, OUT u64* Generation);
void TEXTObjectDestroy(OCObject Object);
TEXTTextInfo TEXTTextInfoFromHash(Access* Acc, u128 Hash);
TEXTTextInfo TEXTTextInfoFromKey(Access* Acc, CKey Key, OUT u128* Hash);

#endif // __NC_TEXT_H__
