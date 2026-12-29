/**
 * @file SH9ColorTestAccess.h
 * @brief 테스트가 `SH9Color` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/SH9Color.h"

#if defined( SW_SHIPPING )
    #error "SH9ColorTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SH9ColorTestAccess @brief `SH9Color` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SH9ColorTestAccess
    {
        static SH9Color makeConstant( const float3& radiance ) { return SH9Color::makeConstant( radiance ); }
        static SH9Color makeDirectional( const float3& toLight, const float3& irradiance ) { return SH9Color::makeDirectional( toLight, irradiance ); }

        static void add( SH9Color& self, const SH9Color& other )
        {
            for ( uint32 index = 0; index < SH9Color::kCoefficientCount; ++index )
            {
                self._arrCoefficient[index] += other._arrCoefficient[index];
            }
        }
        template <typename... Args>
        static decltype( auto ) computeBasis( Args&&... args )
        {
            return SH9Color::computeBasis( std::forward<Args>( args )... );
        }
    };
} // namespace sw
