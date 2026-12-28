/**
 * @file UIActionGlyphSource.h
 * @brief 액션 이름에서 지금 입력 장치의 글리프 텍스트(`[ E ]`, 패드 버튼)를 구합니다. 리치 텍스트 `[action=이름]`(튜토리얼 힌트, 입력 힌트)이 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    enum class InputGlyphStyle : uint8;

    class hashed_string;
    class InputSubsystem;
    class InputMap;

    /**
     * @struct UIActionGlyphSource
     * @brief 텍스트 위젯이 측정과 칠하기 컨텍스트로 받는 글리프 출처입니다(UISubsystem 이 하나 가지며 컨텍스트에 포인터를 싣습니다).
     * @details 게임 입력 맵(`InputSubsystem::getInputMap`)에 그 액션이 있으면 그것을, 없으면 UI 액션 맵(`UI.Accept` 등)에서 찾는다. 장치 종류는
     *          `InputSubsystem::getActiveGlyphStyle`(마지막으로 쓴 장치)이며, 바뀌면 `UISubsystem` 이 위젯마다 `onInputGlyphsChanged` 를 부른다.
     *          자동화의 `Action` 단계도 같은 차례(`findActionMap`)로 액션을 찾는다.
     */
    struct SW_API UIActionGlyphSource
    {
        const InputSubsystem* _pInput{ nullptr };
        const InputMap*       _pUIInputMap{ nullptr };

        /** @brief 행동 @p action 을 가진 입력 맵입니다(게임 맵이 먼저). 어느 맵에도 없으면 nullptr 입니다. */
        const InputMap* findActionMap( const hashed_string& action ) const;
        /** @brief 행동 @p action 의 글리프 글입니다. 어느 맵에도 없으면 `[ ? ]` 입니다. */
        string findGlyph( string_view action ) const;
        /** @brief 지금 장치 종류입니다(입력이 없으면 키보드와 마우스). */
        InputGlyphStyle getStyle() const;
    };
} // namespace sw
