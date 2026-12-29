#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/PayloadComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Match/ObjectiveUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TagProximityUtil.h"

namespace sw
{
    PayloadComponent::PayloadComponent( GameObject& owner )
        : Component{ owner }
        , _bReachedEnd{ SW_FALSE }
    {
    }

    void PayloadComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene != nullptr )
            _startPosition = pScene->getZeroOriginPosition();
    }

    void PayloadComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &PayloadComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( PayloadComponent& payload, GameObjectManager& manager )
        { payload.advance( manager ); } );
    }

    float32 PayloadComponent::computePathLength( const vector<float3>& listPoint )
    {
        float3  previous{};
        float32 length = 0.0f;
        for ( const float3& point : listPoint )
        {
            length += ( point - previous ).getLength();
            previous = point;
        }
        return length;
    }

    float3 PayloadComponent::samplePath( const vector<float3>& listPoint, float32 distance )
    {
        float3  previous{};
        float32 remaining = MathUtil::max( 0.0f, distance );
        for ( const float3& point : listPoint )
        {
            const float32 segment = ( point - previous ).getLength();
            if ( remaining < segment )
                return previous + ( point - previous ) * ( remaining / segment );
            remaining -= segment;
            previous = point;
        }
        return previous;
    }

    void PayloadComponent::advance( GameObjectManager& manager )
    {
        TagProximityUtil::collectWithin( manager, _pusherTags, getOwner(), _radius, _listTagged );
        _pusherCount = static_cast<int32>( _listTagged.size() );
        TagProximityUtil::collectWithin( manager, _blockerTags, getOwner(), _radius, _listTagged );
        _blockerCount = static_cast<int32>( _listTagged.size() );

        const float32 length  = computePathLength( _listPathPoint );
        const float32 seconds = kTickInterval.toSecondsFloat32();
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            if ( _bReachedEnd == SW_TRUE )
                continue;
            const float32 step = ObjectiveUtil::computePayloadStep( _pusherCount, _blockerCount, _idleTime, seconds, _speed, _rollbackSpeed );
            _distance          = MathUtil::clamp( _distance + step, _checkpointDistance, length );
            for ( const float32 checkpoint : _listCheckpoint )
            {
                if ( checkpoint <= _distance )
                    _checkpointDistance = MathUtil::max( _checkpointDistance, checkpoint );
            }
            _bReachedEnd = ( length > 0.0f && _distance >= length ) ? SW_TRUE : SW_FALSE;
        }

        SceneComponent* pScene = findOwnerScene();
        if ( pScene != nullptr )
            pScene->setZeroOriginPosition( _startPosition + samplePath( _listPathPoint, _distance ) );
    }
} // namespace sw
