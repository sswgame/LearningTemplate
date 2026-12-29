/**
 * @file ModuleShadowCopyTestAccess.h
 * @brief 테스트가 `ModuleShadowCopy` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Module/HotReload/ModuleShadowCopy.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ModuleShadowCopyTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ModuleShadowCopyTestAccess @brief `ModuleShadowCopy` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModuleShadowCopyTestAccess
    {
        static constexpr const utf8* kMakeCopyName = "makeCopyName";
        static constexpr const utf8* kShouldRejectDelayImports = "shouldRejectDelayImports";

        static string makeCopyName( string_view moduleName, uint32 serial ) { return test::ReflectedMethod<string( string_view, uint32 )>::callStatic<ModuleShadowCopy>( kMakeCopyName, moduleName, serial ); }
        static bool   shouldRejectDelayImports( string_view moduleName, string_view modulePath, const vector<uint8>& bytes ) { return test::ReflectedMethod<bool( string_view, string_view, const vector<uint8>& )>::callStatic<ModuleShadowCopy>( kShouldRejectDelayImports, moduleName, modulePath, bytes ); }
    };
} // namespace sw
