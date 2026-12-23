/**
 * @file NetBattleRoyaleGameModeComponent.cpp
 * @brief 배틀로얄 미니게임(battleroyale)의 디렉터 — 혼자 하면 키트의 디렉터 그대로이고, 넷 세션이 열려 있으면 서버(리슨 호스트)의 자기장 상태를 붙은 클라이언트에 주기로 보냅니다.
 * @details 배틀로얄 키트(`Game_BattleRoyale`)와 허브의 넷 메시지 표(`HubMatchNetMessage`)를 섞는 게임 몫이다(키트는 넷 세션을 모른다). 자기장의 설정과 시드는 양쪽 씬이 같으므로
 *          원 상태(`BattleRoyaleZone::writeState`)만 싣는다. 클라이언트는 자기 판을 그대로 돌리고 받은 마지막 자기장만 든다.
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/Component/BattleRoyaleGameModeComponent.h"
#include "Game/Samples/Hub/MatchNet/HubMatchNetSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NetBattleRoyaleGameModeComponent
     * @brief 넷 세션이 열렸으면 서버가 간격(`_netSendInterval`)마다 자기장 상태를 보냅니다. 판이 끝난 걸음에는 마지막 상태를 간격과 무관하게 보냅니다.
     */
    REFLECT( Category = "BattleRoyale", DisplayName = "Net Battle Royale Game Mode", Tooltip = "Runs the battle royale match; with an open net session the host sends its zone state to the joined clients" )
    class NetBattleRoyaleGameModeComponent : public BattleRoyaleGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit NetBattleRoyaleGameModeComponent( GameObject& owner );
        ~NetBattleRoyaleGameModeComponent() override;

        /** @brief 처리기를 닫고 판을 끝냅니다. */
        void onEndPlay() override;

        /** @brief 서버가 보낸 마지막 자기장의 반지름(m)입니다. 받은 적이 없으면(서버 · 혼자 하는 판 포함) 값이 없습니다. */
        FUNCTION( Watch = "BattleRoyaleNet.ZoneRadius", Tooltip = "Radius of the zone last received from the host (m; no value on the host or in a solo match)" )
        optional<float32> findNetZoneRadius() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;

    private:
        PROPERTY( Category = "Net", DisplayName = "Send Interval", Tooltip = "Seconds between two zone states the host sends", Min = 0.02, Units = s )
        Duration _netSendInterval{ Duration::fromMilliseconds( 250 ) };
        PROPERTY( Transient )
        HubMatchNetSession _session; ///< 넷 세션이 열렸을 때의 처리기. 판 상태가 아니라 세이브에 싣지 않는다
    };
} // namespace sw

namespace sw
{
    NetBattleRoyaleGameModeComponent::NetBattleRoyaleGameModeComponent( GameObject& owner )
        : BattleRoyaleGameModeComponent{ owner }
        , _session{}
    {
    }

    NetBattleRoyaleGameModeComponent::~NetBattleRoyaleGameModeComponent() = default;

    void NetBattleRoyaleGameModeComponent::onEndPlay()
    {
        _session.close();
        BattleRoyaleGameModeComponent::onEndPlay();
    }

    bool NetBattleRoyaleGameModeComponent::startGame()
    {
        if ( BattleRoyaleGameModeComponent::startGame() == false || _session.open() == false )
            return false;
        _session.seedZone( getMatch().getZone() ); // 클라이언트가 받은 원 상태를 읽을 본(설정 · 시드는 양쪽 씬이 같다)
        return true;
    }

    void NetBattleRoyaleGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        BattleRoyaleGameModeComponent::updateMatch( frameTime );
        if ( _session.consumeSendTurn( frameTime.count(), _netSendInterval, isMatchEnded() ) )
            _session.sendZone( getMatch().getZone() );
    }

    optional<float32> NetBattleRoyaleGameModeComponent::findNetZoneRadius() const
    {
        const BattleRoyaleZone* const pZone = _session.findRemoteZone();
        return pZone != nullptr ? optional<float32>( pZone->getRadius() ) : nullopt;
    }
} // namespace sw

#include "NetBattleRoyaleGameModeComponent.cpp.gen.inl"
