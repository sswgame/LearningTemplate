/**
 * @file QuickSearchPopupTestAccess.h
 * @brief 테스트가 `QuickSearchPopup` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Shell/GUI/Popup/QuickSearchPopup.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "QuickSearchPopupTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct QuickSearchPopupTestAccess @brief `QuickSearchPopup` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct QuickSearchPopupTestAccess
    {
        static constexpr const utf8* kMeasureBadgeColumn = "measureBadgeColumn";

        static float32 measureBadgeColumn( const vector<EditorSearchItem>& listItem, const vector<EditorSearchItem>& listTailItem ) { return test::ReflectedMethod<float32( const vector<EditorSearchItem>&, const vector<EditorSearchItem>& )>::callStatic<QuickSearchPopup>( kMeasureBadgeColumn, listItem, listTailItem ); }
    };
} // namespace sw::editor
