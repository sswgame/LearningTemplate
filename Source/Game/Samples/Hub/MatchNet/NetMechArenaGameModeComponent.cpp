#include "pch.h"

#include "Game/Samples/Hub/MatchNet/NetMechArenaGameModeComponent.h"

namespace sw
{
    NetMechArenaGameModeComponent::NetMechArenaGameModeComponent()
        : _session{}
    {
    }

    NetMechArenaGameModeComponent::~NetMechArenaGameModeComponent() = default;

    void NetMechArenaGameModeComponent::onEndPlay()
    {
        _session.close();
        MechArenaGameModeComponent::onEndPlay();
    }

    bool NetMechArenaGameModeComponent::startGame()
    {
        return MechArenaGameModeComponent::startGame() && _session.open();
    }

    void NetMechArenaGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        MechArenaGameModeComponent::updateMatch( frameTime );
        if ( _session.consumeSendTurn( frameTime.count(), _netSendInterval, isMatchEnded() ) == false )
            return;
        MechArenaSnapshot snapshot;
        getWorld().makeSnapshot( snapshot );
        _session.sendMech( snapshot );
    }

    optional<int32> NetMechArenaGameModeComponent::findNetSnapshotTick() const
    {
        const MechArenaSnapshot* const pSnapshot = _session.findRemoteMech();
        return pSnapshot != nullptr ? optional<int32>( static_cast<int32>( pSnapshot->_tick ) ) : nullopt;
    }
} // namespace sw
