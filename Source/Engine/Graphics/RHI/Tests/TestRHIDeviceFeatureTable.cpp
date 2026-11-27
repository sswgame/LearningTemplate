#include "pch.h"

#include "Core/TestFramework/TestFramework.h"

#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"

// 장치 기능 요구는 표 하나다. 백엔드는 "있는가" 만 답하고, 켜기 · 거절은 표가 정한다.

using namespace sw;

/**
 * @brief [RHIDeviceFeatureTableTest] 필수 기능(IndirectFirstInstance)이 없으면 거절하고, 있는 나머지 기능은 켜게 한다
 * @details 변이: 필수 기능 줄을 선택으로 내리면 첫 단언이 진다(Vulkan 이 drawIndirectFirstInstance 를 켜지 않던 모양).
 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, MissingRequiredFeatureRejectsDevice )
{
    uint32               enabledCount = 0;
    RHIDeviceFeatureMask enabled      = 0;
    SW_EXPECT_LOG( "RHI.RequiredFeatureMissing" );
    const bool bAccepted = RHIDeviceFeatureTable::apply( "test", []( RHIDeviceFeature feature )
    { return feature != RHIDeviceFeature::IndirectFirstInstance; },
                                                         [&enabledCount]( RHIDeviceFeature )
    { ++enabledCount; }, enabled );
    SW_EXPECT_FALSE( bAccepted );
    SW_EXPECT_EQUAL( static_cast<uint32>( SW_COUNT_OF( RHIDeviceFeatureTable::kRules ) ) - 1u, enabledCount ); // 나머지는 모두 켰다
    SW_EXPECT_EQUAL( 0u, enabled & makeDeviceFeatureBit( RHIDeviceFeature::IndirectFirstInstance ) );
}

/** @brief [RHIDeviceFeatureTableTest] 선택 기능(IndependentBlend)만 없으면 장치를 받고 그 기능은 켜지 않으며, 켠 비트에도 싣지 않는다 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, MissingOptionalFeatureIsAccepted )
{
    bool                 bBlendEnabled = false;
    RHIDeviceFeatureMask enabled       = 0;
    const bool           bAccepted     = RHIDeviceFeatureTable::apply( "test", []( RHIDeviceFeature feature )
                  { return feature != RHIDeviceFeature::IndependentBlend; },
                                                                       [&bBlendEnabled]( RHIDeviceFeature feature )
                  { bBlendEnabled = bBlendEnabled || feature == RHIDeviceFeature::IndependentBlend; }, enabled );
    SW_EXPECT_TRUE( bAccepted );
    SW_EXPECT_FALSE( bBlendEnabled );
    SW_EXPECT_EQUAL( 0u, enabled & makeDeviceFeatureBit( RHIDeviceFeature::IndependentBlend ) );
    SW_EXPECT_TRUE( ( enabled & makeDeviceFeatureBit( RHIDeviceFeature::FragmentStores ) ) != 0 );
}

/**
 * @brief [RHIDeviceFeatureTableTest] 셰이더가 요구한 기능 가운데 켜지 않은 것이 있으면 PSO 를 거절한다
 * @details 변이: 대조가 켠 비트 대신 요구 비트만 보면 첫 단언이 진다.
 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, PipelineNeedsEnabledShaderFeatures )
{
    const RHIDeviceFeatureMask geometry = makeDeviceFeatureBit( RHIDeviceFeature::ShaderGeometry );
    const RHIDeviceFeatureMask stores   = makeDeviceFeatureBit( RHIDeviceFeature::FragmentStores );
    SW_EXPECT_LOG( "RHI.PipelineFeatureMissing" );
    SW_EXPECT_FALSE( RHIDeviceFeatureTable::validateEnabled( geometry | stores, stores, "test", "shaders/Test.hlsl" ) );
    SW_EXPECT_TRUE( RHIDeviceFeatureTable::validateEnabled( stores, geometry | stores, "test", "shaders/Test.hlsl" ) );
    SW_EXPECT_TRUE( RHIDeviceFeatureTable::validateEnabled( 0, 0, "test", "shaders/Test.hlsl" ) );
}
