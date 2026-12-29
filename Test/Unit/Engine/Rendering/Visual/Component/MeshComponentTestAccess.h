/**
 * @file MeshComponentTestAccess.h
 * @brief 테스트가 `MeshComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MeshComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MeshComponentTestAccess @brief `MeshComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshComponentTestAccess
    {
        static constexpr const utf8* kStepFadeRamp = "stepFadeRamp";

        static bool stepFadeRamp( float32& inoutAppearance, float32& inoutRate, float32 deltaSeconds ) { return test::ReflectedMethod<bool( float32&, float32&, float32 )>::callStatic<MeshComponent>( kStepFadeRamp, inoutAppearance, inoutRate, deltaSeconds ); }
    };
} // namespace sw
