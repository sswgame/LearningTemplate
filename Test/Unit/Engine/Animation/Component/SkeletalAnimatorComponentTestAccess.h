/**
 * @file SkeletalAnimatorComponentTestAccess.h
 * @brief 테스트가 `SkeletalAnimatorComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SkeletalAnimatorComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SkeletalAnimatorComponentTestAccess @brief `SkeletalAnimatorComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SkeletalAnimatorComponentTestAccess
    {
        static constexpr const utf8* kWaitForAnimationAssets = "waitForAnimationAssets";

        static void waitForAnimationAssets( SkeletalAnimatorComponent& self ) { test::ReflectedMethod<void()>::call( self, kWaitForAnimationAssets ); }
    };
} // namespace sw
