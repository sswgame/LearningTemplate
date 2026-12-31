#include "pch.h"

#include "Game/Framework/Client/View/PrefabViewPoolSet.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"

namespace sw
{
    PrefabViewPoolSet::PrefabViewPoolSet( GameModeViewComponent& view )
        : _mapBatch{}
        , _pBudgetView{ &view }
    {
        view.registerViewBatch( GameModeViewComponent::Batch::of( *this ) );
    }

    void PrefabViewPoolSet::begin()
    {
        for ( auto& entry : _mapBatch )
        {
            entry.second.begin();
        }
    }

    bool PrefabViewPoolSet::show( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw, const SRGBColor& tint )
    {
        // 새로 만든 묶음은 이 프레임의 `begin` 을 거치지 않았지만 보인 수가 0 에서 시작하므로 같다.
        PrefabViewPool& batch = _mapBatch[prefab.getKey()];
        batch.setBudgetView( _pBudgetView );
        return batch.show( manager, prefab, position, scale, yaw, tint );
    }

    void PrefabViewPoolSet::end( GameObjectManager& manager )
    {
        for ( auto& entry : _mapBatch )
        {
            entry.second.end( manager );
        }
    }

    void PrefabViewPoolSet::destroyAll( GameObjectManager& manager )
    {
        for ( auto& entry : _mapBatch )
        {
            entry.second.destroyAll( manager );
        }
    }
} // namespace sw
