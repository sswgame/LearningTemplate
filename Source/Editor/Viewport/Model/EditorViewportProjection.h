/**
 * @file EditorViewportProjection.h
 * @brief 월드 좌표를 뷰포트 캔버스 좌표(float2)로 옮깁니다. ImGui 를 모르는 Model 쪽 투영이고, View 의 `EditorViewportProjectionUtil` 이 이것을 감쌉니다. 선분 · 상자는 엔진 `SceneViewQuery` 가 맡는다.
 * @details 피킹 · 상자 선택 · 빌보드 모으기처럼 Model 이 화면 좌표로 판정하는 일이 같은 규칙(근평면 w 0.001, 캔버스 왼쪽 위가 원점)을 쓴다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/EditorExports.h"

namespace sw
{
    struct float4x4;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct EditorViewportProjection
     * @brief 캔버스 투영 계산입니다(상태 없음).
     */
    struct SW_EDITOR_API EditorViewportProjection
    {
        /** @brief 월드 점을 캔버스 좌표로 옮깁니다. 카메라 뒤면 false 입니다. */
        [[nodiscard]] static bool projectPoint( const float4x4& viewProj, const float3& worldPt, const float2& canvasPos, const float2& canvasSize, float2& outScreenPt );
        /**
         * @brief 손잡이 하나를 캔버스 좌표로 옮깁니다. 축 시작점 @p center 에서 손잡이 @p position 까지의 화면 거리가 @p minPixels 보다 짧으면 축 @p direction 의 화면 방향으로 그만큼 밀어 둔다.
         * @details 크기가 0 인 모양(활성자 볼륨 반경의 기본값 0 등)은 손잡이가 모두 원점에 겹쳐 변환 기즈모의 가운데를 막는다. 형식마다 예외를 두지 않고 그리는 자리 하나가 민다.
         *          끌기는 월드 축으로 계산하므로 민 자리에서 끌어도 값은 레이가 가리키는 거리다. 축이 화면을 바로 보면(화면 길이가 거의 0) 밀지 않는다.
         * @return 손잡이가 카메라 뒤면 false 입니다.
         */
        [[nodiscard]] static bool projectHandle( const float4x4& viewProj, const float3& center, const float3& direction, const float3& position, const float2& canvasPos,
                                                 const float2& canvasSize, float32 minPixels, float2& outScreenPt );
        /** @brief 점 @p point 가 캔버스 사각형 안(경계 포함)이면 true 입니다. */
        [[nodiscard]] static bool isInsideCanvas( const float2& point, const float2& canvasPos, const float2& canvasSize );
    };
} // namespace sw::editor
