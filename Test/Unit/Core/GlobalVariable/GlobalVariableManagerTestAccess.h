/**
 * @file GlobalVariableManagerTestAccess.h
 * @brief 테스트가 `GlobalVariableManager` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/GlobalVariable/GlobalVariableManager.h"

#if defined( SW_SHIPPING )
    #error "GlobalVariableManagerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GlobalVariableManagerTestAccess @brief `GlobalVariableManager` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GlobalVariableManagerTestAccess
    {
        template <typename TStorage>
        static bool registerVariable( GlobalVariableManager& self, string_view name, TStorage& variable, const std::variant<bool, int32, float32, string>& defaultValue, string_view description, string_view enumType = "", string_view moduleName = "", bool bTestOnly = false )
        {
            return self.registerStorage( GlobalVariableDesc::make( name, variable, defaultValue, description, enumType, moduleName, bTestOnly ) );
        }
        static bool resetToDefault( GlobalVariableManager& self, string_view name ) { return self.resetToDefault( name ); }
        static void resetAllToDefault( GlobalVariableManager& self ) { self.resetAllToDefault(); }
    };
} // namespace sw
