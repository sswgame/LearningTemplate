/**
 * @file SkyComponentTestAccess.h
 * @brief 테스트가 `SkyComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Environment/Sky/SkyComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SkyComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SkyComponentTestAccess @brief `SkyComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkyComponentTestAccess
    {
        static constexpr const utf8* kMakeGradient = "makeGradient";

        static SkyGradient makeGradient( const SkyComponent& self ) { return test::ReflectedMethod<SkyGradient()>::call( self, kMakeGradient ); }
    };
} // namespace sw
