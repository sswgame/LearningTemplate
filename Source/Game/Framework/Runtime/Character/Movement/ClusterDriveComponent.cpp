#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/ClusterDriveComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    ClusterDriveComponent::ClusterDriveComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void ClusterDriveComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( ClusterDriveComponent& self )
        { self.drive(); } );
    }

    void ClusterDriveComponent::drive()
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        const float3 move = pPawn->getIntent().computeWorldMove();
        if ( move.getLengthSquared() <= 0.0f )
            return;
        _pendingList.clear();
        _pendingList.push_back( &getOwner() );
        while ( _pendingList.empty() == false )
        {
            GameObject* const pObject = _pendingList.back();
            _pendingList.pop_back();
            pObject->getChildren( _children );
            _pendingList.insert( _pendingList.end(), _children.begin(), _children.end() );
            if ( RigidBodyComponent* const pBody = pObject->getComponent<RigidBodyComponent>() )
                applyDrive( *pBody, move );
        }
    }

    void ClusterDriveComponent::applyDrive( RigidBodyComponent& body, const float3& move ) const
    {
        const float3 velocity = body.getLinearVelocity();
        // 가려는 쪽 속도가 상한 아래일 때만 민다(반대 방향 입력은 늘 받는다).
        if ( float3{ velocity._x, 0.0f, velocity._z }.dot( move ) >= _maxSpeed )
            return;
        body.wake();
        body.addForce( move * ( _acceleration * body.getBodyMass() ) );
    }
} // namespace sw
