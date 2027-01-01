/**
 * @file OnlineServiceClient.h
 * @brief 서비스 틀의 클라이언트 쪽을 정의합니다.
 * @details 연결 하나, 요청 클라이언트, Hello(온라인 스키마 해시 비교), 알림을 영역마다 나누는 일, 끊겼을 때 다시 연결하는 일(물러남)을 맡는다.
 *
 *          - 두 모드가 있다.
 *            자기 엔드포인트(`initialize`)는 전송은 빌려 쓰고 엔드포인트와 요청 클라이언트를 가진다. 게임 클라이언트가 쓴다.
 *            공유 엔드포인트(`initializeOnSharedEndpoint`)는 엔드포인트, 요청 클라이언트, 전송이 부르는 쪽 것이고, 이 객체는 연결 하나의 Hello 와 알림만 맡는다.
 *            부하 테스트 봇이 연결 수천을 한 프로세스에서 열 때 쓴다.
 *          - Hello 가 끝나기 전에 보낸 요청은 모았다가, 끝나면 맡긴 순서대로 보낸다. 시한은 맡긴 때부터 센다.
 *            다시 연결하면 Hello 를 다시 하고 서비스에 `onClientReady` 를 알린다. 계정 키트는 여기서 재접속(토큰)을 먼저 보낸다.
 *            끊길 때 날아가던 요청은 ConnectionLost 로 끝난다. 재시도는 부르는 쪽이 같은 멱등 키로 해야 한다.
 *          - Hello 첫 필드는 `initialize` 때 정한 온라인 스키마 해시(`OnlineProtocolRegistry`)이다. 서버 해시와 다르면 서버가 `kVersionMismatch` 와 서버 해시로 답한다.
 *            그러면 상태가 `VersionMismatch` 가 되고 다시 연결하지 않는다. 모은 요청과 이 뒤의 요청은 모두 `kVersionMismatch` 로 끝난다.
 *            "업데이트 필요" 를 보이는 신호는 `getState()` 와 응답의 `_errorCode`(`kVersionMismatch` · `kUpdateRequired`)이다.
 *            지금 이 신호를 화면으로 보이는 게임 UI 는 없다.
 *          - Hello 에 다른 오류 코드가 오면 `HandshakeFailed` 로 멈추고 요청은 `kInvalidRequest` 로 끝난다. 시한 초과와 과부하는 연결을 닫아 물러남 뒤 다시 연결한다.
 *          - 모든 콜백은 `update`(공유 모드는 `handleFrame`, `handleClosed`)를 부른 스레드에서 불린다.
 */
#pragma once
#include "Core/Algorithm/ExponentialBackoff.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Network/Request/StreamMessageEndpoint.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct OnlineLimitSettings;

    class IStreamTransport;
    class OnlineProtocolEntry;
    class OnlineServiceClient;

    /** @brief 요청이 세션(로그인한 주체)을 요구하는지입니다. 세션 요청 보류(`OnlineServiceClient::holdSessionRequests`) 동안 세션 요청만 모읍니다. */
    ENUM()
    enum class OnlineRequestType : uint8
    {
        Session = 0, ///< 로그인한 주체가 필요하다(기본값)
        Anonymous,   ///< 로그인 없이 부른다(로그인 · 재접속). 보류 중에도 바로 간다
    };

    /**
     * @class OnlineClientService
     * @brief 클라이언트 쪽 키트 하나(계정, 거래, 채팅 등의 클라이언트)입니다. 그 영역의 요청을 보내고 알림을 받습니다.
     */
    class SW_GAME_API OnlineClientService
    {
    public:
        OnlineClientService() = default;
        /**
         * @brief 등록한 서비스 클라이언트에서 스스로 해제합니다.
         * @details 그 영역의 대기 · 보낸 요청의 응답 델리게이트를 부르지 않고 버린다(`OnlineServiceClient::unregisterClientService`).
         *          키트 클라이언트가 서비스 클라이언트보다 먼저 파괴되어도 시한 안에 온 응답이 파괴된 객체를 부르지 않는다.
         *          서비스 클라이언트가 먼저 파괴되면 그 소멸자가 이 키트에서 자기를 지워 두므로 파괴된 객체를 부르지 않는다.
         */
        virtual ~OnlineClientService();

        OnlineClientService( const OnlineClientService& )            = delete;
        OnlineClientService& operator=( const OnlineClientService& ) = delete;

        /** @brief 이 키트의 프로토콜 항목입니다. 영역은 여기서 나오고, 항목은 온라인 스키마 해시에 섞입니다. */
        virtual const OnlineProtocolEntry& getProtocol() const = 0;
        uint16                             getMethodRange() const;
        virtual void                       onServicePush( uint16 type, BitReader& body ) = 0;
        /** @brief Hello 가 끝났을 때(처음 연결과 다시 연결) 불립니다. 계정 키트는 여기서 재접속 요청을 보냅니다. */
        virtual void onClientReady( OnlineServiceClient& /*client*/ ) {}
        /** @brief 연결이 끊겼을 때 불립니다(이쪽에서 `shutdown` 으로 닫을 때도). 계정 키트는 로그인 상태를 해제합니다. */
        virtual void onClientDisconnected( OnlineServiceClient& /*client*/ ) {}
        /**
         * @brief 이 연결에서 로그인한 계정이 다른 계정으로 바뀌었을 때 불립니다(계정 키트가 알린다). 계정의 데이터를 캐시 · 버퍼에 두는 키트는 모두 비운다.
         * @details 순수 가상이다 — 새 키트가 비울 것을 정하지 않고는 컴파일되지 않는다. 같은 계정의 다시 연결 · 다시 로그인에는 불리지 않는다.
         */
        virtual void onClientAccountChanged( OnlineServiceClient& client ) = 0;
        /** @brief 계정이 바뀐 횟수입니다. 키트 클라이언트의 값을 따로 쌓는 모델(`FriendList` · `ChatLog`)이 견줘 자기 목록을 비웁니다. */
        uint32 getAccountRevision() const { return _accountRevision; }

    private:
        friend class OnlineServiceClient;

        OnlineServiceClient* _pRegisteredClient{ nullptr }; ///< 등록한 서비스 클라이언트(하나뿐이다). 소멸자에서 해제할 때 쓴다
        uint16               _registeredRange{ 0 };         ///< 올릴 때의 영역. 기반 소멸자에서는 가상 함수를 부를 수 없어 담아 둔다
        uint32               _accountRevision{ 0 };         ///< `getAccountRevision`
    };

    /** @brief 온라인 연결 상태입니다. 진단 글의 이름은 `EnumNameCache::getEnumName` 입니다. */
    ENUM()
    enum class OnlineClientState : uint8
    {
        Disconnected = 0,
        Connecting,
        Negotiating, ///< 열렸고 Hello 를 기다린다
        Ready,
        VersionMismatch, ///< 온라인 스키마 해시가 다르다. 다시 연결하지 않는다
        HandshakeFailed, ///< Hello 응답이 예상 밖이다(다른 오류 코드). 같은 빌드에서는 결함이므로 다시 연결하지 않는다
    };

    /**
     * @struct OnlineClientSecurity
     * @brief 서비스 연결의 보안 선택입니다 — 설정을 만들 때 반드시 하나를 고른다(기본값이 없다).
     * @details 전용 서버의 서비스 스트림은 늘 TLS 1.3 이다. 컨텍스트 칸이 선택(기본 비움)이면 새 연결기가 그것을 빠뜨려 평문으로 붙는 결함이 생긴다
     *          (`AccountTicketSubsystem` · `AdminToolConnection` 이 그랬다). 그래서 TLS · 공유 엔드포인트 · 시험용 평문 중 하나를 이름 있는 만듦 함수로만 고르게 한다.
     */
    struct SW_GAME_API OnlineClientSecurity
    {
        ENUM()
        enum class Type : uint8
        {
            Tls,
            SharedEndpoint,
            PlaintextLoopback,
        };

        /** @brief 이 컨텍스트로 모든 연결을 TLS 로 맺는다. 컨텍스트는 클라이언트보다 오래 산다. */
        static OnlineClientSecurity tls( ITLSContext& context ) { return OnlineClientSecurity{ Type::Tls, &context }; }
        /** @brief 연결을 호출하는 쪽의 공유 엔드포인트가 맺는다(`initializeOnSharedEndpoint`) — TLS 는 그 엔드포인트의 설정이 정한다. */
        static OnlineClientSecurity sharedEndpoint() { return OnlineClientSecurity{ Type::SharedEndpoint, nullptr }; }
        /**
         * @brief 평문 — 같은 기계의 서버(루프백 주소)에만 맺는다: 개발 구성의 같은 프로세스 로컬 서버(`OnlineSessionSubsystem::startLocalServer`) · 테스트 서버.
         * @details 루프백이 아닌 주소면 `OnlineServiceClient::initialize` 가 거절한다 — 평문이 기계 밖으로 나가면 토큰 · 게임 데이터가 노출 · 변조된다.
         */
        static OnlineClientSecurity plaintextLoopback() { return OnlineClientSecurity{ Type::PlaintextLoopback, nullptr }; }

        Type         _type;
        ITLSContext* _pTLSContext;

    private:
        OnlineClientSecurity( Type type, ITLSContext* pContext )
            : _type{ type }
            , _pTLSContext{ pContext }
        {
        }
    };

    struct OnlineServiceClientDesc
    {
        /**
         * @brief 서버가 "다시 하라" 고 답한 요청의 재시도 정책입니다. 기본값이 없어 연결을 세우는 쪽이 반드시 고릅니다(`OnlineServiceClientDesc` 생성자).
         * @details - 다시 보내는 범주: `kBusy`(저장소 대기 상한 · 버전 충돌 — 적용하지 않았다), `kRateLimited`(받기 전에 거절), `kUnavailable` 은 멱등 키가 있는 요청만(커밋이 적용됐는지 모른다).
         *          - 대기는 지터를 섞은 지수 백오프(`ExponentialBackoff`, 상한 `_maxBackoff`)이고, 요청 시한 안에서만 다시 한다. 같은 요청 id · 멱등 키로 보내며 콜백은 마지막 답으로 한 번 불린다.
         *          - `kRateLimited` 는 서버가 답에 실은 기다릴 시간(창이 닫힐 때까지)을 백오프에 더한다. 그보다 일찍 보내면 재시도를 다 써도 거절된다(HTTP 429 `Retry-After`).
         *          - 지터가 없으면 과부하로 거절된 클라이언트가 한꺼번에 돌아와 같은 폭주를 되풀이한다(AWS SDK · gRPC 재시도 정책의 지터 백오프 · 최대 시도 수).
         */
        struct SW_GAME_API RetryPolicy
        {
            int32 _maxRetryCount{ 0 }; ///< 처음 보낸 뒤 다시 보내는 최대 횟수이다. 0 이면 다시 보내지 않는다

            /** @brief 다시 보내지 않습니다 — 부하 봇(거절 비율을 재야 한다) · 운영 도구(사람이 오류를 본다)가 고른다. */
            static RetryPolicy none() { return RetryPolicy{ 0 }; }
            /** @brief 최대 @p maxRetryCount 번 다시 보냅니다. 값은 설정(게임 설정 `_onlineRequestRetryLimit`)에서 온다. */
            static RetryPolicy make( int32 maxRetryCount ) { return RetryPolicy{ maxRetryCount }; }
        };

        OnlineClientSecurity _security;
        RetryPolicy          _retryPolicy;
        StreamTransportDesc  _transportSettings{}; ///< 자기 엔드포인트 모드. `_ioThreadCount == 0` 이면 `update` 가 전송을 처리한다
        StreamEndpointDesc   _endpointSettings{};
        NetAddress           _serverAddress{};
        uint8                _platform{ 0 };
        string               _gameBuild{}; ///< Hello 에 싣는 게임 빌드 글(64 B 이하)
        Duration             _maxBackoff{ Duration::fromSeconds( 5 ) };
        OnlineServiceClientDesc( OnlineClientSecurity security, RetryPolicy retryPolicy )
            : _security{ security }
            , _retryPolicy{ retryPolicy }
        {
        }

        /** @brief 개발 · 운영 도구(GM 도구 · 티켓 받기)의 연결 설정입니다. 사람이 실패를 보고 다시 하므로 재시도가 없고, 부르는 쪽의 `update` 가 전송을 돌린다(전송 스레드 없음). */
        static OnlineServiceClientDesc makeTool( OnlineClientSecurity security, const NetAddress& serverAddress, string_view gameBuild )
        {
            OnlineServiceClientDesc settings{ security, RetryPolicy::none() };
            settings._transportSettings._ioThreadCount = 0;
            settings._serverAddress                    = serverAddress;
            settings._gameBuild                        = string( gameBuild );
            return settings;
        }
    };

    /**
     * @class OnlineServiceClient
     * @brief 서비스 틀 클라이언트입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API OnlineServiceClient final : public IStreamEndpointListener
    {
    public:
        /** @brief 받은 응답입니다. 몸은 콜백 동안만 유효합니다. */
        struct Response
        {
            const uint8*     _pBody{ nullptr }; ///< Ok 면 서비스 몸, ApplicationError 면 오류 코드 뒤의 자세한 몸
            uint64           _requestID{ 0 };   ///< `sendRequest` 가 돌려준 id
            int32            _bodySize{ 0 };
            uint16           _errorCode{ 0 }; ///< `OnlineError::kOk` 이거나 공통 코드, 키트 코드. 전송 실패(끊김, 시한)는 `kUnavailable`
            NetRequestStatus _status{ NetRequestStatus::Ok };

            bool isOk() const { return _status == NetRequestStatus::Ok; }
        };

        using ResponseDelegate = Delegate<void( const Response& )>;

        /** @brief 서비스 요청의 옵션입니다. 전송 옵션에 요청 종류를 더합니다. 키트 클라이언트(`OnlineProtocolClient::call`)가 표의 메서드 줄의 `kAnonymous` 로 채웁니다. */
        struct RequestParams : NetRequestParams
        {
            OnlineRequestType _type{ OnlineRequestType::Session };
        };

        REFLECT_BODY( DevReflect );
        OnlineServiceClient();
        ~OnlineServiceClient() override;

        OnlineServiceClient( const OnlineServiceClient& )            = delete;
        OnlineServiceClient& operator=( const OnlineServiceClient& ) = delete;

        /** @brief 키트를 등록합니다. 빌려 쓰며 초기화 전에 불러야 합니다. 영역이 겹치거나 키트가 이미 다른 서비스 클라이언트에 올랐으면 false 입니다. */
        [[nodiscard]] bool registerClientService( OnlineClientService* pService );
        /**
         * @brief 키트를 해제하고 그 영역의 요청을 `cancelRequests` 로 버립니다. 등록하지 않은 키트면 아무것도 하지 않습니다.
         * @details 키트 기반 소멸자가 부른다. 스키마 해시는 빌드의 항목 전부에서 나오므로 언로드해도 바뀌지 않는다.
         */
        void unregisterClientService( OnlineClientService* pService );

        /** @brief 자기 엔드포인트 모드로 시작합니다. 전송(빌려 쓴다)을 띄우고 서버에 연결을 겁니다. */
        [[nodiscard]] expected<void> initialize( IStreamTransport* pTransport, const OnlineServiceClientDesc& settings );
        /**
         * @brief 공유 엔드포인트 모드로 시작합니다.
         * @details 엔드포인트, 요청 클라이언트, 전송은 부르는 쪽(봇 실행기)이 갖는다. 이 객체는 연결 하나(@p handle, 이미 열린 것)의 Hello 와 알림 나누기만 한다.
         *          부르는 쪽 리스너가 이 연결의 프레임과 닫힘을 `handleFrame` 과 `handleClosed` 로 넘긴다.
         *          다시 연결하지 않는다. 봇이 스스로 다시 만든다.
         */
        [[nodiscard]] bool initializeOnSharedEndpoint( StreamMessageEndpoint* pEndpoint, NetRequestClient* pRequestClient, StreamConnectionHandle handle,
                                                       const OnlineServiceClientDesc& settings );
        void               shutdown();

        /** @brief 자기 엔드포인트 모드에서는 전송, 엔드포인트, 요청 시한, 다시 연결을 돌립니다. 두 모드 모두 모은 요청의 시한을 봅니다. @p now 는 단조 시각이라 벽시계 보정에 시한 · 백오프가 흔들리지 않습니다. */
        void update( MonotonicMilliseconds now );

        /** @brief 요청을 보내고 id 를 반환합니다. Hello 전이거나 세션 요청을 보류 중이면(세션 요청만) 모아 둡니다. id 는 콜백의 `_requestID` 와 같으며, 콜백은 정확히 한 번 불립니다. */
        uint64 sendRequest( uint16 method, const BitWriter& body, const RequestParams& params, const ResponseDelegate& onResponse );
        /**
         * @brief 세션 요청을 보류합니다(재접속 게이트). 해제(`releaseSessionRequests`)까지 모든 키트의 세션 요청을 모으고, 익명 요청(로그인 · 재접속)은 바로 보냅니다.
         * @details 다시 연결한 뒤 재접속 응답이 오기 전에 세션 요청이 서버에 닿으면 "로그인 안 됨" 으로 끝난다. 계정 키트가 재접속을 보내기 전에 보류하고 응답에서 해제한다.
         *          예전에는 계정 영역만 빼고 문을 닫아 계정 키트가 자기 세션 요청을 따로 모았다 — 보류가 요청 종류로 가르므로 키트마다 모으는 길이 없다.
         */
        void holdSessionRequests();
        /** @brief 보류를 풉니다. @p failureCode 가 `kOk` 이면 모은 세션 요청을 맡긴 순서대로 보내고, 아니면(재접속 실패) 그 코드로 끝냅니다. */
        void releaseSessionRequests( uint16 failureCode );
        bool isHoldingSessionRequests() const { return _bSessionHeld == SW_TRUE; }
        /** @brief 로그인한 계정이 바뀌었음을 모든 키트에 알립니다(`OnlineClientService::onClientAccountChanged`). 계정 키트가 부릅니다. */
        void notifyAccountChanged();

        /** @brief 공유 엔드포인트 모드에서 프레임을 받습니다. Message 프레임(알림)이면 영역의 서비스 `onServicePush` 로 넘깁니다. 요청 응답은 부르는 쪽이 `NetRequestClient::handleFrame` 으로 먼저 거릅니다. */
        void handleFrame( StreamFrameType type, const uint8* pBody, int32 bodySize );
        void handleClosed( StreamCloseReason reason );

        /** @brief `initialize` · `initializeOnSharedEndpoint` 뒤 `shutdown` 전이면 true 입니다(연결이 끊겨 다시 거는 중에도). */
        bool              isInitialized() const { return _bInitialized == SW_TRUE; }
        bool              isReady() const { return _state == OnlineClientState::Ready; }
        OnlineClientState getState() const { return _state; }
        /** @brief 접속한 서버의 방어용 바이트 상한입니다(Hello 답). 보내기 전에 크기를 보는 쪽이 읽습니다. `Ready` 전에는 기본값이나 앞 연결의 값입니다. */
        const OnlineLimitSettings& getLimits() const { return *_limit; }

        // IStreamEndpointListener 구현이다. 자기 엔드포인트 모드의 `update` 안에서 불린다.
        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override;
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        struct QueuedCall
        {
            SecretBuffer          _bodyBytes{}; ///< 보낸 그대로의 몸(로그인 비밀번호 · 티켓이 실린다). 요청은 옮기기만 한다
            NetRequestParams      _params{};
            ResponseDelegate      _onResponse{};
            uint64                _requestID{ 0 };
            MonotonicMilliseconds _deadline{ 0 };
            MonotonicMilliseconds _retryAtMs{ 0 };                      ///< 재시도 대기열(`_listRetryCall`)에서 다시 보낼 시각이다
            ExponentialBackoff    _retryBackoff{ Duration::zero(), 1 }; ///< 첫 재시도에 씨앗을 운영체제 난수로 바꾼다
            int32                 _retryCount{ 0 };
            uint16                _method{ 0 };
            OnlineRequestType     _type{ OnlineRequestType::Session };
            uint8                 _bCancelled{ SW_FALSE }; ///< 꺼내 처리하던 중 `cancelRequests` 가 취소 표시했다. 부르지도 보내지도 않는다
        };

        /** @brief 서버 답 @p response 가 다시 보낼 범주이고 정책 · 시한 안이면 @p inoutCall 을 재시도 대기열에 넣고 true 입니다. */
        [[nodiscard]] bool scheduleRetry( QueuedCall& inoutCall, const NetResponse& response );
        void               updateRetries();

        void sendHello();
        /** @brief @p call 을 보내고 진행 표로 옮깁니다(몸의 사본을 두지 않는다). */
        void sendQueuedCall( QueuedCall&& call );
        void flushQueuedCalls();
        /** @brief 세션 요청 보류에 걸리는 요청인지입니다. */
        bool isHeld( OnlineRequestType type ) const;
        /** @brief Hello 가 끝내 실패한 상태(`VersionMismatch` · `HandshakeFailed`)인가입니다. 이 상태에서는 다시 연결하지 않고 요청은 바로 실패합니다. */
        bool isStopped() const;
        /** @brief @p state 로 멈추고 모은 요청을 @p errorCode 로 끝낸 뒤 연결을 닫습니다. */
        void        stopAfterHello( OnlineClientState state, uint16 errorCode );
        void        failQueuedCalls( NetRequestStatus status, uint16 errorCode );
        void        beginConnect();
        void        onHelloResponse( const NetResponse& response );
        void        onNetResponse( const NetResponse& response );
        static void deliver( const ResponseDelegate& onResponse, uint64 requestID, const NetResponse& response );
        /** @brief 보내지 않은 요청 하나를 @p status · @p errorCode 응답으로 끝냅니다(초기화 전, 멈춤, 끊김, 재접속 실패). */
        static void deliverFailure( const ResponseDelegate& onResponse, uint64 requestID, NetRequestStatus status, uint16 errorCode );
        void        dispatchPush( const uint8* pBody, int32 bodySize );
        void        notifyServices( void ( OnlineClientService::*pNotify )( OnlineServiceClient& ) );
        /**
         * @brief 영역 @p methodRange 의 대기 요청과 보낸 요청에서 응답 델리게이트를 부르지 않고 버립니다.
         * @details 델리게이트 주인(키트 클라이언트)이 먼저 사라질 때 쓴다. 보낸 요청의 응답이 나중에 와도 버려진다.
         */
        FUNCTION( TestCallable )
        void cancelRequests( uint16 methodRange );

    private:
        OnlineServiceClientDesc           _settings; ///< `initialize` 전에는 자리표시(공유 엔드포인트 값)다
        vector<OnlineClientService*>      _listService;
        vector<QueuedCall>                _listQueuedCall;
        vector<QueuedCall>                _listRetryCall;    ///< 서버가 다시 하라고 답해 백오프를 기다리는 요청이다
        vector<vector<QueuedCall>*>       _listDrainingCall; ///< `flushQueuedCalls` · `failQueuedCalls` 가 꺼내 도는 지역 목록(겹쳐 불리면 여럿)
        unordered_map<uint64, QueuedCall> _mapPendingCall;   ///< 요청 클라이언트의 id → 보낸 요청. 재시도할 수 있게 보낸 그대로를 쥔다(재시도 정책이 없으면 몸은 비운다)
        unique_ptr<StreamMessageEndpoint> _ownedEndpoint;
        unique_ptr<NetRequestClient>      _ownedRequestClient;
        StreamMessageEndpoint*            _pEndpoint;
        NetRequestClient*                 _pRequestClient;
        IStreamTransport*                 _pTransport;
        const QueuedCall*                 _pSendingCall; ///< `sendRequest` 가 즉시 실패를 부를 때의 대상
        PROPERTY( NoSave )
        StreamConnectionHandle          _connection;
        unique_ptr<OnlineLimitSettings> _limit; ///< 늘 있다(형식을 헤더에 끌어오지 않으려고 포인터로 든다). 마지막 Hello 가 알린 서버의 값. 처음에는 선언의 기본값이다
        MonotonicMilliseconds           _now;
        MonotonicMilliseconds           _nextConnectMs;
        ExponentialBackoff              _backoff;
        uint64                          _schemaHash; ///< `initialize` 때 `OnlineProtocolRegistry::computeSchemaHash` 로 정한다
        IDAllocator<uint64>             _requestIDAllocator;
        OnlineClientState               _state;
        uint8                           _bSessionHeld;
        uint8                           _bSharedEndpoint;
        uint8                           _bInitialized;
    };
} // namespace sw
