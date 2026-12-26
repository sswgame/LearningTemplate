#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/CombatBuildComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/BarricadeComponent.h"

namespace sw
{
    CombatBuildComponent::CombatBuildComponent( GameObject& owner )
        : Component{ owner }
        , _buttonIndex{}
    {
    }

    void CombatBuildComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _buttonIndex = PawnComponent::findOwnerButton( *this, _buildButton );
    }

    void CombatBuildComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _buttonIndex ) == false )
            return;
        context.deferPostTickOnComponent( *this, []( CombatBuildComponent& self, GameObjectManager& manager )
        { (void)self.buildNearest( manager ); } ); // 지을 것이 없으면 아무 일도 없다
    }

    bool CombatBuildComponent::buildNearest( GameObjectManager& manager )
    {
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return false;
        const float3        position = pScene->getWorldPosition();
        float32             nearest  = _reach;
        BarricadeComponent* pBest    = nullptr;
        for ( BarricadeComponent* pBarricade : manager.getComponentRegistry().getAll<BarricadeComponent>() )
        {
            const SceneComponent* pOther = pBarricade->getOwner().getPrimarySceneComponent();
            if ( pOther == nullptr || pBarricade->needsWork() == false )
                continue;
            const float32 distance = float3::getHorizontalDistance( position, pOther->getWorldPosition() ) - pBarricade->getRadius();
            if ( distance > nearest )
                continue;
            nearest = distance;
            pBest   = pBarricade;
        }
        if ( pBest == nullptr || pBest->buildOrRepair( getOwner() ) == false )
            return false;
        ++_buildCount;
        return true;
    }
} // namespace sw
