/**
 * @file DebugDrawOcclusion.h
 * @brief 디버그 드로우 큐의 보이는 도형에서, 장면에 가려지게 한 카테고리(`DebugDrawQueueSubsystem::setCategoryOccluded`)의 가려진 부분을 뺍니다.
 * @details 씬 뷰(ImGui 오버레이)와 게임 뷰(캔버스)는 도형을 화면에 2D 로 칠해 깊이 버퍼가 없다. 그래서 주 시점의 가림 타일 사본(`OcclusionTileSnapshot`)에 CPU 로 묻는다.
 *          사본은 주 시점 것 하나이고 가림 컬링(`gv_occlusionCulling`)이 켜졌을 때만 있다. 없으면 모두 보인다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

namespace sw
{
    struct DebugLine;
    struct OcclusionTileSnapshot;
    class DebugDrawQueueSubsystem;

    /** @class DebugDrawOcclusion @brief 한 번 그리는 동안의 도형 거르기입니다. 큐보다 오래 두지 않는다. */
    class SW_DEV_TOOLS_API DebugDrawOcclusion
    {
    public:
        /** @param pSnapshot 이 도형을 그릴 시점의 가림 타일 사본입니다. nullptr 이면 아무것도 가리지 않는다. */
        DebugDrawOcclusion( const DebugDrawQueueSubsystem& queue, shared_ptr<const OcclusionTileSnapshot> pSnapshot );

        /** @brief 렌더러가 가장 최근에 읽은 주 시점의 가림 타일 사본입니다. 렌더러나 사본이 없으면 nullptr 입니다. */
        [[nodiscard]] static shared_ptr<const OcclusionTileSnapshot> findMainViewSnapshot();

        /** @brief `DebugDrawQueueSubsystem::appendVisibleSegments` 에서 가려진 부분을 뺀 선분을 @p outListLine 뒤에 붙입니다. */
        void appendVisibleSegments( ViewDimension dimension, vector<DebugLine>& outListLine ) const;
        /** @brief @p category 의 도형이 월드 점 @p position 에서 가려졌으면 true 입니다. */
        [[nodiscard]] bool isOccluded( const hashed_string& category, const float3& position ) const;

    private:
        /** @brief 선분을 화면의 타일 길이로 나눠 보이는 토막만 @p outListLine 에 붙입니다. */
        void appendVisibleParts( const DebugLine& line, vector<DebugLine>& outListLine ) const;

    private:
        const DebugDrawQueueSubsystem&          _queue;
        shared_ptr<const OcclusionTileSnapshot> _pSnapshot; ///< 쓸 수 없는 사본이면 nullptr
        unordered_set<hashed_string>            _uniqueOccludedCategory;
    };
} // namespace sw
