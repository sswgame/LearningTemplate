/**
 * @file EditorPreviewViewportView.h
 * @brief 미리보기 뷰포트(`EditorPreviewViewport`)를 ImGui 창에 놓는 그리기입니다 — 렌더 타깃 이미지 · 포인터 넘기기 · 축 표시.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Math/VectorMath.h"

namespace sw::editor
{
    class EditorPreviewViewport;

    /** @brief 미리보기 뷰포트의 그리기 함수 묶음입니다. 상태가 없다 — 씬 · 카메라 · 렌더 타깃은 Model(`EditorPreviewViewport`)이 든다(언리얼 `SEditorViewport` 와 `FEditorViewportClient` 의 선). */
    struct SW_EDITOR_API EditorPreviewViewportView
    {
        /**
         * @brief 지금 커서 자리에 지난 프레임의 결과를 @p size 의 이미지로 놓고, 포인터를 카메라에 넘긴 뒤 이번 프레임을 그려 달라고 알립니다. 보이는 프레임에만 부른다.
         * @details 마지막 ImGui 항목은 놓은 이미지다(부르는 쪽이 `ImGui::IsItemHovered` 로 묻는다). 타깃이 아직 없으면 항목을 놓지 않는다.
         * @param bInputActive 창이 포커스이거나 마우스가 올라가 있어 카메라 입력을 받아도 되는지입니다. 마우스가 기즈모 위에 있거나 기즈모를 끄는 중이면 부르는 쪽이 false 로 넘깁니다.
         */
        static void draw( EditorPreviewViewport& viewport, const float2& size, bool bInputActive );
        /**
         * @brief 지난 `draw` 가 놓은 이미지의 왼쪽 아래에 월드 축 방향 표시(X 빨강 · Y 초록 · Z 파랑)를 그립니다.
         * @details 언리얼 뷰포트 왼쪽 아래 축 표시 · 유니티 씬 기즈모처럼 카메라가 어느 쪽을 보는지 알린다. 카메라 기저는 오빗 · 팬과 같은 식이다(`EditorPreviewViewport::computeViewBasis`).
         */
        static void drawAxisIndicator( const EditorPreviewViewport& viewport );
    };
} // namespace sw::editor
