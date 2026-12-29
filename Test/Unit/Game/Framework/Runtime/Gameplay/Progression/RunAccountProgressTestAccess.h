/**
 * @file RunAccountProgressTestAccess.h
 * @brief 테스트가 `RunAccountProgress` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "RunAccountProgressTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RunAccountProgressTestAccess @brief `RunAccountProgress` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RunAccountProgressTestAccess
    {
        static constexpr const utf8* kIsAllowed = "isAllowed";

        static bool isAllowed( const RunAccountProgress& self, const RunUpgradeCatalog& catalog ) { return test::ReflectedMethod<bool( const RunUpgradeCatalog& )>::call( self, kIsAllowed, catalog ); }
    };
} // namespace sw
