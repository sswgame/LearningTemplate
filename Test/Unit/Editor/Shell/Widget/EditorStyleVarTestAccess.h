/**
 * @file EditorStyleVarTestAccess.h
 * @brief 테스트가 `EditorStyleVar` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Shell/Widget/EditorWidgets.h"

#if defined( SW_SHIPPING )
    #error "EditorStyleVarTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorStyleVarTestAccess @brief `EditorStyleVar` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorStyleVarTestAccess
    {
        static EditorStyleVar ratio( int32 index, float32 value )
        {
            EditorStyleVar style{ index, EditorPx{ 0.0f } };
            style._x = value;
            return style;
        }
    };
} // namespace sw::editor
