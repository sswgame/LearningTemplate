#include "pch.h"

#include "Engine/Data/Content/AssetID.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAssetID )

using namespace sw;

SW_TEST_CASE( AssetIDTest, KeepsTheTextItWasGiven )
{
    const AssetID id{ "engine/shaders/lit.hlsl" };
    SW_EXPECT_FALSE( id.isEmpty() );
    SW_EXPECT_EQUAL( string_view( "engine/shaders/lit.hlsl" ), id.view() );
    SW_EXPECT_TRUE( AssetID{}.isEmpty() );
}

SW_TEST_FILE_END()
