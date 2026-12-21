#include "pch.h"

#include "Game/Framework/Client/View/PrefabViewBatch.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

namespace sw
{
    namespace
    {
        /** @brief 방 바닥 표식의 모양(m)입니다. */
        struct PrefabViewBatchInternal
        {
            static constexpr float32 kFloorHeight = 0.1f;
            static constexpr float32 kFloorInset  = 0.2f; ///< 방 바닥 사이의 틈
        };
    } // namespace

    PrefabViewBatch::PrefabViewBatch()
        : _listSlot{}
        , _tintCache{}
        , _shownCount{ 0 }
        , _bRefused{ SW_FALSE }
    {
    }

    bool PrefabViewBatch::show( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw, const SRGBColor& tint )
    {
        if ( _bRefused == SW_TRUE )
            return false;
        if ( _shownCount >= _listSlot.size() )
            _listSlot.emplace_back();
        Slot&          slot    = _listSlot[_shownCount];
        GameObject*    pObject = manager.resolveGameObject( slot._object );
        MeshComponent* pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pObject == nullptr )
        {
            pObject = prefab.empty() == false ? PrefabCache::spawnInScene( manager, prefab, SpawnLifetime::Derived, "RuleView" ) : nullptr;
            pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
            if ( pMesh == nullptr )
            {
                SW_LOG_ERROR_ID( "PrefabViewBatch.PrefabUnusable", "View prefab '%#' could not be spawned or has no mesh on its root object - its views are not shown", prefab.c_str() );
                if ( pObject != nullptr )
                    manager.destroyGameObject( pObject );
                _bRefused = SW_TRUE;
                return false;
            }
            slot._object       = pObject->getHandle();
            slot._prefabOffset = pMesh->getLocalPosition();
            slot._prefabScale  = pMesh->getLocalScale();
            slot._bShownValid  = false; // 새 인스턴스라 옛 값은 실리지 않았다
        }
        if ( pMesh == nullptr )
        {
            // 세운 뒤 메시를 뗀 인스턴스다 — 다른 쪽이 한 일이라 다시 붙이지 않는다. 그 칸은 건너뛰어 숨긴다(칸을 넘기지 않으면 뒤 모습이 모두 이 칸에 걸려 하나도 보이지 않는다).
            if ( pObject->isActiveSelf() )
                pObject->setActive( false );
            ++_shownCount;
            return false;
        }
        if ( pObject->isActiveSelf() == false )
            pObject->setActive( true );
        const float3 localPosition = manager.getWorldOrigin().toLocal( position + slot._prefabOffset );
        const float3 localScale{ slot._prefabScale._x * scale._x, slot._prefabScale._y * scale._y, slot._prefabScale._z * scale._z };
        ++_shownCount;
        const bool bSamePlace = slot._shownPosition == localPosition && slot._shownScale == localScale;
        const bool bSameLook  = slot._shownYaw == yaw && slot._shownTint == tint;
        const bool bSame      = bSamePlace && bSameLook;
        if ( slot._bShownValid && bSame )
            return true; // 고정 트랙 조각처럼 프레임마다 같은 값이면 메시 쓰기 · 색 찾기를 모두 건너뛴다
        pMesh->setLocalPosition( localPosition );
        pMesh->setLocalRotation( float3{ 0.0f, yaw, 0.0f } );
        pMesh->setLocalScale( localScale );
        slot._bShownValid   = _tintCache.apply( *pMesh, tint ); // 머티리얼이 아직 없으면 다음 프레임에 다시 건다
        slot._shownPosition = localPosition;
        slot._shownScale    = localScale;
        slot._shownYaw      = yaw;
        slot._shownTint     = tint;
        return true;
    }

    void PrefabViewBatch::showStanding( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& foot, const float3& size, const SRGBColor& tint )
    {
        (void)show( manager, prefab, foot + float3{ 0.0f, size._y * 0.5f, 0.0f }, size, 0.0f, tint );
    }

    void PrefabViewBatch::showAreaFloor( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AreaDef& area, const SRGBColor& tint )
    {
        using Internal = PrefabViewBatchInternal;
        const float3 size{ area._width - Internal::kFloorInset, Internal::kFloorHeight, area._height - Internal::kFloorInset };
        showStanding( manager, prefab, AbsolutePosition::fromGround( area.getCenter() ), size, tint );
    }

    void PrefabViewBatch::showAreaDoor( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AreaGraph& graph, const AreaLink& link, const float3& size, const SRGBColor& tint )
    {
        const AreaDef* const pFrom = graph.findArea( link._from );
        const AreaDef* const pTo   = graph.findArea( link._to );
        if ( pFrom == nullptr || pTo == nullptr )
            return;
        showStanding( manager, prefab, AbsolutePosition::fromGround( ( pFrom->getCenter() + pTo->getCenter() ) * 0.5f ), size, tint );
    }

    void PrefabViewBatch::end( GameObjectManager& manager )
    {
        for ( size_t slotIndex = _shownCount; slotIndex < _listSlot.size(); ++slotIndex )
        {
            GameObject* const pObject = manager.resolveGameObject( _listSlot[slotIndex]._object );
            if ( pObject != nullptr && pObject->isActiveSelf() )
                pObject->setActive( false );
        }
    }

    void PrefabViewBatch::destroyAll( GameObjectManager& manager )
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
