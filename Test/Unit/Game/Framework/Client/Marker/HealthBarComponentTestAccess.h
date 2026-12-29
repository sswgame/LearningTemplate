/**
 * @file HealthBarComponentTestAccess.h
 * @brief 테스트가 `HealthBarComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Client/Marker/HealthBarComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "HealthBarComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct HealthBarComponentTestAccess @brief `HealthBarComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HealthBarComponentTestAccess
    {
        static constexpr const utf8* kSetTargetRatio = "setTargetRatio";
        static constexpr const utf8* kResetRatio = "resetRatio";
        static constexpr const utf8* kSetVisible = "setVisible";

        static void setTargetRatio( HealthBarComponent& self, float32 ratio ) { test::ReflectedMethod<void( float32 )>::call( self, kSetTargetRatio, ratio ); }
        static void resetRatio( HealthBarComponent& self, float32 ratio ) { test::ReflectedMethod<void( float32 )>::call( self, kResetRatio, ratio ); }
        static void setVisible( HealthBarComponent& self, bool bVisible ) { test::ReflectedMethod<void( bool )>::call( self, kSetVisible, bVisible ); }
    };
} // namespace sw
