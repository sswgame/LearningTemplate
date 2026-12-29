#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillagerComponent.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmVillageGameModeComponent.h"

namespace sw
{
    FarmVillagerComponent::FarmVillagerComponent( GameObject& owner )
        : GameComponent{ owner }
        , _agent{}
        , _listGoal{ float3{} }
        , _listNeighbor{}
        , _transform{}
        , _bPlaced{ SW_FALSE }
    {
    }

    void FarmVillagerComponent::assignVillager( GameObjectHandle gameMode, int32 npcIndex )
    {
        linkGameMode( gameMode );
        _npcIndex = npcIndex;
        _bPlaced  = false;
    }

    void FarmVillagerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _transform.isTargetAlive() == false && _transform.tryLink( getOwner().getComponent<MeshComponent>() ) == false )
            return;
        float32                            deltaSeconds  = context.getDeltaTime().count();
        const SignificanceComponent* const pSignificance = getOwner().getComponent<SignificanceComponent>();
        if ( pSignificance != nullptr && pSignificance->isActiveSelf() )
        {
            deltaSeconds = pSignificance->getScheduledDuration().toSecondsFloat32();
            if ( _bPlaced && deltaSeconds <= 0.0f )
                return; // 차례가 아니다 — 건너뛴 시간은 다음 차례에 모아 받는다
        }
        const FarmVillageGameModeComponent* pGameMode         = findGameMode<FarmVillageGameModeComponent>();
        const bool                          bFollowsAVillager = pGameMode != nullptr && 0 <= _npcIndex && _npcIndex < pGameMode->getVillagerCount();
        if ( bFollowsAVillager == false )
            return;
        const float3 goal     = pGameMode->getVillagerPosition( _npcIndex )._value; // 몸(`NavAgent`)도 절대 자리다
        const bool   bTooFar  = float3::getHorizontalDistance( _agent.getPosition(), goal ) > pGameMode->getBodySnapDistance();
        const bool   bJumpsTo = _bPlaced == false || bTooFar;
        if ( bJumpsTo )
        {
            _agent.setPosition( goal );
            _bPlaced = true;
        }
        else
        {
            _agent.setSettings( pGameMode->makeBodySettings( _npcIndex ) );
            _listGoal[0] = goal;
            _agent.followPath( _listGoal );
            pGameMode->collectNeighborPositions( _npcIndex, _listNeighbor );
            _agent.update( pGameMode->getNavGrid(), _listNeighbor, deltaSeconds );
        }
        _transform.setZeroOriginPosition( _agent.getPosition() + float3{ 0.0f, _heightOffset, 0.0f } );
    }
} // namespace sw
