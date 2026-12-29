/**
 * @file EditorVisualizerGeometryUtil.h
 * @brief 뷰포트 시각화가 그릴 월드 도형을 만듭니다. ImGui 에 의존하지 않으며, 투영과 그리기는 시각화 파일이 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

namespace sw
{
    class BoxCollider2DComponent;
} // namespace sw

namespace sw::editor
{
    struct EditorVisualizerLine;

    /**
     * @struct EditorVisualizerGeometryUtil
     * @brief 시각화가 함께 쓰는 월드 도형 계산입니다. 판정이 ImGui 밖에 있어야 단위 테스트(`Test/Unit/`) 가 테스트할 수 있습니다.
     */
    struct SW_EDITOR_API EditorVisualizerGeometryUtil
    {
        /** @brief 크기가 0 에 가까운 콜라이더도 보이도록 그리는 최소 반 크기(월드 단위)입니다. */
        static constexpr float32 kMinColliderHalfExtent = 0.05f;

        /**
         * @brief 콜라이더를 물리가 판정하는 상자(`BoxCollider2DComponent::getWorldShape` — 오너의 회전 · 배율을 받은 상자)의 네 모서리로 만듭니다.
         * @details 반 크기가 `kMinColliderHalfExtent` 보다 작은 축은 그만큼 넓혀서 그린다. 점 콜라이더도 보이게 하기 위해서다. 모서리 순서는 로컬 (-,-), (+,-),
         *          (+,+), (-,+) 이고 Z 는 콜라이더의 월드 Z 다.
         */
        static void computeColliderCorners( const BoxCollider2DComponent& collider, float3 ( &outArrCorner )[4] );
        /**
         * @brief @p center 둘레 수평(XZ) 호를 선분 @p segmentCount 개로 더합니다. 각은 조종 요와 같은 기준(0 이 +Z, 앞 = (sin, 0, cos))의 라디안이고
         *        @p startYaw 에서 @p sweep 만큼 돈다. 반경이나 선분 수가 0 이면 더하지 않는다.
         */
        static void appendArc( vector<EditorVisualizerLine>& outListLine, const float3& center, float32 radius, float32 startYaw, float32 sweep, uint32 segmentCount,
                               const EditorVisualizerLine& prototype );
        /** @brief @p origin 에서 @p rotation 의 세 축으로 길이 @p length 의 선분 셋을 더합니다. 색 역할은 축 색이고 색의 알파 · 통계는 @p prototype 입니다. */
        static void appendAxes( vector<EditorVisualizerLine>& outListLine, const float3& origin, const quaternion& rotation, float32 length, const EditorVisualizerLine& prototype );
        /** @brief 가운데 @p center 에 팔 길이 @p arm 의 세 축 십자를 더합니다. */
        static void appendCross( vector<EditorVisualizerLine>& outListLine, const float3& center, float32 arm, const EditorVisualizerLine& prototype );
    };
} // namespace sw::editor
