/**
 * @file NetSeaVoyageGameModeComponent.cpp
 * @brief 항해 미니게임(seavoyage)의 디렉터 — 혼자 하면 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 서버(리슨 호스트)가 배 상태를 주기로 보내고 클라이언트는 그 상태를 자기 판에 덮습니다.
 * @details 항해 키트(`Game_SeaVoyage`)와 허브의 넷 메시지 표(`HubMatchNetMessage`)를 섞는 게임 몫이다(키트는 넷 세션을 모른다). 갑판 위의 사람은 배 로컬 좌표라 배가 옮겨 가도 그대로 따라간다.
 *          클라이언트는 조작(`SeaCrewInput`)을 올리고, 호스트 판이 자기 조작과 합쳐 배를 몬다(배를 모는 것은 호스트 하나).
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Component/SeaVoyageGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Samples/Hub/MatchNet/HubMatchNetSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NetSeaVoyageGameModeComponent
     * @brief 넷 세션이 열렸으면 서버가 간격(`_netSendInterval`)마다 배 상태를 보냅니다. 판이 끝난 걸음에는 마지막 상태를 간격과 무관하게 보냅니다.
     */
    REFLECT( Category = "SeaVoyage", DisplayName = "Net Sea Voyage Game Mode", Tooltip = "Runs the sea voyage; with an open net session the host sends the ship state and joined clients show it" )
    class NetSeaVoyageGameModeComponent : public SeaVoyageGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit NetSeaVoyageGameModeComponent( GameObject& owner );
        ~NetSeaVoyageGameModeComponent() override;

        /** @brief 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        /** @brief 서버가 보낸 마지막 배 상태의 걸음 번호입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "SeaVoyageNet.SnapshotTick", Tooltip = "Tick of the last ship state received from the host (no value on the host or in a solo match)" )
        optional<int32> findNetSnapshotTick() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;

    private:
        /** @brief 클라이언트: 모인 조작이 바뀌었으면 올립니다. 앞 것과 `kInputInterval` 을 띄우고, 바뀌지 않아도 `kInputRefresh` 마다 한 번 올립니다. */
        void sendInput( GameSeconds frameTime );

    private:
        static constexpr Duration kInputInterval = Duration::fromMilliseconds( 50 );
        static constexpr Duration kInputRefresh  = Duration::fromSeconds( 1 ); ///< 호스트가 판을 다시 열거나 조작을 버려도 이 안에 잡은 축을 다시 안다(레이드와 같은 값)

        PROPERTY( Category = "Net", DisplayName = "Send Interval", Tooltip = "Seconds between two ship states the host sends", Min = 0.02, Units = s )
        Duration _netSendInterval{ Duration::fromMilliseconds( 100 ) };
        PROPERTY( Transient )
        HubMatchNetSession _session; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
        PROPERTY( Transient )
        vector<HubSeaCrewInput> _listCrewInput; ///< 서버: 이번 걸음에 꺼낸 선원 조작
        PROPERTY( Transient )
        vector<int32> _listConnection; ///< 서버: 이번 상태를 받을 연결
        PROPERTY( Transient )
        SeaCrewInput _sentInput; ///< 클라이언트: 마지막으로 올린 조작
        PROPERTY( Transient )
        float32 _sinceInput; ///< 클라이언트: 마지막으로 조작을 올린 뒤 지난 시간
        PROPERTY( Transient )
        uint32 _sendTick; ///< 보낸 스냅샷의 걸음 번호. 세션과 함께 `startGame` 이 다시 센다
    };

    NetSeaVoyageGameModeComponent::NetSeaVoyageGameModeComponent( GameObject& owner )
        : SeaVoyageGameModeComponent{ owner }
        , _session{}
        , _listCrewInput{}
        , _listConnection{}
        , _sentInput{}
        , _sinceInput{ 0.0f }
        , _sendTick{ 0 }
    {
    }

    NetSeaVoyageGameModeComponent::~NetSeaVoyageGameModeComponent() = default;

    void NetSeaVoyageGameModeComponent::onEndPlay()
    {
        _session.close();
        SeaVoyageGameModeComponent::onEndPlay();
    }

    bool NetSeaVoyageGameModeComponent::startGame()
    {
        _sendTick   = 0;
        _sentInput  = SeaCrewInput{};
        _sinceInput = kInputInterval.toSecondsFloat32(); // 첫 조작은 기다리지 않는다
        return SeaVoyageGameModeComponent::startGame() && _session.open();
    }

    void NetSeaVoyageGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( const SeaVoyageSnapshot* const pRemote = _session.findRemoteSea() )
        {
            // 호스트의 상태가 있으면 이쪽 규칙을 돌리지 않는다. 판이 맞지 않는 상태(카탈로그가 다른 빌드)는 메시지 판이 이미 끊는다.
            if ( applyHostSnapshot( *pRemote, _netSendInterval ) )
            {
                sendInput( frameTime );
                predictPlayer( frameTime, _sentInput ); // 보낸 값으로 걷는다 — 아직 보내지 않은 조작으로 앞서 가면 호스트와 어긋난다
                return;
            }
        }
        _session.takeSeaInputs( _listCrewInput );
        for ( const HubSeaCrewInput& remote : _listCrewInput )
        {
            if ( remote._bLeft == SW_TRUE )
                releaseCrew( remote._connection );
            else
                applyCrewInput( remote._connection, remote._input );
        }
        SeaVoyageGameModeComponent::updateMatch( frameTime );
        if ( _session.consumeSendTurn( frameTime.count(), _netSendInterval, isMatchEnded() ) == false )
            return;
        SeaVoyageSnapshot snapshot;
        snapshot._tick = ++_sendTick;
        getSimulation().makeSnapshot( snapshot );
        snapshot._serverTick = getOwner().getManager()->getSubsystem<SceneNetContextSubsystem>().getServerTick();
        _session.collectInWorld( _listConnection );
        for ( const int32 connectionID : _listConnection )
        {
            writeCrewReply( connectionID, snapshot );
            _session.sendSea( connectionID, snapshot, isMatchEnded() );
        }
    }

    void NetSeaVoyageGameModeComponent::sendInput( GameSeconds frameTime )
    {
        _sinceInput += frameTime.count();
        if ( _session.isClient() == false || _sinceInput < kInputInterval.toSecondsFloat32() )
            return;
        // 쉬다가 처음 누른 조작은 그 걸음에 바로 나간다
        const SeaCrewInput input  = makeCrewInput();
        const bool         bStale = _sinceInput >= kInputRefresh.toSecondsFloat32();
        const bool         bNew   = input.hasCommand() || input.hasDifferentStick( _sentInput );
        if ( bStale == false && bNew == false )
            return;
        if ( _session.sendSeaInput( input ) == false )
            return; // 신뢰 창이 찼다 — 요청을 든 채 다음 걸음에 다시 올린다
        clearCrewRequests();
        _sentInput  = input;
        _sinceInput = 0.0f;
    }

    optional<int32> NetSeaVoyageGameModeComponent::findNetSnapshotTick() const
    {
        const SeaVoyageSnapshot* const pSnapshot = _session.findRemoteSea();
        return pSnapshot != nullptr ? optional<int32>( static_cast<int32>( pSnapshot->_tick ) ) : nullopt;
    }
} // namespace sw

#include "NetSeaVoyageGameModeComponent.cpp.gen.inl"
