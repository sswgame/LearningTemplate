#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/InterpToMovementComponent.h"

#include "Foundation/Network/Replication/NetClock.h"

namespace sw
{
    int64 MovingPlatformTickOffset::update( uint32 serverTick, uint32 inputTick )
    {
        const int64 wanted      = static_cast<int64>( serverTick ) - static_cast<int64>( inputTick );
        const int64 drift       = wanted - static_cast<int64>( _offset );
        const bool  bSmallDrift = -kMaxDrift <= drift && drift <= kMaxDrift;
        if ( isKnown() == false || bSmallDrift == false ) // 작은 어긋남은 두어 몰려 온 입력이 저마다 한 틱씩 간다 — 바닥이 명령 사이에서 멈추거나 뛰지 않는다
        {
            _offset = static_cast<int32>( wanted );
            _bKnown = SW_TRUE;
        }
        return static_cast<int64>( inputTick ) + static_cast<int64>( _offset );
    }

    optional<int64> MovingPlatformTickOffset::findTick( uint32 inputTick ) const
    {
        if ( isKnown() == false )
            return nullopt;
        return static_cast<int64>( inputTick ) + static_cast<int64>( _offset );
    }

    float64 MovingPlatformTickOffset::toSeconds( float64 floorTick, uint32 stride )
    {
        return floorTick * ( static_cast<float64>( stride ) * static_cast<float64>( NetClock::kTickStep ) );
    }

    ScopedMovingPlatformPose::ScopedMovingPlatformPose( GameObjectManager& manager, uint32 stride )
        : _listFloor{}
        , _pScene{ manager.getSubsystem<ScenePhysicsSubsystem>().findScene3D() }
        , _stepSeconds{ MovingPlatformTickOffset::toSeconds( 1.0, stride ) }
    {
        if ( _pScene == nullptr )
            return;
        for ( const InterpToMovementComponent* pFloor : manager.getComponentRegistry().getAll<InterpToMovementComponent>() )
        {
            const RigidBodyComponent* pBody = pFloor != nullptr ? pFloor->getOwner().getComponent<RigidBodyComponent>() : nullptr;
            Floor                     floor;
            floor._pFloor = pFloor;
            floor._body   = pBody != nullptr ? pBody->getBodyHandle() : PhysicsBodyHandle{};
            // 키네마틱이 아닌 바닥은 물리가 움직인다 — 이 장치가 놓지 않는다.
            const bool bHeld = floor._body.isValid() && _pScene->getBodyType( floor._body ) == PhysicsBodyType::Kinematic &&
                               _pScene->tryGetBodyTransform( floor._body, floor._savedPosition, floor._savedRotation );
            if ( bHeld == false )
                continue;
            floor._savedLinearVelocity  = _pScene->getLinearVelocity( floor._body );
            floor._savedAngularVelocity = _pScene->getAngularVelocity( floor._body );
            _listFloor.push_back( floor );
        }
    }

    ScopedMovingPlatformPose::~ScopedMovingPlatformPose()
    {
        for ( const Floor& floor : _listFloor )
        {
            _pScene->setBodyTransform( floor._body, floor._savedPosition, floor._savedRotation );
            _pScene->setLinearVelocity( floor._body, floor._savedLinearVelocity );
            _pScene->setAngularVelocity( floor._body, floor._savedAngularVelocity );
        }
    }

    void ScopedMovingPlatformPose::place( const Floor& floor, int64 tick ) const
    {
        float3     position;
        quaternion rotation;
        if ( floor._pFloor->tryComputePose( static_cast<float64>( tick ) * _stepSeconds, position, rotation ) )
            _pScene->setBodyTransform( floor._body, position, rotation );
    }

    void ScopedMovingPlatformPose::beginTick( int64 fromTick, int64 tick )
    {
        // 두 틱이 멀어도 걸음 하나(_stepSeconds) 안에 그 사이를 가는 속도다 — 디딘 몸이 바닥 위의 같은 자리에 남는다.
        const float32 tickSpan = static_cast<float32>( tick - fromTick );
        for ( const Floor& floor : _listFloor )
        {
            place( floor, fromTick );
            float3     fromPosition;
            float3     toPosition;
            quaternion rotation;
            const bool bPosed = floor._pFloor->tryComputePose( static_cast<float64>( fromTick ) * _stepSeconds, fromPosition, rotation ) &&
                                floor._pFloor->tryComputePose( static_cast<float64>( tick ) * _stepSeconds, toPosition, rotation );
            if ( bPosed == false || _stepSeconds <= 0.0 )
                continue;
            _pScene->setLinearVelocity( floor._body, ( toPosition - fromPosition ) * static_cast<float32>( 1.0 / _stepSeconds ) );
            _pScene->setAngularVelocity( floor._body, float3{ 0.0f, floor._pFloor->getTurnRate().radians() * tickSpan, 0.0f } );
        }
    }

    void ScopedMovingPlatformPose::endTick( int64 tick )
    {
        for ( const Floor& floor : _listFloor )
        {
            place( floor, tick );
        }
    }
} // namespace sw
