/**
 * @file ImGuiCursorShape.h
 * @brief 엔진 커서 모양과 ImGui 커서의 짝 표입니다. 게임 뷰 패널(엔진 → ImGui)과 Wayland 플랫폼 백엔드(ImGui → 엔진)가 이 표 하나를 읽습니다.
 * @details ImGui 커서 열거의 수(`EnumCount<ImGuiMouseCursor_>`)도 여기서 줍니다. ImGui 커서가 키인 표(X11 플랫폼 백엔드의 글꼴 커서)가 이 헤더를 함께 봐야
 *          유니티 묶음에서 특수화가 두 번 생기지 않습니다.
 */
#pragma once
#include "Core/Container/EnumArray.h"

#include "Engine/Platform/Window/CursorShape.h"

#include <imgui.h>

/** @brief ImGui 커서 열거의 수입니다(끝 표식 `ImGuiMouseCursor_COUNT`). 서드파티 열거라 끝 열거자 `Count` 대신 특수화로 준다. */
template <>
struct sw::EnumCount<ImGuiMouseCursor_>
{
    static constexpr size_t kValue = ImGuiMouseCursor_COUNT;
};

namespace sw::editor
{
    /**
     * @struct ImGuiCursorShape
     * @brief 엔진 커서 모양 ↔ ImGui 커서입니다. 에디터에서는 ImGui 가 OS 커서를 쥐어, 런타임 UI 가 고른 모양을 ImGui 커서로 넘기고 ImGui 가 권한 커서를 창에 건다.
     */
    struct ImGuiCursorShape
    {
        static constexpr auto kArrImGuiCursor = EnumArray<CursorShape, ImGuiMouseCursor>::makeKeyed( {
            {           CursorShape::Arrow,      ImGuiMouseCursor_Arrow},
            {            CursorShape::Hand,       ImGuiMouseCursor_Hand},
            {        CursorShape::TextBeam,  ImGuiMouseCursor_TextInput},
            {CursorShape::ResizeHorizontal,   ImGuiMouseCursor_ResizeEW},
            {  CursorShape::ResizeVertical,   ImGuiMouseCursor_ResizeNS},
            {      CursorShape::NotAllowed, ImGuiMouseCursor_NotAllowed},
        } );

        /** @brief ImGui 커서의 엔진 모양입니다. 짝이 없는 ImGui 커서(ResizeAll · 대각선 · 기다림 · None)는 화살표입니다. 같은 표를 거꾸로 훑는다. */
        [[nodiscard]] static CursorShape toCursorShape( ImGuiMouseCursor cursor )
        {
            for ( const CursorShape shape : EnumRange<CursorShape>{} )
            {
                if ( kArrImGuiCursor[shape] == cursor )
                    return shape;
            }
            return CursorShape::Arrow;
        }
    };
} // namespace sw::editor
