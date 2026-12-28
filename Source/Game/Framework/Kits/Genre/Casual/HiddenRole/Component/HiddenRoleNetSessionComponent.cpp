#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleNetSessionComponent.h"

#include "Core/Base/Duration.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleGameModeComponent.h"

namespace sw
{
    HiddenRoleNetSessionComponent::HiddenRoleNetSessionComponent( GameObject& owner )
        : SeatNetSessionComponent{ owner }
    {
    }

    HiddenRoleNetSessionComponent::~HiddenRoleNetSessionComponent() = default;

    HiddenRoleGameModeComponent* HiddenRoleNetSessionComponent::findDirector() const
    {
        return getOwner().getComponent<HiddenRoleGameModeComponent>();
    }

    int32 HiddenRoleNetSessionComponent::getSeatCount() const
    {
        const HiddenRoleGameModeComponent* pDirector = findDirector();
        return pDirector != nullptr ? pDirector->getRules()._playerCount : 0;
    }

    void HiddenRoleNetSessionComponent::updateServerGame( GameObjectManager& /*manager*/, SeatSessionServer& server )
    {
        HiddenRoleGameModeComponent* pDirector = findDirector();
        if ( pDirector == nullptr )
            return;
        const uint32 mask = server.getRemoteMask();
        pDirector->setRemoteSeats( mask );
        for ( int32 seat = kHostSeat + 1; seat < getSeatCount(); ++seat )
        {
            const SeatInput* pInput = server.findInput( seat );
            pDirector->setRemoteMove( seat, pInput != nullptr ? pInput->_move : float2{}, pInput != nullptr ? pInput->_sequence : 0u );
        }
        for ( const SeatAction& action : server.takeActions() )
        {
            if ( action._action >= static_cast<uint32>( HiddenRoleCommand::Count ) )
                continue; // 모르는 명령은 버린다
            // 그 때에 할 수 없는 명령은 규칙이 거절한다 — 클라이언트의 판이 늦은 것이라 알리지 않는다
            (void)pDirector->executeCommand( action._seat, static_cast<HiddenRoleCommand>( action._action ), action._argument );
        }
    }

    void HiddenRoleNetSessionComponent::writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes )
    {
        const HiddenRoleGameModeComponent* pDirector = findDirector();
        if ( pDirector == nullptr )
            return;
        const NetInputAck ack = pDirector->findInputAck( seat );
        Archive           archive;
        archive << manager.getSubsystem<SceneNetContextSubsystem>().getServerTick();
        archive << ack.getInputKey();
        archive << ack.computeServedTicks();
        pDirector->getRound().makeSeatView( pDirector->getRules(), seat ).writeState( archive );
        outBytes.assign( archive.getData(), archive.getData() + archive.getSize() );
    }

    void HiddenRoleNetSessionComponent::updateClientGame( GameObjectManager& manager, SeatSessionClient& client )
    {
        HiddenRoleGameModeComponent* pDirector = findDirector();
        if ( pDirector == nullptr || pDirector->isStarted() == false )
            return;
        vector<uint8> bytes;
        if ( client.takeState( bytes ) && bytes.empty() == false )
        {
            Archive         archive( bytes.data(), bytes.size() );
            uint32          serverTick    = 0;
            uint32          inputSequence = 0;
            uint32          servedTicks   = 0;
            HiddenRoleRound round;
            archive >> serverTick;
            archive >> inputSequence;
            archive >> servedTicks;
            const bool   bRead = round.readState( archive );
            const size_t count = round.getPlayers().size();
            // 판은 비었거나(대기) 지도 데이터의 인원 그대로다 — 내 자리로 인덱싱한다
            const bool bFits = count == 0 || count == static_cast<size_t>( pDirector->getRules()._playerCount );
            if ( bRead && bFits )
                pDirector->applyReplica( round, serverTick, Duration::fromSeconds( static_cast<float64>( kStateStride ) * NetClock::kTickStep ), inputSequence, servedTicks );
        }
        SceneNetContextSubsystem& link = manager.getSubsystem<SceneNetContextSubsystem>();
        if ( link.isBound() )
            pDirector->followServerClock( link.getServerClock() );
        SeatInput input;
        input._move = pDirector->getPredictedMove();
        pDirector->recordSentInput( client.sendInput( input ) );
        for ( const HiddenRoleCommandEntry& command : pDirector->takeCommands() )
        {
            client.sendAction( static_cast<uint32>( command._command ), command._argument );
        }
    }

    float32 HiddenRoleNetSessionComponent::computeVoiceGain( int32 speaker, int32 listener ) const
    {
        const HiddenRoleGameModeComponent* pDirector = findDirector();
        return pDirector != nullptr ? pDirector->getRound().computeVoiceGain( pDirector->getRules(), listener, speaker ) : 0.0f;
    }

    void HiddenRoleNetSessionComponent::onVoiceReceived( GameObjectManager& /*manager*/, int32 speaker )
    {
        HiddenRoleGameModeComponent* pDirector = findDirector();
        if ( pDirector != nullptr )
            pDirector->speakAs( speaker );
    }
} // namespace sw
