/**
 * @file HairSurfaceReference.h
 * @brief 머리카락 셰이딩(`hair_shading.hlsli` 의 Marschner 근사: R · TT · TRT)의 CPU 기준 구현입니다. 같은 식을 CPU 에서 돌려 갈래 에너지 · 큐티클 이동 · 탄젠트 이동을 본다.
 * @details HLSL 을 C++ 로 컴파일할 수 없어 테스트 쪽에 둔다. 제품 코드는 부르지 않고 배포 구성은 `Test/` 를 짓지 않는다. 셰이더의 식을 고치면 이 헤더도 함께 고친다.
 *          고른 까닭과 언리얼 대응은 셰이더 머리말에 있다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw::test
{
    /** @brief 머리카락 표면 값과 그 값으로 빛 하나를 받는 식입니다(셰이더 `HairSurface` 와 같은 칸 · 이름). 방향은 모두 단위 벡터입니다. */
    struct HairSurfaceReference
    {
        // 값은 셰이더와 같은 binding_slots.hlsli 의 SW_HAIR_* 에서 읽는다. 아래 식 상수는 hair_shading.hlsli 와 같은 값이다(언리얼 HairBxDF 근사, Karis 2016).
        static constexpr float32 kF0               = SW_HAIR_F0;            ///< 큐티클(굴절률 1.55)의 수직 입사 반사율
        static constexpr float32 kMinRoughness     = SW_HAIR_MIN_ROUGHNESS; ///< 가우스 폭 0 의 나눗셈을 막는 거칠기 하한
        static constexpr float32 kInverseSqrtTwoPi = 0.39894228f;           ///< 가우스 정규화 1 / sqrt( 2π )
        static constexpr float32 kHalf             = 0.5f;
        static constexpr float32 kAzimuthR         = 0.25f; ///< R 갈래의 방위 몫(cos φ/2 에 곱함)
        static constexpr float32 kShiftR           = 2.0f;  ///< R 은 뿌리 쪽으로 2α
        static constexpr float32 kShiftTRT         = 4.0f;  ///< TRT 는 끝 쪽으로 4α
        static constexpr float32 kWidthTT          = 0.5f;  ///< TT 폭 = 폭 / 2
        static constexpr float32 kWidthTRT         = 2.0f;  ///< TRT 폭 = 폭 × 2
        static constexpr float32 kIndexScale       = 1.19f; ///< 유효 굴절률 n' = 1.19 / cos θd + 0.36 cos θd
        static constexpr float32 kIndexBias        = 0.36f;
        static constexpr float32 kHeightBias       = 0.6f; ///< TT 의 출사 높이 h = cos φ/2 (1 + a (0.6 − 0.8 cos φ))
        static constexpr float32 kHeightScale      = 0.8f;
        static constexpr float32 kAzimuthTTScale   = -3.65f; ///< TT 방위 exp( −3.65 cos φ − 3.98 )
        static constexpr float32 kAzimuthTTBias    = -3.98f;
        static constexpr float32 kAzimuthTRTScale  = 17.0f; ///< TRT 방위 exp( 17 cos φ − 16.78 )
        static constexpr float32 kAzimuthTRTBias   = -16.78f;
        static constexpr float32 kAbsorbTRT        = 0.8f;  ///< TRT 흡수 거듭제곱 0.8 / cos θd
        static constexpr float32 kInnerAngle       = 0.5f;  ///< TRT 안쪽 반사의 cos = cos θd × 0.5
        static constexpr float32 kColorFloor       = 1e-5f; ///< 흡수 색 거듭제곱의 0 바닥

        /** @brief 갈래 식이 함께 쓰는 가닥 각 값입니다(셰이더와 같은 순서로 계산한다). */
        struct StrandInput
        {
            float32 _sumSin{ 0.0f };
            float32 _cosThetaD{ 1.0f };
            float32 _cosPhi{ 1.0f };
            float32 _cosHalfPhi{ 1.0f };
            float32 _width{ 0.0f };
        };

        float3  _baseColor{ 1.0f, 1.0f, 1.0f }; ///< 흡수 색(TT · TRT 가 이 색으로 물든다)
        float32 _roughness{ 0.3f };             ///< 세로 거칠기 0..1
        float32 _shift{ 0.035f };               ///< 큐티클 기울기(라디안)
        float32 _specular{ 1.0f };              ///< R 갈래 배율
        float3  _tangent{ 0.0f, 1.0f, 0.0f };   ///< 가닥 방향(단위)

        /** @brief 세로 갈래(넓이 1 인 가우스)입니다. */
        static float32 computeLongitudinal( float32 width, float32 offset ) { return MathUtil::exp( -kHalf * offset * offset / ( width * width ) ) * kInverseSqrtTwoPi / width; }

        /** @brief 슐릭 프레넬(머리카락 F0)입니다. */
        static float32 computeFresnel( float32 cosine )
        {
            const float32 oneMinus = 1.0f - MathUtil::saturate( cosine );
            const float32 square   = oneMinus * oneMinus;
            return kF0 + ( 1.0f - kF0 ) * square * square * oneMinus;
        }

        /** @brief 탄젠트를 노멀 쪽으로 @p shift 만큼 기울인 단위 벡터입니다(Kajiya-Kay 이동 탄젠트). */
        static float3 shiftTangent( const float3& tangent, const float3& normal, float32 shift ) { return ( tangent + normal * shift ).normalize(); }

        /** @brief R 갈래만입니다(테스트가 하이라이트 자리를 본다). */
        float32 evaluateReflection( const float3& toView, const float3& toLight ) const { return computeReflection( makeStrandInput( toView, toLight ), toView, toLight ); }

        /** @brief R · TT · TRT 의 합입니다(빛 하나, 빛 색 · 그림자를 곱하기 전). */
        float3 evaluateLobes( const float3& toView, const float3& toLight ) const
        {
            const StrandInput input = makeStrandInput( toView, toLight );
            const float32     lobeR = computeReflection( input, toView, toLight );

            const float32 inverseIndex    = 1.0f / ( kIndexScale / input._cosThetaD + kIndexBias * input._cosThetaD );
            const float32 height          = input._cosHalfPhi * ( 1.0f + inverseIndex * ( kHeightBias - kHeightScale * input._cosPhi ) );
            const float32 transmitFresnel = computeFresnel( input._cosThetaD * MathUtil::sqrt( MathUtil::saturate( 1.0f - height * height ) ) );
            const float32 transmitPower   = kHalf * MathUtil::sqrt( MathUtil::saturate( 1.0f - height * height * inverseIndex * inverseIndex ) ) / input._cosThetaD;
            const float32 transmitScale   = computeLongitudinal( input._width * kWidthTT, input._sumSin - _shift ) * MathUtil::exp( kAzimuthTTScale * input._cosPhi + kAzimuthTTBias ) *
                                          ( 1.0f - transmitFresnel ) * ( 1.0f - transmitFresnel );

            const float32 innerFresnel = computeFresnel( input._cosThetaD * kInnerAngle );
            const float32 innerScale   = computeLongitudinal( input._width * kWidthTRT, input._sumSin - kShiftTRT * _shift ) * MathUtil::exp( kAzimuthTRTScale * input._cosPhi + kAzimuthTRTBias ) *
                                       ( 1.0f - innerFresnel ) * ( 1.0f - innerFresnel ) * innerFresnel;
            return float3{ lobeR, lobeR, lobeR } + computeAbsorption( _baseColor, transmitPower ) * transmitScale + computeAbsorption( _baseColor, kAbsorbTRT / input._cosThetaD ) * innerScale;
        }

    private:
        StrandInput makeStrandInput( const float3& toView, const float3& toLight ) const
        {
            StrandInput   input{};
            const float32 sinThetaL = MathUtil::clamp( _tangent.dot( toLight ), -1.0f, 1.0f );
            const float32 sinThetaV = MathUtil::clamp( _tangent.dot( toView ), -1.0f, 1.0f );
            input._cosThetaD        = MathUtil::cos( kHalf * MathUtil::abs( MathUtil::asin( sinThetaL ) - MathUtil::asin( sinThetaV ) ) );
            const float3 lightPerp  = toLight - _tangent * sinThetaL;
            const float3 viewPerp   = toView - _tangent * sinThetaV;
            input._cosPhi           = lightPerp.dot( viewPerp ) / MathUtil::sqrt( lightPerp.dot( lightPerp ) * viewPerp.dot( viewPerp ) + MathUtil::kLooseEpsilon );
            input._cosHalfPhi       = MathUtil::sqrt( MathUtil::saturate( kHalf + kHalf * input._cosPhi ) );
            const float32 roughness = MathUtil::max( _roughness, kMinRoughness );
            input._width            = roughness * roughness;
            input._sumSin           = sinThetaL + sinThetaV;
            return input;
        }

        /** @brief 흡수 색의 채널마다 거듭제곱입니다(셰이더 `pow( max( baseColor, 1e-5 ), exponent )`). */
        static float3 computeAbsorption( const float3& color, float32 exponent )
        {
            return float3{ MathUtil::pow( MathUtil::max( color._x, kColorFloor ), exponent ), MathUtil::pow( MathUtil::max( color._y, kColorFloor ), exponent ),
                           MathUtil::pow( MathUtil::max( color._z, kColorFloor ), exponent ) };
        }

        float32 computeReflection( const StrandInput& input, const float3& toView, const float3& toLight ) const
        {
            const float32 fresnel = computeFresnel( MathUtil::sqrt( MathUtil::saturate( kHalf + kHalf * toLight.dot( toView ) ) ) );
            return computeLongitudinal( input._width, input._sumSin + kShiftR * _shift ) * kAzimuthR * input._cosHalfPhi * fresnel * _specular;
        }
    };
} // namespace sw::test
