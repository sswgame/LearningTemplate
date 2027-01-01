/**
 * @file NetRequestClient.h
 * @brief 서비스 요청-응답(복제용 RPC 아님)을 제공합니다. 요청 ID, 시한, 취소, 멱등 키를 다루며 Request, Response, Cancel 프레임 위에서 동작합니다.
 * @details 와이어 형식(본문은 `BitWriter`)은 다음과 같다.
 *          Request 는 `varuint 요청 ID`, 16비트 메서드, `varuint 시한(ms)`, 1비트 키 있음, [32 x 4비트 키], 1비트 추적 ID 있음, [32 x 4비트 추적 ID], 바이트 정렬, 본문 순서다.
 *          Response 는 `varuint 요청 ID`, 8비트 상태, 바이트 정렬, 본문 순서다. Cancel 은 `varuint 요청 ID` 하나다.
 *          요청 ID는 클라이언트마다 1부터 증가한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Hash/ID128.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Log/LogRecord.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Clock.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Network/Transport/Stream/StreamFrameDecoder.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class NetRequestServer;
    class StreamMessageEndpoint;

    /**
     * @brief 멱등 키가 있는 요청의 응답을 서버가 기억할지입니다. 기억하면 같은 키의 재시도는 처리기를 거치지 않고 그 응답을 받는다.
     * @details 결과가 "같은 키로 다시 시도하라"(대기 · 충돌 · 일시 장애)면 기억하지 않는다 — 기억하면 재시도가 영원히 같은 답을 받는다. Stripe 멱등 키가 재시도할 오류를 저장하지 않는 것과 같다(기억에 의존).
     */
    ENUM()
    enum class NetResponseRetention : uint8
    {
        Keep,    ///< 끝난 결과다. 같은 키의 재시도는 이 응답을 받는다
        Discard, ///< 다시 시도할 결과다. 같은 키의 재시도는 처리기가 다시 처리한다(처리 중에 기다리던 같은 키 요청은 이 응답을 함께 받는다)
    };

    // NOLINTBEGIN(readability-enum-initial-value): 와이어 값은 적어 두고 `Count` 는 마지막 다음 값으로 따라온다 — 새 값을 더할 때 고칠 줄이 하나다
    /** @brief 응답 상태입니다. 값은 와이어 형식입니다(Response 의 8비트 상태). 바꾸지 말고 새 값은 `Count` 앞에 더한다. */
    ENUM()
    enum class NetRequestStatus : uint8
    {
        Ok               = 0,
        ApplicationError = 1, ///< 처리기가 거절했다. 본문에 키트의 오류 코드가 있다.
        DeadlineExceeded = 2, ///< 시한 안에 응답이 없다(클라이언트가 스스로 끝낸다).
        Cancelled        = 3, ///< 이쪽이 취소했다.
        ConnectionLost   = 4, ///< 응답 전에 연결이 닫혔다.
        UnknownMethod    = 5, ///< 서버에 그 메서드가 없다.
        Malformed        = 6, ///< 요청 헤더가 깨졌다.
        Overloaded       = 7, ///< 서버의 진행 중 요청이 상한을 넘었다.
        TooLarge         = 8, ///< 요청이나 응답이 프레임 상한(`StreamEndpointDesc::_maxFrameBodySize`)을 넘어 보내지 못했다. 연결은 그대로다.
        Count,
    };
    // NOLINTEND(readability-enum-initial-value)

    struct NetRequestParams
    {
        Duration          _timeout{ Duration::fromSeconds( 10 ) }; ///< 클라이언트 시한. 서버에도 남은 시간을 실어 보낸다(와이어는 밀리초).
        NetIdempotencyKey _idempotencyKey{};                       ///< 상태를 바꾸는 요청(거래, 구매)은 반드시 채운다.
        LogTraceID        _traceID{};                              ///< 요청 추적 ID. 비어 있으면 보내는 스레드의 로그 컨텍스트(`LogContext::getCurrent`) 값을 싣는다.
    };

    /** @brief 받은 응답입니다. 본문은 콜백이 도는 동안만 유효합니다. */
    struct NetResponse
    {
        const uint8*     _pBody{ nullptr };
        uint64           _requestID{ 0 };
        int32            _bodySize{ 0 };
        uint16           _method{ 0 };
        NetRequestStatus _status{ NetRequestStatus::Ok };
    };

    /** @brief 서버가 처리 중인 요청 하나를 가리키는 토큰입니다. 나중에(비동기 처리나 DB 호출 뒤) `respond` 할 때 씁니다. */
    struct NetRequestToken
    {
        StreamConnectionHandle _handle{};
        uint64                 _requestID{ 0 };
        uint32                 _serial{ 0 }; ///< 서버 안의 일련번호. 같은 요청 ID를 다시 쓴 연결과 섞이지 않게 한다.
        uint16                 _method{ 0 };
    };

    /** @brief 서버 처리기에 넘기는 요청입니다. 본문은 콜백이 도는 동안만 유효합니다. */
    struct NetRequestContext
    {
        NetRequestToken      _token{};
        NetIdempotencyKey    _idempotencyKey{};
        LogTraceID           _traceID{};        ///< 요청 헤더의 추적 ID(없으면 서버가 만든다). 처리기는 {추적 ID, 주체} 로그 컨텍스트 안에서 불린다.
        uint64               _principalID{ 0 }; ///< `NetRequestServer::setPrincipal` 로 붙인 주체(로그인한 계정). 없으면 0.
        MonotonicNanoseconds _deadline{};       ///< 서버 단조 시계로 이 시각까지 답하지 않으면 클라이언트는 이미 포기한 것이다.
        const uint8*         _pBody{ nullptr };
        int32                _bodySize{ 0 };
    };

    struct NetRequestServerDesc
    {
        int32 _maxInFlightPerConnection{ 64 }; ///< 진행 중인 요청이 이 수를 넘으면 Overloaded 로 응답한다.
        int32 _maxIdempotencyEntries{ 100000 };
        int64 _maxIdempotencyBytes{ 64 * static_cast<int64>( constant::memory::kBytesPerMegabyte ) }; ///< 기억한 응답 본문의 합. 넘으면 오래된 것부터 잊는다 — 개수만 세면 1 MiB 응답 10 만 개(100 GiB)를 600 초 들고 있을 수 있었다(감사 N-12)
        /// 주체(주체가 없으면 연결) 하나가 쥘 수 있는 멱등 기억 수 · 응답 본문 바이트. 넘으면 그 주인의 새 키는 Overloaded 로 답한다 — 서버 전체 상한만 두면
        /// 한 계정이 키를 몰아 보내 다른 계정의 끝난 기억을 밀어내고, 밀려난 쪽의 재시도가 처리기를 다시 돌렸다(이중 처리). 전체 상한도 함께 본다(연결 범위 주인은 재접속으로 늘어난다).
        int32    _maxIdempotencyEntriesPerOwner{ 4096 };
        int64    _maxIdempotencyBytesPerOwner{ 8 * static_cast<int64>( constant::memory::kBytesPerMegabyte ) };
        Duration _idempotencyTTL{ Duration::fromSeconds( 600 ) };    ///< 응답을 기억하는 시간. 재접속과 재시도 윈도우보다 길게 잡는다.
        Duration _maxRequestTimeout{ Duration::fromSeconds( 300 ) }; ///< 클라이언트가 요청 머리에 적을 수 있는 시한 상한. 넘으면 Malformed 로 답한다(gRPC 서버의 deadline 상한 자리)
        /// 처리기에 닿지 않고 이 서버가 끝내는 요청(깨진 머리 · 모르는 메서드 · 과부하 · 기억한 응답 · 같은 키 대기)을 연결마다 1 초에 받는 수. 넘으면 연결을 닫는다.
        /// 위의 요청 창은 처리기 안에서 세어 이런 요청을 보지 못한다. 한꺼번에 몰린 정상 클라이언트가 걸리지 않게 `_maxInFlightPerConnection` 보다 크게 둔다
        int32 _maxRefusedRequestsPerSecond{ 128 };
    };

    /**
     * @brief 서버의 메서드 처리 함수입니다(`NetRequestServer::registerMethod`). 요청 하나를 처리한다 — 바로 `respond` 하거나, 토큰을 보관했다가 나중에
     *        한 번만 `respond` 한다. 어떤 잠금도 잡지 않은 채 불린다. 주인은 메서드를 등록한 동안 살아 있어야 한다.
     */
    using NetRequestFunction = Delegate<void( NetRequestServer& server, const NetRequestContext& context )>;

    /**
     * @class NetRequestClient
     * @brief 요청을 보내고, 응답, 시한, 취소, 연결 끊김, 과부하를 콜백 하나로 정확히 한 번 알립니다.
     * @details 콜백은 `handleFrame`, `update`, `onConnectionClosed` 를 부른 스레드(`poll` 스레드)에서 실행됩니다. 보내지 못한 경우만 `sendRequest` 를 부른 스레드에서 실행됩니다.
     * @code
     *     const uint64 requestID = _requestClient.sendRequest( handle, LoginMethod::kLogin, body.data(), size, params,
     *                                                           SW_DELEGATE_METHOD( Delegate<void( const NetResponse& )>, &LoginClient::onLoginResponse, this ) );
     *     // 리스너에서:
     *     void onEndpointFrame( handle, type, pBody, size ) { if ( _requestClient.handleFrame( handle, type, pBody, size ) ) return; ... }
     *     void onEndpointClosed( handle, reason )          { _requestClient.onConnectionClosed( handle ); }
     *     // 틱: _requestClient.update();                    // 시한
     * @endcode
     */
    REFLECT( DevReflect )
    class SW_API NetRequestClient
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr int32 kDefaultMaxPendingRequests = 1024;

        /** @brief 요청 시한을 실제 단조 시계로 잽니다. */
        NetRequestClient();
        /** @brief 요청 시한을 @p clock 으로 잽니다(테스트는 `ManualClock` 을 밀어 잠들지 않고 시한을 넘긴다). 시계는 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        explicit NetRequestClient( ClockReference clock );

        void initialize( StreamMessageEndpoint* pEndpoint, int32 maxPendingRequests = kDefaultMaxPendingRequests );
        /** @brief 남은 요청을 Cancelled 로 끝냅니다. */
        void shutdown();

        /** @brief 요청을 보내고 요청 ID를 반환합니다. 0이면 보내지 못한 것이며, 이때 콜백은 이미 ConnectionLost 나 Overloaded 로 불렸습니다. */
        uint64 sendRequest( StreamConnectionHandle handle, uint16 method, const uint8* pBody, int32 bodySize, const NetRequestParams& params,
                            Delegate<void( const NetResponse& )> onResponse );
        /** @brief 요청을 취소합니다. 서버에 Cancel 을 보내고 콜백을 Cancelled 로 바로 부릅니다. 이미 끝났으면 false 를 반환합니다. */
        bool cancel( uint64 requestID );

        /** @brief Response 프레임이면 처리하고 true 를 반환합니다. */
        [[nodiscard]] bool handleFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize );
        void               onConnectionClosed( StreamConnectionHandle handle );
        /** @brief 시한이 지난 요청을 DeadlineExceeded 로 끝냅니다. */
        void update();

    public:
        struct Pending
        {
            Delegate<void( const NetResponse& )> _onResponse{};
            StreamConnectionHandle               _handle{};
            MonotonicNanoseconds                 _deadline{};
            uint16                               _method{ 0 };
        };

    private:
        static void complete( uint64 requestID, const Pending& pending, NetRequestStatus status, const uint8* pBody, int32 bodySize );
        /** @brief @p shouldComplete 가 참인 대기 요청을 잠금 아래 표에서 꺼내고, 잠금 밖에서 @p status 로 끝냅니다(연결 닫힘 · 시한). */
        template <typename TPredicate>
        void completeWhere( TPredicate shouldComplete, NetRequestStatus status );

    private:
        ClockReference _clock; ///< 요청 시한을 재는 시계
        PROPERTY( NoSave )
        mutable mutex             _mutex;
        int32 _maxPendingRequests SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        unordered_map<uint64, Pending> _mapPending SW_GUARDED_BY( _mutex );
        BitWriter _writer                          SW_GUARDED_BY( _mutex ); ///< 비밀 쓰개(`BitWriter::makeSecret`)다. 로그인 비밀번호 · 토큰 요청 본문이 지나가므로 다시 쓸 때 · 사라질 때 지운다.
        StreamMessageEndpoint* _pEndpoint          SW_GUARDED_BY( _mutex );
        IDAllocator<uint64> _requestIDAllocator    SW_GUARDED_BY( _mutex );
    };

    /** @brief 요청 · 응답 프레임 머리의 128 비트 값과 몸 위치를 다루는 함수 묶음입니다(와이어 형식은 파일 머리). 쓰는 쪽(`NetRequestClient`)과 읽는 쪽(`NetRequestServer`)이 같은 함수를 쓴다. */
    struct NetRequestWire
    {
        static constexpr int32  kBitsPerByte   = 8;
        static constexpr uint32 kWordBits      = 32; ///< 와이어의 단어 — 64 비트 값은 위 단어가 먼저다
        static constexpr int32  kHalfID128Bits = 64;
        static constexpr int32  kMethodBits    = 16; ///< 요청 머리의 메서드 번호(`uint16`)
        static constexpr int32  kStatusBits    = 8;  ///< 응답 머리의 상태(`NetRequestStatus`)

        /** @brief 바이트 정렬한 뒤의 몸 — 읽은 비트를 바이트로 올림한 위치부터 끝까지입니다. */
        static void findPayload( const BitReader& reader, const uint8* pBody, int32 bodySize, const uint8*& pOutPayload, int32& outPayloadSize )
        {
            const int32 offset = ( reader.getBitPosition() + kBitsPerByte - 1 ) / kBitsPerByte;
            pOutPayload        = pBody + offset;
            outPayloadSize     = bodySize - offset;
        }

        /** @brief 128 비트 값을 32 비트씩 위에서부터 씁니다(와이어 형식 `[32 x 4비트]`). */
        template <typename TTag>
        static void writeID128( BitWriter& writer, const ID128<TTag>& value )
        {
            writer.writeBits64( swapWords( value.getHigh() ), kHalfID128Bits );
            writer.writeBits64( swapWords( value.getLow() ), kHalfID128Bits );
        }

        /** @brief `writeID128` 이 쓴 값을 @p TID(`LogTraceID` · `NetIdempotencyKey`)로 읽습니다. 두 읽기를 한 식에 두면 차례가 정해지지 않아 문장으로 나눈다. */
        template <typename TID>
        static TID readID128( BitReader& reader )
        {
            const uint64 high = swapWords( reader.readBits64( kHalfID128Bits ) );
            const uint64 low  = swapWords( reader.readBits64( kHalfID128Bits ) );
            return TID{ high, low };
        }

    private:
        /** @brief 64 비트의 위 · 아래 32 비트를 맞바꿉니다. `writeBits64` 는 아래 32 비트를 먼저 쓰는데 이 와이어는 위 32 비트가 먼저라 바꿔 넘긴다. */
        static constexpr uint64 swapWords( uint64 value ) { return ( value << kWordBits ) | ( value >> kWordBits ); }
    };
} // namespace sw
