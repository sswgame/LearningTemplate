/**
 * @file TriggerComponentTestAccess.h
 * @brief 테스트가 `TriggerComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TriggerComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TriggerComponentTestAccess @brief `TriggerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TriggerComponentTestAccess
    {
        static constexpr const utf8* kSetOnce = "setOnce";

        static void setOnce( TriggerComponent& self, bool bOnce ) { test::ReflectedMethod<void( bool )>::call( self, kSetOnce, bOnce ); }
    };
} // namespace sw
