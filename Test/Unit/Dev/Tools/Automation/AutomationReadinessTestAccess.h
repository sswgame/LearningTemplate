/**
 * @file AutomationReadinessTestAccess.h
 * @brief 테스트가 `AutomationReadiness` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Automation/Interface/AutomationReadiness.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "AutomationReadinessTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AutomationReadinessTestAccess @brief `AutomationReadiness` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationReadinessTestAccess
    {
        static constexpr const utf8* kStateField = "_state";

        static bool isNotApplicable( const AutomationReadiness& self ) { return test::ReflectedFieldRead::readReference<AutomationReadiness::State>( self, kStateField ) == AutomationReadiness::State::NotApplicable; }
    };
} // namespace sw
