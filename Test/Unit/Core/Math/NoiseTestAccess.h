/**
 * @file NoiseTestAccess.h
 * @brief 테스트가 `Noise` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/Noise.h"

#if defined( SW_SHIPPING )
    #error "NoiseTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NoiseTestAccess @brief `Noise` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NoiseTestAccess
    {
        static float32 hashLattice( int32 x, int32 z, uint32 seed ) { return Noise::hashLattice( x, z, seed ); }
        static float32 sampleValue( float32 x, float32 z, uint32 seed ) { return Noise::sampleValue( x, z, seed ); }
    };
} // namespace sw
