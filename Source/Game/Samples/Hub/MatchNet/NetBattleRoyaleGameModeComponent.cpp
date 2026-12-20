#include "pch.h"

#include "Game/Samples/Hub/MatchNet/NetBattleRoyaleGameModeComponent.h"

namespace sw
{
    NetBattleRoyaleGameModeComponent::NetBattleRoyaleGameModeComponent()
        : _session{}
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
