/**
 * @file DebugLevelMapData.h
 * @brief 위에서 본 레벨 지도입니다 — 씬 루트 컴포넌트가 있는 오브젝트의 XZ 자리를 레벨(영속 · 하위 레벨)과 함께 모읍니다. HUD 구역 `map` 과 Debug Stats 창의 지도가 씁니다.
 * @details 언리얼 World Partition 미니맵 · 유니티 Scene 뷰의 Top 직교 보기 가운데 "무엇이 어디에 몇 개" 만 가져온 판입니다. 화면 위가 +Z, 오른쪽이 +X 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class GameObjectManager;
    class SceneIterationKey;

    /** @brief 지도의 점 하나입니다. */
    struct DebugLevelMapPoint
    {
        float2           _position{}; ///< 월드 (x, z)
        GameObjectHandle _object{};
        uint32           _levelIndex{ 0 }; ///< `DebugLevelMapData::_listLevelName` 의 번호
    };

    /** @brief 점들의 XZ 범위입니다. 점이 없으면 `_bEmpty` 입니다. */
    struct SW_DEV_TOOLS_API DebugLevelMapBounds
    {
        /** @brief 레벨 번호 자리에 넣으면 모든 점, 점 번호 자리에서는 "없음" 입니다. */
        static constexpr uint32 kNoPoint = ~0u;

        float2 _min{};
        float2 _max{};
        bool   _bEmpty{ true };

        /** @brief @p levelIndex 점의 범위입니다. `kNoPoint` 면 모든 점입니다. */
        static DebugLevelMapBounds compute( const vector<DebugLevelMapPoint>& listPoint, uint32 levelIndex );
        /** @brief 월드 (x, z) 를 지도 칸 [0, 1]² 로 옮깁니다. 두 축의 비율을 지키고(긴 축이 칸의 0.9), 위가 +Z 입니다. */
        float2 toMapPosition( const float2& position ) const;
    };

    /** @brief 한 번 모은 지도입니다. 0 번 레벨은 영속 레벨입니다. */
    struct SW_DEV_TOOLS_API DebugLevelMapData
    {
        vector<string>             _listLevelName{};
        vector<DebugLevelMapPoint> _listPoint{};

        /** @brief @p manager 의 루트 컴포넌트가 있는 오브젝트를 모읍니다. 게임 스레드에서 부릅니다. */
        void collect( const SceneIterationKey& key, const GameObjectManager& manager );
        /** @brief 칸 좌표 @p target 에서 @p maxDistance 안의 가장 가까운 점 번호입니다(없으면 `DebugLevelMapBounds::kNoPoint`). */
        static uint32 findNearest( const vector<float2>& listMapPosition, const float2& target, float32 maxDistance );
    };
} // namespace sw
