/**
 * @file UserSettingsViewModelTestAccess.h
 * @brief 테스트가 `UserSettingsViewModel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Panels/Config/UserSettings/Model/UserSettingsViewModel.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "UserSettingsViewModelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct UserSettingsViewModelTestAccess @brief `UserSettingsViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UserSettingsViewModelTestAccess
    {
        static constexpr const utf8* kGetCategoryLabel = "getCategoryLabel";

        static const utf8* getCategoryLabel( const UserSettingCategoryDef& category ) { return test::ReflectedMethod<const utf8*( const UserSettingCategoryDef& )>::callStatic<UserSettingsViewModel>( kGetCategoryLabel, category ); }
    };
} // namespace sw::editor
