#include "pch.h"

#include "Dev/Tools/Console/DebugLevelMapData.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"

namespace sw
{
    namespace
    {
        struct DebugLevelMapDataInternal
        {
            /** @brief 긴 축이 칸에서 차지하는 비율입니다(가장자리 점이 테두리에 걸리지 않게). */
            static constexpr float32 kFillRatio = 0.9f;
            /** @brief 점이 모두 한 자리여도 0 으로 나누지 않는 최소 폭(m)입니다. */
            static constexpr float32 kMinSpan = 1.0f;
        };
    } // namespace

    void DebugLevelMapData::collect( const SceneIterationKey& key, const GameObjectManager& manager )
    {
        _listPoint.clear();
        _listLevelName.clear();
        const SceneSubLevelSubsystem& subLevels = manager.getSubsystem<SceneSubLevelSubsystem>();
        vector<string>                listSubLevelName;
        subLevels.collectSubLevelNames( listSubLevelName );
        _listLevelName.push_back( "persistent" );
        _listLevelName.insert( _listLevelName.end(), listSubLevelName.begin(), listSubLevelName.end() );
        manager.forEachGameObject( key, [this, &subLevels]( const GameObject* pObject )
        {
            if ( pObject == nullptr )
                return;
            const SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
            if ( pRoot == nullptr )
                return;
            const float3       world = pRoot->getWorldPosition();
            DebugLevelMapPoint point{
                float2{ world._x, world._z },
                pObject->getHandle(), 0
            };
            for ( uint32 index = 1; index < static_cast<uint32>( _listLevelName.size() ); ++index )
            {
                if ( subLevels.isObjectInSubLevel( _listLevelName[index], pObject->getObjectID() ) )
                    point._levelIndex = index;
            }
            _listPoint.push_back( point );
        } );
    }

    DebugLevelMapBounds DebugLevelMapBounds::compute( const vector<DebugLevelMapPoint>& listPoint, uint32 levelIndex )
    {
        DebugLevelMapBounds bounds;
        for ( const DebugLevelMapPoint& point : listPoint )
        {
            if ( levelIndex != kNoPoint && point._levelIndex != levelIndex )
                continue;
            if ( bounds._bEmpty )
            {
                bounds = DebugLevelMapBounds{ point._position, point._position, false };
                continue;
            }
            bounds._min = float2{ MathUtil::min( bounds._min._x, point._position._x ), MathUtil::min( bounds._min._y, point._position._y ) };
            bounds._max = float2{ MathUtil::max( bounds._max._x, point._position._x ), MathUtil::max( bounds._max._y, point._position._y ) };
        }
        return bounds;
    }

    float2 DebugLevelMapBounds::toMapPosition( const float2& position ) const
    {
        const float32 spanX = _max._x - _min._x;
        const float32 spanZ = _max._y - _min._y;
        const float32 span  = MathUtil::max( MathUtil::max( spanX, spanZ ), DebugLevelMapDataInternal::kMinSpan );
        const float32 scale = DebugLevelMapDataInternal::kFillRatio / span;
        const float32 x     = ( position._x - ( _min._x + spanX * 0.5f ) ) * scale;
        const float32 z     = ( position._y - ( _min._y + spanZ * 0.5f ) ) * scale;
        return float2{ 0.5f + x, 0.5f - z };
    }

    uint32 DebugLevelMapData::findNearest( const vector<float2>& listMapPosition, const float2& target, float32 maxDistance )
    {
        uint32  nearest     = DebugLevelMapBounds::kNoPoint;
        float32 bestSquared = maxDistance * maxDistance;
        for ( uint32 index = 0; index < static_cast<uint32>( listMapPosition.size() ); ++index )
        {
            const float32 dx      = listMapPosition[index]._x - target._x;
            const float32 dy      = listMapPosition[index]._y - target._y;
            const float32 squared = dx * dx + dy * dy;
            if ( squared <= bestSquared )
            {
                nearest     = index;
                bestSquared = squared;
            }
        }
        return nearest;
    }
} // namespace sw
