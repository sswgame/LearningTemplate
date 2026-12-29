#include "pch.h"

#include "Core/Math/DisplayEncoding.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    float32 DisplayEncoding::encodePQ( const float32 nits ) noexcept
    {
        const float64 luminance = static_cast<float64>( MathUtil::clamp( nits, 0.0f, kPQMaxNits ) / kPQMaxNits );
        const float64 powered   = MathUtil::pow( luminance, kPQInputExponent );
        return static_cast<float32>( MathUtil::pow( ( kPQOffset + kPQNumeratorScale * powered ) / ( 1.0 + kPQDenominatorScale * powered ), kPQOutputExponent ) );
    }

    float32 DisplayEncoding::decodePQ( const float32 signal ) noexcept
    {
        const float64 powered   = MathUtil::pow( static_cast<float64>( MathUtil::saturate( signal ) ), 1.0 / kPQOutputExponent );
        const float64 numerator = MathUtil::max( powered - kPQOffset, 0.0 );
        const float64 luminance = MathUtil::pow( numerator / ( kPQNumeratorScale - kPQDenominatorScale * powered ), 1.0 / kPQInputExponent );
        return static_cast<float32>( luminance * static_cast<float64>( kPQMaxNits ) );
    }

    float3 DisplayEncoding::convertRec709ToRec2020( const float3& linearRec709 ) noexcept
    {
        const float32( &matrix )[3][3] = kArrRec709ToRec2020;
        return float3{ matrix[0][0] * linearRec709._x + matrix[0][1] * linearRec709._y + matrix[0][2] * linearRec709._z,
                       matrix[1][0] * linearRec709._x + matrix[1][1] * linearRec709._y + matrix[1][2] * linearRec709._z,
                       matrix[2][0] * linearRec709._x + matrix[2][1] * linearRec709._y + matrix[2][2] * linearRec709._z };
    }
} // namespace sw
