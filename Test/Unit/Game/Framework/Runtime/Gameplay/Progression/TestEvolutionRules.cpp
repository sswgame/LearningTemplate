#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/EvolutionDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEvolutionRules )

/**
 * @brief [EvolutionRulesTest] 조건은 모두 맞아야 하고 계기(성장 · 아이템 · 교환)는 서로 섞이지 않는다
 */
SW_TEST_CASE( EvolutionRulesTest, TriggersAndConditions )
{
    sw::EvolutionDef grown{};
    grown._level      = 10;
    grown._friendship = 100;
    grown._timeOfDay  = sw::hashed_string( "Night" );
    grown._place      = sw::hashed_string( "glade" );

    sw::EvolutionContext context{};
    context._level      = 10;
    context._friendship = 100;
    context._timeOfDay  = sw::hashed_string( "Night" );
    context._place      = sw::hashed_string( "glade" );
    SW_EXPECT_TRUE( grown.isMet( context ) );

    context._level = 9;
    SW_EXPECT_FALSE( grown.isMet( context ) );
    context._level     = 10;
    context._timeOfDay = sw::hashed_string( "Day" );
    SW_EXPECT_FALSE( grown.isMet( context ) );
    context._timeOfDay = sw::hashed_string( "Night" );
    context._place     = sw::hashed_string( "cave" );
    SW_EXPECT_FALSE( grown.isMet( context ) );
    context._place  = sw::hashed_string( "glade" );
    context._bTrade = true; // 교환 직후에는 성장 분기가 아니다
    SW_EXPECT_FALSE( grown.isMet( context ) );

    sw::EvolutionDef tradeOnly{};
    tradeOnly._bTrade = true;
    SW_EXPECT_TRUE( tradeOnly.isMet( context ) );
    SW_EXPECT_FALSE( tradeOnly.isMet( sw::EvolutionContext{} ) );
}

SW_TEST_FILE_END()
