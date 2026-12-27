#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectibleLog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCollectibleLog )

using namespace sw;

SW_TEST_CASE( CollectibleLogTest, CountsEachOnce )
{
    CollectibleLog log;
    SW_EXPECT_TRUE( log.add( hashed_string( "letter_01" ) ) );
    SW_EXPECT_FALSE( log.add( hashed_string( "letter_01" ) ) );
    SW_EXPECT_FALSE( log.add( hashed_string{} ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, log.getCount() );
}

SW_TEST_FILE_END()
