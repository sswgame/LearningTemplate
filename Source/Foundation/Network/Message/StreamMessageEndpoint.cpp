#include "pch.h"

#include "Foundation/Network/Message/StreamMessageEndpoint.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Serialization/VarIntUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TokenBucket.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/StreamParseResult.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 봉투 머리에서 읽은 크기입니다. */
    struct StreamEndpointDesc::CompressionDesc::EnvelopeHeader
    {
        int32 _rawSize{ 0 };    ///< 풀면 나올 크기(상한 · 비율을 지난 값)
        int32 _headerSize{ 0 }; ///< 압축 바이트가 시작하는 자리
    };

    namespace
    {
        ENUM()
        enum class EndpointEventType : uint8
        {
            Opened = 0,
            Frame,
            Closed,
        };

        struct StreamMessageEndpointInternal
        {
            static constexpr int32 kPingBodySize = 8;
            /// 받은 프레임 하나가 본문 밖에 차지하는 몫(수신 큐의 사건 칸)입니다. 읽기 멈춤의 셈에 더한다 — 본문만 세면 빈 프레임을 몰아 보내
            /// 셈이 0 인 채 사건 목록이 끝없이 늘었다. 사건 크기보다 작지 않아야 한다(아래 `static_assert`).
            static constexpr int32 kFrameOverheadBytes = 64;
            /// 단단한 상한이 전체 예산의 몇 배인가. 멈춤만으로는 연결마다 프레임 하나(1 MiB)씩 더 쌓이므로 그 합을 막는 마지막 방어선이다. 한 주소(연결 64 개)가 쌓을 수 있는
            /// 양(약 112 MiB)이 기본 예산의 두 배 아래라, 네 배면 한 주소가 상한을 채워 다른 연결을 끊게 만들지 못한다.
            static constexpr int64 kReceiveHardLimitMultiple = 4;
            /// 받은 줄(사건 목록 · 본문 아레나)이 비운 뒤에도 쥐고 있을 용량의 상한(4 MiB)이다. 엔드포인트에 두 벌뿐이라 연결마다의 상한(64 KiB)보다 넉넉히 쥐어 할당이 끓지 않는다.
            static constexpr size_t kMaxRetainedInboxBytes = static_cast<size_t>( 4 * constant::memory::kBytesPerMegabyte );
            /// 핑 · 핸드셰이크 시한을 훑는 간격입니다. poll 마다 모든 연결을 훑지 않는다(간격이 더 짧으면 그 간격).
            static constexpr Duration kSweepInterval = Duration::fromMilliseconds( 250 );

            /** @brief 모든 연결의 받은 줄 합이 넘을 수 없는 바이트입니다. 예산이 프레임 하나보다 작은 설정에서도 프레임 하나는 늘 쌓을 수 있다. */
            static int64 computeReceiveHardLimit( const StreamEndpointDesc& settings )
            {
                const int64 largestFrame = static_cast<int64>( settings._maxFrameBodySize ) + kFrameOverheadBytes;
                return kReceiveHardLimitMultiple * MathUtil::max( static_cast<int64>( settings._maxTotalPendingReceiveBytes ), largestFrame );
            }

            /**
             * @brief 풀지 않고 봉투 머리만 읽어 검사합니다. 원래 크기가 0 이거나 @p maxRawSize · 봉투 크기의 @p maxRatio 배를 넘으면, 또는 머리가 깨졌으면 비었습니다(압축 폭탄).
             * @details 받는 쪽은 이 크기로 받은 줄의 몫을 먼저 예약한 뒤 푼다.
             */
            static optional<StreamEndpointDesc::CompressionDesc::EnvelopeHeader> readEnvelopeHeader( const uint8* pData, int32 size, int32 maxRawSize, int32 maxRatio )
            {
                const bool bHasEnvelope = pData != nullptr && size >= 2;
                if ( bHasEnvelope == false || maxRatio < 1 )
                    return nullopt;
                size_t     headerSize = 1;
                uint32     rawSize    = 0;
                const bool bReadSize  = VarIntUtil::decodeVarUint32( pData, static_cast<size_t>( size ), headerSize, rawSize );
                // 몸 상한만 보면 작은 봉투 여럿이 한 청크 안에서 저마다 상한까지 불어난다. 비율은 청크 전체가 낳는 바이트를 묶는다.
                const bool bOverRatio               = static_cast<uint64>( rawSize ) > static_cast<uint64>( size ) * static_cast<uint64>( maxRatio );
                const bool bInvalidCompressedHeader = bReadSize == false || rawSize == 0 || rawSize > static_cast<uint32>( maxRawSize ) || bOverRatio;
                if ( bInvalidCompressedHeader )
                    return nullopt;
                return StreamEndpointDesc::CompressionDesc::EnvelopeHeader{ static_cast<int32>( rawSize ), static_cast<int32>( headerSize ) };
            }
        };
    } // namespace

    /**
     * @brief 엔드포인트가 보는 연결 하나입니다. I/O 스레드가 열고 닫고, 보내는 스레드는 shared_ptr 로 붙잡으므로 닫힌 뒤 지워져도 안전합니다.
     * @details 연결 잠금을 쥔 채 하는 일(`…Locked` · `closeForError`)은 잠금의 주인인 이 형식의 멤버이고 선언에 계약이 있다 — 엔드포인트의 멤버로 두면 잠금이 이 형식의 칸이라
     *          헤더의 선언에서 이름을 댈 수 없어, 잠그지 않고 부르는 자리를 잠금 분석이 보지 못한다. 설정 · 전송 · 받은 줄은 엔드포인트의 것이라 @p endpoint 로 받는다.
     */
    struct StreamMessageEndpoint::Connection
    {
        mutex                               _mutex; ///< 디코더, 보낼 프레임 버퍼, TLS 세션, 핑 몫, 읽기 멈춤 · 닫는 중 · 뗌 깃발을 보호한다.
        StreamFrameDecoder _decoder         SW_GUARDED_BY( _mutex );
        SecretBuffer _frameScratch          SW_GUARDED_BY( _mutex ); ///< 보낼 프레임을 만드는 스크래치 버퍼. 보낸 뒤 지운다(로그인 비밀번호 · 티켓이 실린다).
        unique_ptr<ITLSSession> _tlsSession SW_GUARDED_BY( _mutex ); ///< 있으면 오가는 모든 바이트가 이 세션을 지난다. 만들 때 받는다
        SecretBuffer _plainScratch          SW_GUARDED_BY( _mutex ); ///< 세션이 복호한 평문. 프레임을 푼 뒤 지운다.
        vector<uint8> _cipherScratch        SW_GUARDED_BY( _mutex ); ///< 세션이 내놓은 보낼 암호문.
        SecretBuffer _compressScratch       SW_GUARDED_BY( _mutex ); ///< 보낼 본문의 압축 봉투. 보낸 뒤 지운다.
        SecretBuffer _decompressScratch     SW_GUARDED_BY( _mutex ); ///< 받은 봉투를 푼 본문. 사건으로 옮긴 뒤 지운다.
        NetAddress                          _remote{};
        StreamConnectionHandle              _handle{};
        atomic<int64>                       _roundTripNanoseconds{ constant::invalid_index::kInt64 };
        atomic<int32>                       _pendingBytes{ 0 }; ///< 큐에 쌓였지만 아직 poll 가 넘기지 않은 본문 바이트.
        /// 엔드포인트가 연결을 끊은 이유(ProtocolError, SendQueueOverflow, ReceiveOverflow, SecurityFailure). 전송이 알려 주는 이유보다 우선한다.
        /// 쓰기는 연결 잠금 안이고, 닫힘 콜백(`onStreamClosed`)은 잠금 없이 읽는다 — 그 콜백은 연결 잠금을 쥔 채 전송을 닫는 길에서도 불려 잠금을 잡을 수 없다.
        atomic<StreamCloseReason> _errorReason{ StreamCloseReason::None };
        StreamOpenOrigin          _origin{ StreamOpenOrigin::Connected };
        atomic<bool>              _bOpenAnnounced{ false };                                         ///< 쓰기는 연결 잠금 안 — poll 의 핸드셰이크 시한이 잠금 없이 먼저 걸러 본다
        MonotonicNanoseconds      _streamOpenedTime{};                                              ///< 전송이 연 시각 — 이때부터 `_handshakeTimeout` 안에 열림이 알려져야 한다
        TokenBucket _pingBucket   SW_GUARDED_BY( _mutex ){};                                        ///< 답할 핑의 몫 — 몰아서 `_maxPingsPerSecond` 번, 그 뒤로 초당 그만큼. 만들 때 채운다
        atomic<int32>             _outstandingPingCount{ 0 };                                       ///< 보낸 뒤 퐁이 오지 않은 핑 수. poll 이 올리고 I/O 스레드가 퐁에서 0 으로 되돌린다
        uint8 _bReceivePaused     SW_GUARDED_BY( _mutex ){ SW_FALSE };                              ///< 읽기를 멈췄다. 디코더에 자르지 않은 프레임이 남아 있을 수 있다(`poll` 이 이어 자른다)
        uint8 _bLocalClosing      SW_GUARDED_BY( _mutex ){ SW_FALSE };                              ///< 이쪽이 우아하게 닫는 중이다. 전송은 상대의 FIN 까지 계속 읽으므로 읽기를 멈출 수 없다
        uint8 _bDetached          SW_GUARDED_BY( _mutex ){ SW_FALSE };                              ///< `shutdown` 이 표에서 뗐다. 켜진 뒤로는 설정 · 전송을 짚지 않는다
        uint8 _bClosedQueued      SW_GUARDED_BY( &StreamMessageEndpoint::_inboxMutex ){ SW_FALSE }; ///< 닫힘 사건을 쌓았다. 연결 잠금이 아니라 엔드포인트의 잠금이다

        /**
         * @brief 세션 @p tlsSession(평문 연결이면 비었다)과 핑 몫은 여기서 받는다 — 만든 뒤에 넣으면 잠금 없는 쓰기이고, 표에서 찾은 다른 스레드의 보내기가 세션 없이 평문을 내보낼 틈이 생긴다.
         * @param openedTime 전송이 연 시각입니다(핑 몫이 이때부터 찬다).
         */
        Connection( const StreamEndpointDesc& settings, unique_ptr<ITLSSession> tlsSession, MonotonicNanoseconds openedTime )
            : _decoder{ settings._maxFrameBodySize }
            , _frameScratch{}
            , _tlsSession{ std::move( tlsSession ) }
            , _plainScratch{}
            , _cipherScratch{}
            , _compressScratch{}
            , _decompressScratch{}
        {
            _pingBucket.initialize( settings._maxPingsPerSecond, Duration::fromSeconds( 1 ) / settings._maxPingsPerSecond, openedTime );
        }

        /** @brief 받은 바이트를 (TLS 면 복호해서) 디코더에 넣고 프레임을 큐에 쌓습니다(I/O 스레드). */
        void acceptIncomingLocked( StreamMessageEndpoint& endpoint, const uint8* pData, int32 size ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 디코더가 든 바이트를 프레임으로 잘라 큐에 쌓고, 상대의 close_notify 까지 처리했으면 마칩니다. 읽기를 멈춰야 하면 남은 프레임을 디코더에 둔 채 돌아옵니다.
         * @details 받은 I/O 스레드와, 멈춘 연결을 다시 여는 `poll` 이 부른다.
         * @return 디코더를 다 비웠으면 true 다. 멈췄거나 연결을 끊었으면 false 다.
         */
        bool decodeFramesLocked( StreamMessageEndpoint& endpoint ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 디코더에서 꺼낸 프레임 하나를 처리합니다. 연결을 끊었거나 이미 닫혔으면 false 를 반환합니다. */
        [[nodiscard]] bool acceptFrameLocked( StreamMessageEndpoint& endpoint, const StreamFrameView& frame ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 위 층에 넘길 프레임을 받은 줄에 쌓습니다. 몫을 먼저 예약하고, 단단한 상한을 넘거나 봉투가 깨졌으면 연결을 끊고 false 를 반환합니다. */
        [[nodiscard]] bool queueFrameLocked( StreamMessageEndpoint& endpoint, const StreamFrameView& frame ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 프레임 바이트를 (TLS 면 세션을 거쳐) 전송에 넘깁니다. */
        StreamSendResult writeOutgoingLocked( StreamMessageEndpoint& endpoint, const SecretBuffer& frameBytes ) SW_REQUIRES_LOCK( _mutex );
        /** @brief TLS 세션이 내놓은 암호문(핸드셰이크, 레코드, 경고)을 전송에 넘깁니다. */
        StreamSendResult flushCiphertextLocked( StreamMessageEndpoint& endpoint ) SW_REQUIRES_LOCK( _mutex );
        void             announceOpenLocked( StreamMessageEndpoint& endpoint ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 연결을 끊고 까닭을 로그에 남깁니다. 잠금을 잡는 곳은 그 앞에 `ScopedDeferredLog` 를 두어 로그가 잠금을 놓은 뒤에 쓰이게 한다. */
        void closeForError( StreamMessageEndpoint& endpoint, StreamCloseReason reason ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 받은 줄이 연결 상한을 넘었거나, 전체 예산이 넘친 동안 이 연결의 프레임이 줄에 남아 있으면 읽기를 멈춥니다. 멈춘 상태면(이미 멈췄어도) true 를 반환합니다.
         * @details 전체 예산은 프레임이 남은 연결만 멈춘다 — 그 프레임이 `poll` 로 나갈 때 다시 읽기를 풀기 때문이다(남은 프레임이 없는 연결을 멈추면 풀 계기가 없다).
         */
        [[nodiscard]] bool pauseReceiveIfOverBudgetLocked( StreamMessageEndpoint& endpoint ) SW_REQUIRES_LOCK( _mutex );
    };

    /** @brief poll 로 넘길 사건 하나입니다. 프레임 본문은 아레나의 [_offset, _offset + _size) 범위입니다. */
    struct StreamMessageEndpoint::Event
    {
        NetAddress             _remote{};
        StreamConnectionHandle _handle{};
        size_t                 _offset{ 0 }; ///< 아레나 전체의 자리라 아레나 크기와 같은 형식이다(int32 면 2 GiB 에서 음수가 된다)
        int32                  _size{ 0 };
        StreamCloseReason      _reason{ StreamCloseReason::None };
        StreamFrameType        _frameType{ StreamFrameType::Message };
        EndpointEventType      _type{ EndpointEventType::Opened };
        StreamOpenOrigin       _origin{ StreamOpenOrigin::Connected };
    };

    StreamMessageEndpoint::StreamMessageEndpoint()
        : _tableMutex{}
        , _mapConnection{}
        , _mapUnopened{}
        , _inboxMutex{}
        , _listInbox{}
        , _inboxBytes{}
        , _pollThread{}
        , _listPolling{}
        , _pollingBytes{}
        , _totalPendingBytes{ 0 }
        , _mapLastPingTime{}
        , _nextSweepTime{}
        , _settings{}
        , _pTransport{}
    {
    }

    StreamMessageEndpoint::~StreamMessageEndpoint() = default;

    bool StreamMessageEndpoint::initialize( IStreamTransport* pTransport, const StreamEndpointDesc& settings )
    {
        const bool bLimitMissing = settings._maxDecompressRatio < 1 || settings._maxPingsPerSecond < 1 || settings._maxOutstandingPings < 1 || settings._maxTotalPendingReceiveBytes < 1;
        if ( pTransport == nullptr || bLimitMissing )
            return false;
        _pTransport.set( pTransport );
        _settings.set( settings );
        return true;
    }

    void StreamMessageEndpoint::shutdown()
    {
        // 전송을 먼저 종료한다(소유자의 일). 그 뒤에는 콜백이 오지 않으므로 테이블과 큐를 비운다.
        StreamConnectionMap<Connection> mapConnection;
        {
            ScopedLock<mutex> lock{ _tableMutex };
            mapConnection = std::move( _mapConnection );
            _mapConnection.clear();
            _mapUnopened.clear();
        }
        // 다른 스레드의 `sendFrame` 이 표에서 찾은 연결을 쥐고 설정 · 전송을 읽는 중일 수 있다. 연결 잠금을 잡아 그 보내기가 끝나기를 기다리고 떼어 둔다 —
        // 잠금을 늦게 잡은 보내기는 뗀 것을 보고 Closed 로 돌아간다. 그 뒤에야 설정 · 전송을 놓는다.
        mapConnection.forEach( []( Connection& connection )
        {
            ScopedLock<mutex> connectionLock{ connection._mutex };
            connection._bDetached = SW_TRUE;
        } );
        // 넘기지 못한 사건은 버린다 — 두면 다시 띄운 엔드포인트가 지난 연결의 프레임 · 닫힘을 새 소유자에게 넘긴다. 닫힘 사건이 지우던 핑 표도 함께 비운다.
        {
            ScopedLock<mutex> lock{ _inboxMutex };
            StreamLimit::releaseScratch( _listInbox );
            StreamLimit::releaseScratch( _inboxBytes );
        }
        _totalPendingBytes.store( 0, std::memory_order_relaxed );
        // `poll` 과 겹쳐 부르지 않는다(설정 · 전송을 놓는다) — poll 스레드 전용 칸도 여기서 처음으로 돌린다.
        _mapLastPingTime.clear();
        _nextSweepTime = MonotonicNanoseconds{};
        ScopedLock<mutex> lock{ _tableMutex };
        _pTransport.reset();
        _settings.reset(); // initialize 가 한 번 정한다 — 다시 시작할 수 있게 비운다
    }

    shared_ptr<StreamMessageEndpoint::Connection> StreamMessageEndpoint::findConnection( StreamConnectionHandle handle ) const
    {
        ScopedLock<mutex> lock{ _tableMutex };
        return _mapConnection.find( handle );
    }

    bool StreamMessageEndpoint::pushEvent( Connection* pConnection, Event event, const uint8* pBody, int32 bodySize )
    {
        static_assert( sizeof( Event ) <= StreamMessageEndpointInternal::kFrameOverheadBytes, "프레임 몫이 사건 칸보다 작다" );
        ScopedLock<mutex> lock{ _inboxMutex };
        if ( pConnection != nullptr )
        {
            if ( pConnection->_bClosedQueued == SW_TRUE )
                return false;
            if ( event._type == EndpointEventType::Closed )
                pConnection->_bClosedQueued = SW_TRUE;
        }
        event._offset = _inboxBytes.size();
        event._size   = bodySize;
        if ( bodySize > 0 )
            _inboxBytes.append( pBody, static_cast<size_t>( bodySize ) );
        _listInbox.push_back( event );
        return true;
    }

    void StreamMessageEndpoint::Connection::closeForError( StreamMessageEndpoint& endpoint, StreamCloseReason reason )
    {
        if ( _errorReason == StreamCloseReason::None )
        {
            _errorReason = reason;
            // 연결 잠금을 쥔 채 불린다 — 연결 잠금을 잡는 곳마다 그 앞에 둔 ScopedDeferredLog 가 잠금을 놓은 뒤에 쓴다
            SW_LOG_WARNING_ID( "Stream.ClosedForError", "Closing stream %# (%#): %#", _remote.toString().c_str(), _handle.getPacked(), EnumNameCache::getEnumName( reason ) );
        }
        endpoint._pTransport->close( _handle, StreamCloseMode::Abort );
    }

    bool StreamMessageEndpoint::Connection::pauseReceiveIfOverBudgetLocked( StreamMessageEndpoint& endpoint )
    {
        if ( _bReceivePaused == SW_TRUE )
            return true;
        const int32 pendingBytes = _pendingBytes.load( std::memory_order_relaxed );
        const bool  bOverTotal   = pendingBytes > 0 && endpoint._totalPendingBytes.load( std::memory_order_relaxed ) > endpoint._settings->_maxTotalPendingReceiveBytes;
        if ( pendingBytes <= endpoint._settings->_maxPendingReceiveBytes && bOverTotal == false )
            return false;
        _bReceivePaused = SW_TRUE;
        endpoint._pTransport->setReceivePaused( _handle, true );
        return true;
    }

    // ---- I/O 스레드 ----

    void StreamMessageEndpoint::onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin )
    {
        ITLSContext* const         pTLSContext = _settings->_security._pTLSContext;
        const MonotonicNanoseconds openedTime  = MonotonicClock::now();
        shared_ptr<Connection>     connection  = make_shared<Connection>( _settings.get(), pTLSContext != nullptr ? pTLSContext->createSession() : unique_ptr<ITLSSession>{}, openedTime );
        connection->_streamOpenedTime          = openedTime;
        connection->_handle                    = handle;
        connection->_remote                    = remote;
        connection->_origin                    = origin;
        {
            ScopedLock<mutex> lock{ _tableMutex };
            _mapConnection.insert( handle, connection );
            if ( _settings->_handshakeTimeout > Duration::zero() )
                _mapUnopened[handle.getPacked()] = connection; // poll 의 핸드셰이크 시한이 이 표만 훑는다
        }
        const ScopedDeferredLog deferredLog; // 잠금보다 먼저 선언 — 잠금 안의 로그를 잠금을 놓은 뒤에 쓴다
        ScopedLock<mutex>       lock{ connection->_mutex };
        if ( pTLSContext == nullptr )
        {
            connection->announceOpenLocked( *this );
            return;
        }
        if ( connection->_tlsSession == nullptr || connection->_tlsSession->getState() == TLSSessionState::Failed )
        {
            connection->closeForError( *this, StreamCloseReason::SecurityFailure );
            return;
        }
        // 클라이언트는 만들 때 ClientHello 를 만들어 두었으므로 보낸다. 서버는 상대의 ClientHello 를 기다린다. 열림은 핸드셰이크가 끝난 뒤에 알린다.
        (void)connection->flushCiphertextLocked( *this );
    }

    void StreamMessageEndpoint::Connection::announceOpenLocked( StreamMessageEndpoint& endpoint )
    {
        _bOpenAnnounced.store( true, std::memory_order_release );
        (void)endpoint.pushEvent( this, Event{ _remote, _handle, 0, 0, StreamCloseReason::None, StreamFrameType::Message, EndpointEventType::Opened, _origin }, nullptr,
                                  0 ); // 열림과 닫힘은 한 연결의 I/O 콜백이 차례로 쌓는다 — 닫힌 뒤에 오지 않는다
    }

    void StreamMessageEndpoint::onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        shared_ptr<Connection> connection = findConnection( handle );
        if ( connection == nullptr )
            return;
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ connection->_mutex };
        if ( connection->_errorReason != StreamCloseReason::None )
            return; // 이미 끊는 중이므로 남은 바이트는 버린다.
        if ( connection->_bLocalClosing == SW_TRUE && connection->_bReceivePaused == SW_TRUE )
        {
            // 전송이 멈춤을 받지 않으므로 쌓으면 디코더가 상한 없이 자란다. 이쪽이 이미 닫은 연결이라 여기부터 버린다.
            connection->_errorReason = StreamCloseReason::LocalClose;
            return;
        }
        connection->acceptIncomingLocked( *this, pData, size );
    }

    void StreamMessageEndpoint::Connection::acceptIncomingLocked( StreamMessageEndpoint& endpoint, const uint8* pData, int32 size )
    {
        if ( _tlsSession == nullptr )
        {
            _decoder.append( pData, size );
            (void)decodeFramesLocked( endpoint ); // 멈췄으면 `poll` 이 잇는다
            return;
        }
        ITLSSession& session = *_tlsSession;
        const bool   bFed    = session.feedCiphertext( pData, size );
        (void)flushCiphertextLocked( endpoint ); // 핸드셰이크 응답, 세션 티켓, 실패 경고를 내보낸다.
        if ( bFed == false || session.getState() == TLSSessionState::Failed )
        {
            SW_LOG_WARNING_ID( "Stream.TLSFailed", "TLS handshake failed on stream %#: %#", _remote.toString().c_str(), session.getFailureText() );
            closeForError( endpoint, StreamCloseReason::SecurityFailure );
            return;
        }
        if ( session.getState() == TLSSessionState::Established && _bOpenAnnounced.load( std::memory_order_relaxed ) == false )
        {
            announceOpenLocked( endpoint );
            (void)flushCiphertextLocked( endpoint ); // 핸드셰이크 중에 모아 둔 평문이 이제 레코드로 나왔다.
        }
        if ( session.readPlaintext( _plainScratch ) == false )
        {
            _plainScratch.secureZero();
            SW_LOG_WARNING_ID( "Stream.TLSFailed", "TLS record rejected on stream %#: %#", _remote.toString().c_str(), session.getFailureText() );
            closeForError( endpoint, StreamCloseReason::SecurityFailure ); // 변조된 레코드(bad record mac).
            return;
        }
        (void)flushCiphertextLocked( endpoint ); // 읽기가 내놓은 레코드(세션 티켓 응답 등).
        if ( _plainScratch.empty() == false )
            _decoder.append( _plainScratch.data(), static_cast<int32>( _plainScratch.size() ) );
        StreamLimit::releaseScratch( _plainScratch ); // 디코더가 옮겼다 — 받을 때마다 비어 있다
        (void)decodeFramesLocked( endpoint );         // 멈췄으면 `poll` 이 잇는다
    }

    bool StreamMessageEndpoint::Connection::decodeFramesLocked( StreamMessageEndpoint& endpoint )
    {
        StreamFrameView frame;
        for ( ;; )
        {
            // 청크 끝이 아니라 프레임마다 본다. 청크 하나가 1 MiB 프레임을 완성하거나 압축 봉투 여럿으로 수 MiB 를 낳을 수 있다.
            if ( pauseReceiveIfOverBudgetLocked( endpoint ) )
                return false;
            const StreamParseResult result = _decoder.next( frame );
            if ( result == StreamParseResult::NeedMore )
            {
                // 상대의 close_notify. 그 앞의 프레임을 다 쌓은 뒤에 닫는다 — 멈춘 채 닫으면 디코더에 남은 프레임을 잃는다.
                if ( _tlsSession != nullptr && _tlsSession->getState() == TLSSessionState::Closed )
                    endpoint._pTransport->close( _handle, StreamCloseMode::Graceful );
                return true;
            }
            if ( result == StreamParseResult::Failed )
            {
                closeForError( endpoint, StreamCloseReason::ProtocolError );
                return false;
            }
            if ( acceptFrameLocked( endpoint, frame ) == false )
                return false;
        }
    }

    bool StreamMessageEndpoint::Connection::acceptFrameLocked( StreamMessageEndpoint& endpoint, const StreamFrameView& frame )
    {
        switch ( frame._type )
        {
            case StreamFrameType::Ping:
            {
                // 엔드포인트가 스스로 응답한다. 게임 스레드를 거치지 않으므로 RTT 에 프레임 길이가 섞이지 않는다.
                // 핑 본문은 보낸 시각 8 바이트뿐이고 빈도도 묶는다. 큰 핑을 그대로 되돌리면 대역 증폭이 된다(RFC 6455 제어 프레임 125 바이트 상한과 같은 자리).
                if ( frame._bodySize > StreamMessageEndpointInternal::kPingBodySize || _pingBucket.tryConsume( MonotonicClock::now() ) == false )
                {
                    closeForError( endpoint, StreamCloseReason::ProtocolError );
                    return false;
                }
                _frameScratch.secureZero();
                if ( StreamFrameView::appendFrame( _frameScratch, StreamFrameType::Pong, 0, frame._pBody, frame._bodySize, endpoint._settings->_maxFrameBodySize ) )
                    (void)writeOutgoingLocked( endpoint, _frameScratch ); // Pong 전송이 실패하면 writeOutgoingLocked 가 연결을 닫고 알린다.
                _frameScratch.secureZero();
                return true;
            }
            case StreamFrameType::Pong:
            {
                _outstandingPingCount.store( 0, std::memory_order_relaxed );
                if ( frame._bodySize == StreamMessageEndpointInternal::kPingBodySize )
                    _roundTripNanoseconds.store( ( MonotonicClock::now() - MonotonicNanoseconds{ ByteReader( frame._pBody, static_cast<size_t>( frame._bodySize ) ).readInt64() } ).toNanoseconds(), std::memory_order_relaxed );
                return true;
            }
            case StreamFrameType::Message:
            case StreamFrameType::Request:
            case StreamFrameType::Response:
            case StreamFrameType::Cancel:
            {
                return queueFrameLocked( endpoint, frame );
            }
            case StreamFrameType::Count:
            {
                break; // 디코더가 Failed 로 걸렀다
            }
        }
        return true;
    }

    bool StreamMessageEndpoint::Connection::queueFrameLocked( StreamMessageEndpoint& endpoint, const StreamFrameView& frame )
    {
        const StreamEndpointDesc& settings    = endpoint._settings.get();
        const bool                bCompressed = ( frame._flags & StreamFrameView::kCompressedFlag ) != 0;
        int32                     bodySize    = frame._bodySize;
        if ( bCompressed )
        {
            // 원래 크기가 본문 상한이나 봉투 크기의 비율 상한을 넘으면 풀기 전에 끊는다(압축 폭탄).
            const optional<StreamEndpointDesc::CompressionDesc::EnvelopeHeader> header =
                StreamMessageEndpointInternal::readEnvelopeHeader( frame._pBody, frame._bodySize, settings._maxFrameBodySize, settings._maxDecompressRatio );
            if ( header.has_value() == false )
            {
                closeForError( endpoint, StreamCloseReason::ProtocolError );
                return false;
            }
            bodySize = header->_rawSize;
        }
        // 셈은 본문에 사건 칸 몫을 더한다(빈 프레임도 수신 큐를 키운다). poll 이 프레임을 넘길 때 같은 몫을 뺀다(연결이 그사이 닫혀도).
        // 풀거나 쌓기 전에 더해 본다. I/O 스레드가 여럿이라 읽고 견준 뒤 더하면 여러 스레드가 함께 상한을 넘긴다.
        const int32 queuedBytes   = bodySize + StreamMessageEndpointInternal::kFrameOverheadBytes;
        const int64 reservedBytes = endpoint._totalPendingBytes.fetch_add( queuedBytes, std::memory_order_relaxed ) + queuedBytes;
        if ( reservedBytes > StreamMessageEndpointInternal::computeReceiveHardLimit( settings ) )
        {
            endpoint._totalPendingBytes.fetch_sub( queuedBytes, std::memory_order_relaxed );
            closeForError( endpoint, StreamCloseReason::ReceiveOverflow );
            return false;
        }
        const uint8* pBody = frame._pBody;
        if ( bCompressed )
        {
            // 모르는 코덱이나 깨진 봉투도 끊는다.
            if ( StreamEndpointDesc::CompressionDesc::decompressEnvelope( frame._pBody, frame._bodySize, settings._maxFrameBodySize, settings._maxDecompressRatio, _decompressScratch ) == false )
            {
                endpoint._totalPendingBytes.fetch_sub( queuedBytes, std::memory_order_relaxed );
                closeForError( endpoint, StreamCloseReason::ProtocolError );
                return false;
            }
            pBody = _decompressScratch.data();
        }
        _pendingBytes.fetch_add( queuedBytes, std::memory_order_relaxed );
        const bool bQueued = endpoint.pushEvent( this, Event{ {}, _handle, 0, 0, StreamCloseReason::None, frame._type, EndpointEventType::Frame }, pBody, bodySize );
        StreamLimit::releaseScratch( _decompressScratch ); // 사건이 몸을 옮겼다(빈 버퍼면 할 일이 없다)
        if ( bQueued == false )
        {
            _pendingBytes.fetch_sub( queuedBytes, std::memory_order_relaxed );
            endpoint._totalPendingBytes.fetch_sub( queuedBytes, std::memory_order_relaxed );
        }
        return bQueued;
    }

    void StreamMessageEndpoint::onStreamWritable( StreamConnectionHandle /*handle*/ )
    {
    }

    void StreamMessageEndpoint::onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason )
    {
        shared_ptr<Connection> connection;
        {
            ScopedLock<mutex> lock{ _tableMutex };
            connection = _mapConnection.take( handle );
            _mapUnopened.erase( handle.getPacked() ); // 핸들로 바로 뺀다 — 목록을 훑으면 한꺼번에 끊길 때 연결 수의 제곱이다
        }
        const StreamCloseReason errorReason = connection != nullptr ? connection->_errorReason.load( std::memory_order_acquire ) : StreamCloseReason::None;
        const StreamCloseReason finalReason = errorReason != StreamCloseReason::None ? errorReason : reason;
        (void)pushEvent( connection.get(), Event{ {}, handle, 0, 0, finalReason, StreamFrameType::Message, EndpointEventType::Closed }, nullptr, 0 ); // 전송은 닫힘을 한 번만 알린다
    }

    // ---- 아무 스레드 ----

    StreamSendResult StreamMessageEndpoint::Connection::writeOutgoingLocked( StreamMessageEndpoint& endpoint, const SecretBuffer& frameBytes )
    {
        if ( _tlsSession != nullptr )
        {
            if ( _tlsSession->writePlaintext( frameBytes.data(), static_cast<int32>( frameBytes.size() ) ) == false )
                return StreamSendResult::Closed; // 세션이 실패했거나 닫혔다.
            return flushCiphertextLocked( endpoint );
        }
        const StreamSendResult result = endpoint._pTransport->send( _handle, frameBytes.data(), static_cast<int32>( frameBytes.size() ) );
        if ( result == StreamSendResult::QueueFull )
            closeForError( endpoint, StreamCloseReason::SendQueueOverflow ); // 느린 상대다. 메시지를 버리면 그 위 계층의 순서가 깨지므로 연결을 끊는다.
        return result;
    }

    StreamSendResult StreamMessageEndpoint::Connection::flushCiphertextLocked( StreamMessageEndpoint& endpoint )
    {
        _cipherScratch.clear();
        _tlsSession->takeCiphertext( _cipherScratch );
        if ( _cipherScratch.empty() )
            return StreamSendResult::Queued;
        const StreamSendResult result = endpoint._pTransport->send( _handle, _cipherScratch.data(), static_cast<int32>( _cipherScratch.size() ) );
        if ( result == StreamSendResult::QueueFull )
            closeForError( endpoint, StreamCloseReason::SendQueueOverflow );
        StreamLimit::releaseScratch( _cipherScratch ); // 전송이 바이트를 옮겼다 — 큰 메시지의 블록은 놓는다
        return result;
    }

    StreamSendResult StreamMessageEndpoint::sendFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize )
    {
        shared_ptr<Connection> connection = findConnection( handle );
        if ( connection == nullptr )
            return StreamSendResult::Closed;
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ connection->_mutex };
        if ( connection->_bDetached == SW_TRUE )
            return StreamSendResult::Closed; // `shutdown` 이 뗐다 — 설정 · 전송을 이미 놓았을 수 있다
        connection->_frameScratch.secureZero();
        // 압축한 뒤 (TLS 면) 암호화하는 순서다. 줄어들지 않으면 원문을 보낸다. 상한은 원문 크기로 판단한다(받는 쪽도 푼 크기로 판단한다).
        const uint8* pFrameBody    = pBody;
        int32        frameBodySize = bodySize;
        uint8        flags         = 0;
        if ( bodySize <= _settings->_maxFrameBodySize && StreamEndpointDesc::CompressionDesc::compressEnvelope( _settings->_compression, pBody, bodySize, connection->_compressScratch ) )
        {
            pFrameBody    = connection->_compressScratch.data();
            frameBodySize = static_cast<int32>( connection->_compressScratch.size() );
            flags         = StreamFrameView::kCompressedFlag;
        }
        if ( bodySize > _settings->_maxFrameBodySize ||
             StreamFrameView::appendFrame( connection->_frameScratch, type, flags, pFrameBody, frameBodySize, _settings->_maxFrameBodySize ) == false )
        {
            SW_LOG_ERROR_ID( "Stream.FrameTooLarge", "Stream frame of %# bytes exceeds the limit of %# bytes - not sent", bodySize, _settings->_maxFrameBodySize );
            StreamLimit::releaseScratch( connection->_compressScratch );
            return StreamSendResult::TooLarge; // 보내지 않았고 연결은 그대로다 — 줄이 찬 것(QueueFull)과 가른다
        }
        const StreamSendResult result = connection->writeOutgoingLocked( *this, connection->_frameScratch );
        StreamLimit::releaseScratch( connection->_frameScratch ); // 세션 · 전송이 바이트를 옮겼다. 큰 메시지의 블록은 놓는다
        StreamLimit::releaseScratch( connection->_compressScratch );
        return result;
    }

    StreamSendResult StreamMessageEndpoint::sendMessage( StreamConnectionHandle handle, const uint8* pBody, int32 bodySize )
    {
        return sendFrame( handle, StreamFrameType::Message, pBody, bodySize );
    }

    IStreamTransport* StreamMessageEndpoint::findTransport() const
    {
        ScopedLock<mutex> lock{ _tableMutex }; // `shutdown` 이 이 잠금 아래에서 놓는다 — 칸을 잠금 없이 읽지 않는다
        return _pTransport.get();
    }

    StreamConnectionHandle StreamMessageEndpoint::connect( const NetAddress& remote )
    {
        IStreamTransport* const pTransport = findTransport();
        return pTransport != nullptr ? pTransport->connect( remote ) : StreamConnectionHandle{};
    }

    void StreamMessageEndpoint::close( StreamConnectionHandle handle, StreamCloseMode mode )
    {
        const shared_ptr<Connection> connection = findConnection( handle );
        if ( connection == nullptr )
        {
            // 표에 없는 핸들(열리기 전의 건 연결 · 이미 닫힌 연결)은 전송이 답한다
            IStreamTransport* const pTransport = findTransport();
            if ( pTransport != nullptr )
                pTransport->close( handle, mode );
            return;
        }
        // 연결 잠금 안에서 뗐는지 보고 닫는다 — `shutdown` 은 연결마다 이 잠금을 잡고 뗀 뒤에야 전송을 놓는다(`sendFrame` 과 같은 규칙).
        // 전송의 닫힘 콜백(`onStreamClosed`)은 표 잠금만 잡으므로 연결 잠금을 쥔 채 불러도 잠금 순서(연결 → 표)가 같다.
        const ScopedDeferredLog deferredLog; // close_notify 를 내보내다 줄이 차면 closeForError 가 로그를 남긴다
        ScopedLock<mutex>       lock{ connection->_mutex };
        if ( connection->_bDetached == SW_TRUE )
            return;
        const bool bEstablished = connection->_tlsSession != nullptr && connection->_tlsSession->getState() == TLSSessionState::Established;
        if ( mode == StreamCloseMode::Graceful && bEstablished )
        {
            // 우아한 종료이므로 close_notify 를 먼저 보낸다(상대가 잘린 연결과 정상 종료를 구분할 수 있다).
            connection->_tlsSession->close();
            (void)connection->flushCiphertextLocked( *this );
        }
        connection->_bLocalClosing = SW_TRUE;
        _pTransport->close( handle, mode );
    }

    float64 StreamMessageEndpoint::getRoundTripSeconds( StreamConnectionHandle handle ) const
    {
        const shared_ptr<Connection> connection  = findConnection( handle );
        const int64                  nanoseconds = connection != nullptr ? connection->_roundTripNanoseconds.load( std::memory_order_relaxed ) : constant::invalid_index::kInt64;
        return nanoseconds >= 0 ? Duration::fromNanoseconds( nanoseconds ).toSeconds() : -1.0;
    }

    // ---- poll 스레드 ----

    int32 StreamMessageEndpoint::poll( IStreamEndpointListener& listener )
    {
        _pollThread.assertHeld(); // 받은 것을 꺼내 알리는 스레드는 하나다(엔드포인트 계약) — 꺼낸 목록은 그 스레드 것이다
        {
            ScopedLock<mutex> lock{ _inboxMutex }; // 바꿔 줄 목록 · 아레나는 지난 poll 끝에 비워 두었다
            _listPolling.swap( _listInbox );
            _pollingBytes.swap( _inboxBytes );
        }
        int32 frameCount = 0;
        for ( const Event& event : _listPolling )
        {
            switch ( event._type )
            {
                case EndpointEventType::Opened:
                {
                    _mapLastPingTime[event._handle.getPacked()] = MonotonicClock::now();
                    listener.onEndpointOpened( event._handle, event._remote, event._origin );
                    break;
                }
                case EndpointEventType::Frame:
                {
                    ++frameCount;
                    listener.onEndpointFrame( event._handle, event._frameType, _pollingBytes.data() + event._offset, event._size );
                    const int32                  queuedBytes    = event._size + StreamMessageEndpointInternal::kFrameOverheadBytes; // 받을 때 더한 몫과 같다
                    const int64                  totalRemaining = _totalPendingBytes.fetch_sub( queuedBytes, std::memory_order_relaxed ) - queuedBytes;
                    const shared_ptr<Connection> connection     = findConnection( event._handle );
                    if ( connection != nullptr )
                    {
                        const int32 remaining = connection->_pendingBytes.fetch_sub( queuedBytes, std::memory_order_relaxed ) - queuedBytes;
                        // 전체 예산이 반 아래로 내려왔거나 이 연결의 프레임이 더 없으면 다시 읽는다. 프레임이 남은 연결은 그 프레임이 나갈 때 다시 본다 —
                        // 프레임이 없는 연결을 멈춘 채 두면 풀 계기가 없다(`pauseReceiveIfOverBudgetLocked` 가 프레임이 남은 연결만 멈춘다).
                        const bool bTotalAllowsResume = totalRemaining <= _settings->_maxTotalPendingReceiveBytes / 2 || remaining <= 0;
                        if ( remaining <= _settings->_maxPendingReceiveBytes / 2 && bTotalAllowsResume )
                        {
                            const ScopedDeferredLog deferredLog; // 이어 자른 프레임이 깨졌으면 closeForError 가 로그를 남긴다
                            ScopedLock<mutex>       lock{ connection->_mutex };
                            if ( connection->_bReceivePaused == SW_TRUE && connection->_errorReason == StreamCloseReason::None )
                            {
                                // 디코더에 남은 프레임을 먼저 자른다. 그러다 다시 멈췄으면 읽기를 열지 않는다(새로 쌓은 프레임이 나갈 때 다시 온다).
                                connection->_bReceivePaused = SW_FALSE;
                                if ( connection->decodeFramesLocked( *this ) )
                                    _pTransport->setReceivePaused( event._handle, false );
                            }
                        }
                    }
                    break;
                }
                case EndpointEventType::Closed:
                {
                    _mapLastPingTime.erase( event._handle.getPacked() );
                    listener.onEndpointClosed( event._handle, event._reason );
                    break;
                }
            }
        }
        // 다 넘겼다. 다음 poll 까지 토큰을 들고 있지 않게 지금 지운다. 몰아 받은 뒤의 큰 블록은 놓는다 — 단단한 상한까지 찬 아레나를 계속 쥐지 않는다.
        StreamLimit::releaseScratch( _listPolling, StreamMessageEndpointInternal::kMaxRetainedInboxBytes );
        StreamLimit::releaseScratch( _pollingBytes, StreamMessageEndpointInternal::kMaxRetainedInboxBytes );
        // 핸드셰이크 시한 — 수락한 뒤 상한 안에 열림(TLS 핸드셰이크 끝)이 알려지지 않은 연결은 닫는다. 위 층은 열림 전의 연결을 볼 수도 끊을 수도 없어서
        // 여기가 막아야 한다(nginx client_header_timeout · 언리얼 Stateless 핸드셰이크 자리, 감사 N-10).
        // 연결 수만큼 훑는 두 일(핸드셰이크 시한 · 핑)은 poll 마다 하지 않고 `kSweepInterval`(핑 간격이 더 짧으면 그 간격)마다 한다.
        const MonotonicNanoseconds sweepNow = MonotonicClock::now();
        if ( sweepNow < _nextSweepTime )
            return frameCount;
        const bool     bPingEnabled  = _settings->_pingInterval > Duration::zero();
        const Duration sweepInterval = bPingEnabled && _settings->_pingInterval < StreamMessageEndpointInternal::kSweepInterval ? _settings->_pingInterval
                                                                                                                                : StreamMessageEndpointInternal::kSweepInterval;
        _nextSweepTime               = sweepNow + sweepInterval;
        if ( _settings->_handshakeTimeout > Duration::zero() )
        {
            const MonotonicNanoseconds     now   = sweepNow;
            const Duration                 limit = _settings->_handshakeTimeout;
            vector<shared_ptr<Connection>> listConnection;
            {
                // 열림을 알리지 않은 연결만 훑는다(`_mapUnopened`). 알린 것은 여기서 뺀다.
                ScopedLock<mutex> lock{ _tableMutex };
                ContainerUtil::removeIf( _mapUnopened, []( const auto& entry )
                { return entry.second->_bOpenAnnounced.load( std::memory_order_acquire ); } );
                for ( [[maybe_unused]] const auto& [packed, connection] : _mapUnopened )
                {
                    if ( now - connection->_streamOpenedTime > limit )
                        listConnection.push_back( connection ); // 오래된 것만 — 닫기 전에 연결 잠금 안에서 한 번 더 본다
                }
            }
            for ( const shared_ptr<Connection>& pConnection : listConnection )
            {
                const ScopedDeferredLog deferredLog;
                ScopedLock<mutex>       lock{ pConnection->_mutex };
                if ( pConnection->_bOpenAnnounced.load( std::memory_order_relaxed ) == false )
                    pConnection->closeForError( *this, StreamCloseReason::SecurityFailure );
            }
        }
        // 핑은 열린 연결마다 간격이 지났을 때 보낸다(전송의 유휴 시한을 넘지 않게 하고 RTT 를 측정한다).
        if ( bPingEnabled )
        {
            const MonotonicNanoseconds now      = sweepNow;
            const Duration             interval = _settings->_pingInterval;
            uint8                      arrBody[StreamMessageEndpointInternal::kPingBodySize];
            for ( auto& [packed, lastPingNanoseconds] : _mapLastPingTime )
            {
                if ( now - lastPingNanoseconds < interval )
                    continue;
                lastPingNanoseconds                     = now;
                const StreamConnectionHandle handle     = StreamConnectionHandle::fromPacked( packed );
                const shared_ptr<Connection> connection = findConnection( handle );
                if ( connection == nullptr )
                    continue; // 닫혔다 — 닫힘 사건이 표에서 지운다
                if ( connection->_outstandingPingCount.fetch_add( 1, std::memory_order_relaxed ) >= _settings->_maxOutstandingPings )
                {
                    const ScopedDeferredLog deferredLog;
                    ScopedLock<mutex>       lock{ connection->_mutex };
                    connection->closeForError( *this, StreamCloseReason::IdleTimeout );
                    continue;
                }
                ByteOrderCodec::writeInt64( arrBody, now.count() ); // 핑 본문은 보낸 시각이다(퐁이 그대로 돌려준다)
                (void)sendFrame( handle, StreamFrameType::Ping, arrBody, StreamMessageEndpointInternal::kPingBodySize );
            }
        }
        return frameCount;
    }

    bool StreamEndpointDesc::CompressionDesc::compressEnvelope( const CompressionDesc& settings, const uint8* pData, int32 size, SecretBuffer& outBytes,
                                                                CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.secureZero();
        const bool bCompressionSkipped = settings._codec == CompressionCodecType::None || size < settings._minInputBytes || size <= 0;
        if ( bCompressionSkipped )
            return false;
        const shared_ptr<ICompressionCodec> pCodec = CompressionCodecRegistrySubsystem::findCodec( settings._codec, pRegistry );
        if ( pCodec == nullptr )
            return false;
        vector<uint8> listHeader; // 코덱 표식 · 원래 크기 — 비밀이 아니다
        listHeader.push_back( CompressionCodecTypeInfo::toByte( settings._codec ) );
        const size_t headerSize = 1 + VarIntUtil::encodeVarUint64( static_cast<uint64>( size ), listHeader );
        uint8* const pOut       = outBytes.resetForWrite( static_cast<size_t>( kMaxEnvelopeHeaderSize ) + pCodec->compressBound( static_cast<size_t>( size ) ) );
        Memory::copy( pOut, listHeader.data(), headerSize );
        size_t compressedSize = 0;
        if ( pCodec->compress( pData, static_cast<size_t>( size ), pOut + headerSize, outBytes.size() - headerSize, compressedSize, settings._level ) == false ||
             static_cast<int64>( compressedSize + headerSize ) >= static_cast<int64>( size ) )
        {
            outBytes.secureZero();
            return false; // 줄지 않았다 — 원문을 보낸다
        }
        outBytes.truncate( headerSize + compressedSize );
        return true;
    }

    bool StreamEndpointDesc::CompressionDesc::decompressEnvelope( const uint8* pData, int32 size, int32 maxRawSize, int32 maxRatio, SecretBuffer& outBytes, CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.secureZero();
        const optional<EnvelopeHeader> header = StreamMessageEndpointInternal::readEnvelopeHeader( pData, size, maxRawSize, maxRatio );
        if ( header.has_value() == false )
            return false; // 폭탄 · 깨진 크기 — 코덱을 부르기 전에 끊는다
        const size_t         rawSize        = static_cast<size_t>( header->_rawSize );
        const uint8* const   pCompressed    = pData + header->_headerSize;
        const size_t         compressedSize = static_cast<size_t>( size - header->_headerSize );
        CompressionCodecType codec          = CompressionCodecType::None;
        if ( CompressionCodecTypeInfo::tryFromByte( pData[0], codec ) == false || codec == CompressionCodecType::None )
            return false;
        const shared_ptr<ICompressionCodec> pCodec = CompressionCodecRegistrySubsystem::findCodec( codec, pRegistry );
        if ( pCodec == nullptr )
            return false;
        if ( rawSize > pCodec->decompressBound( compressedSize ) )
            return false; // 압축 바이트로는 나올 수 없는 원본 크기 — resize 전에 끊는다(B-5)
        uint8* const pOut    = outBytes.resetForWrite( rawSize );
        size_t       written = 0;
        if ( pCodec->decompress( pCompressed, compressedSize, pOut, outBytes.size(), written ) == false || written != rawSize )
        {
            outBytes.secureZero();
            return false;
        }
        return true;
    }
} // namespace sw

#include "StreamMessageEndpoint.cpp.gen.inl"
