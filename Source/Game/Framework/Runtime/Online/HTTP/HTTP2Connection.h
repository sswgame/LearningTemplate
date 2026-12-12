/**
 * @file HTTP2Connection.h
 * @brief HTTP/2 클라이언트 연결 하나의 상태 기계입니다(RFC 9113). 연결 서문 · SETTINGS · 스트림 · 흐름 제어 · PING · GOAWAY 를 다루고 요청마다 응답 하나를 만듭니다(온라인 키트 G4, H2-4).
 * @details - 소켓과 TLS 를 모른다. 받은 평문 바이트를 `feed` 로 넣으면 보낼 바이트가 `outBytes` 뒤에 붙고, 끝난 응답은 `takeResponses` 로 꺼낸다(`HTTPClient` 가 길을 잇는다). 시계도 모른다 — 시한은 부르는 쪽이 `cancel` 로 건다.
 *          - 요청 하나는 응답 하나로 반드시 끝난다(실패도 `_bTransportFailed` 응답). 같은 요청 id 로 두 번 끝나지 않는다.
 *          - 동시 스트림 상한(상대의 SETTINGS)을 넘는 요청은 줄을 서고 스트림이 끝나면 열린다. 연결 · 스트림의 보내기 창이 모자라면 본문은 WINDOW_UPDATE 가 올 때까지 기다린다.
 *          - 받은 DATA 는 쓰는 대로 곧바로 창을 돌려준다(연결 · 스트림 WINDOW_UPDATE). 응답 본문이 상한(`_maxResponseBodyBytes`)을 넘으면 그 스트림만 취소한다.
 *          - 부호기는 동적 표를 쓰지 않으므로 상대의 HEADER_TABLE_SIZE 에 기대지 않는다. 헤더 블록 하나가 프레임 상한(상대의 MAX_FRAME_SIZE)을 넘으면 그 요청은 실패다(CONTINUATION 쓰기는 없다).
 *          - 연결 오류(틀린 프레임 · 압축 상태 오류 · 흐름 제어 위반)는 `feed` 가 false 와 이유를 주고 모든 요청을 실패로 끝낸다 — 부르는 쪽이 전송을 닫는다. 푸시는 켜지 않는다(PUSH_PROMISE 는 연결 오류).
 *          한 스레드가 쓴다(`HTTPClient` 가 잠금 안에서 부른다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/deque.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/HTTP/HPACKDecoder.h"
#include "Game/Framework/Runtime/Online/HTTP/HTTP2FrameHeader.h"

namespace sw
{
    /** @brief HTTP/2 오류 코드입니다(RFC 9113 7절). */
    struct HTTP2ErrorCode
    {
        static constexpr uint32 kNoError          = 0;
        static constexpr uint32 kProtocolError    = 1;
        static constexpr uint32 kFlowControlError = 3;
        static constexpr uint32 kFrameSizeError   = 6;
        static constexpr uint32 kCancel           = 8;
        static constexpr uint32 kCompressionError = 9;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief HPACK 으로 쓴 요청 하나(헤더 블록 + 본문)입니다. `HTTP2Connection::encodeRequest` 가 만듭니다.
     * @details 헤더 블록에는 `authorization` 의 토큰이, 본문에는 키 · 토큰이 평문으로 실리므로 둘 다 지우는 버퍼다. 연결이 서기를 기다리는 요청도 이 꼴로 들어 `HTTPClientRequest` 사본을 두지 않는다.
     */
    struct HTTP2EncodedRequest
    {
        SecretBuffer _listHeaderBlock{};
        SecretBuffer _bodyBytes{};
    };

    /** @brief 연결 설정입니다. */
    struct HTTP2ConnectionDesc
    {
        /// 게임 클라이언트 프로세스의 HTTP 클라이언트(텔레메트리 올리기 · PKCE 토큰 교환)가 `_maxControlRepliesPerSecond` 에 넣는 값입니다.
        /// 서버는 온라인 서버 설정(`_maxHTTP2ControlRepliesPerSecond`)에서 읽는다. 클라이언트에는 그 설정 파일이 없어 코드가 정한다(서버 견본 설정과 같은 값).
        static constexpr int32 kGameClientControlRepliesPerSecond = 32;

        /** @brief 게임 클라이언트 프로세스의 HTTP 클라이언트가 `HTTPClient::initialize` 에 넘기는 설정입니다(제어 프레임 상한만 채운 기본값). */
        static HTTP2ConnectionDesc makeGameClient()
        {
            HTTP2ConnectionDesc settings;
            settings._maxControlRepliesPerSecond = kGameClientControlRepliesPerSecond;
            return settings;
        }

        int32 _maxResponseBodyBytes{ HTTPConstant::kDefaultMaxBodyBytes };
        /// 머리 상한 둘은 HTTP/1.1 응답 머리 상한(`HTTPConstant::kMaxHeaderBytes`)과 같다. 한 클라이언트가 협상한 프로토콜에 따라 상한이 느슨해지지 않게 한다.
        int32  _maxHeaderBlockBytes{ HTTPConstant::kMaxHeaderBytes };                       ///< 받는 헤더 블록(HEADERS + CONTINUATION)의 합 상한. 넘으면 연결 오류
        uint32 _maxHeaderListBytes{ static_cast<uint32>( HTTPConstant::kMaxHeaderBytes ) }; ///< 푼 헤더 목록의 상한(SETTINGS_MAX_HEADER_LIST_SIZE 로 알린다). 넘으면 연결 오류
        int32  _maxControlRepliesPerSecond{ 0 };                                            ///< 필수(1 이상. 서버는 온라인 서버 설정, 게임 클라이언트는 `kGameClientControlRepliesPerSecond`). 1 초 동안 답하는 PING · SETTINGS 수. 넘으면 연결 오류(제어 프레임 홍수, CVE-2019-9512 · 9515)
    };
} // namespace sw

namespace sw
{
    /**
     * @class HTTP2Connection
     * @brief 클라이언트 쪽 HTTP/2 연결입니다.
     */
    class SW_GAME_API HTTP2Connection
    {
    public:
        static constexpr uint32 kDefaultWindowSize = 65535; ///< 연결 · 스트림 창의 처음 크기(RFC 9113 6.9.2)
        static constexpr int64  kMaxWindowSize     = 0x7FFFFFFF;
        static constexpr uint32 kMinMaxFrameSize   = 16384;
        static constexpr uint32 kMaxMaxFrameSize   = 0xFFFFFFu;
        static constexpr uint32 kUnlimitedStreams  = 0xFFFFFFFFu;
        static constexpr size_t kPingOpaqueSize    = 8;

        explicit HTTP2Connection( const HTTP2ConnectionDesc& settings );

        HTTP2Connection( const HTTP2Connection& )            = delete;
        HTTP2Connection& operator=( const HTTP2Connection& ) = delete;

        /**
         * @brief @p request 를 HPACK 헤더 블록과 본문으로 씁니다. 연결 상태와 무관합니다(부호기가 동적 표를 쓰지 않는다). 헤더 이름이 비었으면 false 입니다.
         * @param url 는 `https://` 로 나눈 주소(`:authority` · `:path` 가 된다).
         */
        [[nodiscard]] static bool encodeRequest( const HTTPClientRequest& request, const HTTPAddress& url, HTTP2EncodedRequest& outRequest );

        /** @brief 연결 서문과 첫 SETTINGS(푸시 끔)를 @p outBytes 에 씁니다. TLS 가 선 뒤 한 번 부릅니다. */
        void start( SecretBuffer& outBytes );
        /**
         * @brief 요청 하나를 보냅니다(동시 스트림 상한이면 줄을 선다). 보내지 못하는 요청(연결이 쓸 수 없음 · 헤더가 프레임을 넘음)은 실패 응답으로 끝납니다.
         * @param requestID 0 이 아닌 요청 id(응답의 `_requestID`).
         */
        void submit( uint64 requestID, HTTP2EncodedRequest&& request, SecretBuffer& outBytes );
        /** @brief 받은 평문 바이트를 먹입니다. @p now 로 제어 프레임 답의 1 초 창을 잽니다. 실패면 연결 오류(그 이유)이고 요청은 모두 실패로 끝났습니다. */
        [[nodiscard]] expected<void> feed( const uint8* pData, size_t size, MonotonicMilliseconds now, SecretBuffer& outBytes );
        /** @brief 요청 하나를 실패(@p pFailure)로 끝내고 열린 스트림이면 RST_STREAM(CANCEL)을 씁니다. 모르는 요청 id 는 무시합니다. */
        void cancel( uint64 requestID, const utf8* pFailure, SecretBuffer& outBytes );
        /** @brief 남은 요청을 모두 실패로 끝내고 연결을 쓸 수 없게 합니다(전송이 닫혔다). */
        void failAll( const utf8* pFailure );
        /** @brief 끝난 응답을 @p outListResponse 뒤에 붙입니다. 붙인 수입니다. */
        int32 takeResponses( vector<HTTPClientResponse>& outListResponse );

        /** @brief 새 요청을 받을 수 있는가 — 시작했고 GOAWAY · 연결 오류가 없고 스트림 id 가 남았다. */
        bool isUsable() const;
        bool isStarted() const { return _bStarted == SW_TRUE; }
        bool hasGoneAway() const { return _bGoAway == SW_TRUE; }
        /** @brief 열린 스트림과 줄 선 요청의 합입니다. */
        int32 getActiveCount() const { return static_cast<int32>( _mapStream.size() + _listQueued.size() ); }
        /** @brief 지금 보낼 수 있는 연결 창(상대가 허락한 남은 바이트)입니다. */
        int64  getConnectionSendWindow() const { return _connectionSendWindow; }
        uint32 getPeerMaxFrameSize() const { return _peerMaxFrameSize; }

    private:
        struct Stream
        {
            vector<HTTPHeader> _listHeader{};
            SecretBuffer       _responseBytes{}; ///< 받은 본문(토큰 응답). 응답으로 옮긴다
            SecretBuffer       _sendBytes{};     ///< 아직 보내지 않은 요청 본문(앞 `_sendOffset` 바이트는 보냈다). 앞을 덜지 않고 오프셋으로 넘긴다(프레임마다 남은 몫을 밀지 않는다)
            size_t             _sendOffset{ 0 };
            int64              _sendWindow{ 0 };
            uint64             _requestID{ 0 };
            int32              _statusCode{ 0 };
            uint8              _bHeadDone{ SW_FALSE };
            uint8              _bRequestEnded{ SW_FALSE }; ///< END_STREAM 을 보냈다
        };

        struct Queued
        {
            HTTP2EncodedRequest _request{};
            uint64              _requestID{ 0 };
        };

        void                         openStream( Queued&& queued, SecretBuffer& outBytes );
        void                         promoteQueued( SecretBuffer& outBytes );
        void                         flushData( SecretBuffer& outBytes );
        [[nodiscard]] expected<void> handleFrame( const HTTP2FrameHeader& header, const uint8* pBody, MonotonicMilliseconds now, SecretBuffer& outBytes );
        [[nodiscard]] expected<void> handleSettings( const HTTP2FrameHeader& header, const uint8* pBody, MonotonicMilliseconds now, SecretBuffer& outBytes );
        /** @brief 답할 제어 프레임(PING · SETTINGS) 하나를 셉니다. 1 초 창에서 `_maxControlRepliesPerSecond` 를 넘으면 연결 오류입니다. */
        [[nodiscard]] expected<void> recordControlReply( MonotonicMilliseconds now );
        [[nodiscard]] expected<void> handleWindowUpdate( const HTTP2FrameHeader& header, const uint8* pBody );
        [[nodiscard]] expected<void> handleHeaders( const HTTP2FrameHeader& header, const uint8* pBody, SecretBuffer& outBytes );
        [[nodiscard]] expected<void> handleContinuation( const HTTP2FrameHeader& header, const uint8* pBody, SecretBuffer& outBytes );
        [[nodiscard]] expected<void> handleData( const HTTP2FrameHeader& header, const uint8* pBody, SecretBuffer& outBytes );
        [[nodiscard]] expected<void> finishHeaderBlock( SecretBuffer& outBytes );
        void                         handleGoAway( const HTTP2GoAway& goAway );
        void                         completeStream( uint32 streamID, SecretBuffer& outBytes );
        /** @brief 스트림 하나를 실패 응답으로 끝내고 지웁니다. @p bResetPeer 면 RST_STREAM(@p errorCode)을 씁니다. */
        void                         failStream( uint32 streamID, const utf8* pFailure, bool bResetPeer, uint32 errorCode, SecretBuffer& outBytes );
        void                         pushFailure( uint64 requestID, const utf8* pFailure );
        [[nodiscard]] expected<void> failConnection( const utf8* pReason );
        /** @brief @p error 로 연결을 실패시킵니다(모든 요청을 그 문장으로 끝낸다). */
        [[nodiscard]] expected<void> failConnection( const Error& error );

    private:
        HPACKDecoder                    _decoder;
        HTTP2ConnectionDesc             _settings;
        unordered_map<uint32, Stream>   _mapStream;
        deque<Queued>                   _listQueued; ///< 스트림 자리를 기다리는 요청(보낸 순서) — 앞에서 꺼내므로 링이다
        EventBuffer<HTTPClientResponse> _responseBuffer;
        SecretBuffer                    _inBytes;         ///< 아직 프레임으로 끊지 못한 받은 평문
        SecretBuffer                    _listHeaderBlock; ///< 이어 받는 헤더 블록(Set-Cookie 같은 자격 머리가 실릴 수 있다). 풀고 나면 지운다
        uint32                          _headerStreamID;
        int64                           _connectionSendWindow;
        int64                           _peerInitialWindow;
        uint32                          _peerMaxFrameSize;
        uint32                          _peerMaxConcurrentStreams;
        uint32                          _nextStreamID;
        uint32                          _continuationStreamID; ///< 0 이 아니면 CONTINUATION 만 와야 한다
        MonotonicMilliseconds           _controlWindowStart;   ///< 답한 제어 프레임을 세는 1 초 창의 시작
        int32                           _controlReplyCount;    ///< 이 창에서 답한 PING · SETTINGS 수
        uint8                           _bHeaderEndStream;
        uint8                           _bStarted;
        uint8                           _bGoAway;
        uint8                           _bFailed;
    };
} // namespace sw
