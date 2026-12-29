/**
 * @file SurfaceLayerWeightsTestAccess.h
 * @brief 테스트가 `SurfaceLayerWeights` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Environment/Placement/SurfaceLayerWeights.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "SurfaceLayerWeightsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SurfaceLayerWeightsTestAccess @brief `SurfaceLayerWeights` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SurfaceLayerWeightsTestAccess
    {
        static constexpr const utf8* kGetSum = "getSum";

        static float32 getSum( const SurfaceLayerWeights& self ) { return test::ReflectedMethod<float32()>::call( self, kGetSum ); }
    };
} // namespace sw
