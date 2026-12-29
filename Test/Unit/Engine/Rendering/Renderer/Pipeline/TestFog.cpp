#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Environment/Fog/FogComponent.h"
#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Environment/Water/WaterBodyComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFog )

// 안개 — 높이 · 거리 지수 안개의 광학 두께 식(셰이더 fog.hlsl · fog_common.hlsli 가 같은 식)과 컴포넌트 찾기 · 물속 덮어쓰기.

using namespace sw;

namespace
{
    /** @struct FogSettingsTestAccess @brief `FogSettings` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FogSettingsTestAccess
    {
        static constexpr const utf8* kComputeOpticalDepth = "computeOpticalDepth";

        static float32 computeOpticalDepth( const FogSettings& self, const float3& eye, const float3& point ) { return test::ReflectedMethod<float32( const float3&, const float3& )>::call( self, kComputeOpticalDepth, eye, point ); }
    };

    /** @struct FrameFogTestAccess @brief `FrameFog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FrameFogTestAccess
    {
        static constexpr const utf8* kNeedsVolume = "needsVolume";

        static bool needsVolume( const FrameFog& self ) { return test::ReflectedMethod<bool()>::call( self, kNeedsVolume ); }
    };

    struct FogTestUtil
    {
        /// 시선 위 광학 두께를 잘게 나눈 합으로 구합니다(식의 닫힌 형태를 확인하는 기준값).
        static float32 integrateNumerically( const FogSettings& fog, const float3& eye, const float3& point )
        {
            constexpr uint32 kStepCount = 20000;
            const float3     delta      = point - eye;
            const float32    length     = delta.getLength();
            const float32    stepLength = length / static_cast<float32>( kStepCount );
            float32          sum{ 0.0f };
            for ( uint32 step = 0; step < kStepCount; ++step )
            {
                const float32 distance = ( static_cast<float32>( step ) + 0.5f ) * stepLength;
                const float3  position = eye + delta * ( distance / length );
                if ( distance < fog._startDistance )
                    continue;
                sum += fog._density * MathUtil::exp( -fog._heightFalloff * ( position._y - fog._baseHeight ) ) * stepLength;
            }
            return sum;
        }
    };
} // namespace

/**
 * @brief [FogTest] 균일 안개(높이 감쇠 0)의 광학 두께는 밀도 × 길이 하나이고, 불투명도는 1 - exp(-두께)에서 최대 불투명도로 잘린다
 */
SW_TEST_CASE( FogTest, UniformFogOpticalDepthIsDensityTimesLength )
{
    FogSettings fog;
    fog._density       = 0.05f;
    fog._heightFalloff = 0.0f;
    fog._maxOpacity    = 0.8f;
    const float3 eye{ 0.0f, 2.0f, 0.0f };
    const float3 point{ 6.0f, 2.0f, 8.0f }; // 길이 10 - 불투명도(약 0.39)가 최대 불투명도 0.8 아래라 잘리지 않는다
    SW_EXPECT_NEAR( 0.05f * 10.0f, FogSettingsTestAccess::computeOpticalDepth( fog, eye, point ), 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f - MathUtil::exp( -0.5f ), fog.computeOpacity( eye, point ), 1.0e-4f );
    // 아주 먼 점은 최대 불투명도에서 멈춘다.
    SW_EXPECT_NEAR( 0.8f, fog.computeOpacity( eye, float3{ 0.0f, 2.0f, 5000.0f } ), 1.0e-6f );
    // 눈과 같은 점은 두께가 없다.
    SW_EXPECT_NEAR( 0.0f, FogSettingsTestAccess::computeOpticalDepth( fog, eye, eye ), 1.0e-7f );
}

/**
 * @brief [FogTest] 높이 안개의 닫힌 형태는 잘게 나눈 합과 같다 — 오르막 · 내리막 · 수평(지수가 0 에 가까운 갈래)과 시작 거리
 */
SW_TEST_CASE( FogTest, HeightFogClosedFormMatchesNumericIntegration )
{
    FogSettings fog;
    fog._density       = 0.08f;
    fog._heightFalloff = 0.15f;
    fog._baseHeight    = 1.0f;
    fog._startDistance = 3.0f;
    const float3 eye{ 0.0f, 4.0f, 0.0f };
    const float3 arrPoint[] = {
        float3{20.0f,  25.0f,  5.0f}, // 오르막
        float3{15.0f,  -6.0f, 10.0f}, // 내리막
        float3{40.0f,   4.0f, 30.0f}, // 수평 — 지수 인자가 0
        float3{30.0f, 4.001f,  0.0f}, // 거의 수평 — 테일러 갈래
    };
    for ( const float3& point : arrPoint )
    {
        const float32 expected = FogTestUtil::integrateNumerically( fog, eye, point );
        SW_EXPECT_NEAR( expected, FogSettingsTestAccess::computeOpticalDepth( fog, eye, point ), expected * 2.0e-3f + 1.0e-5f );
    }
    // 시작 거리 안쪽의 점은 안개가 없다.
    SW_EXPECT_NEAR( 0.0f, FogSettingsTestAccess::computeOpticalDepth( fog, eye, float3{ 1.0f, 4.0f, 1.0f } ), 1.0e-7f );
}

/**
 * @brief [FogTest] 안개 아래로 아주 가파르게 내려가는 시선도 유한한 값을 낸다(지수가 넘치지 않는다) — 불투명도는 0..1 안이다
 */
SW_TEST_CASE( FogTest, SteepDescentStaysFinite )
{
    FogSettings fog;
    fog._density       = 0.02f;
    fog._heightFalloff = 0.5f;
    fog._baseHeight    = 0.0f;
    const float3  eye{ 0.0f, 1000.0f, 0.0f };
    const float32 depth   = FogSettingsTestAccess::computeOpticalDepth( fog, eye, float3{ 0.0f, -5000.0f, 0.0f } );
    const float32 opacity = fog.computeOpacity( eye, float3{ 0.0f, -5000.0f, 0.0f } );
    SW_EXPECT_TRUE( depth >= 0.0f );
    SW_EXPECT_TRUE( 0.0f <= opacity && opacity <= 1.0f );
    SW_EXPECT_TRUE( depth == depth ); // NaN 이 아니다
}

/**
 * @brief [FogTest] 방향광 산란 가중치는 해를 바라볼 때 1 이고, 지수가 클수록 해 둘레만 남으며, 반대편은 0 이다
 */
SW_TEST_CASE( FogTest, InscatterWeightPeaksTowardTheSun )
{
    FogSettings fog;
    fog._inscatterExponent = 8.0f;
    const float3 toSun{ 0.0f, 0.6f, 0.8f };
    SW_EXPECT_NEAR( 1.0f, fog.computeInscatterWeight( toSun, toSun ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, fog.computeInscatterWeight( float3{ 0.0f, -0.6f, -0.8f }, toSun ), 1.0e-6f );
    const float32 wideWeight = fog.computeInscatterWeight( float3{ 0.0f, 0.5f, 0.866025f }, toSun );
    fog._inscatterExponent   = 32.0f;
    SW_EXPECT_TRUE( fog.computeInscatterWeight( float3{ 0.0f, 0.5f, 0.866025f }, toSun ) < wideWeight );
}

/**
 * @brief [FogTest] 컴포넌트가 없으면 안개가 없고, 있으면 속성이 값이 되며, 카메라가 물속이면 물의 안개(균일, 볼륨 없음)가 컴포넌트의 값을 덮는다
 */
SW_TEST_CASE( FogTest, ComponentAndUnderwaterOverride )
{
    GameObjectManager manager;
    FogSettings       settings;
    SW_EXPECT_FALSE( FogComponent::tryGetFog( manager, float3{ 0.0f, 5.0f, 0.0f }, settings ) );

    GameObject* pFogObject = manager.createGameObject( hashed_string( "Fog" ) );
    SW_REQUIRE_NOT_NULL( pFogObject );
    FogComponent* pFog = pFogObject->addComponent<FogComponent>();
    SW_REQUIRE_NOT_NULL( pFog );
    pFog->setDensity( 0.07f );
    pFog->setHeightFalloff( 0.3f );
    pFog->setVolumetric( true );
    SW_REQUIRE_TRUE( FogComponent::tryGetFog( manager, float3{ 0.0f, 5.0f, 0.0f }, settings ) );
    SW_EXPECT_NEAR( 0.07f, settings._density, 1.0e-6f );
    SW_EXPECT_NEAR( 0.3f, settings._heightFalloff, 1.0e-6f );
    SW_EXPECT_TRUE( settings._bVolumetric );
    SW_EXPECT_FALSE( settings._bUnderwater );

    // 호수 하나 — 수면 높이 3. 눈이 수면 아래면 물의 안개다.
    GameObject* pLakeObject = manager.createGameObject( hashed_string( "Lake" ) );
    SW_REQUIRE_NOT_NULL( pLakeObject );
    WaterBodyComponent* pWater = pLakeObject->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setLocalPosition( float3{ 0.0f, 3.0f, 0.0f } );
    pWater->setSize( float2{ 40.0f, 40.0f } );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    WaterBodyComponentTestAccess::rebuildSurface( *pWater );
    SW_REQUIRE_TRUE( FogComponent::tryGetFog( manager, float3{ 1.0f, 0.0f, 1.0f }, settings ) );
    SW_EXPECT_TRUE( settings._bUnderwater );
    SW_EXPECT_NEAR( 0.0f, settings._heightFalloff, 1.0e-7f ); // 균일
    SW_EXPECT_FALSE( settings._bVolumetric );                 // 물속은 볼륨이 없다
    // 수면 위는 컴포넌트의 값이다.
    SW_REQUIRE_TRUE( FogComponent::tryGetFog( manager, float3{ 1.0f, 10.0f, 1.0f }, settings ) );
    SW_EXPECT_FALSE( settings._bUnderwater );
    SW_EXPECT_NEAR( 0.07f, settings._density, 1.0e-6f );
}

/**
 * @brief [FogTest] 안개 패스의 표 줄 — 장면 깊이만 읽는 계약이고, 블렌드(프리멀티플라이)로 색 위에 그리며, 파이프라인 XML 에 쓸 수 있다
 */
SW_TEST_CASE( FogTest, PassTypeRowDeclaresDepthOnlyBlendedDraw )
{
    const RenderPassTypeInfo& info = RenderPassTypeInfo::find( "Fog" );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Fog" ).isPipelinePass() );
    SW_EXPECT_TRUE( info.getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_FALSE( info.isGenericFullscreen() ); // 전용 실행 — 일반 길의 복사 · 지우기를 타면 장면이 지워진다
    SW_EXPECT_TRUE( info.getInputContract().hasRole( EngineTextureRole::SceneDepth ) );
    SW_EXPECT_TRUE( info.getInputContract().hasRole( EngineTextureRole::FogVolume ) );
    SW_EXPECT_FALSE( info.getInputContract().hasRole( EngineTextureRole::SourceColor ) ); // 색을 읽지 않는다 — 읽으면서 쓰는 첨부가 없다
    // froxel 패스 둘은 뷰 패스다 — 뷰의 그림자 패스 뒤에 돌아야 그림자 맵을 읽는다(에뮬 백엔드 컴퓨트는 깊이 텍스처를 못 읽어 픽셀 패스다).
    for ( const hashed_string type : std::initializer_list<hashed_string>{ "VolumetricFog", "VolumetricFogIntegrate" } )
    {
        SW_EXPECT_TRUE( RenderPassTypeInfo::find( type ).isViewPass() );
        SW_EXPECT_FALSE( RenderPassTypeInfo::find( type ).isFramePass() );
        SW_EXPECT_FALSE( RenderPassTypeInfo::find( type ).isComputePass() );
        SW_EXPECT_TRUE( RenderPassTypeInfo::find( type ).shouldCullWhenUnconsumed() ); // 볼륨 안개가 없는 뷰는 출력 · 기록이 없다
    }
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "VolumetricFog" ).getInputContract().hasRole( EngineTextureRole::ShadowMap ) );
    // 표면과 같은 `Shadow::sampleAtWorld` 를 부르므로 모멘트 맵도 계약에 있어야 한다.
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "VolumetricFog" ).getInputContract().hasRole( EngineTextureRole::ShadowMoment ) );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "VolumetricFog" ).getDefaultHistoryRole() == EngineTextureRole::GBufferAlbedo );
}

/**
 * @brief [FogTest] froxel 패스 상수 — 기록을 못 읽는 프레임(처음 · 컷)은 기록 비율이 0 이고, 안개가 그림자를 끄면 그림자 표본 수가 0 이다
 */
SW_TEST_CASE( FogTest, VolumeTemporalParamsFollowHistoryAndShadows )
{
    VolumetricFogSettings config{};
    config._historyWeight     = 0.9f;
    config._bVolumetric       = true;
    config._shadowSampleCount = 2;
    FogSettings settings{};
    settings._bVolumetric = true;
    FrameFog fog;
    fog.applyFrameFog( true, settings );
    fog.prepareVolumetricFog( true, true, config );
    SW_EXPECT_TRUE( fog.getVolumeState() == FogVolumeState::Active );
    SW_EXPECT_NEAR( fog.makeTemporalParams( true )._x, 0.9f, 1e-6f );
    SW_EXPECT_NEAR( fog.makeTemporalParams( false )._x, 0.0f, 1e-6f ); // 컷 · 처음 — 이번 표본만
    SW_EXPECT_NEAR( fog.makeTemporalParams( true )._y, 2.0f, 1e-6f );
    settings._bVolumetricShadows = false;
    fog.applyFrameFog( true, settings );
    fog.prepareVolumetricFog( true, true, config );
    SW_EXPECT_NEAR( fog.makeTemporalParams( true )._y, 0.0f, 1e-6f );
    // 파이프라인이 준비되지 않은 프레임은 오류를 한 번 남기고 평범한 안개로 그린다(이 케이스가 일부러 밟는 길이다).
    SW_EXPECT_LOG( "FrameFog.VolumetricFogPass" );
    fog.prepareVolumetricFog( true, false, config );
    SW_EXPECT_TRUE( fog.getVolumeState() == FogVolumeState::MissingPipeline );
}

/**
 * @brief [FogTest] 엔진 설정이 볼륨 안개를 끈 층(모바일)은 froxel 패스가 없는 파이프라인이어도 오류 없이 꺼짐(`Disabled`)이다
 */
SW_TEST_CASE( FogTest, VolumeOffInConfigIsDisabledWithoutError )
{
    VolumetricFogSettings config{};
    config._bVolumetric = false;
    FogSettings settings{};
    settings._bVolumetric = true;
    FrameFog fog;
    fog.applyFrameFog( true, settings );
    fog.prepareVolumetricFog( true, false, config ); // 파이프라인이 없어도 오류 로그(FrameFog.VolumetricFogPass)를 남기지 않는다
    SW_EXPECT_TRUE( fog.getVolumeState() == FogVolumeState::Disabled );
    SW_EXPECT_TRUE( FrameFogTestAccess::needsVolume( fog ) ); // 안개 쪽 요구는 그대로이고 끈 것은 설정 층이다
}

/**
 * @brief [FogTest] 안개 진단 상수는 볼륨이 켜진 뷰에서만 진단 보기를 싣고, 단면 번호는 froxel 조각 범위로 묶인다 — 꺼진 뷰가 없는 볼륨을 읽지 않는다
 */
SW_TEST_CASE( FogTest, DebugParamsNeedTheVolume )
{
    RenderDiagnosticsPolicy policy{};
    policy._fogDebugView       = FogDebugView::Compare;
    policy._fogDebugSlice      = 99;
    const float4 withVolume    = FrameFog::makeDebugParams( true, policy );
    const float4 withoutVolume = FrameFog::makeDebugParams( false, policy );
    SW_EXPECT_NEAR( static_cast<float32>( FogDebugView::Compare ), withVolume._x, 1.0e-6f );
    SW_EXPECT_NEAR( static_cast<float32>( SW_FOG_VOLUME_DIM_Z - 1u ), withVolume._y, 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, withVolume._z, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, withoutVolume._x, 1.0e-6f );
}

/**
 * @brief [FogTest] 주 렌더러가 올린 볼륨 상태를 게임 스레드가 그대로 읽는다(에디터 창 · 감시 값 `Render.FogVolumeState` 의 원천)
 */
SW_TEST_CASE( FogTest, MainVolumeStateIsPublished )
{
    const FogVolumeState previous = FrameFog::getLastMainVolumeState();
    FrameFog::publishMainVolumeState( FogVolumeState::MissingPipeline );
    SW_EXPECT_TRUE( FrameFog::getLastMainVolumeState() == FogVolumeState::MissingPipeline );
    FrameFog::publishMainVolumeState( previous );
}

/** @brief [FogTest] 안개 컴포넌트는 씬에 하나다 — 켜진 것이 둘이면 오류로 쓰지 않는다(등록 순서로 첫 것을 고르지 않는다) */
SW_TEST_CASE( FogTest, SecondActiveFogIsAnError )
{
    SW_EXPECT_LOG( "ComponentRegistry.DuplicateUnique" );
    GameObjectManager manager;
    FogComponent*     pFirst  = manager.createGameObject( hashed_string( "FogA" ) )->addComponent<FogComponent>();
    FogComponent*     pSecond = manager.createGameObject( hashed_string( "FogB" ) )->addComponent<FogComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    pFirst->setDensity( 0.07f );
    pSecond->setActive( false );
    FogSettings settings;
    SW_REQUIRE_TRUE( FogComponent::tryGetFog( manager, float3{ 0.0f, 5.0f, 0.0f }, settings ) );
    SW_EXPECT_NEAR( 0.07f, settings._density, 1.0e-6f );

    pSecond->setActive( true );
    SW_EXPECT_FALSE( FogComponent::tryGetFog( manager, float3{ 0.0f, 5.0f, 0.0f }, settings ) );
}

SW_TEST_FILE_END()
