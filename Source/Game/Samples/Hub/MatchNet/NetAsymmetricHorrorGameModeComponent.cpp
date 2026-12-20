#include "pch.h"

#include "Game/Samples/Hub/MatchNet/NetAsymmetricHorrorGameModeComponent.h"

namespace sw
{
    NetAsymmetricHorrorGameModeComponent::NetAsymmetricHorrorGameModeComponent()
        : _session{}
    {
    }

    NetAsymmetricHorrorGameModeComponent::~NetAsymmetricHorrorGameModeComponent() = default;

    void NetAsymmetricHorrorGameModeComponent::onEndPlay()
    {
        _session.close();
        AsymmetricHorrorGameModeComponent::onEndPlay();
    }

    bool NetAsymmetricHorrorGameModeComponent::startGame()
    {
        return AsymmetricHorrorGameModeComponent::startGame() && _session.open();
    }

    void NetAsymmetricHorrorGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        AsymmetricHorrorGameModeComponent::updateMatch( frameTime );
        if ( _session.consumeSendTurn( frameTime.count(), _netSendInterval, isMatchEnded() ) == false )
            return;
        AsymmetricHorrorSnapshot snapshot;
        getMatch().makeSnapshot( snapshot );
        _session.sendHorror( snapshot );
    }

    optional<int32> NetAsymmetricHorrorGameModeComponent::findNetSnapshotTick() const
    {
        const AsymmetricHorrorSnapshot* const pSnapshot = _session.findRemoteHorror();
        return pSnapshot != nullptr ? optional<int32>( static_cast<int32>( pSnapshot->_tick ) ) : nullopt;
    }
} // namespace sw
