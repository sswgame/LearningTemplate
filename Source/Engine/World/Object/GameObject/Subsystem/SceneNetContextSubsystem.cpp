#include "pch.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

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

    uint8 SceneNetContextSubsystem::getWorldGeneration() const
    {
        return isBound() ? _value._pRouter->getWorldGeneration() : uint8{ 0 };
    }

    const SceneNetContext* SceneNetContextSubsystem::findBoundFor( const Component& component )
    {
        const SceneNetContextSubsystem* pLink = ISceneSubsystem::findSceneSubsystem<SceneNetContextSubsystem>( component.findManager() );
        return pLink != nullptr && pLink->isBound() ? &pLink->_value : nullptr;
    }
} // namespace sw
