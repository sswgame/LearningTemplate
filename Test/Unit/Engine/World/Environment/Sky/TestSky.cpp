#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Environment/Sky/SkyGradient.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/SH9ColorTestAccess.h"
#include "Unit/Engine/World/Environment/Sky/SkyComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestSky )

// 하늘 — 그러데이션 식(천정 · 지평선 · 땅, 지수, 세기)과 씬의 하늘 찾기. 같은 식의 셰이더(sky.hlsl evaluateSky)는 GPU 캡처로 본다.

using namespace sw;

namespace
{
    struct SkyTestUtil
    {
        static SkyGradient makeGradient()
        {
            SkyGradient gradient;
            gradient._zenithColor     = float3{ 0.0f, 0.0f, 1.0f };
            gradient._horizonColor    = float3{ 1.0f, 1.0f, 1.0f };
            gradient._groundColor     = float3{ 0.0f, 1.0f, 0.0f };
            gradient._intensity       = 2.0f;
            gradient._horizonExponent = 2.0f;
            return gradient;
        }
    };

    struct AtmosphereTestUtil
    {
        /// 대기 모드의 하늘 하나 — 해는 해 쪽 방향 @p toSun, 흰색, 땅 반사율 @p groundAlbedo 입니다.
        static SkyGradient makeAtmosphere( const float3& toSun, float32 groundAlbedo )
        {
            SkyGradient sky;
            sky._mode        = SkyMode::Atmosphere;
            sky._intensity   = 1.0f;
            sky._groundColor = float3{ groundAlbedo, groundAlbedo, groundAlbedo };
            sky.setSun( toSun * -1.0f, float3{ 1.0f, 1.0f, 1.0f } ); // setSun 은 빛이 나아가는 방향을 받는다
            sky.prepareAtmosphereTables();
            return sky;
        }
    };
} // namespace

/**
 * @brief [SkyTest] 바로 위는 천정 색, 바로 아래는 땅 색, 수평은 지평선 색이고 모두 세기를 곱한다. 방향의 길이는 결과를 바꾸지 않는다
 */
SW_TEST_CASE( SkyTest, GradientPolesAndHorizonMatchColorsTimesIntensity )
{
    const SkyGradient gradient = SkyTestUtil::makeGradient();

    const float3 zenith = gradient.evaluateRadiance( float3{ 0.0f, 5.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.0f, zenith._x, 1.0e-5f );
    SW_EXPECT_NEAR( 2.0f, zenith._z, 1.0e-5f );

    const float3 ground = gradient.evaluateRadiance( float3{ 0.0f, -1.0f, 0.0f } );
    SW_EXPECT_NEAR( 2.0f, ground._y, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, ground._z, 1.0e-5f );

    const float3 horizon = gradient.evaluateRadiance( float3{ 3.0f, 0.0f, 4.0f } );
    SW_EXPECT_NEAR( 2.0f, horizon._x, 1.0e-5f );
    SW_EXPECT_NEAR( 2.0f, horizon._y, 1.0e-5f );
    SW_EXPECT_NEAR( 2.0f, horizon._z, 1.0e-5f );

    // 0 벡터는 지평선으로 본다(나누기 0 이 아니다).
    const float3 degenerate = gradient.evaluateRadiance( float3{} );
    SW_EXPECT_NEAR( 2.0f, degenerate._x, 1.0e-5f );
}

/**
 * @brief [SkyTest] 30 도 위는 지평선 비율 (1 - 0.5)^2 = 0.25 로 천정과 지평선을 섞는다 — 셰이더와 같은 식
 */
SW_TEST_CASE( SkyTest, HorizonWeightFollowsExponent )
{
    const SkyGradient gradient = SkyTestUtil::makeGradient();
    const float3      up30     = gradient.evaluateRadiance( float3{ MathUtil::sqrt( 3.0f ), 1.0f, 0.0f } );
    // 천정(0,0,1)과 지평선(1,1,1)을 0.25 로 섞으면 (0.25, 0.25, 1) — 세기 2 를 곱한다.
    SW_EXPECT_NEAR( 0.5f, up30._x, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, up30._z, 1.0e-4f );
}

/**
 * @brief [SkyTest] 씬에 하늘이 없으면 찾기가 false 이고 세기 0 이며, 비활성 하늘은 건너뛰고 활성 하늘의 값을 돌려준다
 */
SW_TEST_CASE( SkyTest, FindSkySkipsInactiveAndReportsAbsence )
{
    GameObjectManager manager;
    SkyGradient       gradient;
    SW_EXPECT_FALSE( SkyComponent::tryGetSky( manager, gradient ) );
    SW_EXPECT_NEAR( 0.0f, gradient._intensity, 1.0e-6f );

    GameObject*   pInactiveObject = manager.createGameObject( hashed_string( "InactiveSky" ) );
    SkyComponent* pInactive       = pInactiveObject != nullptr ? pInactiveObject->addComponent<SkyComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pInactive );
    pInactive->setIntensity( 5.0f );
    pInactive->setActive( false );

    GameObject*   pSkyObject = manager.createGameObject( hashed_string( "Sky" ) );
    SkyComponent* pSky       = pSkyObject != nullptr ? pSkyObject->addComponent<SkyComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pSky );
    pSky->setIntensity( 3.0f );

    SW_EXPECT_TRUE( SkyComponent::tryGetSky( manager, gradient ) );
    SW_EXPECT_NEAR( 3.0f, gradient._intensity, 1.0e-6f );
}

/**
 * @brief [SkyTest] 해가 높은(고도 60 도) 맑은 낮 하늘은 파랗다(파랑 > 빨강). 천정이 지평선 근처보다 푸르고 지평선은 더 하얗다
 * @details 해를 천정에 두면 천정 표본이 해 둘레의 미 산란 광륜(이방성 0.76)이라 회색 빛이 파랑 비율을 누른다. 그래서 해를 천정에서 30 도 비키고, 지평선 표본은 해와 방위 90 도에 둔다.
 */
SW_TEST_CASE( SkyTest, NoonAtmosphereIsBlue )
{
    const SkyGradient sky     = AtmosphereTestUtil::makeAtmosphere( float3{ 0.0f, 0.8660254f, -0.5f }, 0.3f );
    const float3      zenith  = sky.evaluateRadiance( float3{ 0.0f, 1.0f, 0.0f } );
    const float3      horizon = sky.evaluateRadiance( float3{ 1.0f, 0.05f, 0.0f } );
    SW_EXPECT_TRUE( zenith._z > zenith._x );
    SW_EXPECT_TRUE( zenith._x > 0.0f );
    // 지평선 쪽은 대기를 길게 지나 파랑이 흩어져 줄고 하얘진다(파랑 비율이 천정보다 낮다).
    SW_EXPECT_TRUE( horizon._z / horizon._x < zenith._z / zenith._x );
}

/**
 * @brief [SkyTest] 해가 지평선에 닿으면 해 쪽 하늘이 붉다(빨강 > 파랑)
 */
SW_TEST_CASE( SkyTest, SunsetTowardTheSunIsRed )
{
    const float3      toSun{ 1.0f, 0.02f, 0.0f };
    const SkyGradient sky       = AtmosphereTestUtil::makeAtmosphere( toSun * ( 1.0f / toSun.getLength() ), 0.3f );
    const float3      towardSun = sky.evaluateRadiance( toSun );
    SW_EXPECT_TRUE( towardSun._x > towardSun._z );
    // 해 반대쪽 하늘은 해 쪽보다 어둡다.
    const float3 away = sky.evaluateRadiance( float3{ -1.0f, 0.3f, 0.0f } );
    SW_EXPECT_TRUE( away._x + away._y + away._z < towardSun._x + towardSun._y + towardSun._z );
}

/**
 * @brief [SkyTest] 해가 행성 뒤로 넘어가면(지평선 아래 깊이) 하늘이 거의 어둡다 — 행성 그림자. 해가 없거나(색 0) 산란 계수가 0 이면 정확히 0 이다
 */
SW_TEST_CASE( SkyTest, NightAndMissingSunAreDark )
{
    const SkyGradient noon  = AtmosphereTestUtil::makeAtmosphere( float3{ 0.0f, 1.0f, 0.0f }, 0.3f );
    const float3      day   = noon.evaluateRadiance( float3{ 0.0f, 1.0f, 0.0f } );
    const float3      night = AtmosphereTestUtil::makeAtmosphere( float3{ 0.0f, -0.4f, 0.917f }, 0.3f ).evaluateRadiance( float3{ 0.0f, 1.0f, 0.0f } );
    SW_EXPECT_TRUE( night._x + night._y + night._z < 0.05f * ( day._x + day._y + day._z ) );

    SkyGradient noSun = noon;
    noSun.setSun( float3{}, float3{ 1.0f, 1.0f, 1.0f } ); // 길이 0 의 방향 = 해 없음
    const float3 dark = noSun.evaluateRadiance( float3{ 0.0f, 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.0f, dark._x + dark._y + dark._z, 1.0e-7f );

    SkyGradient clear                = noon;
    clear._atmosphere._rayleighScale = 0.0f;
    clear._atmosphere._mieScale      = 0.0f;
    clear.prepareAtmosphereTables();
    const float3 empty = clear.evaluateRadiance( float3{ 0.0f, 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.0f, empty._x + empty._y + empty._z, 1.0e-7f );
}

/**
 * @brief [SkyTest] 아래를 보면 행성 표면이 보인다 — 땅 반사율이 클수록 밝고 0 이면 산란만 남는다. 방향의 길이는 결과를 바꾸지 않는다
 */
SW_TEST_CASE( SkyTest, GroundAlbedoLightsTheDownwardView )
{
    const SkyGradient bright = AtmosphereTestUtil::makeAtmosphere( float3{ 0.0f, 1.0f, 0.0f }, 0.8f );
    const SkyGradient dull   = AtmosphereTestUtil::makeAtmosphere( float3{ 0.0f, 1.0f, 0.0f }, 0.0f );
    const float3      down{ 0.3f, -1.0f, 0.2f };
    const float3      lit  = bright.evaluateRadiance( down );
    const float3      base = dull.evaluateRadiance( down );
    SW_EXPECT_TRUE( lit._x + lit._y + lit._z > base._x + base._y + base._z );
    const float3 scaled = bright.evaluateRadiance( down * 7.0f );
    SW_EXPECT_NEAR( lit._y, scaled._y, 1.0e-5f );
}

/**
 * @brief [SkyTest] 대기 모드의 해는 씬의 주광(가장 밝은 활성 방향광)이다 — 해 쪽은 빛이 나아가는 방향의 반대이고, 방향광이 없으면 해 색이 0 이다. 구름 값은 컴포넌트에서 그대로 온다
 */
SW_TEST_CASE( SkyTest, FindSkyTakesTheSunFromTheDirectionalLight )
{
    GameObjectManager manager;
    GameObject*       pSkyObject = manager.createGameObject( hashed_string( "Sky" ) );
    SkyComponent*     pSky       = pSkyObject != nullptr ? pSkyObject->addComponent<SkyComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pSky );
    SkyGradient gradient;
    SW_REQUIRE_TRUE( SkyComponent::tryGetSky( manager, gradient ) );
    SW_EXPECT_NEAR( 0.0f, gradient._sunColor._x + gradient._sunColor._y + gradient._sunColor._z, 1.0e-7f ); // 방향광 없음

    GameObject*                pLightObject = manager.createGameObject( hashed_string( "Sun" ) );
    DirectionalLightComponent* pLight       = pLightObject != nullptr ? pLightObject->addComponent<DirectionalLightComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pLight );
    pLight->setColor( SRGBColor{ 1.0f, 0.5f, 0.25f } );
    SW_REQUIRE_TRUE( SkyComponent::tryGetSky( manager, gradient ) );
    const float3 travel = pLight->getLightDirection();
    SW_EXPECT_NEAR( -travel._x, gradient._toSunDirection._x, 1.0e-5f );
    SW_EXPECT_NEAR( -travel._y, gradient._toSunDirection._y, 1.0e-5f );
    SW_EXPECT_NEAR( -travel._z, gradient._toSunDirection._z, 1.0e-5f );
    SW_EXPECT_NEAR( 0.2140411f, gradient._sunColor._y, 1.0e-6f );   // 적은 sRGB 0.5 를 선형으로 푼 값(`LightComponent::getLinearColor`)
    SW_EXPECT_TRUE( gradient._clouds._mode == SkyCloudMode::None ); // 구름 기본은 끔
}

/** @brief [SkyTest] 볼륨 구름은 품질이 켠 때만 볼륨으로 남고 걸음 수 · 기록 비율을 받는다. 끄면 평면 구름이고, 평면 · 없음은 품질과 무관하다 */
SW_TEST_CASE( SkyTest, CloudQualityTurnsVolumetricIntoLayer )
{
    SkyCloudSettings config;
    config._bVolumetric        = true;
    config._viewStepCount      = 32;
    config._scatterOctaveCount = 4;
    config._historyWeight      = 0.9f;
    config._resolutionDivisor  = 2;

    SkyClouds clouds;
    clouds._mode = SkyCloudMode::Volumetric;
    clouds.applyQuality( config );
    SW_EXPECT_TRUE( clouds._mode == SkyCloudMode::Volumetric );
    SW_EXPECT_EQUAL( 32u, clouds._viewStepCount );
    SW_EXPECT_EQUAL( 2u, clouds._resolutionDivisor );
    SW_EXPECT_EQUAL( 4u, clouds._scatterOctaveCount );
    SW_EXPECT_NEAR( 0.9f, clouds._historyWeight, 1.0e-6f );

    config._bVolumetric = false;
    clouds.applyQuality( config );
    SW_EXPECT_TRUE( clouds._mode == SkyCloudMode::Layer );

    SkyClouds none;
    none.applyQuality( config );
    SW_EXPECT_TRUE( none._mode == SkyCloudMode::None );
}

/** @brief [SkyTest] 볼륨 구름이 해 말고 받는 빛 — 고른 하늘은 반구 몫 1/2 이고, 땅 빛은 구름이 덮은 몫만큼 줄고 배율을 따른다. 대기 모드의 낮은 바닥을 밝힐 땅 빛이 있고 해가 없으면 0 이다 */
SW_TEST_CASE( SkyTest, CloudLightingComesFromSkyAndGround )
{
    SkyGradient sky;
    sky._zenithColor       = float3{ 0.4f, 0.4f, 0.4f };
    sky._horizonColor      = float3{ 0.4f, 0.4f, 0.4f };
    sky._groundColor       = float3{ 0.2f, 0.2f, 0.2f };
    sky._horizonExponent   = 4.0f;
    sky._intensity         = 1.0f;
    sky._clouds._coverage  = 0.5f;
    sky._clouds._opacity   = 1.0f;
    SkyGradient::CloudLighting light = sky.computeCloudLighting();
    SW_EXPECT_NEAR( 0.2f, light._sky._y, 1.0e-5f );
    SW_EXPECT_NEAR( 0.05f, light._ground._y, 1.0e-5f );
    sky._clouds._groundLight = 2.0f;
    SW_EXPECT_NEAR( 0.1f, sky.computeCloudLighting()._ground._y, 1.0e-5f );

    sky._mode                     = SkyMode::Atmosphere;
    sky._atmosphere._sunIntensity = 20.0f;
    sky.setSun( float3{ 0.0f, -1.0f, 0.0f }, float3{ 1.0f, 1.0f, 1.0f } );
    sky.prepareAtmosphereTables();
    light = sky.computeCloudLighting();
    SW_EXPECT_TRUE( light._sky._z > light._sky._x ); // 파란 하늘
    SW_EXPECT_TRUE( light._ground._x > 0.0f );
    sky.setSun( float3{}, float3{} );
    SW_EXPECT_NEAR( 0.0f, sky.computeCloudLighting()._ground._x, 1.0e-6f );
}

/** @brief [SkyTest] 눈에서 해까지의 투과율은 해가 높으면 파랑이 조금 줄고, 낮으면 더 붉고, 행성에 가리면 0 이다 */
SW_TEST_CASE( SkyTest, SunTransmittanceReddensTowardTheHorizon )
{
    const SkyAtmosphere atmosphere;
    const float3        noon = atmosphere.computeSunTransmittance( float3{ 0.0f, 1.0f, 0.0f }, 0.0f );
    SW_EXPECT_TRUE( noon._x > noon._z && noon._z > 0.0f && noon._x < 1.0f );
    const float3 low{ 1.0f, 0.1f, 0.0f };
    const float3 dusk = atmosphere.computeSunTransmittance( low * ( 1.0f / low.getLength() ), 0.0f );
    SW_EXPECT_TRUE( dusk._z / dusk._x < noon._z / noon._x );
    const float3 below = atmosphere.computeSunTransmittance( float3{ 0.0f, -1.0f, 0.0f }, 0.0f );
    SW_EXPECT_NEAR( 0.0f, below._x + below._y + below._z, 1.0e-7f );
    // 구름 층 높이에서는 지나는 대기가 짧아 덜 붉다.
    const float3 duskHigh = atmosphere.computeSunTransmittance( low * ( 1.0f / low.getLength() ), 3.0f );
    SW_EXPECT_TRUE( duskHigh._z > dusk._z );
}

/** @brief [SkyTest] CPU 전달률 LUT 의 읽기는 같은 자리의 바로 적분과 맞는다 — LUT 매개화(Bruneton)와 그 역이 짝이다. 행성에 닿는 방향은 0 이다 */
SW_TEST_CASE( SkyTest, TransmittanceTableMatchesDirectIntegral )
{
    const SkyAtmosphere                         atmosphere;
    const shared_ptr<const SkyAtmosphereTables> pTables = atmosphere.createTables( float3{ 0.3f, 0.3f, 0.3f } );
    SW_REQUIRE_NOT_NULL( pTables.get() );
    const float32 arrCosZenith[] = { 1.0f, 0.5f, 0.1f, 0.02f };
    for ( const float32 cosZenith : arrCosZenith )
    {
        const float3 up{ MathUtil::sqrt( 1.0f - cosZenith * cosZenith ), cosZenith, 0.0f };
        const float3 direct = atmosphere.computeSunTransmittance( up, 2.0f );
        const float3 table  = pTables->sampleTransmittance( atmosphere._planetRadiusKm + 2.0f, cosZenith );
        SW_EXPECT_NEAR( direct._x, table._x, 1.0e-2f ); // 남는 차이는 LUT 쌍선형 보간뿐이다
        SW_EXPECT_NEAR( direct._z, table._z, 1.0e-2f );
    }
    const float3 blocked = pTables->sampleTransmittance( atmosphere._planetRadiusKm + 1.0f, -0.5f );
    SW_EXPECT_NEAR( 0.0f, blocked._x + blocked._y + blocked._z, 1.0e-7f );
    SW_EXPECT_TRUE( pTables->matches( atmosphere, float3{ 0.3f, 0.3f, 0.3f } ) );
    SW_EXPECT_FALSE( pTables->matches( atmosphere, float3{ 0.5f, 0.3f, 0.3f } ) );
}

/** @brief [SkyTest] 다중 산란은 해 질 녘 하늘을 단일 산란보다 밝힌다(Hillaire 2020 이 다중 산란을 넣은 까닭) — Ψ 를 0 으로 둔 LUT 와 견준다 */
SW_TEST_CASE( SkyTest, MultiScatteringBrightensTheSunsetSky )
{
    const float3      low{ 1.0f, 0.05f, 0.0f };
    const float3      toSun = low * ( 1.0f / low.getLength() );
    const SkyGradient sky   = AtmosphereTestUtil::makeAtmosphere( toSun, 0.3f );
    SW_REQUIRE_NOT_NULL( sky._pAtmosphereTables.get() );
    SkyAtmosphereTables singleOnly = *sky._pAtmosphereTables;
    for ( float3& texel : singleOnly._listMultiScattering )
    {
        texel = float3{};
    }
    const float3 arrDirection[] = {
        float3{ 0.0f, 1.0f, 0.0f},
        float3{-0.9f, 0.3f, 0.3f}
        * ( 1.0f / float3{-0.9f, 0.3f, 0.3f}
                                                   .getLength() )
    };
    for ( const float3& direction : arrDirection )
    {
        const float3 multiple = sky._atmosphere.evaluateScattering( direction, toSun, sky._groundColor, *sky._pAtmosphereTables );
        const float3 single   = sky._atmosphere.evaluateScattering( direction, toSun, sky._groundColor, singleOnly );
        SW_EXPECT_TRUE( multiple._x + multiple._y + multiple._z > ( single._x + single._y + single._z ) * 1.05f );
    }
}

/** @brief [SkyTest] 대기 값을 바꾼 뒤 LUT 를 다시 준비하면 새 LUT 이고, 같은 값이면 지난 LUT 를 그대로 쓴다 */
SW_TEST_CASE( SkyTest, PrepareAtmosphereTablesRebuildsOnlyOnChange )
{
    SkyGradient                                 sky    = AtmosphereTestUtil::makeAtmosphere( float3{ 0.0f, 1.0f, 0.0f }, 0.3f );
    const shared_ptr<const SkyAtmosphereTables> pFirst = sky._pAtmosphereTables;
    sky.prepareAtmosphereTables();
    SW_EXPECT_TRUE( sky._pAtmosphereTables == pFirst );
    sky._atmosphere._mieScale = 2.0f;
    sky.prepareAtmosphereTables();
    SW_EXPECT_TRUE( sky._pAtmosphereTables != pFirst );
    SW_EXPECT_TRUE( sky._pAtmosphereTables->matches( sky._atmosphere, sky._groundColor ) );
}

/** @brief [SkyTest] HDRI 모드의 CPU 식은 SH9 계수를 세기 · 회전과 함께 평가하고, 음수 링잉은 0 으로 자른다 */
SW_TEST_CASE( SkyTest, HdriEvaluatesAmbientWithRotation )
{
    SkyGradient sky;
    sky._mode      = SkyMode::Hdri;
    sky._intensity = 2.0f;

    // 한 색 하늘 — 어느 방향이든 그 색 × 세기다.
    sky._hdriAmbient = SH9ColorTestAccess::makeConstant( float3{ 0.25f, 0.5f, 1.0f } );
    const float3 up  = sky.evaluateRadiance( float3{ 0.0f, 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.5f, up._x, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, up._y, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, up._z, 1.0e-4f );

    // +Z 쪽에서 오는 빛 — 돌리지 않으면 +Z 가 -Z 보다 밝다. 하늘을 Y 축으로 반 바퀴 돌리면 뒤바뀐다.
    sky._intensity            = 1.0f;
    sky._hdriAmbient          = SH9ColorTestAccess::makeDirectional( float3{ 0.0f, 0.0f, 1.0f }, float3{ 1.0f, 1.0f, 1.0f } );
    const float32 frontBefore = sky.evaluateRadiance( float3{ 0.0f, 0.0f, 1.0f } )._x;
    const float32 backBefore  = sky.evaluateRadiance( float3{ 0.0f, 0.0f, -1.0f } )._x;
    SW_EXPECT_TRUE( frontBefore > backBefore );
    sky._hdriRotation = MathUtil::kPi;
    SW_EXPECT_NEAR( frontBefore, sky.evaluateRadiance( float3{ 0.0f, 0.0f, -1.0f } )._x, 1.0e-4f );
    SW_EXPECT_NEAR( backBefore, sky.evaluateRadiance( float3{ 0.0f, 0.0f, 1.0f } )._x, 1.0e-4f );
    SW_EXPECT_TRUE( backBefore >= 0.0f );
}

/** @brief [SkyTest] 컴포넌트는 HDRI 모드에서만 텍스처 · 원본 경로와 계수를 값으로 넘긴다 */
SW_TEST_CASE( SkyTest, ComponentPassesHdriOnlyInHdriMode )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sky" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkyComponent* pSky = pObject->addComponent<SkyComponent>();
    SW_REQUIRE_NOT_NULL( pSky );
    pSky->setHdriTexture( "engine/textures/sky/moonless_golf.dds" );
    pSky->setHdriRadianceMap( "engine/prefabs/sky/moonless_golf.radiancemap" );
    pSky->setHdriAmbient( SH9ColorTestAccess::makeConstant( float3{ 1.0f, 1.0f, 1.0f } ) );
    SW_EXPECT_TRUE( SkyComponentTestAccess::makeGradient( *pSky )._hdriTexture.empty() );
    SW_EXPECT_TRUE( SkyComponentTestAccess::makeGradient( *pSky )._hdriRadianceMap.empty() );

    pSky->setMode( SkyMode::Hdri );
    const SkyGradient gradient = SkyComponentTestAccess::makeGradient( *pSky );
    SW_EXPECT_TRUE( gradient._hdriTexture == hashed_string( "engine/textures/sky/moonless_golf.dds" ) );
    SW_EXPECT_TRUE( gradient._hdriRadianceMap == hashed_string( "engine/prefabs/sky/moonless_golf.radiancemap" ) );
    SW_EXPECT_NEAR( 1.0f, gradient.evaluateRadiance( float3{ 0.0f, 1.0f, 0.0f } )._x, 1.0e-4f );
}

/** @brief [SkyTest] 하늘빛을 정하는 값은 하나만 달라도 다른 하늘이고, 구름과 출처만 다르면 같은 하늘이다 — 스카이 라이트가 다시 거를지 이것으로 정한다 */
SW_TEST_CASE( SkyTest, SameRadianceComparesEveryRadianceField )
{
    const SkyGradient base = AtmosphereTestUtil::makeAtmosphere( float3{ 0.0f, 1.0f, 0.0f }, 0.3f );
    SW_EXPECT_TRUE( base.hasSameRadiance( base ) );

    SkyGradient same       = base;
    same._clouds._mode     = SkyCloudMode::Volumetric;
    same._clouds._coverage = 0.9f;
    same._sourceID         = 77;
    SW_EXPECT_TRUE( base.hasSameRadiance( same ) );

    using Change             = void ( * )( SkyGradient& );
    const Change arrChange[] = {
        []( SkyGradient& sky )
    { sky._zenithColor._x += 0.1f; },
        []( SkyGradient& sky )
    { sky._horizonColor._y += 0.1f; },
        []( SkyGradient& sky )
    { sky._groundColor._z += 0.1f; },
        []( SkyGradient& sky )
    { sky._intensity += 0.1f; },
        []( SkyGradient& sky )
    { sky._horizonExponent += 0.1f; },
        []( SkyGradient& sky )
    { sky._mode = SkyMode::Gradient; },
        []( SkyGradient& sky )
    { sky._atmosphere._rayleighScale += 0.1f; },
        []( SkyGradient& sky )
    { sky._atmosphere._mieScale += 0.1f; },
        []( SkyGradient& sky )
    { sky._atmosphere._mieAnisotropy += 0.1f; },
        []( SkyGradient& sky )
    { sky._atmosphere._sunIntensity += 0.1f; },
        []( SkyGradient& sky )
    { sky._atmosphere._planetRadiusKm += 1.0f; },
        []( SkyGradient& sky )
    { sky._atmosphere._atmosphereHeightKm += 1.0f; },
        []( SkyGradient& sky )
    { sky._atmosphere._observerAltitudeKm += 0.1f; },
        []( SkyGradient& sky )
    { sky._atmosphere._sunDiscAngle += Radians::fromRadians( 0.01f ); },
        []( SkyGradient& sky )
    { sky.setSun( float3{ -1.0f, -1.0f, 0.0f }, sky._sunColor ); },
        []( SkyGradient& sky )
    { sky._sunColor._x += 0.1f; },
        []( SkyGradient& sky )
    { sky._hdriTexture = hashed_string( "engine/textures/sky/moonless_golf.dds" ); },
        []( SkyGradient& sky )
    { sky._hdriRotation += 0.1f; },
        []( SkyGradient& sky )
    { sky._hdriRadianceMap = hashed_string( "engine/prefabs/sky/moonless_golf.radiancemap" ); },
        []( SkyGradient& sky )
    { sky._hdriAmbient._arrCoefficient[SH9Color::kCoefficientCount - 1u] += 0.1f; },
    };
    uint32 missedChangeCount = 0;
    for ( const Change change : arrChange )
    {
        SkyGradient changed = base;
        change( changed );
        missedChangeCount += base.hasSameRadiance( changed ) ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 0u, missedChangeCount );
}

/** @brief [SkyTest] 찾은 하늘은 그 컴포넌트의 번호를 출처로 싣는다 — 하늘을 갈아 끼우면 출처가 달라진다 */
SW_TEST_CASE( SkyTest, FindSkyCarriesTheComponentAsSource )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Sky" ) );
    SkyComponent*     pSky    = pObject != nullptr ? pObject->addComponent<SkyComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pSky );
    SkyGradient gradient;
    SW_REQUIRE_TRUE( SkyComponent::tryGetSky( manager, gradient ) );
    SW_EXPECT_EQUAL( pSky->getComponentID(), gradient._sourceID );
    SW_EXPECT_TRUE( gradient._sourceID != 0 );
}

/** @brief [SkyTest] 하늘은 씬에 하나다 — 켜진 하늘이 둘이면 오류로 찾지 않는다(등록 순서로 첫 것을 고르지 않는다) */
SW_TEST_CASE( SkyTest, SecondActiveSkyIsAnError )
{
    SW_EXPECT_LOG( "ComponentRegistry.DuplicateUnique" );
    GameObjectManager manager;
    SkyComponent*     pFirst  = manager.createGameObject( hashed_string( "SkyA" ) )->addComponent<SkyComponent>();
    SkyComponent*     pSecond = manager.createGameObject( hashed_string( "SkyB" ) )->addComponent<SkyComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    pSecond->setActive( false );
    SkyGradient gradient;
    SW_REQUIRE_TRUE( SkyComponent::tryGetSky( manager, gradient ) );
    SW_EXPECT_EQUAL( pFirst->getComponentID(), gradient._sourceID );

    pSecond->setActive( true );
    SW_EXPECT_FALSE( SkyComponent::tryGetSky( manager, gradient ) );
    SW_EXPECT_NEAR( 0.0f, gradient._intensity, 1.0e-6f );
}

SW_TEST_FILE_END()
