/**
 * @file SelectionMode.h
 * @brief 고르기 한 번이 앞 선택과 어떻게 합쳐지는지(선택 모드)와 수정 키 → 모드 변환입니다. Core · 입력 수정 키 상수만 include 하는 값이라 에디터 View 도 쓴다.
 * @details 에디터(씬 뷰 · 계층 · 미리보기 창 · 시퀀서 키 · Output Log 행)와 게임 키트(RTS 유닛 고르기)가 이 열거 하나로 고른다(언리얼 뷰포트 · 아웃라이너의 선택 연산, 유니티 `Selection` + `EventModifiers`).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Input/RawInputEvent.h"

namespace sw
{
    /** @brief 선택 모드입니다. 순서가 없는 선택(씬 오브젝트 · 애셋 집합 · 유닛)에는 범위가 없어 `Extend` · `ExtendAdd` 가 `Add` 와 같다. */
    enum class SelectionMode : uint8
    {
        Replace = 0, ///< 기존 선택을 지우고 새로 선택
        Add,         ///< 기존 선택에 추가
        Remove,      ///< 기존 선택에서 제거
        Toggle,      ///< 이미 선택되어 있으면 제거, 아니면 추가
        Extend,      ///< 목록에서 기준 항목부터 이 항목까지로 바꾼다(Shift)
        ExtendAdd,   ///< 목록에서 기준 항목부터 이 항목까지를 기존 선택에 더한다(Ctrl+Shift, 윈도 탐색기와 같다)
    };

    /** @brief `SelectionMode` 의 변환입니다. */
    struct SelectionModeInfo
    {
        /** @brief 누를 때의 수정 키(@p modifierMask, `ModifierKey` 비트)로 모드를 고릅니다. Ctrl 은 넣고 빼기, Shift 는 범위, 둘 다면 범위를 더한다. */
        [[nodiscard]] static constexpr SelectionMode fromModifiers( uint8 modifierMask )
        {
            const bool bCtrl  = ( modifierMask & ModifierKey::Ctrl ) != 0;
            const bool bShift = ( modifierMask & ModifierKey::Shift ) != 0;
            if ( bShift )
                return bCtrl ? SelectionMode::ExtendAdd : SelectionMode::Extend;
            return bCtrl ? SelectionMode::Toggle : SelectionMode::Replace;
        }
        /** @brief 범위 모드(`Extend` · `ExtendAdd`)이면 true 입니다. */
        [[nodiscard]] static constexpr bool isRange( SelectionMode mode ) { return mode == SelectionMode::Extend || mode == SelectionMode::ExtendAdd; }
    };
} // namespace sw
