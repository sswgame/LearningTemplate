/**
 * @file NetSimHarness.h
 * @brief 한 프로세스 안에서 서버 월드 하나와 클라이언트 월드 여럿을 루프백 망 위에서 고정 스텝으로 함께 돌립니다.
 * @details 월드마다 씬, 오브젝트 매니저, 물리를 따로 가진다. 언리얼 PIE의 "Play As Client, Number of Players N"과 Network Emulation,
 *          유니티의 Multiplayer Play Mode와 Network Simulator에 해당한다.
 *          엔진 루프(`Engine`)는 활성 씬 하나만 틱하므로 하니스가 월드마다 오브젝트 매니저를 직접 틱한다.
 *          렌더러와 오디오는 쓰지 않으므로 화면 없이 nogpu 테스트와 게임 자동화에 쓸 수 있다.
 *
 *          - 결정적: 시각은 틱 × 간격으로 계산하고 벽시계를 읽지 않는다. 망, 연결별 흉내, 챌린지 솔트는 모두 시드에서 나온다.
 *            한 스레드가 `step` 을 부르면 같은 시드와 같은 게임에서 같은 패킷이 같은 틱에 도착한다.
 *          - 연결별 조건: 클라이언트마다 업스트림(클라이언트 → 서버)과 다운스트림(서버 → 클라이언트) 조건을 따로 준다.
 *            조건(`NetEmulationConditions`)은 지연, 지터, 손실, 중복, 손상, 순서 뒤바뀜, 대역폭이다. 도중에 `setLinkConditions` 로 바꿀 수 있다.
 *          - 늦은 참가와 이탈: `addClient` 와 `removeClient` 는 어느 틱 사이에서나 부를 수 있다.
 *            떠나는 클라이언트는 연결 끊김 알림을 보내므로 서버는 타임아웃이 아니라 Remote 이벤트로 이탈을 안다. 월드는 종료되고 포트는 다시 쓰지 않는다.
 *
 *          `step` 한 번의 순서는 언리얼 NetDriver의 TickDispatch(받은 메시지 분배), 월드 틱, TickFlush(송신)와 같다.
 *          1. 시각을 틱 × 간격으로 정한다.
 *          2. 월드마다(서버가 먼저, 이어서 클라이언트를 번호 순으로) 다음을 처리한다.
 *             라우터가 호스트 이벤트(연결, 끊김)와 받은 메시지를 꺼내 핸들러에 나눠 준다. 이벤트를 먼저 처리한다.
 *             이어서 `INetSimSession::onHostEvent`, `INetSimSession::onTickBegin`, 오브젝트 매니저 틱(물리 포함), `INetSimSession::onTickEnd` 순서로 부른다.
 *             `onTickEnd` 에서 보낼 메시지를 쌓는다.
 *          3. 망을 처리한다. 호스트마다 `update` 로 쌓인 메시지를 보내고, 흉내 큐에서 전달 시각이 된 패킷을 망에 싣는다.
 *             망이 배달한 뒤 호스트마다 `update` 를 한 번 더 불러 받는다.
 *
 *          조건이 깨끗하면 틱 N 끝에 보낸 메시지를 틱 N + 1 이 받는다. 지연이 L 이면 보낸 시각 + L 이 지난 첫 틱에 받는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/INetTransport.h"
#include "Foundation/Network/Transport/NetEmulationTransport.h"

namespace sw
{
    class GameObjectManager;
    class NetSimWorld;
    struct AutomationWatchValue;
    class Scene;

} // namespace sw

namespace sw
{
    /** @brief 클라이언트 하나와 서버 사이 회선의 두 방향 조건입니다. */
    struct NetSimLinkConditions
    {
        NetEmulationConditions _upstream{};   ///< 클라이언트 → 서버 방향. 클라이언트의 송신 쪽에 적용한다
        NetEmulationConditions _downstream{}; ///< 서버 → 클라이언트 방향. 서버의 송신 쪽에서 그 클라이언트로 가는 패킷에만 적용한다

        /** @brief 두 방향에 같은 조건을 겁니다. */
        static NetSimLinkConditions makeSymmetric( const NetEmulationConditions& conditions ) { return NetSimLinkConditions{ conditions, conditions }; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class INetSimSceneSource
     * @brief 하니스 월드의 씬을 빌려 주는 쪽입니다. 에디터의 한 프로세스 재생은 `SceneSubsystem` 의 미리보기 씬을 빌려 주어(`NetSimPreviewSceneSource`)
     *        월드마다 자기 렌더 타깃에 그린다(ServerDebug S8).
     * @details 빌린 씬은 하니스가 틱한다(`GameObjectManager::update` 를 직접 부른다) — 빌려 주는 쪽은 씬 매니저가 그 씬을 틱하지 않게 해야 한다.
     *          씬을 빌려 주지 못하면 nullptr 을 돌려주고, 그 월드는 만들어지지 않는다(`initialize` false · `addClient` −1).
     */
    class INetSimSceneSource
    {
    public:
        INetSimSceneSource()          = default;
        virtual ~INetSimSceneSource() = default;

        INetSimSceneSource( const INetSimSceneSource& )            = delete;
        INetSimSceneSource& operator=( const INetSimSceneSource& ) = delete;

        /** @brief @p role · @p worldIndex 월드의 씬을 빌려 줍니다. 못 하면 nullptr 입니다. */
        virtual Scene* acquireScene( NetPeerRole role, int32 worldIndex ) = 0;
        /** @brief 빌려 준 씬을 돌려받습니다. 월드가 플레이를 끝낸 뒤 부릅니다. */
        virtual void releaseScene( Scene& scene ) = 0;
    };
} // namespace sw

namespace sw
{
    /** @brief 하니스 설정입니다. */
    struct NetSimDesc
    {
        NetEndpointDesc _hostSettings{};                                  ///< 월드마다 쓰는 호스트 설정. 챌린지 솔트 시드는 `_seed` 로, 송신 상한 · 속도 조절은 엔진 설정 `_netSendThrottle` 로 다시 정한다(게임과 같은 회선 동작)
        Duration        _tickInterval{ Duration::fromSeconds( 1 ) / 60 }; ///< 고정 스텝. 오브젝트 틱과 망 시각이 모두 이 간격으로 진행한다
        uint32          _seed{ 1u };                                      ///< 망, 연결별 흉내, 챌린지 솔트의 시드
        uint16          _serverPort{ 7000 };                              ///< 서버 엔드포인트 포트. 클라이언트는 그다음 번호부터 차례로 받고 다시 쓰지 않는다
        /**
         * @brief 월드의 씬을 빌려 주는 쪽입니다. 비우면 하니스가 월드마다 씬을 만들어 가진다(화면 없는 테스트 · 게임 자동화 — 두 가지 다 명시적인 쓰임이다).
         * @details 하니스보다 오래 살아야 한다. 에디터 재생은 `NetSimPreviewSceneSource` 를 준다.
         */
        INetSimSceneSource* _pSceneSource{ nullptr };
    };
} // namespace sw

namespace sw
{
    /** @brief 엔드포인트 하나가 보내고 받은 양입니다. 헤더와 체크섬을 포함한 데이터그램 바이트이고, 보낸 양은 흉내가 패킷을 버리기 전의 값입니다. */
    struct NetSimTraffic
    {
        uint64 _sentBytes{ 0 };
        uint64 _sentPacketCount{ 0 };
        uint64 _receivedBytes{ 0 };
        uint64 _receivedPacketCount{ 0 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetSimTrafficCounter
     * @brief 다른 전송을 감싸 보내고 받은 바이트를 셉니다. 목적지별 송신량도 셉니다.
     * @details 하니스가 호스트와 흉내 사이에 둔다.
     */
    class SW_KIT_API NetSimTrafficCounter final : public INetTransport
    {
    public:
        explicit NetSimTrafficCounter( INetTransport* pInner );

        [[nodiscard]] bool send( const NetAddress& to, const uint8* pData, int32 size ) override;
        [[nodiscard]] bool receive( NetAddress& outFrom, SecretBuffer& outBuffer ) override;
        NetAddress         getLocalAddress() const override;
        void               update( MonotonicNanoseconds now ) override;
        bool               waitForReceive( Duration timeout ) override; ///< 안쪽 전송에 넘긴다 — 감싸도 소켓 대기 · 깨움을 잃지 않는다
        void               wake() override;
        void               markHandshakeComplete( const NetAddress& remote ) override;

        const NetSimTraffic& getTraffic() const { return _traffic; }
        /** @brief @p to 로 보낸 바이트입니다. 서버 엔드포인트에서 클라이언트 하나로 내려간 양입니다. */
        uint64 getSentBytesTo( const NetAddress& to ) const;

    private:
        struct Destination
        {
            NetAddress _to{};
            uint64     _sentBytes{ 0 };
        };

        INetTransport*      _pInner;
        vector<Destination> _listDestination;
        NetSimTraffic       _traffic;
    };
} // namespace sw

namespace sw
{
    /**
     * @class INetSimSession
     * @brief 월드 하나 위에서 도는 게임의 네트워크 부분입니다. 복제 서버, 클라이언트, 게임 메시지를 다룹니다.
     * @details 월드가 소유하며 월드와 함께 종료된다.
     *          핸들러(`INetMessageHandler`)는 `INetSimGame::createSession` 에서 `world.getRouter()` 에 등록한다. 하니스가 틱마다 받은 메시지를 핸들러에 나눠 준다.
     */
    class SW_KIT_API INetSimSession
    {
    public:
        INetSimSession()          = default;
        virtual ~INetSimSession() = default;

        INetSimSession( const INetSimSession& )            = delete;
        INetSimSession& operator=( const INetSimSession& ) = delete;

        /** @brief 오브젝트 틱 직전에 호출합니다. 받은 메시지는 이미 분배된 상태이며, 서버는 입력을 꺼내고 클라이언트는 받은 상태를 씬에 반영한다. */
        virtual void onTickBegin( NetSimWorld& world, float32 deltaTime )
        {
            (void)world;
            (void)deltaTime;
        }
        /** @brief 오브젝트 틱 직후에 호출합니다. 보낼 스냅샷, 이벤트, 입력을 쌓아 두면 이 틱의 망 단계에서 전송된다. */
        virtual void onTickEnd( NetSimWorld& world, float32 deltaTime )
        {
            (void)world;
            (void)deltaTime;
        }
        /**
         * @brief 호스트 이벤트를 받아 처리합니다. 서버는 클라이언트의 연결과 끊김을, 클라이언트는 서버의 연결과 끊김을 받습니다.
         * @details 틱 직전에 라우터가 핸들러에 이벤트를 알린 바로 뒤에 불린다.
         *          키트의 연결별 상태는 라우터가 `INetMessageHandler::onConnectionOpened` 와 `onConnectionClosed` 로 이미 맞춰 두므로 여기서는 게임 쪽 처리만 한다.
         */
        virtual void onHostEvent( NetSimWorld& world, const NetEndpointEvent& event )
        {
            (void)world;
            (void)event;
        }
        /** @brief 월드가 종료되기 직전에 호출합니다. 플레이 종료와 씬 파괴보다 앞선다. */
        virtual void onWorldStopping( NetSimWorld& world ) { (void)world; }
        /**
         * @brief 자동화가 읽을 이 월드의 값입니다(감시 값 `Editor.NetSimValue` — 월드가 여럿이라 게임의 전역 감시 값은 어느 월드인지 모른다). 이름은 게임이 정합니다.
         * @details 수는 `setNumber`, 열거 결과는 `setEnum` 으로 이름을 낸다(시나리오는 `is="<이름>"` 로 비교한다).
         * @return 모르는 이름이면 false 입니다.
         */
        virtual bool readValue( string_view key, AutomationWatchValue& outValue ) const
        {
            (void)key;
            (void)outValue;
            return false;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 월드 뷰포트가 처음 잡을 오빗 카메라와 바닥 크기입니다(`INetSimGame::describePreviewFraming`).
     * @details 각은 라디안이고 피치는 카메라가 대상 위로 올라가는 쪽이 +입니다(뷰포트의 오빗과 같다).
     */
    struct NetSimPreviewFraming
    {
        float3  _target{ 0.0f, 0.0f, 0.0f }; ///< 바라보는 점
        float32 _distance{ 10.0f };          ///< 대상에서 카메라까지의 거리
        float32 _yaw{ 0.0f };
        float32 _pitch{ 0.6f };
        float32 _floorSize{ 10.0f }; ///< 뷰포트가 깔아 주는 바닥 한 변(미터). 월드 내용이 바닥을 가지면 0 으로 두어 깔지 않는다
    };
} // namespace sw

namespace sw
{
    /**
     * @class INetSimGame
     * @brief 하니스가 월드를 만들 때마다 호출하는 게임입니다. 월드의 내용(오브젝트와 씬 문서)을 만들고 그 월드의 세션을 반환합니다.
     */
    class INetSimGame
    {
    public:
        INetSimGame()          = default;
        virtual ~INetSimGame() = default;

        INetSimGame( const INetSimGame& )            = delete;
        INetSimGame& operator=( const INetSimGame& ) = delete;

        /**
         * @brief @p world 의 내용을 만들고 세션을 반환합니다. 하니스가 그 뒤에 플레이를 시작합니다(`GameObjectManager::beginPlay`).
         * @details 서버 월드를 먼저 만들고, 클라이언트 월드는 `addClient` 때 만든다. 늦은 참가도 같은 경로를 쓴다. nullptr 을 반환하면 세션 없이 돈다.
         */
        virtual unique_ptr<INetSimSession> createSession( NetSimWorld& world ) = 0;

        /**
         * @brief 에디터의 월드 뷰포트가 처음 잡을 카메라와 바닥을 게임이 알립니다. 월드 내용을 아는 쪽이 정하므로 뷰포트는 게임 크기를 짐작하지 않는다.
         * @return 알리면 true. 알리면 뷰포트가 이 카메라로 잡고 조명 환경(방향광 · 하늘 · `_floorSize` 바닥)을 월드 씬에 더한다. 기본(false)은 뷰포트의 기본 카메라 그대로이고 환경을 더하지 않는다(게임이 자기 조명을 가진다). 화면 없는 하니스(테스트 · 자동화)는 부르지 않는다.
         */
        virtual bool describePreviewFraming( NetSimPreviewFraming& outFraming ) const
        {
            (void)outFraming;
            return false;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetSimWorld
     * @brief 하니스의 월드 하나입니다. 자기 씬(오브젝트 매니저와 물리), 호스트, 메시지 라우터, 세션을 가지며 하니스가 만들고 소유합니다.
     */
    class SW_KIT_API NetSimWorld
    {
    public:
        /**
         * @brief @p pBorrowedScene 이 비면 월드가 @p services 로 씬을 만들어 가진다. 있으면 @p pSceneSource 에서 빌린 씬이고 `stop` 이 돌려준다.
         * @details 호스트는 만든 쪽(하니스)이 `_host.initialize` 로 세운다 — 실패를 생성자가 돌려줄 수 없기 때문이다.
         */
        NetSimWorld( const SceneEngineSubsystems& services, NetPeerRole role, int32 worldIndex, INetTransport* pTransport, INetSimSceneSource* pSceneSource, Scene* pBorrowedScene );
        ~NetSimWorld();

        NetSimWorld( const NetSimWorld& )            = delete;
        NetSimWorld& operator=( const NetSimWorld& ) = delete;

        NetPeerRole getRole() const { return _role; }
        bool        isServer() const { return _role == NetPeerRole::Server; }
        /** @brief 하니스 안의 월드 번호입니다. 서버는 0이고, 클라이언트는 들어온 순서대로 1부터 매기며 떠나도 번호를 다시 쓰지 않습니다. 호스트의 연결 id 와는 다릅니다. */
        int32 getWorldIndex() const { return _worldIndex; }
        /** @brief 이 월드가 진행한 틱 수입니다. 늦게 들어온 클라이언트는 하니스의 틱 수보다 작습니다. */
        uint32 getLocalTick() const { return _localTick; }
        /** @brief 클라이언트가 서버에 연결돼 있으면 true 입니다. 서버 월드는 항상 true 입니다. */
        bool isConnected() const;
        /**
         * @brief 이 월드가 사람의 입력을 받는 월드이면 true 입니다(`NetSimHarness::setInputFocus`). 한 번에 하나뿐입니다.
         * @details 게임 세션은 입력(키보드 · 패드 · 가상 입력)을 이 값이 참일 때만 읽는다 — 한 프로세스에서 클라이언트 여럿이 같은 입력을 읽으면 모두 같이 움직인다.
         */
        bool hasInputFocus() const { return _bInputFocus; }

        Scene&             getScene() { return *_pScene; }
        GameObjectManager& getObjectManager();
        /**
         * @brief 미니게임 @p minigame 의 정의 파일에 적힌 맵을 이 월드의 씬에 풀어 넣습니다(게임의 `createSession` 이 월드 내용을 만들 때).
         * @return 정의 · 맵을 읽고 풀었으면 true. 아니면 이유를 남기고 false 다(월드는 비거나 덜 찬 채로 남는다).
         */
        [[nodiscard]] bool instantiateMinigameMap( string_view minigame );
        /** @brief 키트가 보내고 연결을 묻는 창구입니다(게임 세션의 `NetSessionSubsystem::getPeers` 와 같은 모양). 호스트 자체(연결 · 진행)는 하니스만 다룬다. */
        INetPeers&        getPeers() { return _host; }
        NetMessageRouter& getRouter() { return _router; }
        INetSimSession*   getSession() const { return _pSession.get(); }
        /** @brief 라우터의 핸들러가 받지 않은 메시지(게임 영역 등)입니다. 틱마다 비우고 다시 채웁니다. */
        const vector<NetReceivedMessage>& getUnhandledMessages() const { return _listUnhandled; }
        /** @brief 이 월드의 엔드포인트가 보내고 받은 양입니다. */
        const NetSimTraffic& getTraffic() const { return _counter.getTraffic(); }
        /** @brief 서버가 @p to(클라이언트 엔드포인트)로 보낸 바이트입니다. */
        uint64     getSentBytesTo( const NetAddress& to ) const { return _counter.getSentBytesTo( to ); }
        NetAddress getAddress() const { return _counter.getLocalAddress(); }

    private:
        friend class NetSimHarness;

        void start( INetSimGame* pGame );
        void update( float32 deltaTime );
        void stop();

    private:
        NetSimTrafficCounter       _counter; ///< 호스트 → 카운터 → 흉내 → 루프백 엔드포인트 순서로 거친다
        NetEndpoint                _host;
        NetMessageRouter           _router;
        unique_ptr<Scene>          _pOwnedScene;  ///< 빌려 주는 쪽이 없을 때 월드가 만든 씬
        INetSimSceneSource*        _pSceneSource; ///< 빌린 씬이면 돌려줄 곳
        Scene*                     _pScene;       ///< 쓰는 씬(만든 것 또는 빌린 것)
        unique_ptr<INetSimSession> _pSession;
        vector<NetReceivedMessage> _listUnhandled;
        vector<NetEndpointEvent>   _listEvent;
        int32                      _worldIndex;
        uint32                     _localTick;
        NetPeerRole                _role;
        uint8                      _bInputFocus : 1;
    };
} // namespace sw

namespace sw
{
    /**
     * @class NetSimHarness
     * @brief 서버 월드 1개와 클라이언트 월드 N개를 한 스레드에서 고정 스텝으로 돌립니다. 자세한 동작은 파일 머리말을 참고하세요.
     * @code
     *     NetSimHarness harness;
     *     harness.initialize( services, settings, &game );                // 서버 월드를 만든다
     *     const int32 clientA = harness.addClient( NetSimLinkConditions::makeSymmetric( lossy ) ).value();
     *     harness.stepTicks( 600 );
     *     const int32 lateClient = harness.addClient( {} ).value();       // 늦은 참가
     *     harness.stepUntil( &isConverged, 300 );
     *     harness.removeClient( clientA );
     * @endcode
     */
    class SW_KIT_API NetSimHarness
    {
    public:
        NetSimHarness();
        ~NetSimHarness();

        NetSimHarness( const NetSimHarness& )            = delete;
        NetSimHarness& operator=( const NetSimHarness& ) = delete;

        /** @brief 망을 만들고 서버 월드를 만듭니다. `INetSimGame::createSession` 호출, 플레이 시작, listen 까지 처리합니다. @p pGame 은 하니스보다 오래 살아야 합니다.
         *        @p services 는 월드마다의 씬을 지을 엔진 서비스 묶음입니다(물리 · 오디오 · 에셋). 전역 표를 다시 찾지 않습니다. */
        [[nodiscard]] bool initialize( const SceneEngineSubsystems& services, const NetSimDesc& settings, INetSimGame* pGame );
        /** @brief 클라이언트와 서버 월드를 모두 종료합니다. 소멸자도 이 함수를 부릅니다. */
        void shutdown();

        /** @brief 고정 스텝 하나를 진행합니다. 순서는 파일 머리말과 같습니다. */
        void step();
        void stepTicks( uint32 tickCount );
        /**
         * @brief @p pPredicate 가 true 를 반환할 때까지 최대 @p maxTicks 틱을 진행합니다. 진행한 틱 수를 반환하고, 끝내 조건이 맞지 않으면 없음입니다.
         * @param pPredicate 틱마다 부른다. @p pContext 를 그대로 넘긴다. 처음부터 true 이면 0을 반환한다. nullptr 은 부른 쪽의 잘못이다(단언).
         */
        [[nodiscard]] optional<uint32> stepUntil( bool ( *pPredicate )( const NetSimHarness&, void* ), void* pContext, uint32 maxTicks );

        /**
         * @brief 클라이언트 월드를 만들고 서버에 연결을 시작합니다. 월드 번호(1부터)를 반환합니다.
         * @details 실패는 까닭이 있는 오류다 — 서버가 없음 · 회선을 못 만듦 · 씬을 빌리지 못함 · 연결을 시작하지 못함(예전에는 -1 과 무효 번호가 섞였다).
         */
        [[nodiscard]] expected<int32> addClient( const NetSimLinkConditions& conditions );
        /** @brief 클라이언트를 내보냅니다. 끊김 알림을 보내고 월드를 종료하며, 없는 번호면 아무것도 하지 않습니다. */
        void removeClient( int32 worldIndex );
        /** @brief 클라이언트 회선의 조건을 바꿉니다. 다음 송신부터 적용됩니다. */
        void setLinkConditions( int32 worldIndex, const NetSimLinkConditions& conditions );
        /**
         * @brief 사람의 입력을 받을 월드를 @p worldIndex 하나로 정합니다(다른 월드는 모두 놓는다). −1 이면 아무 월드도 받지 않습니다.
         * @return 그 번호의 월드가 있으면(또는 −1 이면) true. 없는 번호면 초점을 바꾸지 않고 false 입니다.
         * @details 에디터의 한 프로세스 재생이 포커스된 클라이언트 창의 월드를 넘긴다. 늦게 들어온 클라이언트는 초점 없이 시작한다.
         */
        bool setInputFocus( int32 worldIndex );
        /** @brief 입력을 받는 월드 번호입니다. 없으면 −1 입니다. */
        int32 getInputFocus() const;

        NetSimWorld&       getServer() { return *_pServer; }
        const NetSimWorld& getServer() const { return *_pServer; }
        /** @brief 살아 있는 클라이언트 월드입니다. 없으면 nullptr 입니다. */
        NetSimWorld* findClient( int32 worldIndex ) const;
        /** @brief 월드 번호의 월드입니다(0 = 서버, N = 클라이언트). 없으면 nullptr 입니다. */
        NetSimWorld* findWorld( int32 worldIndex ) const;
        /** @brief 살아 있는 클라이언트 월드를 들어온 순서대로 모읍니다. */
        void  collectClients( vector<NetSimWorld*>& outListWorld ) const;
        int32 getClientCount() const { return static_cast<int32>( _listClient.size() ); }
        /** @brief 살아 있는 클라이언트가 모두 서버에 연결됐으면 true 입니다. */
        bool isEveryClientConnected() const;

        uint32               getTick() const { return _tick; }
        MonotonicNanoseconds getTime() const { return _time; }
        Duration             getTickInterval() const { return _settings._tickInterval; }
        /** @brief 버려진 패킷 수입니다. 엔드포인트 흉내가 버린 패킷(손실, 큐 넘침, 필터)과 받을 엔드포인트가 없어 망이 버린 패킷의 합입니다. */
        uint64 getDroppedPacketCount() const;

    private:
        /** @brief 엔드포인트 하나의 흉내 전송입니다. 월드가 떠나도 남아서 큐에 있는 패킷(끊김 알림)을 마저 내보냅니다. */
        struct Link
        {
            unique_ptr<NetEmulationTransport> _pEmulation{};
            NetAddress                        _address{};
            int32                             _worldIndex{ constant::invalid_index::kInt32 };
        };

        Link* createLink( int32 worldIndex );
        Link* findLink( int32 worldIndex );
        /** @brief 월드를 만들어 소유째 돌려줍니다. 씬을 빌리지 못하면 빈 포인터입니다. */
        unique_ptr<NetSimWorld> createWorld( NetPeerRole role, int32 worldIndex, Link& link );
        void                    updateNetwork();

    private:
        NetSimDesc                      _settings;
        SceneEngineSubsystems           _services; ///< `initialize` 가 받은 묶음(빌림). 월드의 씬을 이것으로 짓는다
        unique_ptr<LoopbackNetwork>     _pNetwork;
        vector<unique_ptr<Link>>        _listLink;
        unique_ptr<NetSimWorld>         _pServer;
        vector<unique_ptr<NetSimWorld>> _listClient; ///< 들어온 순서대로 보관한다
        INetSimGame*                    _pGame;
        MonotonicNanoseconds            _time;
        uint32                          _tick;
        int32                           _nextWorldIndex;
        uint8                           _bStepping : 1;
    };
} // namespace sw
