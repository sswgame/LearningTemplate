#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterDeployComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/TrapComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterInvasionComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterDeployComponentInternal
        {
            static constexpr const utf8* kPlaceMineButton     = "PlaceMine";
            static constexpr const utf8* kPlaceTripwireButton = "PlaceTripwire";
            static constexpr const utf8* kCarryBodyButton     = "CarryBody";

            static constexpr float32 kCorpseHeight = 0.3f; ///< 누운 몸의 높이(시선이 닿는 점)

            static const hashed_string& getTripKind()
            {
                static const hashed_string s_name( "Trap" );
                return s_name;
            }
        };
    } // namespace

    ShooterDeployComponent::ShooterDeployComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void ShooterDeployComponent::onEndPlay()
    {
        clearPlacements();
        GameComponent::onEndPlay();
    }

    void ShooterDeployComponent::onTick( TickContext& context )
    {
        using Internal = ShooterDeployComponentInternal;
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr )
        {
            const ControlIntent& intent = pPawn->getIntent();
            _bMineRequested             = intent.wasTriggered( pPawn->findButton( hashed_string( Internal::kPlaceMineButton ) ) ) ? SW_TRUE : SW_FALSE;
            _bTripwireRequested         = intent.wasTriggered( pPawn->findButton( hashed_string( Internal::kPlaceTripwireButton ) ) ) ? SW_TRUE : SW_FALSE;
            _bCarryRequested            = intent.wasTriggered( pPawn->findButton( hashed_string( Internal::kCarryBodyButton ) ) ) ? SW_TRUE : SW_FALSE;
        }
        const bool bRequested = _bMineRequested == SW_TRUE || _bTripwireRequested == SW_TRUE || _bCarryRequested == SW_TRUE;
        const bool bWatching  = _corpseFindRadius > 0.0f || _listPlacement.empty() == false;
        if ( bRequested || bWatching )
        {
            // 놓기(구조 변경)와 감지(남의 오브젝트에 쓰기)는 틱 뒤 게임 스레드에서 한다.
            context.deferPostTickOnComponent( *this, []( ShooterDeployComponent& self )
            { self.flushDeploy(); } );
        }
    }

    void ShooterDeployComponent::flushDeploy()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        if ( _bMineRequested == SW_TRUE )
            deploy( *pManager, _minePrefab, "Mine", 0.0f, _mineUsed, _mineCapacity );
        if ( _bTripwireRequested == SW_TRUE )
            deploy( *pManager, _tripwirePrefab, "Tripwire", _tripwireAhead, _tripwireUsed, _tripwireCapacity );
        if ( _bCarryRequested == SW_TRUE )
            toggleCarry( *pManager );
        _bMineRequested     = SW_FALSE;
        _bTripwireRequested = SW_FALSE;
        _bCarryRequested    = SW_FALSE;
        stepPlacements( *pManager );
        updateFoundCorpse( *pManager );
    }

    void ShooterDeployComponent::deploy( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName, float32 ahead, int32& used, int32 capacity )
    {
        const ShooterPlayerComponent* const   pPlayer = getOwner().getComponent<ShooterPlayerComponent>();
        const ShooterGameModeComponent* const pGame   = findGameMode<ShooterGameModeComponent>();
        const bool                            bCannot = pPlayer == nullptr || pGame == nullptr || pPlayer->isAlive() == false || used >= capacity;
        if ( bCannot || SceneNetLinkSubsystem::findBoundFor( *this ) != nullptr )
            return;
        GameObject*     pObject = PrefabCache::spawnInScene( manager, prefab, SpawnLifetime::Persistent, pName );
        SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterDeploy.PrefabInvalid", "[Shooter] 설치물 프리팹 '%#' 을 세우지 못했다(경로 · 씬 컴포넌트)", prefab.c_str() );
            return;
        }
        const float32    yaw      = pPlayer->getLookYaw();
        const float3     feet     = manager.getWorldOrigin().toLocal( pPlayer->getFeetPosition() );
        float3           position = feet + float3{ MathUtil::sin( yaw ), 0.0f, MathUtil::cos( yaw ) } * ahead;
        ShooterPlacement placement;
        placement._object                   = pObject->getHandle();
        ShooterEnemyComponent* const pEnemy = findCorpse( manager, feet );
        if ( pEnemy != nullptr )
        {
            position               = pEnemy->getOwner().getPrimarySceneComponent()->getWorldPosition();
            placement._corpseNetID = pEnemy->getNetObjectID();
            pEnemy->trapCorpse(); // 시체에 건 동안은 걷지 않는다
        }
        position._y += pScene->getLocalPosition()._y; // 프리팹이 적은 바닥 위 높이
        pScene->setLocalPosition( position );
        pScene->setLocalRotation( float3{ 0.0f, yaw, 0.0f } );
        _listPlacement.push_back( placement );
        ++used;
    }

    void ShooterDeployComponent::stepPlacements( GameObjectManager& manager )
    {
        ShooterGameModeComponent* const pGame = findMutableGameMode<ShooterGameModeComponent>( manager );
        if ( pGame == nullptr )
            return;
        for ( ShooterPlacement& placement : _listPlacement )
        {
            GameObject* const pObject = manager.resolveGameObject( placement._object );
            if ( pObject == nullptr )
                continue;
            TrapComponent* const            pTrap   = pObject->getComponent<TrapComponent>();
            ExplosiveBarrelComponent* const pBarrel = pObject->getComponent<ExplosiveBarrelComponent>();
            const SceneComponent* const     pScene  = pObject->getPrimarySceneComponent();
            const bool                      bBroken = pTrap == nullptr || pBarrel == nullptr || pScene == nullptr;
            if ( bBroken )
                continue;
            if ( pBarrel->hasExploded() )
            {
                // 섬광과 플레이어 피해는 게임 모드가 낸다(`refreshBoxes`). 오브젝트는 판을 다시 열 때 걷는다.
                releaseCorpse( manager, placement );
                continue;
            }
            if ( pTrap->isArmed() == false )
                continue;
            const float4x4 world = pScene->getWorldMatrix();
            for ( uint32 index = 0; index < pGame->getEnemyCount(); ++index )
            {
                GameObject* const                  pTarget = manager.resolveGameObject( pGame->getEnemyObject( index ) );
                const ShooterEnemyComponent* const pEnemy  = pTarget != nullptr ? pTarget->getComponent<ShooterEnemyComponent>() : nullptr;
                const SceneComponent* const        pBody   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
                const bool                         bNoBody = pEnemy == nullptr || pBody == nullptr || pEnemy->isAlive() == false;
                if ( bNoBody || pTrap->isTouching( world, pBody->getWorldPosition() ) == false )
                    continue;
                if ( pTrap->trigger() )
                {
                    pBarrel->setInstigator( getOwner().getHandle() );
                    GimmickUtil::applyDamage( *pObject, &getOwner(), ShooterDeployComponentInternal::getTripKind(), pTrap->getDamage() );
                }
                break;
            }
        }
    }

    void ShooterDeployComponent::updateFoundCorpse( GameObjectManager& manager )
    {
        ShooterGameModeComponent* const pGame     = findMutableGameMode<ShooterGameModeComponent>( manager );
        ShooterInvasionComponent* const pInvasion = getOwner().getComponent<ShooterInvasionComponent>();
        const bool                      bIdle     = _corpseFindRadius <= 0.0f || pGame == nullptr || pInvasion == nullptr;
        if ( bIdle || SceneNetLinkSubsystem::findBoundFor( *this ) != nullptr )
            return;
        const auto enemyAt = [&manager, pGame]( uint32 index ) -> ShooterEnemyComponent*
        {
            GameObject* const pObject = manager.resolveGameObject( pGame->getEnemyObject( index ) );
            return pObject != nullptr ? pObject->getComponent<ShooterEnemyComponent>() : nullptr;
        };
        for ( uint32 corpseIndex = 0; corpseIndex < pGame->getEnemyCount(); ++corpseIndex )
        {
            ShooterEnemyComponent* const pCorpse = enemyAt( corpseIndex );
            if ( pCorpse == nullptr || pCorpse->canFindCorpse( _corpseFindDelay ) == false )
                continue;
            const float3 body = pCorpse->getPosition()._value + float3{ 0.0f, ShooterDeployComponentInternal::kCorpseHeight, 0.0f };
            for ( uint32 index = 0; index < pGame->getEnemyCount(); ++index )
            {
                const ShooterEnemyComponent* const pEnemy = enemyAt( index );
                if ( pEnemy == nullptr || pEnemy->isAlive() == false )
                    continue;
                const float3 eye      = pEnemy->getPosition()._value + float3{ 0.0f, pEnemy->getHeight(), 0.0f };
                const bool   bInSight = float3::getDistance( eye, body ) <= _corpseFindRadius && pGame->hasClearLine( eye, body );
                if ( bInSight == false )
                    continue;
                pCorpse->markCorpseFound();
                ++_foundCorpseCount;
                if ( _foundCorpseCount >= _callCorpseCount )
                    pInvasion->callInvasion();
                break;
            }
        }
    }

    void ShooterDeployComponent::releaseCorpse( GameObjectManager& manager, ShooterPlacement& placement ) const
    {
        ShooterEnemyComponent* const pEnemy = findEnemy( manager, placement._corpseNetID );
        if ( pEnemy != nullptr )
            pEnemy->releaseTrap();
        placement._corpseNetID = 0;
    }

    ShooterEnemyComponent* ShooterDeployComponent::findEnemy( GameObjectManager& manager, uint32 netObjectID ) const
    {
        const ShooterGameModeComponent* const pGame   = findGameMode<ShooterGameModeComponent>();
        GameObject* const                     pObject = pGame != nullptr ? manager.resolveGameObject( pGame->findEnemyObject( netObjectID ) ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<ShooterEnemyComponent>() : nullptr;
    }

    ShooterEnemyComponent* ShooterDeployComponent::findCorpse( GameObjectManager& manager, const float3& feet ) const
    {
        const ShooterGameModeComponent* const pGame = findGameMode<ShooterGameModeComponent>();
        if ( pGame == nullptr )
            return nullptr;
        for ( uint32 index = 0; index < pGame->getEnemyCount(); ++index )
        {
            GameObject* const            pTarget = manager.resolveGameObject( pGame->getEnemyObject( index ) );
            ShooterEnemyComponent* const pEnemy  = pTarget != nullptr ? pTarget->getComponent<ShooterEnemyComponent>() : nullptr;
            const SceneComponent* const  pBody   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
            const bool                   bNoBody = pEnemy == nullptr || pBody == nullptr || pEnemy->isLooseCorpse() == false;
            if ( bNoBody == false && float3::getDistance( pBody->getWorldPosition(), feet ) <= _corpseReach )
                return pEnemy;
        }
        return nullptr;
    }

    void ShooterDeployComponent::toggleCarry( GameObjectManager& manager )
    {
        const ShooterPlayerComponent* const pPlayer = getOwner().getComponent<ShooterPlayerComponent>();
        const bool                          bCannot = pPlayer == nullptr || pPlayer->isAlive() == false;
        if ( bCannot || SceneNetLinkSubsystem::findBoundFor( *this ) != nullptr )
            return;
        if ( _carriedNetID != 0 )
        {
            dropCarried( manager );
            return;
        }
        ShooterEnemyComponent* const pEnemy = findCorpse( manager, manager.getWorldOrigin().toLocal( pPlayer->getFeetPosition() ) );
        if ( pEnemy == nullptr )
            return;
        pEnemy->pickUpCorpse();
        _carriedNetID = pEnemy->getNetObjectID();
    }

    void ShooterDeployComponent::dropCarried( GameObjectManager& manager )
    {
        const ShooterPlayerComponent* const pPlayer = getOwner().getComponent<ShooterPlayerComponent>();
        ShooterEnemyComponent* const        pEnemy  = findEnemy( manager, _carriedNetID );
        if ( pPlayer != nullptr && pEnemy != nullptr )
            pEnemy->dropCorpse( pPlayer->getFeetPosition() );
        _carriedNetID = 0;
    }

    void ShooterDeployComponent::clearPlacements()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            dropCarried( *pManager );
            for ( ShooterPlacement& placement : _listPlacement )
            {
                releaseCorpse( *pManager, placement );
                pManager->destroyGameObject( placement._object );
            }
        }
        _listPlacement.clear();
        _mineUsed         = 0;
        _tripwireUsed     = 0;
        _foundCorpseCount = 0;
    }
} // namespace sw
