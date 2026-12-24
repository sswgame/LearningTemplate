#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Parallel/Component/ParallelShiftComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    ParallelShiftComponent::ParallelShiftComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void ParallelShiftComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _shiftIndex = PawnComponent::findOwnerButton( *this, _shiftButton );
    }

    void ParallelShiftComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr && pPawn->wasButtonTriggered( _shiftIndex ) )
        {
            context.deferPostTickOnComponent( *this, []( ParallelShiftComponent& self )
            { self.shift(); } );
        }
    }

    bool ParallelShiftComponent::isShifted() const
    {
        const SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr )
            return false;
        const float3 fromFirst = pRoot->getWorldPosition() - _firstCenter;
        return ( fromFirst - _offset ).getLengthSquared() < fromFirst.getLengthSquared();
    }

    void ParallelShiftComponent::shift()
    {
        GameObjectManager* const    pManager = findMutableManager();
        const SceneComponent* const pRoot    = findOwnerScene();
        if ( pManager == nullptr || pRoot == nullptr )
            return;
        // shortcut: 도착 자리가 막혔는지 보지 않는다. 두 세계의 벽 배치가 달라 몸이 끼는 레벨이 생기면 겹침 질의로 거절한다.
        const float3 current = pRoot->getWorldPosition();
        const float3 target  = isShifted() ? current - _offset : current + _offset;
        pManager->traverseLink( getOwner(), SceneLinkTransform::make( current, quaternion::Identity, target, quaternion::Identity, false ) );
    }
} // namespace sw
