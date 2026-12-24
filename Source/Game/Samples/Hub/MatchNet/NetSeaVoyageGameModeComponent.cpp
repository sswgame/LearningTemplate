/**
 * @file NetSeaVoyageGameModeComponent.cpp
 * @brief 항해 미니게임(seavoyage)의 디렉터 — 혼자 하면 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 서버(리슨 호스트)가 배 상태를 주기로 보내고 클라이언트는 그 상태를 자기 판에 덮습니다.
 * @details 항해 키트(`Game_SeaVoyage`)와 허브의 넷 메시지 표(`HubMatchNetMessage`)를 섞는 게임 몫이다(키트는 넷 세션을 모른다). 갑판 위의 사람은 배 로컬 좌표라 배가 옮겨 가도 그대로 따라간다.
 *          클라이언트의 입력은 아직 올려 보내지 않는다(호스트가 배를 몬다).
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Component/SeaVoyageGameModeComponent.h"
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
        PROPERTY( Category = "Net", DisplayName = "Send Interval", Tooltip = "Seconds between two ship states the host sends", Min = 0.02, Units = s )
        Duration _netSendInterval{ Duration::fromMilliseconds( 100 ) };
        PROPERTY( Transient )
        HubMatchNetSession _session; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
        PROPERTY( Transient )
        uint32 _sendTick; ///< 보낸 스냅샷의 걸음 번호. 세션과 함께 `startGame` 이 다시 센다
    };
} // namespace sw

namespace sw
{
    NetSeaVoyageGameModeComponent::NetSeaVoyageGameModeComponent( GameObject& owner )
        : SeaVoyageGameModeComponent{ owner }
        , _session{}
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
        _sendTick = 0;
        return SeaVoyageGameModeComponent::startGame() && _session.open();
    }

    void NetSeaVoyageGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( const SeaVoyageSnapshot* const pRemote = _session.findRemoteSea() )
        {
            // 호스트의 상태가 있으면 이쪽 규칙을 돌리지 않는다. 판이 맞지 않는 상태(카탈로그가 다른 빌드)는 메시지 판이 이미 끊는다.
            if ( applyHostSnapshot( *pRemote, frameTime ) )
                return;
        }
        SeaVoyageGameModeComponent::updateMatch( frameTime );
        if ( _session.consumeSendTurn( frameTime.count(), _netSendInterval, isMatchEnded() ) == false )
            return;
        SeaVoyageSnapshot snapshot;
        snapshot._tick = ++_sendTick;
        getSim().makeSnapshot( snapshot );
        _session.sendSea( snapshot );
    }

    optional<int32> NetSeaVoyageGameModeComponent::findNetSnapshotTick() const
    {
        const SeaVoyageSnapshot* const pSnapshot = _session.findRemoteSea();
        return pSnapshot != nullptr ? optional<int32>( static_cast<int32>( pSnapshot->_tick ) ) : nullopt;
    }
} // namespace sw

#include "NetSeaVoyageGameModeComponent.cpp.gen.inl"
