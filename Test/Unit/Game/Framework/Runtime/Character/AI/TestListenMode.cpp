#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/ListenMode.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestListenMode )

using namespace sw;

SW_TEST_CASE( ListenSenseTest, OnlyNoisySourcesAfterFocus )
{
    const ListenModeRules          rules{};
    const vector<ListenMode::Source> listSource{
        {float3{ 5.0f, 0.0f, 0.0f }, 8.0f, 1},
        {float3{ 2.0f, 0.0f, 0.0f }, 0.0f, 2},
        {float3{ 9.0f, 0.0f, 0.0f }, 4.0f, 3}
    };
    ListenMode                sense;
    vector<uint32>             listID;
    sense.update( rules, GameSeconds{ 0.1f }, true, float3{}, listSource, listID );
    SW_EXPECT_FALSE( sense.isFocused() );
    SW_EXPECT_EQUAL( size_t{ 0 }, listID.size() );
    sense.update( rules, GameSeconds{ 0.5f }, true, float3{}, listSource, listID );
    SW_EXPECT_EQUAL( size_t{ 1 }, listID.size() );
    SW_EXPECT_EQUAL( uint32{ 1 }, listID[0] );
    sense.update( rules, GameSeconds{ 0.1f }, false, float3{}, listSource, listID );
    SW_EXPECT_FALSE( sense.isFocused() );
}

SW_TEST_FILE_END()
