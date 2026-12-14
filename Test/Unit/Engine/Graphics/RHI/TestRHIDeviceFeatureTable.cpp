#include "pch.h"

#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIDeviceFeatureTable )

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
    SW_EXPECT_EQUAL( RHIDeviceFeatureMask{ 0 }, enabled & RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::IndirectFirstInstance ) );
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
    SW_EXPECT_EQUAL( RHIDeviceFeatureMask{ 0 }, enabled & RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::IndependentBlend ) );
    SW_EXPECT_TRUE( ( enabled & RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::FragmentStores ) ) != 0 );
}

/**
 * @brief [RHIDeviceFeatureTableTest] 셰이더가 요구한 기능 가운데 켜지 않은 것이 있으면 PSO 를 거절한다
 * @details 변이: 대조가 켠 비트 대신 요구 비트만 보면 첫 단언이 진다.
 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, PipelineNeedsEnabledShaderFeatures )
{
    const RHIDeviceFeatureMask geometry = RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderGeometry );
    const RHIDeviceFeatureMask stores   = RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::FragmentStores );
    SW_EXPECT_LOG( "RHI.PipelineFeatureMissing" );
    SW_EXPECT_FALSE( RHIDeviceFeatureTable::validateEnabled( geometry | stores, stores, "test", "shaders/Test.hlsl" ) );
    SW_EXPECT_TRUE( RHIDeviceFeatureTable::validateEnabled( stores, geometry | stores, "test", "shaders/Test.hlsl" ) );
    SW_EXPECT_TRUE( RHIDeviceFeatureTable::validateEnabled( 0, 0, "test", "shaders/Test.hlsl" ) );
}

/**
 * @brief [RHIDeviceFeatureTableTest] 1.1 · 1.2 기능 구조체 짝은 32 번째 비트 위에도 있고, 대조 · 켠 비트에서 빠지지 않는다
 * @details 표 줄 수가 32 를 넘는다(비트 합은 64 비트). 변이: 비트 합을 32 비트로 되돌리면 높은 비트가 잘려 첫 단언과 거절 단언이 진다.
 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, HighFeatureBitsAreChecked )
{
    const RHIDeviceFeatureMask address = RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::BufferDeviceAddress );
    SW_EXPECT_TRUE( address > ( RHIDeviceFeatureMask{ 1 } << 32 ) );
    SW_EXPECT_LOG( "RHI.PipelineFeatureMissing" );
    SW_EXPECT_FALSE( RHIDeviceFeatureTable::validateEnabled( address, ~address, "test", "shaders/Test.hlsl" ) );

    RHIDeviceFeatureMask enabled   = 0;
    const bool           bAccepted = RHIDeviceFeatureTable::apply( "test", []( RHIDeviceFeature feature )
              { return feature != RHIDeviceFeature::ShaderDrawParameters; },
                                                                   []( RHIDeviceFeature ) {}, enabled );
    SW_EXPECT_TRUE( bAccepted );
    SW_EXPECT_TRUE( ( enabled & address ) != 0 );
    SW_EXPECT_EQUAL( RHIDeviceFeatureMask{ 0 }, enabled & RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::ShaderDrawParameters ) );
}

/**
 * @brief [RHIDeviceFeatureTableTest] 표 줄은 열거자마다 하나씩 열거자 순서로 있다
 * @details Vulkan 의 열거자 키 표(`findFeatureSlot`)는 열거자 수를 이 표의 줄 수로 센다. 변이: 중간 열거자의 줄을 빠뜨리거나 줄 순서를 바꾸면 반복 단언이 진다.
 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, RowsCoverEveryFeatureInOrder )
{
    constexpr size_t kRowCount = SW_COUNT_OF( RHIDeviceFeatureTable::kRules );
    for ( size_t index = 0; index < kRowCount; ++index )
    {
        SW_EXPECT_EQUAL( index, static_cast<size_t>( RHIDeviceFeatureTable::kRules[index]._feature ) );
    }
    SW_EXPECT_EQUAL( kRowCount - 1u, static_cast<size_t>( RHIDeviceFeature::BufferDeviceAddress ) );
}

SW_TEST_FILE_END()
