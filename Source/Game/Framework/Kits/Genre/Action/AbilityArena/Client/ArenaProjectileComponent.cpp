#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Client/ArenaProjectileComponent.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"

namespace sw
{
    ArenaProjectileComponent::ArenaProjectileComponent( GameObject& owner )
        : GameComponent{ owner }
        , _projectileID{ 0 }
        , _indexHint{ 0 }
        , _transform{}
        , _bFinished{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ArenaProjectileComponent::assignProjectile( GameObjectHandle gameMode, uint32 projectileID, const float3& position )
    {
        linkGameMode( gameMode );
        _projectileID = projectileID;
        _indexHint    = 0;
        _bFinished    = SW_FALSE;
        placeMesh( position );
        setMeshVisible( true ); // 풀에서 다시 꺼낸 모습은 끝날 때 숨긴 그대로다
    }

    SpawnStateReset ArenaProjectileComponent::resetToSpawnState()
    {
        if ( _bFinished == SW_TRUE )
            setMeshVisible( true ); // `finish` 가 숨긴 것이다 — 프리팹의 메시는 보이는 채 스폰한다
        _projectileID = 0;
        _indexHint    = 0;
        _bFinished    = SW_FALSE;
        return SpawnStateReset::Reset;
    }

    void ArenaProjectileComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _projectileID == 0 || _bFinished == SW_TRUE )
            return;
        const ArenaGameModeComponent* pGameMode   = findGameMode<ArenaGameModeComponent>();
        const ProjectileState*        pProjectile = pGameMode != nullptr ? pGameMode->findProjectile( _projectileID, _indexHint ) : nullptr;
        if ( pProjectile == nullptr )
        {
            finish(); // 맞았거나 사거리 · 판 밖에서 끝났다(디렉터가 이번 프레임 `PrePhysics` 에서 뺐다)
            return;
        }
        placeMesh( pProjectile->_position );
    }

    void ArenaProjectileComponent::placeMesh( const float3& position )
    {
        if ( _transform.isTargetAlive() == false && _transform.tryLink( getOwner().getComponent<MeshComponent>() ) == false )
            return;
        _transform.setZeroOriginPosition( position + float3{ 0.0f, _visualLift, 0.0f } ); // 탄은 절대 자리다
    }

    void ArenaProjectileComponent::setMeshVisible( bool bVisible ) const
    {
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setVisible( bVisible );
    }

    void ArenaProjectileComponent::finish()
    {
        // 지우지 않는다 — 뷰가 틱 밖에서 풀에 돌려받아 꺼 두었다가 다음 탄에 다시 쓴다(`ArenaViewComponent`).
        _bFinished = SW_TRUE;
        setMeshVisible( false );
    }
} // namespace sw
