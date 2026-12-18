#include "pch.h"

#include "Engine/Renderer/Lighting/HairSurface.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/Lighting/ShadingMath.h"

namespace sw
{
    namespace
    {
        struct HairShadingInternal
        {
            /** @brief 가닥 각 값으로 세 갈래의 스칼라 몫을 셉니다. 벡터 내적만 여기서 하고 식은 셰이더와 같은 글(`ShadingMath::computeHairLobes`)이다. */
            static shadermath::HairLobes computeLobes( const HairSurface& surface, const float3& toView, const float3& toLight )
            {
                const float32 sinThetaL = MathUtil::clamp( surface._tangent.dot( toLight ), -1.0f, 1.0f );
                const float32 sinThetaV = MathUtil::clamp( surface._tangent.dot( toView ), -1.0f, 1.0f );
                const float3  lightPerp = toLight - surface._tangent * sinThetaL;
                const float3  viewPerp  = toView - surface._tangent * sinThetaV;
                const float32 cosPhi    = shadermath::ShadingMath::computeHairCosPhi( lightPerp.dot( viewPerp ), lightPerp.dot( lightPerp ), viewPerp.dot( viewPerp ) );
                return shadermath::ShadingMath::computeHairLobes( sinThetaL, sinThetaV, cosPhi, toLight.dot( toView ), surface._roughness, surface._shift, surface._specular,
                                                                  HairSurface::kF0, HairSurface::kMinRoughness );
            }

            /** @brief 흡수 색의 채널마다 거듭제곱입니다(셰이더 `pow( max( baseColor, kHairAbsorptionFloor ), exponent )`). */
            static float3 computeAbsorption( const float3& color, float32 exponent )
            {
                using shadermath::kHairAbsorptionFloor;
                return float3{ MathUtil::pow( MathUtil::max( color._x, kHairAbsorptionFloor ), exponent ), MathUtil::pow( MathUtil::max( color._y, kHairAbsorptionFloor ), exponent ),
                               MathUtil::pow( MathUtil::max( color._z, kHairAbsorptionFloor ), exponent ) };
            }
        };
    } // namespace

    float32 HairSurface::computeLongitudinal( float32 width, float32 offset )
    {
        return shadermath::ShadingMath::computeHairLongitudinal( width, offset );
    }

    float32 HairSurface::computeFresnel( float32 cosine )
    {
        return shadermath::ShadingMath::computeFresnelSchlick( kF0, cosine );
    }

    float3 HairSurface::shiftTangent( const float3& tangent, const float3& normal, float32 shift )
    {
        return ( tangent + normal * shift ).normalize();
    }

    float32 HairSurface::evaluateReflection( const float3& toView, const float3& toLight ) const
    {
        return HairShadingInternal::computeLobes( *this, toView, toLight )._reflection;
    }

    float3 HairSurface::evaluateLobes( const float3& toView, const float3& toLight ) const
    {
        using Internal                    = HairShadingInternal;
        const shadermath::HairLobes lobes = Internal::computeLobes( *this, toView, toLight );
        return float3{ lobes._reflection, lobes._reflection, lobes._reflection } + Internal::computeAbsorption( _baseColor, lobes._transmitPower ) * lobes._transmitScale +
               Internal::computeAbsorption( _baseColor, lobes._innerPower ) * lobes._innerScale;
    }

    float3 HairSurface::evaluateScatter( const float3& normal, const float3& toView, const float3& toLight ) const
    {
        const float3  viewFlat   = toView - normal * toView.dot( normal );
        const float32 flatLength = viewFlat.getLength();
        const float3  fakeNormal = flatLength > shadermath::kHairFlatViewEpsilon ? viewFlat * ( 1.0f / flatLength ) : normal;
        const float32 scale      = shadermath::ShadingMath::computeHairScatterScale( fakeNormal.dot( toLight ), _tangent.dot( toLight ), _scatter );
        return float3{ MathUtil::sqrt( MathUtil::max( _baseColor._x, 0.0f ) ), MathUtil::sqrt( MathUtil::max( _baseColor._y, 0.0f ) ), MathUtil::sqrt( MathUtil::max( _baseColor._z, 0.0f ) ) } *
               scale;
    }
} // namespace sw
