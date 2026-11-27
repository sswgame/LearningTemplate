/**
 * @file EditorVisualizerGeometryUtil.h
 * @brief 뷰포트 시각화가 그릴 월드 도형을 만듭니다. ImGui 에 의존하지 않으며, 투영과 그리기는 시각화 파일이 합니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/EditorExports.h"

namespace sw
{
    struct DebugLine;
    struct float4x4;

    class BoxCollider2DComponent;
    class DebugDrawQueueSubsystem;
} // namespace sw

namespace sw::editor
{
    /** @brief 월드 선분 하나와 그 색입니다. */
    struct EditorWorldSegment
    {
        float3 _from{};
        float3 _to{};
        float4 _color{ 1.0f, 1.0f, 1.0f, 1.0f };
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @struct EditorVisualizerGeometryUtil
     * @brief 시각화가 함께 쓰는 월드 도형 계산입니다. 판정이 ImGui 밖에 있어야 단위 테스트(`Tests/`) 가 테스트할 수 있습니다.
     */
    struct SW_EDITOR_API EditorVisualizerGeometryUtil
    {
        /** @brief 크기가 0 에 가까운 콜라이더도 보이도록 그리는 최소 반 크기(월드 단위)입니다. */
        static constexpr float32 kMinColliderHalfExtent = 0.05f;

        /**
         * @brief 콜라이더를 물리가 판정하는 상자의 네 모서리로 만듭니다. 상자는 `BoxCollider2DComponent::getWorldBox` 가 구하는 월드 회전과 스케일을 반영한 축 정렬 상자입니다.
         * @details 반 크기가 `kMinColliderHalfExtent` 보다 작은 축은 그만큼 넓혀서 그린다. 점 콜라이더도 보이게 하기 위해서다. 모서리 순서는 (min,min), (max,min),
         *          (max,max), (min,max) 이고 Z 는 콜라이더의 월드 Z 다.
         */
        static void computeColliderCorners( const BoxCollider2DComponent& collider, float3 ( &outArrCorner )[4] );

        /**
         * @brief 디버그 큐가 확정한(`getVisible*`) 선과 구를 월드 선분으로 이어 붙입니다. 구는 대원 세 개이며 각각 `DebugDrawQueueSubsystem::kSphereCircleSegmentCount` 개의 선분입니다(펼치기는 `DebugDrawQueueSubsystem::appendVisibleSegments`).
         * @param bFlat2D 2D 뷰(직교 카메라가 Z 축을 본다)이면 true 입니다. 구는 XY 평면의 원 하나만 만듭니다. 다른 두 대원은 그 뷰에서 중심을 지나는
         *                선으로 겹쳐 보일 뿐입니다.
         * @param listScratchLine 큐의 선분을 펼치는 중간 버퍼입니다. 부르는 쪽이 소유하고 재사용한다(이 함수는 비우고 쓴다) — 함수 정적 버퍼를 두지 않는다.
         * @details @p outListSegment 를 비우지 않고 뒤에 붙인다. 호출하는 쪽이 프레임마다 재사용 버퍼를 비운다.
         */
        static void appendDebugDrawSegments( const DebugDrawQueueSubsystem& queue, bool bFlat2D, vector<DebugLine>& listScratchLine, vector<EditorWorldSegment>& outListSegment );
        /**
         * @brief 이 뷰가 2D(직교 투영이고 시선이 월드 Z 축과 나란하다)인지 판단합니다.
         * @param bOrthographic 카메라가 직교 투영이면 true 입니다.
         * @param view          카메라의 뷰 행렬입니다.
         */
        static bool isFlat2DView( bool bOrthographic, const float4x4& view );
    };
} // namespace sw::editor
