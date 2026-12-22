#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Lighting/ShadingMath.h"

#include "Framework/TestCaseRegistration.h"

#include "binding/binding_slots.hlsli"

SW_TEST_FILE_BEGIN( TestHairShading )

// 머리카락 셰이딩(hair_shading.hlsli)이 부르는 공유 식 `ShadingMath::computeHair*` 를 CPU 에서 본다 — 갈래 넓이 · 구 적분(에너지) · 큐티클 이동 · 흡수 색.
// 가닥은 +Y 로 둔다(벡터 조립은 셰이더의 몫이라 여기서는 가닥 각 · 방위각만 만든다).

using namespace sw;
using namespace sw::shadermath;

namespace
{
    struct HairTestUtil
    {
        /** @brief 가닥 +Y 에서 시선 · 빛 방향(단위)으로 세 갈래의 스칼라 몫을 셉니다. */
        static HairLobes computeLobes( const float3& toView, const float3& toLight, float32 roughness, float32 shift )
        {
            const float3  lightPerp{ toLight._x, 0.0f, toLight._z };
            const float3  viewPerp{ toView._x, 0.0f, toView._z };
            const float32 cosPhi = ShadingMath::computeHairCosPhi( lightPerp.dot( viewPerp ), lightPerp.dot( lightPerp ), viewPerp.dot( viewPerp ) );
            return ShadingMath::computeHairLobes( toLight._y, toView._y, cosPhi, toLight.dot( toView ), roughness, shift, 1.0f, SW_HAIR_F0, SW_HAIR_MIN_ROUGHNESS );
        }

        /** @brief 흡수 색의 채널마다 거듭제곱입니다(셰이더 `pow( max( baseColor, kHairAbsorptionFloor ), exponent )`). */
        static float3 computeAbsorption( const float3& color, float32 exponent )
        {
            return float3{ MathUtil::pow( MathUtil::max( color._x, kHairAbsorptionFloor ), exponent ), MathUtil::pow( MathUtil::max( color._y, kHairAbsorptionFloor ), exponent ),
                           MathUtil::pow( MathUtil::max( color._z, kHairAbsorptionFloor ), exponent ) };
        }

        /** @brief R 는 무색이고 TT · TRT 는 흡수 색의 거듭제곱으로 물든다(셰이더 `HairShading::evaluateLobes` 의 끝줄). */
        static float3 computeColor( const HairLobes& lobes, const float3& baseColor )
        {
            return float3{ lobes._reflection, lobes._reflection, lobes._reflection } + computeAbsorption( baseColor, lobes._transmitPower ) * lobes._transmitScale +
                   computeAbsorption( baseColor, lobes._innerPower ) * lobes._innerScale;
        }

        /** @brief 빛 방향을 구 위 격자(z 고르게 · 방위 고르게)로 돌며 갈래 합의 구 적분(입체각)을 구합니다. */
        static float3 integrateOverSphere( const float3& toView, const float3& baseColor, float32 roughness )
        {
            constexpr uint32 kHeightSteps  = 240;
            constexpr uint32 kAzimuthSteps = 480;
            float3           sum{};
            for ( uint32 heightIndex = 0; heightIndex < kHeightSteps; ++heightIndex )
            {
                const float32 height = -1.0f + ( static_cast<float32>( heightIndex ) + 0.5f ) * 2.0f / static_cast<float32>( kHeightSteps );
                const float32 radius = MathUtil::sqrt( MathUtil::max( 1.0f - height * height, 0.0f ) );
                for ( uint32 azimuthIndex = 0; azimuthIndex < kAzimuthSteps; ++azimuthIndex )
                {
                    const float32 azimuth = ( static_cast<float32>( azimuthIndex ) + 0.5f ) * MathUtil::kTwoPi / static_cast<float32>( kAzimuthSteps );
                    const float3  toLight{ radius * MathUtil::cos( azimuth ), height, radius * MathUtil::sin( azimuth ) };
                    sum += computeColor( computeLobes( toView, toLight, roughness, 0.035f ), baseColor );
                }
            }
            return sum * ( 4.0f * MathUtil::kPi / static_cast<float32>( kHeightSteps * kAzimuthSteps ) );
        }
    };
} // namespace

// 세로 갈래는 넓이 1 인 가우스다 — 폭이 좁든 넓든 적분이 1 이다.
SW_TEST_CASE( HairShadingTest, LongitudinalLobeHasUnitArea )
{
    for ( const float32 width : { 0.02f, 0.09f, 0.3f } )
    {
        float32          area      = 0.0f;
        constexpr uint32 kSteps    = 4000;
        constexpr float  kHalfSpan = 2.0f;
        for ( uint32 index = 0; index < kSteps; ++index )
        {
            const float32 offset = -kHalfSpan + ( static_cast<float32>( index ) + 0.5f ) * 2.0f * kHalfSpan / static_cast<float32>( kSteps );
            area += ShadingMath::computeHairLongitudinal( width, offset ) * 2.0f * kHalfSpan / static_cast<float32>( kSteps );
        }
        SW_EXPECT_NEAR( area, 1.0f, 1.0e-3f );
    }
}

// 흰 머리카락의 세 갈래 구 적분은 1 근처다(언리얼 근사의 에너지 — 빛 세기를 머티리얼마다 맞출 일이 없다). 시선을 바꿔도 같다.
SW_TEST_CASE( HairShadingTest, WhiteHairLobesIntegrateNearOne )
{
    const float3 arrView[] = {
        float3{0.0f,  0.0f, 1.0f},
        float3{0.0f,  0.5f, 1.0f}
            .normalize(),
        float3{0.3f, -0.4f, 1.0f}
            .normalize()
    };
    for ( const float3& toView : arrView )
    {
        const float3 energy = HairTestUtil::integrateOverSphere( toView, float3{ 1.0f, 1.0f, 1.0f }, 0.3f );
        SW_EXPECT_TRUE( 0.85f < energy._x && energy._x < 1.15f );
        SW_EXPECT_NEAR( energy._x, energy._z, 1.0e-4f ); // 흰색이면 채널이 같다
    }
}

// 검은 머리카락은 투과 갈래(TT · TRT)를 흡수해 R 만 남는다 — 구 적분이 R 의 몫(0.1 안쪽)으로 떨어진다.
SW_TEST_CASE( HairShadingTest, BlackHairKeepsOnlyTheSurfaceReflection )
{
    const float3 energy = HairTestUtil::integrateOverSphere( float3{ 0.0f, 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f }, 0.3f );
    SW_EXPECT_TRUE( 0.02f < energy._x && energy._x < 0.1f );
}

// 큐티클 이동: R 하이라이트는 sin θi + sin θr = −2α 에서 가장 밝다(뿌리 쪽으로 옮겨 간다). 이동이 0 이면 정반사(합 0)가 가장 밝다.
SW_TEST_CASE( HairShadingTest, CuticleShiftMovesTheReflectionPeak )
{
    const float3 toView{ 0.0f, 0.0f, 1.0f };
    float32      bestSum   = 0.0f;
    float32      bestValue = -1.0f;
    for ( int32 step = -60; step <= 60; ++step )
    {
        const float32 sinLight = static_cast<float32>( step ) / 100.0f;
        const float3  toLight{ 0.0f, sinLight, MathUtil::sqrt( 1.0f - sinLight * sinLight ) };
        const float32 value = HairTestUtil::computeLobes( toView, toLight, 0.25f, 0.1f )._reflection;
        if ( value > bestValue )
        {
            bestValue = value;
            bestSum   = sinLight;
        }
    }
    SW_EXPECT_NEAR( bestSum, -0.2f, 0.021f );
}

// 역광: 빛이 가닥 뒤(눈 반대쪽)에 있으면 투과(TT)가 앞에서 비출 때보다 훨씬 밝다.
SW_TEST_CASE( HairShadingTest, BacklightTransmitsMoreThanFrontLight )
{
    const float3 baseColor{ 0.8f, 0.6f, 0.4f };
    const float3 toView{ 0.0f, 0.0f, 1.0f };
    const float3 behind = HairTestUtil::computeColor( HairTestUtil::computeLobes( toView, float3{ 0.0f, 0.0f, -1.0f }, 0.3f, 0.035f ), baseColor );
    const float3 front  = HairTestUtil::computeColor( HairTestUtil::computeLobes( toView, float3{ 0.05f, 0.0f, 1.0f }.normalize(), 0.3f, 0.035f ), baseColor );
    SW_EXPECT_TRUE( behind._x > front._x * 2.0f );
    SW_EXPECT_TRUE( behind._x > behind._z ); // 투과 빛은 흡수 색으로 물든다
}

SW_TEST_FILE_END()
