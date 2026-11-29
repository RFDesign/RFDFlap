#include "linux_platform.h"
#include "../nc_types.h"
#include "../nc_http.h"
#include "../nc_atomics.h"
#include "../nc_sync.h"
#include "../nc_thread.h"
#include "../nc_string.h"
#include "../nc_memory.h"

#define LINUX_HTTP_MAX_ACTIVE_REQUESTS 16
#define LINUX_HTTP_RECEIVE_BUFFER_SIZE KB(256)
#define LINUX_HTTP_POLL_TIMEOUT_MSECS  60000

// NOTE: a request is owned by one side at a time, and the status says which.
//     : the tick sets the easy handle up and leaves it SEND_PENDING. the
//     : transfer thread takes it, and owns the easy handle until it leaves
//     : the request COMPLETED or FAILED.
typedef u32 LinuxHTTPRequestStatusKind;
enum : u32 {
    LINUX_HTTP_REQUEST_STATUS_KIND_NULL,
    LINUX_HTTP_REQUEST_STATUS_KIND_SEND_PENDING,
    LINUX_HTTP_REQUEST_STATUS_KIND_RECEIVE_PENDING,
    LINUX_HTTP_REQUEST_STATUS_KIND_COMPLETED,
    LINUX_HTTP_REQUEST_STATUS_KIND_FAILED
};

// NOTE: the Received fields are the only ones that both sides touch while a
//     : transfer runs, and they are behind ReceivedMtx. the transfer thread
//     : pushes body chunks to them, and the tick takes them all at once by
//     : swapping the arena for an empty one.
struct LinuxHTTPRequest {
    b32                        Active;
    Arena*                     MemPool;
    SafeByteRing*              SafeRing;
    u64                        ID;
    LinuxHTTPRequestStatusKind RequestStatus;
    CURL*                      EasyHandle;
    u64                        TotalResponseBytesSent;
    Handle                     ReceivedMtx;
    HTTPStatusCode             ReceivedStatusCode;
    u64                        ReceivedTotalResponseBytes;
    Arena*                     ReceivedBodyMemPool;
    Str8List                   ReceivedBodyChunks;
    Arena*                     TakenBodyMemPool;
    Arena*                     CompletedBodyMemPool;
    Str8List                   CompletedBodyChunks;
};

struct LinuxHTTPState {
    Arena*           MemPool;
    CURLM*           MultiHandle;
    Handle           TransferThread;
    SafeByteRing*    RequestSafeRing;
    LinuxHTTPRequest ActiveRequests[LINUX_HTTP_MAX_ACTIVE_REQUESTS];
};

global LinuxHTTPState* LINUX_HTTP_STATE = NULL;

global char* LINUX_HTTP_METHOD_NAMES[HTTP_METHOD_KIND_COUNT] = {
    (char*) "GET",
    (char*) "HEAD",
    (char*) "POST",
    (char*) "PUT",
    (char*) "DELETE",
    (char*) "CONNECT",
    (char*) "OPTIONS",
    (char*) "TRACE",
    (char*) "PATCH"
};

// NOTE: curl only reads a header list, so the nodes are of the arena of the
//     : request, and there is nothing to free
INTERNAL void
LinuxHTTPPushHeader(Arena* MemPool, curl_slist** Head, Str8 Name, Str8 Value)
{
    curl_slist* Node = ArenaPushArrayZero(MemPool, curl_slist, 1);

    Node->data = (char*) ArenaPushStrCat(MemPool, Name, Value).Str;
    Node->next = *Head;
    *Head = Node;
}

// NOTE: transfer thread, with ReceivedMtx held
INTERNAL void
LinuxHTTPReadResponseInfo(LinuxHTTPRequest* Request)
{
    long StatusCode = 0;
    curl_off_t ContentLength = -1;

    curl_easy_getinfo(
        Request->EasyHandle,
        CURLINFO_RESPONSE_CODE,
        &StatusCode
    );
    curl_easy_getinfo(
        Request->EasyHandle,
        CURLINFO_CONTENT_LENGTH_DOWNLOAD_T,
        &ContentLength
    );
    Request->ReceivedStatusCode = (HTTPStatusCode) StatusCode;
    Request->ReceivedTotalResponseBytes = 0;

    if (ContentLength > 0)
        Request->ReceivedTotalResponseBytes = (u64) ContentLength;
}

// NOTE: transfer thread. the tick has nothing to do with a body until there
//     : is enough of it for a record, so it is not woken before then.
INTERNAL size_t
LinuxHTTPWriteFunc(char* Data, size_t Size, size_t Count, void* UserData)
{
    LinuxHTTPRequest* Request = (LinuxHTTPRequest*) UserData;
    u64 DataSize = Size * Count;
    u64 ReceivedSize = 0;

    MutexLock(Request->ReceivedMtx);

    if (!Request->ReceivedStatusCode)
        LinuxHTTPReadResponseInfo(Request);

    ListPush(
        Request->ReceivedBodyMemPool,
        &Request->ReceivedBodyChunks,
        ArenaPushStrCpy(
            Request->ReceivedBodyMemPool,
            Str((u8*) Data, DataSize)
        )
    );
    ReceivedSize = Request->ReceivedBodyChunks.TotalSize;
    MutexUnlock(Request->ReceivedMtx);

    if (ReceivedSize >= Request->SafeRing->Ring->Size / 2)
        AsyncWake(FALSE);

    return DataSize;
}

// NOTE: the one thread that touches the multi handle. it sleeps in
//     : curl_multi_poll until a socket is ready, a timeout of curl is due, or
//     : the tick wakes it for a new request.
INTERNAL void
LinuxHTTPTransferThreadFunc(void* Params)
{
    CURLM* MultiHandle = LINUX_HTTP_STATE->MultiHandle;

    ThreadSetName("[HTTP]"_s8);

    for (;;) {
        for (
            u64 Index = 0;
            Index < LINUX_HTTP_MAX_ACTIVE_REQUESTS;
            ++Index
        ) {
            LinuxHTTPRequest* Request = &LINUX_HTTP_STATE->ActiveRequests[Index];
            LinuxHTTPRequestStatusKind PrevStatus = AtomicCASU32(
                &Request->RequestStatus,
                LINUX_HTTP_REQUEST_STATUS_KIND_SEND_PENDING,
                LINUX_HTTP_REQUEST_STATUS_KIND_RECEIVE_PENDING,
                MEM_ORDER_SEQ_CST,
                MEM_ORDER_SEQ_CST
            );

            if (
                PrevStatus == LINUX_HTTP_REQUEST_STATUS_KIND_SEND_PENDING &&
                curl_multi_add_handle(MultiHandle, Request->EasyHandle) != CURLM_OK
            ) {
                AtomicExchangeU32(
                    &Request->RequestStatus,
                    LINUX_HTTP_REQUEST_STATUS_KIND_FAILED,
                    MEM_ORDER_SEQ_CST
                );
                AsyncWake(FALSE);
            }
        }

        int RunningCount = 0;
        int MessagesLeft = 0;

        curl_multi_perform(MultiHandle, &RunningCount);

        for (
            CURLMsg* Message = curl_multi_info_read(MultiHandle, &MessagesLeft);
            Message;
            Message = curl_multi_info_read(MultiHandle, &MessagesLeft)
        ) {
            if (Message->msg == CURLMSG_DONE) {
                CURL* EasyHandle = Message->easy_handle;
                CURLcode Code = Message->data.result;
                b32 Okay = (Code == CURLE_OK);
                LinuxHTTPRequest* Request = NULL;

                curl_easy_getinfo(EasyHandle, CURLINFO_PRIVATE, (char**) &Request);
                MutexLock(Request->ReceivedMtx);
                LinuxHTTPReadResponseInfo(Request);
                MutexUnlock(Request->ReceivedMtx);
                curl_multi_remove_handle(MultiHandle, EasyHandle);
                AtomicExchangeU32(
                    &Request->RequestStatus,
                    Okay
                        ? LINUX_HTTP_REQUEST_STATUS_KIND_COMPLETED
                        : LINUX_HTTP_REQUEST_STATUS_KIND_FAILED,
                    MEM_ORDER_SEQ_CST
                );
                AsyncWake(FALSE);
            }
        }

        curl_multi_poll(
            MultiHandle,
            NULL,
            0,
            LINUX_HTTP_POLL_TIMEOUT_MSECS,
            NULL
        );
    }
}

void
HTTPInit(void)
{
    Arena* MemPool = ArenaAlloc();

    LINUX_HTTP_STATE = ArenaPushArrayZero(
        MemPool,
        LinuxHTTPState,
        1
    );
    LINUX_HTTP_STATE->MemPool = MemPool;
    LINUX_HTTP_STATE->RequestSafeRing = SafeByteRingAlloc(MemPool, MB(1));
    curl_global_init(CURL_GLOBAL_DEFAULT);
    LINUX_HTTP_STATE->MultiHandle = curl_multi_init();

    for (u64 Index = 0; Index < LINUX_HTTP_MAX_ACTIVE_REQUESTS; ++Index) {
        LinuxHTTPRequest* Request = &LINUX_HTTP_STATE->ActiveRequests[Index];

        Request->MemPool = ArenaAlloc();
        Request->ReceivedBodyMemPool = ArenaAlloc();
        Request->TakenBodyMemPool = ArenaAlloc();
        Request->CompletedBodyMemPool = ArenaAlloc();
        Request->ReceivedMtx = MutexAlloc();
        Request->EasyHandle = curl_easy_init();
    }

    if (LINUX_HTTP_STATE->MultiHandle) {
        LINUX_HTTP_STATE->TransferThread = ThreadLaunch(
            LinuxHTTPTransferThreadFunc,
            NULL
        );
    }
}

void
HTTPAsyncTick(void)
{
    if (!LaneIndex()) {
        for (;;) {
            TempArena Scratch = GetScratch(NULL, 0);
            u64 FreeSlotIndex = 0;

            for (
                u64 Index = 0;
                Index < LINUX_HTTP_MAX_ACTIVE_REQUESTS;
                ++Index
            ) {
                if (!LINUX_HTTP_STATE->ActiveRequests[Index].Active) {
                    FreeSlotIndex = Index + 1;
                    break;
                }
            }

            Str8 RequestData = {};

            if (FreeSlotIndex) {
                ByteRingGuard Guard = SafeByteRingOpen(LINUX_HTTP_STATE->RequestSafeRing);

                SafeByteRingTryReadStruct(
                    &Guard,
                    &RequestData.Size
                );

                if (RequestData.Size) {
                    RequestData.Str = ArenaPushArrayZero(
                        Scratch.MemPool,
                        u8,
                        RequestData.Size
                    );
                    SafeByteRingReadOrWait(
                        &Guard,
                        RequestData.Size,
                        RequestData.Str,
                        U64_MAX
                    );
                }

                SafeByteRingClose(&Guard);
            }

            SafeByteRing* SafeRing = NULL;
            HTTPRequestParams Params = {};

            // NOTE: read request
            if (RequestData.Size) {
                u64 Offset = 0;

                Offset += SerialPopStruct(RequestData, Offset, &SafeRing);
                Offset += SerialPopStruct(RequestData, Offset, &Params.ID);
                Offset += SerialPopStruct(RequestData, Offset, &Params.Method);
                Offset += SerialPopStruct(RequestData, Offset, &Params.URL.Size);
                Params.URL = StrSub(
                    RequestData,
                    Rng(Offset, Offset + Params.URL.Size)
                );
                Offset += Params.URL.Size;
                Offset += SerialPopStruct(RequestData, Offset, &Params.Body.Size);
                Params.Body = StrSub(
                    RequestData,
                    Rng(Offset, Offset + Params.Body.Size)
                );
                Offset += Params.Body.Size;
                Offset += SerialPopStruct(RequestData, Offset, &Params.UserAgent.Size);
                Params.UserAgent = StrSub(
                    RequestData,
                    Rng(Offset, Offset + Params.UserAgent.Size)
                );
                Offset += Params.UserAgent.Size;
                Offset += SerialPopStruct(RequestData, Offset, &Params.Authorisation.Size);
                Params.Authorisation = StrSub(
                    RequestData,
                    Rng(Offset, Offset + Params.Authorisation.Size)
                );
                Offset += Params.Authorisation.Size;
                Offset += SerialPopStruct(RequestData, Offset, &Params.ContentType.Size);
                Params.ContentType = StrSub(
                    RequestData,
                    Rng(Offset, Offset + Params.ContentType.Size)
                );
                Offset += Params.ContentType.Size;
            }

            LinuxHTTPRequest* Request = NULL;

            if (FreeSlotIndex && RequestData.Size) {
                Request = &LINUX_HTTP_STATE->ActiveRequests[FreeSlotIndex - 1];
                Request->Active = TRUE;
                ArenaClear(Request->MemPool);
                ArenaClear(Request->ReceivedBodyMemPool);
                ArenaClear(Request->CompletedBodyMemPool);
                MemZero(
                    &Request->ReceivedBodyChunks,
                    sizeof(Request->ReceivedBodyChunks)
                );
                MemZero(
                    &Request->CompletedBodyChunks,
                    sizeof(Request->CompletedBodyChunks)
                );
                Request->SafeRing = SafeRing;
                Request->ID = Params.ID;
                Request->ReceivedStatusCode = 0;
                Request->ReceivedTotalResponseBytes = 0;
                Request->TotalResponseBytesSent = 0;
            }

            if (Request) {
                CURL* EasyHandle = Request->EasyHandle;
                b32 Okay = (EasyHandle && LINUX_HTTP_STATE->MultiHandle);

                if (Okay) {
                    HTTPMethodKind MethodKind = Params.Method;
                    Str8 URL = ArenaPushStrCpy(Request->MemPool, Params.URL);
                    Str8 Body = ArenaPushStrCpy(Request->MemPool, Params.Body);
                    curl_slist* Headers = NULL;

                    if ((u32) MethodKind >= HTTP_METHOD_KIND_COUNT)
                        MethodKind = HTTP_METHOD_KIND_GET;

                    // NOTE: a header with no value takes out the one that
                    //     : curl would add, which WinHTTP does not send
                    LinuxHTTPPushHeader(
                        Request->MemPool,
                        &Headers,
                        "Accept:"_s8,
                        ""_s8
                    );
                    LinuxHTTPPushHeader(
                        Request->MemPool,
                        &Headers,
                        "Expect:"_s8,
                        ""_s8
                    );

                    if (Params.UserAgent.Size) {
                        LinuxHTTPPushHeader(
                            Request->MemPool,
                            &Headers,
                            "User-Agent: "_s8,
                            Params.UserAgent
                        );
                    }

                    if (Params.Authorisation.Size) {
                        LinuxHTTPPushHeader(
                            Request->MemPool,
                            &Headers,
                            "Authorization: "_s8,
                            Params.Authorisation
                        );
                    }

                    if (Params.ContentType.Size) {
                        LinuxHTTPPushHeader(
                            Request->MemPool,
                            &Headers,
                            "Content-Type: "_s8,
                            Params.ContentType
                        );
                    } else {
                        LinuxHTTPPushHeader(
                            Request->MemPool,
                            &Headers,
                            "Content-Type:"_s8,
                            ""_s8
                        );
                    }

                    // NOTE: the handle is reused, which keeps its
                    //     : connections alive for the next request
                    curl_easy_reset(EasyHandle);
                    Request->ErrorBuffer[0] = 0;
                    curl_easy_setopt(EasyHandle, CURLOPT_ERRORBUFFER, Request->ErrorBuffer);
                    curl_easy_setopt(EasyHandle, CURLOPT_URL, (char*) URL.Str);
                    curl_easy_setopt(EasyHandle, CURLOPT_DEFAULT_PROTOCOL, "https");
                    curl_easy_setopt(EasyHandle, CURLOPT_PROTOCOLS_STR, "http,https");
                    curl_easy_setopt(EasyHandle, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
                    curl_easy_setopt(EasyHandle, CURLOPT_PROXY, "");
                    curl_easy_setopt(EasyHandle, CURLOPT_NOSIGNAL, 1L);
                    curl_easy_setopt(EasyHandle, CURLOPT_FOLLOWLOCATION, 1L);
                    curl_easy_setopt(EasyHandle, CURLOPT_MAXREDIRS, 10L);
                    curl_easy_setopt(EasyHandle, CURLOPT_CONNECTTIMEOUT, 60L);
                    curl_easy_setopt(EasyHandle, CURLOPT_LOW_SPEED_LIMIT, 1L);
                    curl_easy_setopt(EasyHandle, CURLOPT_LOW_SPEED_TIME, 30L);
                    curl_easy_setopt(EasyHandle, CURLOPT_BUFFERSIZE, (long) LINUX_HTTP_RECEIVE_BUFFER_SIZE);
                    curl_easy_setopt(EasyHandle, CURLOPT_HTTPHEADER, Headers);
                    curl_easy_setopt(EasyHandle, CURLOPT_WRITEFUNCTION, LinuxHTTPWriteFunc);
                    curl_easy_setopt(EasyHandle, CURLOPT_WRITEDATA, Request);
                    curl_easy_setopt(EasyHandle, CURLOPT_PRIVATE, Request);

                    // NOTE: curl picks GET or POST from whether there is a
                    //     : body, and any other method is named over that
                    b32 HasBody = (
                        Body.Size ||
                        MethodKind == HTTP_METHOD_KIND_POST ||
                        MethodKind == HTTP_METHOD_KIND_PUT ||
                        MethodKind == HTTP_METHOD_KIND_PATCH
                    );
                    HTTPMethodKind CurlMethodKind = HasBody
                        ? HTTP_METHOD_KIND_POST
                        : HTTP_METHOD_KIND_GET;

                    if (HasBody) {
                        curl_easy_setopt(EasyHandle, CURLOPT_POSTFIELDS, (char*) Body.Str);
                        curl_easy_setopt(EasyHandle, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t) Body.Size);
                    }

                    if (MethodKind == HTTP_METHOD_KIND_HEAD) {
                        curl_easy_setopt(EasyHandle, CURLOPT_NOBODY, 1L);
                    } else if (MethodKind != CurlMethodKind) {
                        curl_easy_setopt(
                            EasyHandle,
                            CURLOPT_CUSTOMREQUEST,
                            LINUX_HTTP_METHOD_NAMES[MethodKind]
                        );
                    }
                }

                AtomicExchangeU32(
                    &Request->RequestStatus,
                    Okay
                        ? LINUX_HTTP_REQUEST_STATUS_KIND_SEND_PENDING
                        : LINUX_HTTP_REQUEST_STATUS_KIND_FAILED,
                    MEM_ORDER_SEQ_CST
                );

                if (Okay)
                    curl_multi_wakeup(LINUX_HTTP_STATE->MultiHandle);
            }

            ReleaseScratch(Scratch);

            if (!FreeSlotIndex || !RequestData.Size)
                break;
        }
    }

    LaneSync();

    // NOTE: push response output, and complete the requests whose final
    //     : record is out
    {
        r1u64 Range = LaneRange(LINUX_HTTP_MAX_ACTIVE_REQUESTS);

        for (u64 Index = Range.Min; Index < Range.Max; ++Index) {
            LinuxHTTPRequest* Request = &LINUX_HTTP_STATE->ActiveRequests[Index];

            if (!Request->Active)
                continue;

            // NOTE: the status is read before the chunks are taken. a
            //     : transfer that is done has pushed all of its body, so
            //     : what is taken after is the whole rest of it.
            LinuxHTTPRequestStatusKind RequestStatus = AtomicLoadU32(
                &Request->RequestStatus,
                MEM_ORDER_SEQ_CST
            );
            b32 IsDone = (
                RequestStatus == LINUX_HTTP_REQUEST_STATUS_KIND_COMPLETED ||
                RequestStatus == LINUX_HTTP_REQUEST_STATUS_KIND_FAILED
            );
            b32 ShouldPush = FALSE;
            HTTPStatusCode StatusCode = 0;
            u64 TotalResponseBytes = 0;
            Str8List TakenBodyChunks = {};

            MutexLock(Request->ReceivedMtx);
            ShouldPush = (
                IsDone ||
                (
                    Request->ReceivedBodyChunks.TotalSize +
                    Request->CompletedBodyChunks.TotalSize
                ) >= Request->SafeRing->Ring->Size / 2
            );

            if (ShouldPush) {
                Arena* TakenBodyMemPool = Request->ReceivedBodyMemPool;

                Request->ReceivedBodyMemPool = Request->TakenBodyMemPool;
                Request->TakenBodyMemPool = TakenBodyMemPool;
                TakenBodyChunks = Request->ReceivedBodyChunks;
                MemZero(
                    &Request->ReceivedBodyChunks,
                    sizeof(Request->ReceivedBodyChunks)
                );
                StatusCode = Request->ReceivedStatusCode;
                TotalResponseBytes = Request->ReceivedTotalResponseBytes;
            }

            MutexUnlock(Request->ReceivedMtx);

            if (!ShouldPush)
                continue;

            TempArena Scratch = GetScratch(NULL, 0);
            b32 FinalPushed = FALSE;

            ListPushCat(&Request->CompletedBodyChunks, &TakenBodyChunks);

            Str8 Body = StrListJoin(
                Scratch.MemPool,
                &Request->CompletedBodyChunks,
                NULL
            );

            ArenaClear(Request->TakenBodyMemPool);
            ArenaClear(Request->CompletedBodyMemPool);
            MemZero(
                &Request->CompletedBodyChunks,
                sizeof(Request->CompletedBodyChunks)
            );

            u64 MaxRecordSize = Request->SafeRing->Ring->Size;
            u64 BytesPerRecordHeader = (
                sizeof(u64) +
                sizeof(u64) +
                sizeof(u64) +
                sizeof(u64) +
                sizeof(b32) +
                sizeof(HTTPStatusCode)
            );

            for (
                u64 Offset = 0, NextOffset = 0;
                Offset <= Body.Size;
                Offset = NextOffset
            ) {
                u64 BodyDataSize = Body.Size - Offset;

                if (BytesPerRecordHeader + BodyDataSize > MaxRecordSize)
                    BodyDataSize = MaxRecordSize - BytesPerRecordHeader;

                NextOffset = Offset + BodyDataSize;

                b32 IsFinal = (NextOffset == Body.Size && IsDone);
                b32 DataRemaining = !IsFinal;
                Str8 RecordData = {};

                if (IsFinal || NextOffset != Offset) {
                    Str8List Chunks = {};
                    u64 RecordSize = BytesPerRecordHeader + (NextOffset - Offset);

                    ListPush(
                        Scratch.MemPool,
                        &Chunks,
                        Str8Struct(&RecordSize)
                    );
                    ListPush(
                        Scratch.MemPool,
                        &Chunks,
                        Str8Struct(&Request->ID)
                    );
                    ListPush(
                        Scratch.MemPool,
                        &Chunks,
                        Str8Struct(&Request->TotalResponseBytesSent)
                    );
                    ListPush(
                        Scratch.MemPool,
                        &Chunks,
                        Str8Struct(&TotalResponseBytes)
                    );
                    ListPush(
                        Scratch.MemPool,
                        &Chunks,
                        Str8Struct(&DataRemaining)
                    );
                    ListPush(
                        Scratch.MemPool,
                        &Chunks,
                        Str8Struct(&StatusCode)
                    );
                    ListPush(
                        Scratch.MemPool,
                        &Chunks,
                        StrSub(
                            Body,
                            Rng(Offset, NextOffset)
                        )
                    );
                    RecordData = StrListJoin(
                        Scratch.MemPool,
                        &Chunks,
                        NULL
                    );
                }

                b32 PushFailed = TRUE;

                if (RecordData.Size) {
                    ByteRingGuard G = SafeByteRingOpen(Request->SafeRing);

                    PushFailed = !SafeByteRingWriteOrWait(
                        &G,
                        RecordData.Size,
                        RecordData.Str,
                        0
                    );
                    SafeByteRingClose(&G);
                }

                if (PushFailed) {
                    Str8 UnPushedBodyChunk = StrSub(
                        Body,
                        Rng(Offset, Body.Size)
                    );

                    if (UnPushedBodyChunk.Size) {
                        ListPush(
                            Request->CompletedBodyMemPool,
                            &Request->CompletedBodyChunks,
                            ArenaPushStrCpy(
                                Request->CompletedBodyMemPool,
                                UnPushedBodyChunk
                            )
                        );
                    }
                }

                if (!PushFailed) {
                    Request->TotalResponseBytesSent += (NextOffset - Offset);
                    FinalPushed = IsFinal;
                }

                // NOTE: the final record ends the loop, or a body that is
                //     : not empty would be followed by a second, empty one
                if (FinalPushed || NextOffset == Offset || PushFailed)
                    break;
            }

            // NOTE: a final record that did not fit in the ring is tried
            //     : again on the next tick, so the request stays active
            if (FinalPushed) {
                Request->Active = FALSE;
                ArenaClear(Request->MemPool);
            }

            ReleaseScratch(Scratch);
        }

        LaneSync();
    }
}

b32
HTTPPushRequest(
    OUT SafeByteRing* SafeRing,
    HTTPRequestParams* Params,
    u64 EndTimeUSecs
) {
    TempArena Scratch = GetScratch(NULL, 0);
    b32 Result = FALSE;
    Str8 Data = {};
    Str8List Chunks = {};

    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&SafeRing)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&Params->ID)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&Params->Method)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&Params->URL.Size)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Params->URL
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&Params->Body.Size)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Params->Body
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&Params->UserAgent.Size)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Params->UserAgent
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&Params->Authorisation.Size)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Params->Authorisation
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Str8Struct(&Params->ContentType.Size)
    );
    ListPush(
        Scratch.MemPool,
        &Chunks,
        Params->ContentType
    );

    u64 DataSize = Chunks.TotalSize;

    ListPushFront(Scratch.MemPool, &Chunks, Str8Struct(&DataSize));
    Data = StrListJoin(
        Scratch.MemPool,
        &Chunks,
        NULL
    );

    if (Data.Size < LINUX_HTTP_STATE->RequestSafeRing->Ring->Size) {
        ByteRingGuard G = SafeByteRingOpen(
            LINUX_HTTP_STATE->RequestSafeRing
        );

        Result = SafeByteRingWriteOrWait(
            &G,
            Data.Size,
            Data.Str,
            EndTimeUSecs
        );
        SafeByteRingClose(&G);
    }

    ReleaseScratch(Scratch);

    return Result;
}

b32
HTTPPopResponse(
    Arena* MemPool,
    OUT SafeByteRing* SafeRing,
    OUT HTTPResponse* Response,
    u64 EndTimeUSecs
) {
    ByteRingGuard G = SafeByteRingOpen(SafeRing);
    u64 DataSize = 0;
    b32 Result = SafeByteRingReadStructOrWait(
        &G,
        &DataSize,
        EndTimeUSecs
    );

    if (Result) {
        TempArena Scratch = GetScratch(&MemPool, 1);
        u64 DataSizeLessSizePrefix = DataSize - sizeof(DataSize);
        Str8 Data = {};

        Data.Size = DataSizeLessSizePrefix;
        Data.Str = ArenaPushArrayZero(
            Scratch.MemPool,
            u8,
            Data.Size
        );
        SafeByteRingReadOrWait(
            &G,
            Data.Size,
            Data.Str,
            U64_MAX
        );

        u64 Offset = 0;

        Offset += SerialPopStruct(Data, Offset, &Response->ID);
        Offset += SerialPopStruct(Data, Offset, &Response->StartOffset);
        Offset += SerialPopStruct(Data, Offset, &Response->EndOffset);
        Offset += SerialPopStruct(Data, Offset, &Response->HasExtra);
        Offset += SerialPopStruct(Data, Offset, &Response->Code);
        Response->Body.Size = Data.Size - Offset;
        Response->Body.Str = ArenaPushArrayZero(
            MemPool,
            u8,
            Response->Body.Size
        );
        Offset += SerialPop(
            Data,
            Offset,
            Response->Body.Str,
            Response->Body.Size,
            1
        );
        ReleaseScratch(Scratch);
    }

    SafeByteRingClose(&G);

    return Result;
}
