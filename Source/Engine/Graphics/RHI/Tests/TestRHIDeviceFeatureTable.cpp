#include "pch.h"

#include "Core/TestFramework/TestFramework.h"

#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"

// 장치 기능 요구는 표 하나다. 백엔드는 "있는가" 만 답하고, 켜기 · 거절은 표가 정한다.

using namespace sw;

/**
 * @brief [RHIDeviceFeatureTableTest] 필수 기능(IndirectFirstInstance)이 없으면 거절하고, 있는 선택 기능은 켜게 한다
 * @details 변이: 필수 기능 줄을 선택으로 내리면 첫 단언이 진다(Vulkan 이 drawIndirectFirstInstance 를 켜지 않던 모양).
 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, MissingRequiredFeatureRejectsDevice )
{
    uint32 enabledCount = 0;
    SW_EXPECT_LOG( "RHI.RequiredFeatureMissing" );
    const bool bAccepted = RHIDeviceFeatureTable::apply( "test", []( RHIDeviceFeature feature )
    { return feature != RHIDeviceFeature::IndirectFirstInstance; },
                                                         [&enabledCount]( RHIDeviceFeature )
    { ++enabledCount; } );
    SW_EXPECT_FALSE( bAccepted );
    SW_EXPECT_EQUAL( 2u, enabledCount ); // 남은 둘은 켰다
}

/** @brief [RHIDeviceFeatureTableTest] 선택 기능(IndependentBlend)만 없으면 장치를 받고 그 기능은 켜지 않는다 */
SW_TEST_CASE( RHIDeviceFeatureTableTest, MissingOptionalFeatureIsAccepted )
{
    bool       bBlendEnabled = false;
    const bool bAccepted     = RHIDeviceFeatureTable::apply( "test", []( RHIDeviceFeature feature )
        { return feature != RHIDeviceFeature::IndependentBlend; },
                                                             [&bBlendEnabled]( RHIDeviceFeature feature )
        { bBlendEnabled = bBlendEnabled || feature == RHIDeviceFeature::IndependentBlend; } );
    SW_EXPECT_TRUE( bAccepted );
    SW_EXPECT_FALSE( bBlendEnabled );
}
