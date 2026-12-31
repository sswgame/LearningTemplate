#include "pch.h"

#include "Game/Framework/Client/View/PrefabViewPool.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

namespace sw
{
    namespace
    {
        /** @brief 방 바닥 표식의 모양(m)입니다. */
        constexpr float32 kPrefabViewPoolFloorHeight = 0.1f;
        constexpr float32 kFloorInset                = 0.2f; ///< 방 바닥 사이의 틈
    } // namespace

    PrefabViewPool::PrefabViewPool()
        : _listSlot{}
        , _tintCache{}
        , _pBudgetView{ nullptr }
        , _shownCount{ 0 }
        , _bRefused{ SW_FALSE }
    {
    }

    PrefabViewPool::PrefabViewPool( GameModeViewComponent& view )
        : PrefabViewPool()
    {
        setBudgetView( &view );
        view.registerViewBatch( GameModeViewComponent::Batch::of( *this ) );
    }

    bool PrefabViewPool::show( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw, const SRGBColor& tint )
    {
        MeshComponent* const pMesh = placeNext( manager, prefab, position, scale, yaw );
        if ( pMesh == nullptr )
            return false;
        (void)_tintCache.apply( *pMesh, tint ); // 머티리얼이 아직 없으면 다음 프레임에 다시 건다(같은 색은 메시가 거른다)
        return true;
    }

    GameObject* PrefabViewPool::showBody( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, float32 yaw )
    {
        MeshComponent* const pMesh = placeNext( manager, prefab, position, float3{ 1.0f, 1.0f, 1.0f }, yaw );
        return pMesh != nullptr ? &pMesh->getOwner() : nullptr;
    }

    MeshComponent* PrefabViewPool::placeNext( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw )
    {
        if ( _bRefused == SW_TRUE )
            return nullptr;
        if ( _shownCount >= _listSlot.size() )
            _listSlot.emplace_back();
        Slot&          slot    = _listSlot[_shownCount];
        GameObject*    pObject = manager.resolveGameObject( slot._object );
        MeshComponent* pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pObject == nullptr )
        {
            if ( _pBudgetView != nullptr && _pBudgetView->tryStartSpawn() == false )
                return nullptr; // 이번 프레임의 스폰 시간을 다 썼다 — 프레임마다 다시 적으므로 다음 프레임이 이어 세운다
            pObject = prefab.empty() == false ? PrefabCache::spawnInScene( manager, prefab, SpawnLifetime::Derived, "RuleView" ) : nullptr;
            pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            if ( pMesh == nullptr )
            {
                SW_LOG_ERROR_ID( "PrefabViewPool.PrefabUnusable", "View prefab '%#' could not be spawned or has no mesh on its root object - its views are not shown", prefab.c_str() );
                if ( pObject != nullptr )
                    manager.destroyGameObject( pObject );
                _bRefused = SW_TRUE;
                return nullptr;
            }
            slot._object       = pObject->getHandle();
            slot._prefabOffset = pMesh->getLocalPosition();
            slot._prefabScale  = pMesh->getLocalScale();
        }
        if ( pMesh == nullptr )
        {
            // 세운 뒤 메시를 뗀 인스턴스다 — 다른 쪽이 한 일이라 다시 붙이지 않는다. 그 칸은 건너뛰어 숨긴다(칸을 넘기지 않으면 뒤 모습이 모두 이 칸에 걸려 하나도 보이지 않는다).
            if ( pObject->isActiveSelf() )
                pObject->setActive( false );
            ++_shownCount;
            return nullptr;
        }
        if ( pObject->isActiveSelf() == false )
            pObject->setActive( true );
        pMesh->setLocalPosition( manager.getWorldOrigin().toLocal( position + slot._prefabOffset ) );
        pMesh->setLocalRotation( float3{ 0.0f, yaw, 0.0f } );
        pMesh->setLocalScale( float3{ slot._prefabScale._x * scale._x, slot._prefabScale._y * scale._y, slot._prefabScale._z * scale._z } );
        ++_shownCount;
        return pMesh;
    }

    void PrefabViewPool::showStanding( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& foot, const float3& size, const SRGBColor& tint )
    {
        (void)show( manager, prefab, foot + float3{ 0.0f, size._y * 0.5f, 0.0f }, size, 0.0f, tint );
    }

    void PrefabViewPool::showAreaFloor( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AreaDef& area, const SRGBColor& tint )
    {
        const float3 size{ area._width - kFloorInset, kPrefabViewPoolFloorHeight, area._height - kFloorInset };
        showStanding( manager, prefab, AbsolutePosition::fromGround( area.getCenter() ), size, tint );
    }

    void PrefabViewPool::showAreaDoor( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AreaGraph& graph, const AreaLink& link, const float3& size, const SRGBColor& tint )
    {
        const AreaDef* const pFrom = graph.findArea( link._from );
        const AreaDef* const pTo   = graph.findArea( link._to );
        if ( pFrom == nullptr || pTo == nullptr )
            return;
        showStanding( manager, prefab, AbsolutePosition::fromGround( ( pFrom->getCenter() + pTo->getCenter() ) * 0.5f ), size, tint );
    }

    void PrefabViewPool::end( GameObjectManager& manager )
    {
        for ( size_t slotIndex = _shownCount; slotIndex < _listSlot.size(); ++slotIndex )
        {
            GameObject* const pObject = manager.resolveGameObject( _listSlot[slotIndex]._object );
            if ( pObject != nullptr && pObject->isActiveSelf() )
                pObject->setActive( false );
        }
    }

    void PrefabViewPool::destroyAll( GameObjectManager& manager )
    {
        for ( const Slot& slot : _listSlot )
        {
            manager.destroyGameObject( slot._object );
        }
        _listSlot.clear();
        _tintCache.clear();
        _shownCount = 0;
        _bRefused   = SW_FALSE;
    }
} // namespace sw
