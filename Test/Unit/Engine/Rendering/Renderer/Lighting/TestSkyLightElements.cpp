#include "pch.h"

#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Environment/Sky/SkyLightCache.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/World/Scene/Scene.h"

#include "shared/lighting/reflection_filter_math.hlsli"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/ShaderTestReflection.h"
#include "Unit/Engine/Rendering/Renderer/Lighting/LightProbeElementBuilderTestAccess.h"

SW_TEST_FILE_BEGIN( TestSkyLightElements )

// SkyLightElementsTest — 스카이 라이트가 프로브 버퍼(t13)에 놓이는 자리와 다시 올리는 때(CPU 쪽). 셰이더 lighting.hlsli SkyLight 가 같은 배치를 읽는다:
// 첫 원소부터 텍셀(단계 → 행 → 열), 그 뒤에 거르기 컴퓨트(reflection_filter.hlsl)가 읽는 원본 밉 사슬. SH9 는 버퍼가 아니라 `getSkyLight` 의 상수다. 디바이스 없음(nogpu).

using namespace sw;

namespace
{
    struct SkyLightElementsTestUtil
    {
        static constexpr uint32 kResolution = 4;
        static constexpr uint32 kLevelCount = 2;
        static constexpr uint32 kTexelCount = kResolution * kResolution * kLevelCount;
        static constexpr uint32 kSourceTexelCount = 16 + 4 + 1; ///< 원본 밉 셋(4 · 2 · 1)

        /** @brief 묶음을 올리고 라이트 버퍼를 갱신합니다(라이트 없음). */
        static void upload( test::FakeRHIDevice& device, GPULightBuffer& lightBuffer, const shared_ptr<const LightProbeElements>& pElements )
        {
            const vector<GPULight> listEmpty;
            lightBuffer.populate( listEmpty, listEmpty, listEmpty, pElements, false );
            const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
            lightBuffer.update( phase, {}, LightGridProducer::None, 0u );
        }

        /** @brief reflection_filter.hlsl 의 선언(t0 일 · u0 프로브 버퍼)으로 푼 파이프라인입니다. */
        static ComputePipeline makeFilterPipeline()
        {
            ShaderReflectionData reflection{};
            test::ShaderTestReflection::addResource( reflection, "g_ReflectionFilterJobs", ShaderBindingType::StructuredBuffer, 0, 0, 1 );
            test::ShaderTestReflection::addResource( reflection, "g_ReflectionFilterRW", ShaderBindingType::RwStructuredBuffer, 0, 0, 1 );
            vector<pair<ShaderStage, const ShaderReflectionData*>> listStage;
            listStage.push_back( { ShaderStage::Compute, &reflection } );
            ComputePipeline pipeline{};
            pipeline._pso = RHIPipelineStateHandle{ 40 };
            SW_EXPECT_TRUE( ComputeShaderBindings::tryResolve( ShaderBindingLayout::make( listStage ), ComputeShaderParameterTable::ofType<ReflectionFilterShader>(), "reflection_filter.hlsl", pipeline._bindings ) );
            return pipeline;
        }

        /** @brief 스카이 라이트 하나만 든 묶음입니다. */
        static shared_ptr<const LightProbeElements> makeElements( const SkyLightData& skyLight )
        {
            LightProbeElementBuilder builder;
            builder.begin();
            builder.appendSkyLight( skyLight );
            builder.finish();
            return builder.getElements();
        }

        /** @brief 위가 @p zenith 밝기인 하늘을 거른 스카이 라이트입니다(번호 @p revision). */
        static SkyLightData makeSkyLight( float32 zenith, uint32 revision )
        {
            SkyGradient sky;
            sky._zenithColor  = float3{ zenith, zenith, zenith };
            sky._horizonColor = float3{ 0.5f, 0.5f, 0.5f };
            sky._intensity    = 1.0f;
            SkyLightSettings config;
            config._resolution            = kResolution;
            config._levelCount            = kLevelCount;
            config._filterSampleCount     = 4;
            config._filterMipCount        = 3;
            config._captureIntervalFrames = 1;
            SkyLightData data;
            SW_EXPECT_TRUE( SkyLightData::make( sky, nullptr, config, data ) );
            data._revision = revision;
            return data;
        }
    };
    using Util = SkyLightElementsTestUtil;
} // namespace

/** @brief [SkyLightElementsTest] 스카이 라이트 텍셀은 앞선 원소 뒤에 붙고, 자리(한 변 · 단계 수 · 첫 원소)와 SH9 는 엔진 상수 모양으로 나온다 */
SW_TEST_CASE( SkyLightElementsTest, TexelsFollowTheEarlierElementsAndAmbientIsConstant )
{
    const SkyLightData       skyLight = Util::makeSkyLight( 1.0f, 1 );
    LightProbeElementBuilder builder;
    builder.begin();
    const LightProbeElementBuilder::RealtimeSlot volume = builder.appendRealtimeVolume( 2 ); // 앞선 원소 — 프로브 둘(SH9 float4 열넷 + 모먼트)
    builder.appendSkyLight( skyLight );
    builder.finish();

    const uint32 firstElement = LightProbeElementBuilderTestAccess::computeRealtimeElementCount( 2 );
    SW_EXPECT_EQUAL( 0u, volume._probeBase );
    SW_EXPECT_EQUAL( 2u * shaderslot::kLightProbeFloat4Count, volume._visibilityBase ); // 모먼트는 SH9 원소 바로 뒤
    SW_EXPECT_NEAR( static_cast<float32>( Util::kResolution ), builder.getSkyLight()._location._x, 0.0f );
    SW_EXPECT_NEAR( static_cast<float32>( Util::kLevelCount ), builder.getSkyLight()._location._y, 0.0f );
    SW_EXPECT_NEAR( static_cast<float32>( firstElement ), builder.getSkyLight()._location._z, 0.0f );

    const shared_ptr<const LightProbeElements> pListElement = builder.getElements();
    SW_REQUIRE_NOT_NULL( pListElement );
    SW_REQUIRE_EQUAL( static_cast<size_t>( firstElement + Util::kTexelCount + Util::kSourceTexelCount ), pListElement->_listElement.size() );
    // 텍셀은 데이터의 차례 그대로다(단계 → 행 → 열).
    const uint32  lastTexel = Util::kTexelCount - 1u;
    const float3& first     = skyLight._reflection._listTexel[0];
    const float3& last      = skyLight._reflection._listTexel[lastTexel];
    SW_EXPECT_NEAR( first._x, pListElement->_listElement[firstElement]._x, 0.0f );
    SW_EXPECT_NEAR( last._z, pListElement->_listElement[firstElement + lastTexel]._z, 0.0f );
    SW_EXPECT_NEAR( 0.0f, last._z, 0.0f ); // 거친 단계는 GPU 가 채운다
    // SH9 는 셰이더가 읽는 조도 / π 원소(`SH9Color::makeGPUElement`)가 상수로 나온다.
    float4 arrAmbient[SH9Color::kGPUFloat4Count];
    skyLight._ambient.makeGPUElement( arrAmbient );
    for ( uint32 element = 0; element < SH9Color::kGPUFloat4Count; ++element )
    {
        const float4& constantElement = builder.getSkyLight()._arrAmbient[element];
        SW_EXPECT_NEAR( arrAmbient[element]._x, constantElement._x, 0.0f );
        SW_EXPECT_NEAR( arrAmbient[element]._w, constantElement._w, 0.0f );
    }
}

/**
 * @brief [SkyLightElementsTest] 실시간 볼륨은 SH9 원소 뒤에 가시성 모먼트 묶음을 잡고, 그 묶음을 프로브 원소 수의 배수로 올려 다음 볼륨의 프로브 번호가 정수로 남는다
 * @details 묶음은 0 으로 채운다 — 거리² 0 은 "모름" 이라 갱신 컴퓨트가 쓰기 전에는 소비 셰이더가 가리지 않는다.
 */
SW_TEST_CASE( SkyLightElementsTest, RealtimeVolumeReservesVisibilityMomentsAfterSH9 )
{
    LightProbeElementBuilder builder;
    builder.begin();
    const LightProbeElementBuilder::RealtimeSlot first  = builder.appendRealtimeVolume( 3 );
    const LightProbeElementBuilder::RealtimeSlot second = builder.appendRealtimeVolume( 1 );
    builder.finish();

    const uint32 firstCount = LightProbeElementBuilderTestAccess::computeRealtimeElementCount( 3 );
    SW_EXPECT_EQUAL( 0u, firstCount % shaderslot::kLightProbeFloat4Count );
    SW_EXPECT_TRUE( firstCount >= 3u * ( shaderslot::kLightProbeFloat4Count + shaderslot::kProbeVisibilityFloat4Count ) );
    SW_EXPECT_EQUAL( 3u * shaderslot::kLightProbeFloat4Count, first._visibilityBase );
    SW_EXPECT_EQUAL( firstCount / shaderslot::kLightProbeFloat4Count, second._probeBase );
    SW_EXPECT_EQUAL( firstCount + shaderslot::kLightProbeFloat4Count, second._visibilityBase );

    const shared_ptr<const LightProbeElements> pListElement = builder.getElements();
    SW_REQUIRE_NOT_NULL( pListElement );
    SW_REQUIRE_EQUAL( static_cast<size_t>( firstCount + LightProbeElementBuilderTestAccess::computeRealtimeElementCount( 1 ) ), pListElement->_listElement.size() );
    SW_EXPECT_NEAR( 0.0f, pListElement->_listElement[second._visibilityBase]._y, 0.0f );
}

/** @brief [SkyLightElementsTest] 번호가 같으면 지난 묶음을 그대로 주고(다시 올리지 않는다), 번호가 오르면 새 묶음이며, 스카이 라이트가 없는 수집은 자리가 0 이다 */
SW_TEST_CASE( SkyLightElementsTest, ElementsAreRebuiltOnlyWhenTheRevisionChanges )
{
    SkyLightData             skyLight = Util::makeSkyLight( 1.0f, 1 );
    LightProbeElementBuilder builder;
    builder.begin();
    builder.appendSkyLight( skyLight );
    builder.finish();
    const shared_ptr<const LightProbeElements> pFirst = builder.getElements();
    SW_REQUIRE_NOT_NULL( pFirst );

    builder.begin();
    builder.appendSkyLight( skyLight );
    builder.finish();
    SW_EXPECT_TRUE( builder.getElements() == pFirst );

    skyLight = Util::makeSkyLight( 3.0f, 2 );
    builder.begin();
    builder.appendSkyLight( skyLight );
    builder.finish();
    SW_REQUIRE_NOT_NULL( builder.getElements() );
    SW_EXPECT_TRUE( builder.getElements() != pFirst );

    builder.begin();
    builder.finish();
    SW_EXPECT_NULL( builder.getElements() );
    SW_EXPECT_NEAR( 0.0f, builder.getSkyLight()._location._y, 0.0f );
}

/** @brief [SkyLightElementsTest] 씬 수집은 받은 스카이 라이트를 묶음에 붙이되 라이트 원소는 넣지 않는다 — 빛이 하나도 없는 씬도 스카이 라이트를 올린다 */
SW_TEST_CASE( SkyLightElementsTest, CollectAppendsTheSkyLightWithoutALightElement )
{
    const SkyLightData       skyLight = Util::makeSkyLight( 1.0f, 1 );
    Scene                    scene( "SkyLightOnly" );
    vector<GPULight>         listLight;
    LightProbeElementBuilder builder;
    GPULightBuffer::collectSceneLights( &scene, listLight, nullptr, &builder, nullptr, nullptr, &skyLight );
    SW_EXPECT_TRUE( listLight.empty() );
    SW_REQUIRE_NOT_NULL( builder.getElements() );
    SW_EXPECT_EQUAL( static_cast<size_t>( Util::kTexelCount + Util::kSourceTexelCount ), builder.getElements()->_listElement.size() );
    SW_EXPECT_NEAR( static_cast<float32>( Util::kLevelCount ), builder.getSkyLight()._location._y, 0.0f );

    GPULightBuffer::collectSceneLights( &scene, listLight, nullptr, &builder );
    SW_EXPECT_NULL( builder.getElements() );
    SW_EXPECT_NEAR( 0.0f, builder.getSkyLight()._location._y, 0.0f );
}

/**
 * @brief [SkyLightElementsTest] 올린 원소와 일 한 줄만으로 거른 거친 단계가 CPU 베이크가 거른 것과 같다
 * @details 컴퓨트가 보는 것(원소 묶음 · 일 · `ReflectionFilterMath::computeMipFirstTexel`)에서 원본을 되살려 같은 거르기에 넣는다. 자리 · 밉 번호 · 표본 수가 하나라도 어긋나면 값이 달라진다.
 *          셰이더 몸통이 내는 그림은 시나리오 골든이 본다.
 */
SW_TEST_CASE( SkyLightElementsTest, GPUFilterMatchesTheBakeFilter )
{
    const SkyLightData       skyLight = Util::makeSkyLight( 3.0f, 1 );
    LightProbeElementBuilder builder;
    builder.begin();
    (void)builder.appendRealtimeVolume( 2 ); // 첫 원소가 0 이 아니게
    builder.appendSkyLight( skyLight );
    builder.finish();
    const shared_ptr<const LightProbeElements> pElements = builder.getElements();
    SW_REQUIRE_NOT_NULL( pElements );
    SW_REQUIRE_EQUAL( size_t( 1 ), pElements->_listFilterJob.size() );
    const ReflectionFilterJob& job = pElements->_listFilterJob[0];
    SW_EXPECT_NEAR( builder.getSkyLight()._location._z, static_cast<float32>( job._firstTexel ), 0.0f );
    SW_REQUIRE_EQUAL( 3u, job._sourceMipCount );

    OctahedralRadianceMap source;
    for ( uint32 mipIndex = 0; mipIndex < job._sourceMipCount; ++mipIndex )
    {
        OctahedralRadianceMap::Mip mip;
        mip._resolution    = job._sourceResolution >> mipIndex;
        const uint32 first = job._firstSourceTexel + shadermath::ReflectionFilterMath::computeMipFirstTexel( job._sourceResolution, mip._resolution );
        for ( uint32 texelIndex = 0; texelIndex < mip._resolution * mip._resolution; ++texelIndex )
        {
            const float4& element = pElements->_listElement[first + texelIndex];
            mip._listTexel.push_back( float3{ element._x, element._y, element._z } );
        }
        source._listMip.push_back( std::move( mip ) );
    }
    ReflectionProbeAsset fromElements;
    SW_REQUIRE_TRUE( fromElements.allocate( float3{}, job._resolution, job._levelCount ) );
    SW_REQUIRE_TRUE( fromElements.filterRoughnessLevels( source, job._sampleCount ) );

    ReflectionProbeAsset baked = skyLight._reflection;
    SW_REQUIRE_TRUE( baked.filterRoughnessLevels( skyLight._reflection._filterSource, skyLight._reflection._filterSampleCount ) );
    SW_EXPECT_TRUE( baked._filterSource._listMip.empty() ); // 다 거른 데이터는 원본을 쥐지 않는다
    SW_REQUIRE_EQUAL( baked._listTexel.size(), fromElements._listTexel.size() );
    for ( size_t texelIndex = 0; texelIndex < baked._listTexel.size(); ++texelIndex )
    {
        SW_EXPECT_NEAR( baked._listTexel[texelIndex]._x, fromElements._listTexel[texelIndex]._x, 0.0f );
    }
    SW_EXPECT_TRUE( baked._listTexel.back()._x > 0.0f );
}

/** @brief [SkyLightElementsTest] 하늘이 바뀐 프레임에만 거르기를 부탁하고, 같은 묶음을 다시 넣은 프레임은 부탁하지 않는다 */
SW_TEST_CASE( SkyLightElementsTest, FilterRunsOnlyAfterTheElementsChange )
{
    test::FakeRHIDevice                        device;
    GPULightBuffer                             lightBuffer;
    test::FakeRHICommandList                   commandList{ 0 };
    const shared_ptr<const LightProbeElements> pFirst = Util::makeElements( Util::makeSkyLight( 1.0f, 1 ) );
    SW_EXPECT_FALSE( lightBuffer.hasPendingReflectionFilter() );
    Util::upload( device, lightBuffer, pFirst );
    SW_EXPECT_TRUE( lightBuffer.hasPendingReflectionFilter() );
    // 파이프라인이 아직 없으면 부탁이 남는다 — 같은 묶음의 다음 프레임이 다시 거른다.
    lightBuffer.dispatchReflectionFilter( commandList, ComputePipeline{} );
    SW_EXPECT_TRUE( commandList._listComputeDispatch.empty() );
    Util::upload( device, lightBuffer, pFirst );
    SW_EXPECT_TRUE( lightBuffer.hasPendingReflectionFilter() );
    lightBuffer.dispatchReflectionFilter( commandList, Util::makeFilterPipeline() );
    SW_REQUIRE_EQUAL( size_t( 1 ), commandList._listComputeDispatch.size() );
    SW_EXPECT_EQUAL( Util::kResolution, commandList._listComputeDispatch[0]._threadCountX );
    SW_EXPECT_EQUAL( Util::kResolution * ( Util::kLevelCount - 1u ), commandList._listComputeDispatch[0]._threadCountY );
    SW_EXPECT_EQUAL( 1u, commandList._listComputeDispatch[0]._threadCountZ );
    SW_EXPECT_FALSE( lightBuffer.hasPendingReflectionFilter() );
    Util::upload( device, lightBuffer, pFirst );
    SW_EXPECT_FALSE( lightBuffer.hasPendingReflectionFilter() );
    // 자리가 같은 새 하늘 — 바뀐 구간만 올려도 다시 거른다.
    Util::upload( device, lightBuffer, Util::makeElements( Util::makeSkyLight( 2.0f, 2 ) ) );
    SW_EXPECT_TRUE( lightBuffer.hasPendingReflectionFilter() );
    lightBuffer.release( &device );
    SW_EXPECT_FALSE( lightBuffer.hasPendingReflectionFilter() );
}

SW_TEST_FILE_END()
