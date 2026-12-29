#include "pch.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Replication/NetClock.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SceneNetContextSubsystem, FlushEnd, SceneFrameAccess{} )

    struct SceneNetContextSubsystem::SimulationState
    {
        float64 _serverTick{ 0.0 };
        bool    _bServer{ false }; ///< 서버 월드에서 찍은 키다(`_serverTick` 이 뜻을 가진다)

        SW_DECLARE_STATE_IO();
    };

    void SceneNetContextSubsystem::SimulationState::serializeState( StateIO& io )
    {
        io.value( _bServer );
        io.value( _serverTick );
        io.end();
    }

    bool SceneNetContext::isComplete() const
    {
        return _pPeers != nullptr && _pRouter != nullptr && _pRouter->getSessionSerial() == _sessionSerial;
    }

    SceneNetContextSubsystem::SceneNetContextSubsystem( [[maybe_unused]] GameObjectManager& manager )
        : _value{}
        , _worldLinkSerial{ 0 }
        , _bServerWorld{ SW_FALSE }
    {
    }

    bool SceneNetContextSubsystem::link( const SceneNetContext& value, uint64 sceneID )
    {
        if ( value.isComplete() == false )
        {
            SW_LOG_ERROR_ID( "SceneNetContextSubsystem.SceneNetLinkNeeds", "Scene net link needs both the peers and the router of an open session - the link stays unbound" );
            return false;
        }
        _value = value;
        if ( value._role == NetPeerRole::Server )
        {
            value._pRouter->openWorld( *value._pPeers, sceneID );
        }
        else
        {
            value._pRouter->setLocalScene( *value._pPeers, sceneID );
            markServerWorld();
        }
        _worldLinkSerial = value._pRouter->getWorldLinkSerial();
        return true;
    }

    void SceneNetContextSubsystem::update( GameSeconds deltaTime )
    {
        const bool bOwnsClock = isBound() && _value._pRouter->getWorldLinkSerial() == _worldLinkSerial; // 나가는 씬과 들어온 씬이 겹치는 동안 두 번 흘리지 않는다
        if ( bOwnsClock )
            _value._pRouter->advanceWorldClock( *_value._pPeers, deltaTime );
    }

    bool SceneNetContextSubsystem::writeSimulationState( vector<uint8>& outBytes ) const
    {
        SimulationState state;
        state._bServer = isBound() && _value._role == NetPeerRole::Server;
        if ( state._bServer )
            state._serverTick = getServerClock().getServerTick();
        return StateIO::writeBytes( state, outBytes );
    }

    bool SceneNetContextSubsystem::restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        (void)context; // 오브젝트 id 를 싣지 않는다
        SimulationState state;
        Archive         arch( bytes.data(), bytes.size() );
        const bool      bRead = state.readState( arch ) && MathUtil::isFinite( state._serverTick );
        if ( bRead == false || state._serverTick < 0.0 )
        {
            SW_LOG_ERROR_ID( "SceneNetContextSubsystem.SimulationStateUnread", "The server clock of the replay key could not be read - floors that follow the server tick are not restored" );
            return false;
        }
        if ( state._bServer && isBound() )
            getServerClock().restore( state._serverTick );
        return true;
    }

    NetClock& SceneNetContextSubsystem::getServerClock() // NOLINT(readability-make-member-function-const): const 판이 바로 아래에 따로 있다 — 이쪽은 쓸 수 있는 시계를 준다
    {
        SW_ASSERT( isBound() );
        return _value._pRouter->getWorldClock();
    }

    const NetClock& SceneNetContextSubsystem::getServerClock() const
    {
        SW_ASSERT( isBound() );
        return _value._pRouter->getWorldClock();
    }

    uint64 SceneNetContextSubsystem::computeSceneID( string_view scenePath )
    {
        return scenePath.empty() ? 0u : Hash::compute( scenePath.data(), scenePath.size(), TextCase::IgnoreCase );
    }

    uint32 SceneNetContextSubsystem::getServerTick() const
    {
        return isBound() ? _value._pRouter->getWorldClock().getWholeTick( 1u ) : 0u;
    }

    float32 SceneNetContextSubsystem::computeSecondsSince( uint32 serverTick ) const
    {
        if ( isBound() == false || _value._pRouter->getWorldClock().hasServerTick() == false )
            return 0.0f;
        const NetClock&    clock = _value._pRouter->getWorldClock();
        NetConnectionStats stats;
        const bool         bClient = _value._role == NetPeerRole::Client && _value._pPeers->tryGetConnectionStats( 0, stats );
        const float64      elapsed = ( clock.getReceivedTick() - static_cast<float64>( serverTick ) ) * static_cast<float64>( NetClock::kTickStep );
        return MathUtil::max( 0.0f, static_cast<float32>( elapsed ) + ( bClient ? stats._rtt * 0.5f : 0.0f ) );
    }

    const SceneNetContext* SceneNetContextSubsystem::findBoundFor( const Component& component )
    {
        const SceneNetContextSubsystem* pLink = ISceneSubsystem::findSceneSubsystem<SceneNetContextSubsystem>( component.findManager() );
        return pLink != nullptr && pLink->isBound() ? &pLink->_value : nullptr;
    }
} // namespace sw
