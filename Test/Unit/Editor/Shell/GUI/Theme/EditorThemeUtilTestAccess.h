/**
 * @file EditorThemeUtilTestAccess.h
 * @brief 테스트가 `EditorThemeUtil` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "EditorThemeUtilTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorThemeUtilTestAccess @brief `EditorThemeUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorThemeUtilTestAccess
    {
        static constexpr const utf8* kSaveToConfig = "saveToConfig";

        static void saveToConfig() { test::ReflectedMethod<void()>::callStatic<EditorThemeUtil>( kSaveToConfig ); }
    };
} // namespace sw::editor
