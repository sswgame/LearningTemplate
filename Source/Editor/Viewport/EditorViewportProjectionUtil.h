/**
 * @file EditorViewportProjectionUtil.h
 * @brief 월드 좌표를 뷰포트 화면 좌표(ImVec2)로 투영하고 마우스 아래 레이를 만듭니다(뷰포트 조각들이 함께 씁니다). ImGuizmo 행렬 배열은 Model 의 `EditorViewportProjection` 이 옮긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

// ImGui 헤더를 프로젝트 헤더에서 include 하지 않는다. 화면 좌표 out 파라미터는 참조로만
// 받으므로 전방 선언으로 충분하다 (EditorViewportGuides.h 의 ImDrawList 와 같은 방식).

struct ImDrawList;
struct ImVec2;

namespace sw
{
    struct Ray;
    struct float2;
    struct float3;
    struct float4x4;
} // namespace sw

namespace sw::editor
{

    /**
     * @class EditorViewportProjectionUtil
     * @brief 뷰포트 캔버스 좌표 변환입니다. 그리드 · 자 · 컴포넌트 시각화 · 피킹 · 기즈모 · 애셋 드롭이 함께 씁니다.
     */
    class SW_EDITOR_API EditorViewportProjectionUtil
    {
    public:
        /**
         * @brief 마우스 아래의 월드 레이를 만듭니다. 캔버스 밖이거나 퇴화했으면 false 입니다.
         * @details 피킹, 자, 애셋 드롭이 같은 레이를 쓴다. ImGui 에 의존하는 부분은 마우스 위치뿐이고, 나머지는
         *          `EditorViewportRayPick::tryMakeRay` 이므로 테스트가 있다.
         */
        static bool tryMakeMouseRay( const float4x4& invViewProj, const float2& canvasPosition, const float2& canvasSize, Ray& outRay );

        /** @brief 월드 점을 캔버스 좌표로 옮깁니다. 카메라 뒤면 false 입니다. 계산은 `EditorViewportProjection`(Model)이고 이 함수는 ImVec2 로 감쌉니다. */
        static bool projectPoint( const float4x4& viewProj, const float3& worldPt, const float2& canvasPosition,
                                  const float2& canvasSize, ImVec2& outScreenPt );

        /**
         * @brief 모양 손잡이(축 시작점 @p center · 축 @p direction · 자리 @p position)를 캔버스 좌표로 옮깁니다. 카메라 뒤면 false 입니다.
         * @details 시작점에서 화면으로 `kMinHandlePixels`(DPI 배율) 안에 있는 손잡이는 축 방향으로 그만큼 밀어 그린다(`EditorViewportProjection::projectHandle`).
         *          씬 뷰 모양 손잡이와 래그돌 미리보기 손잡이가 이 하나로 그린다 — 크기 0 인 칸의 손잡이가 기즈모 가운데에 겹치지 않는다.
         */
        static bool projectHandle( const float4x4& viewProj, const float3& center, const float3& direction, const float3& position, const float2& canvasPosition,
                                   const float2& canvasSize, ImVec2& outScreenPt );
        /**
         * @brief 손잡이를 시작점에서 띄우는 가장 짧은 화면 거리(96 DPI 논리 px)입니다. 변환 기즈모 가운데 사각형보다 바깥이다.
         * @details `EditorPx` 가 아니라 float 로 둔다. 공개 헤더가 테마 헤더(`EditorThemeUtil.h`)를 끌지 않게 하려는 것이고, 배율은 .cpp 가 `EditorPx` 로 감싸 곱한다.
         */
        static constexpr float32 kMinHandlePixels = 16.0f;

        /**
         * @brief 월드 선분을 화면 선분으로 옮깁니다. 근평면에서 잘라서 냅니다.
         * @details 점 단위로 투영하면 한쪽 끝이 카메라 뒤에 있는 선분을 통째로 버리게 됩니다. 그리드는 카메라를 중심으로
         *          ±kGridExtent 로 깔리므로 카메라를 가로지르는 선이 대부분이고, 그래서 격자가 한두 줄만 남았습니다. 동차
         *          좌표에서 w 가 근평면을 넘는 지점을 찾아 그 점으로 자릅니다.
         * @return 선분 전체가 카메라 뒤면 false
         */
        static bool projectSegment( const float4x4& viewProj, const float3& worldA, const float3& worldB,
                                    const float2& canvasPosition, const float2& canvasSize, ImVec2& outScreenA,
                                    ImVec2& outScreenB );
        /**
         * @brief 월드 선분을 투영해 @p color(ImU32) · @p thickness(픽셀)로 긋습니다. 캔버스 밖에 놓이는 선분은 그리기 목록에 넣지 않습니다.
         * @details ImGui 는 잘림 사각형 밖의 선도 정점을 만든다. 격자 · 시각화 · 미리보기의 선은 이 함수로만 긋는다 — 화면 밖 선이 정점 만들기와 올리기를 치르지 않는다.
         * @return 선분 전체가 카메라 뒤면 false. 캔버스 밖이라 긋지 않은 선분은 true 다(그린 수 통계가 카메라 방향에 따라 흔들리지 않는다)
         */
        static bool drawSegment( ImDrawList* pDrawList, const float4x4& viewProj, const float3& worldA, const float3& worldB,
                                 const float2& canvasPosition, const float2& canvasSize, uint32 color, float32 thickness );
    };
} // namespace sw::editor
