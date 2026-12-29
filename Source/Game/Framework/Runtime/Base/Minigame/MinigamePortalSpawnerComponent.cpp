#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigamePortalSpawnerComponent.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameTriggerComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    MinigamePortalSpawnerComponent::MinigamePortalSpawnerComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _listPortal{}
    {
    }

    void MinigamePortalSpawnerComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        GameObjectManager* const       pManager = findMutableManager();
        const MinigameSubsystem* const pFlow    = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        if ( pManager != nullptr && pFlow != nullptr )
            spawnPortals( *pManager, *pFlow );
    }

    void MinigamePortalSpawnerComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObjects( _listPortal );
        _listPortal.clear();
        SceneComponent::onEndPlay();
    }

    float3 MinigamePortalSpawnerComponent::computeSlotPosition( int32 slot ) const
    {
        const int32  column = slot % _columnCount;
        const int32  row    = slot / _columnCount;
        const float3 offset{ static_cast<float32>( column ) * _slotSpacing._x, 0.0f, static_cast<float32>( row ) * _slotSpacing._y };
        return getWorldPosition() + offset;
    }

    template <typename TTrigger>
    TTrigger* MinigamePortalSpawnerComponent::spawnVolume( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName, uint32 volumeType, const MinigameDef& definition )
    {
        // 트리거 바디라 (이 컴포넌트, 열쇠)로 정체를 받는다. 열쇠는 미니게임 정의의 자리 번호와 볼륨 종류다(정의 목록 차례는 등록 이력마다 다를 수 있다).
        const SpawnedChildKey orderKey = SpawnedChildKey::make( volumeType, static_cast<uint32>( definition._portalSlot ) );
        GameObject* const     pVolume  = spawnChild( prefab.path(), orderKey, pName );
        TTrigger* const       pTrigger = pVolume != nullptr ? pVolume->getComponent<TTrigger>() : nullptr;
        SceneComponent* const pRoot    = pVolume != nullptr ? pVolume->getPrimarySceneComponent() : nullptr;
        if ( pTrigger == nullptr || pRoot == nullptr )
        {
            SW_LOG_ERROR_ID( "MinigamePortal.PrefabRefused", "Minigame portal '%#': the prefab '%#' could not be spawned or has no scene component with a %#", definition._name.c_str(), prefab.path(),
                             TTrigger::StaticType()->_name.c_str() );
            if ( pVolume != nullptr )
                manager.destroyGameObject( pVolume );
            return nullptr;
        }
        pRoot->setWorldPosition( computeSlotPosition( definition._portalSlot ) );
        _listPortal.push_back( pVolume->getHandle() );
        return pTrigger;
    }

    void MinigamePortalSpawnerComponent::spawnPortals( GameObjectManager& manager, const MinigameSubsystem& flow )
    {
        const bool bCanSpawn = _portalPrefab.empty() == false && manager.getSceneEngineSubsystems()._pAssetManager != nullptr;
        if ( bCanSpawn == false || _columnCount < 1 ) // 스폰(`Component::spawnChild`)이 쓰는 씬의 에셋 매니저를 본다
        {
            SW_LOG_ERROR_ID( "MinigamePortal.CannotSpawn", "Minigame portal spawner '%#' cannot spawn - it needs a portal prefab, the asset manager and at least one column (columns %#)",
                             getOwner().getName().c_str(), _columnCount );
            return;
        }
        vector<MinigameDef> listPortal;
        flow.collectPortals( listPortal );
        for ( const MinigameDef& definition : listPortal )
        {
            StringBuilder<constant::buffer::kMax256> nameBuilder;
            nameBuilder.appendFormat( "%#%#", kPortalNamePrefix, definition._name.c_str() );
            MinigameTriggerComponent* const pTrigger = spawnVolume<MinigameTriggerComponent>( manager, _portalPrefab, nameBuilder.c_str(), kPortalVolumeType, definition );
            if ( pTrigger == nullptr )
                return; // 같은 프리팹이라 나머지도 진다
            pTrigger->setMinigame( definition._name );
            pTrigger->setSubLevelOffset( definition._portalOffset );
            if ( _preloadPrefab.empty() )
                continue;
            nameBuilder.clear();
            nameBuilder.appendFormat( "%#%#", kPreloadNamePrefix, definition._name.c_str() );
            TriggerComponent* const pPreload = spawnVolume<TriggerComponent>( manager, _preloadPrefab, nameBuilder.c_str(), kPreloadVolumeType, definition );
            if ( pPreload == nullptr )
                return;
            StringBuilder<constant::buffer::kMax256> actionBuilder;
            actionBuilder.appendFormat( "minigame.preload(%#)", definition._name.c_str() );
            if ( pPreload->setEnterActions( actionBuilder.view() ) == false )
                return; // 동작 등록이 빠진 빌드다 — 읽기가 오류(`GameAction.Invalid`)를 남겼고 나머지도 진다
        }
    }
} // namespace sw
