#include "pch.h"

#include "Game/Framework/Client/View/PrefabViewBatchSet.h"

namespace sw
{
    void PrefabViewBatchSet::begin()
    {
        for ( auto& entry : _mapBatch )
        {
            entry.second.begin();
        }
    }

    bool PrefabViewBatchSet::show( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw, const SRGBColor& tint )
    {
        // 새로 만든 묶음은 이 프레임의 `begin` 을 거치지 않았지만 보인 수가 0 에서 시작하므로 같다.
        return _mapBatch[hashed_string( string_view( prefab.path() ) )].show( manager, prefab, position, scale, yaw, tint );
    }

    void PrefabViewBatchSet::end( GameObjectManager& manager )
    {
        for ( auto& entry : _mapBatch )
        {
            entry.second.end( manager );
        }
    }

    void PrefabViewBatchSet::destroyAll( GameObjectManager& manager )
    {
        for ( auto& entry : _mapBatch )
        {
            entry.second.destroyAll( manager );
        }
    }
} // namespace sw
