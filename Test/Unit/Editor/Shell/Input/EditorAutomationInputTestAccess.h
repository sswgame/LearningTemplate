/**
 * @file EditorAutomationInputTestAccess.h
 * @brief 테스트가 `EditorAutomationInput` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Shell/Input/EditorAutomationInput.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "EditorAutomationInputTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorAutomationInputTestAccess @brief `EditorAutomationInput` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorAutomationInputTestAccess
    {
        static constexpr const utf8* kMoveMouseAway = "moveMouseAway";

        static void moveMouseAway() { test::ReflectedMethod<void()>::callStatic<EditorAutomationInput>( kMoveMouseAway ); }
    };
} // namespace sw::editor
