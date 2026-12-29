/**
 * @file EditorViewportGuides.h
 * @brief 씬 뷰 이미지 위에 ImGui 로 그리는 보조 그림입니다. 적응형 격자, 자(M 키), 방향 큐브가 있습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Viewport/Model/EditorGridLevel.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

struct ImDrawList;

namespace sw::editor
{
    /**
     * @class EditorViewportGuides
     * @brief 씬 뷰 캔버스의 격자, 자, 방향 큐브를 그립니다. 상태는 자의 양 끝 두 점과 격자가 그린 결과입니다.
     * @details `EditorViewportClient` 가 값 멤버로 들고 직접 부릅니다. 오버레이 바(보기 · 표시 · 도구 · 트랜스폼)는 `EditorViewportClient::Overlays` 이고,
     *          HUD 박스는 `EditorViewportClient::DebugHUDView` 입니다.
     */
    class EditorViewportGuides
    {
    public:
        /** @brief 방향 큐브의 축 손잡이 수(X · -X · Y · -Y · Z · -Z)와 반지름(화면 px)입니다. */
        static constexpr uint32  kOrientationAxisCount  = 6;
        static constexpr float32 kOrientationCubeRadius = 26.0f;

        /** @brief 방향 큐브의 축 손잡이 하나입니다(화면 자리 · 누르면 바라볼 회전). */
        struct OrientationCubeHandle
        {
            float2  _position{};       ///< 화면 자리
            float3  _targetRotation{}; ///< 누르면 카메라가 돌 회전(도, 피치 · 요 · 롤)
            float32 _depth{ 0.0f };    ///< 보는 사람 쪽 성분(클수록 앞)
            float32 _radius{ 0.0f };   ///< 손잡이 반지름(화면 px)
            uint32  _axisIndex{ 0 };   ///< X · -X · Y · -Y · Z · -Z 차례의 번호
        };

        /** @brief 한 프레임의 방향 큐브 배치입니다. 손잡이는 깊이 오름차순이다(먼 것부터 그린다). */
        struct OrientationCubeLayout
        {
            float2                _center{};
            OrientationCubeHandle _arrHandle[kOrientationAxisCount]{};

            /** @brief 화면 점 @p mousePosition 아래의 손잡이 번호(`_arrHandle`)입니다. 겹치면 앞의 것이다. 없으면 비어 있다. */
            [[nodiscard]] optional<uint32> findHandleAt( const float2& mousePosition ) const;
        };

        EditorViewportGuides();

        /** @brief 자 도구입니다. M 키를 누르고 있거나 툴바의 자가 켜져 있으면 @p dimension 의 바닥(3D 는 Y = 0, 2D 는 Z = 0)을 끌어 거리를 측정합니다. */
        void processRulerTool( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float32* pView, const float32* pProj, bool bShowRuler,
                               ViewDimension dimension );

        /**
         * @brief 카메라 높이에 맞춰 간격을 고르는 격자를 그립니다. 2D 는 XY 평면, 3D 는 XZ 바닥입니다.
         * @details 선 모양은 월드 인덱스로만 정한다(`EditorGridLevel`). 그린 결과는 이 오버레이가 값으로 든 `EditorGridStats` 에 남아 자체 테스트가 읽는다(`getGridStats`).
         */
        void drawAdaptiveGrid( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float32* pView, const float32* pProj,
                               const float3& cameraPosition, ViewDimension dimension );
        /** @brief 격자가 마지막으로 그린 결과입니다. 에디터 시나리오 감시 값(`Editor.Grid*`)와 자체 테스트가 읽습니다. */
        const EditorGridStats& getGridStats() const { return _gridStats; }
        /**
         * @brief 오른쪽 위(@p topInset 아래)의 방향 큐브 배치를 카메라 회전 @p cameraRotation 으로 계산합니다(ImGui 없음).
         * @details 큐브는 그리기 목록이라 ImGui 항목이 아니다. 손잡이 누름은 캔버스의 클릭 선택보다 먼저 이 배치로 받아야 선택이 비워지지 않는다(`EditorViewportClient::draw`).
         */
        [[nodiscard]] static OrientationCubeLayout computeOrientationCube( const float2& canvasPosition, const float2& canvasSize, float32 topInset, const float3& cameraRotation );
        /** @brief 배치 @p layout 의 방향 큐브를 그립니다. @p mousePosition 아래 손잡이는 밝게 보인다(누름은 부른 쪽이 받는다). */
        static void drawOrientationCube( ImDrawList* pDrawList, const OrientationCubeLayout& layout, const float2& mousePosition );

    private:
        EditorGridStats        _gridStats; ///< 격자가 마지막으로 그린 결과(뷰포트마다 하나)
        float3                 _rulerStartWorld;
        float3                 _rulerEndWorld;
        uint8                  _bRulerActive : 1;
        [[maybe_unused]] uint8 _reserved     : 7;
    };
} // namespace sw::editor
