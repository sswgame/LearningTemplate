#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/HeistTargetComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

namespace sw
{
    /** @struct HeistTargetComponentTestAccess @brief `HeistTargetComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HeistTargetComponentTestAccess
    {
        static int32           computeScore( const GameFlags& flags, const vector<HeistPreparation>& listPreparation, const FlagName& approach ) { return HeistTargetComponent::computeScore( flags, listPreparation, approach ); }
        static int32           computeCrewScore( const GameFlags& flags, const vector<HeistCrewMember>& listCrew, const FlagName& approach ) { return HeistTargetComponent::computeCrewScore( flags, listCrew, approach ); }
        static int64           computePlayerTake( const GameFlags& flags, const vector<HeistCrewMember>& listCrew, int64 take ) { return HeistTargetComponent::computePlayerTake( flags, listCrew, take ); }
        static HeistHireResult hireMember( GameFlags& flags, Wallet& wallet, const hashed_string& currency, const vector<HeistCrewMember>& listCrew, const FlagName& member, int32 maxSharePercent ) { return HeistTargetComponent::hireMember( flags, wallet, currency, listCrew, member, maxSharePercent ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestHeistTarget )

SW_TEST_CASE( HeistTarget, OnlyFinishedPreparationsForTheApproachCount )
{
    const sw::FlagName quiet = sw::test::TestRunner::declareTestFlag( "heistTest.quiet" );
    const sw::FlagName loud  = sw::test::TestRunner::declareTestFlag( "heistTest.loud" );
    const sw::FlagName scout = sw::test::TestRunner::declareTestFlag( "heistTest.scout" );
    const sw::FlagName bomb  = sw::test::TestRunner::declareTestFlag( "heistTest.bomb" );
    const sw::vector<sw::HeistPreparation> listPreparation{
        sw::HeistPreparation{ scout, sw::FlagName{}, 1 },
        sw::HeistPreparation{ bomb, loud, 2 },
    };
    sw::GameFlags flags;
    SW_EXPECT_EQUAL( sw::HeistTargetComponentTestAccess::computeScore( flags, listPreparation, quiet ), 0 );
    flags.setFlag( scout );
    flags.setFlag( bomb );
    SW_EXPECT_EQUAL( sw::HeistTargetComponentTestAccess::computeScore( flags, listPreparation, quiet ), 1 );
    SW_EXPECT_EQUAL( sw::HeistTargetComponentTestAccess::computeScore( flags, listPreparation, loud ), 3 );
}

SW_TEST_CASE( HeistTarget, HiringChecksRoleShareAndMoneyBeforeSpending )
{
    const sw::FlagName      first  = sw::test::TestRunner::declareTestFlag( "heistTest.crewFirst" );
    const sw::FlagName      second = sw::test::TestRunner::declareTestFlag( "heistTest.crewSecond" );
    const sw::FlagName      third  = sw::test::TestRunner::declareTestFlag( "heistTest.crewThird" );
    const sw::FlagName      fourth = sw::test::TestRunner::declareTestFlag( "heistTest.crewFourth" );
    const sw::hashed_string dollar( "Dollar" );
    const sw::vector<sw::HeistCrewMember> listCrew{
        sw::HeistCrewMember{ first, sw::hashed_string( "safe" ), sw::FlagName{}, 1, 8, 20 },
        sw::HeistCrewMember{ second, sw::hashed_string( "safe" ), sw::FlagName{}, 1, 5, 30 },
        sw::HeistCrewMember{ third, sw::hashed_string( "watch" ), sw::FlagName{}, 1, 15, 10 },
        sw::HeistCrewMember{ fourth, sw::hashed_string( "drive" ), sw::FlagName{}, 1, 1, 40 },
    };
    sw::GameFlags flags;
    sw::Wallet    wallet;
    SW_EXPECT_TRUE( wallet.add( dollar, 20 ) );
    const auto hire = [&]( const sw::FlagName& member )
    { return sw::HeistTargetComponentTestAccess::hireMember( flags, wallet, dollar, listCrew, member, 50 ); };

    SW_EXPECT_TRUE( hire( sw::test::TestRunner::declareTestFlag( "heistTest.stranger" ) ) == sw::HeistHireResult::UnknownMember );
    SW_EXPECT_TRUE( hire( first ) == sw::HeistHireResult::Hired );
    SW_EXPECT_TRUE( hire( first ) == sw::HeistHireResult::AlreadyHired );
    SW_EXPECT_TRUE( hire( second ) == sw::HeistHireResult::RoleTaken );
    SW_EXPECT_TRUE( hire( fourth ) == sw::HeistHireResult::ShareOverLimit );
    SW_EXPECT_TRUE( hire( third ) == sw::HeistHireResult::NotEnoughMoney );
    SW_EXPECT_EQUAL( wallet.getBalance( dollar ), int64( 12 ) );
    SW_EXPECT_FALSE( flags.hasFlag( third ) );
    SW_EXPECT_EQUAL( sw::HeistTargetComponentTestAccess::computeCrewScore( flags, listCrew, sw::FlagName{} ), 1 );
}

SW_TEST_CASE( HeistTarget, CrewSharesAreFlooredAndTheRestIsThePlayers )
{
    const sw::FlagName first  = sw::test::TestRunner::declareTestFlag( "heistTest.first" );
    const sw::FlagName second = sw::test::TestRunner::declareTestFlag( "heistTest.other" );
    const sw::vector<sw::HeistCrewMember> listCrew{
        sw::HeistCrewMember{ first, sw::hashed_string( "a" ), sw::FlagName{}, 1, 0, 20 },
        sw::HeistCrewMember{ second, sw::hashed_string( "b" ), sw::FlagName{}, 1, 0, 30 },
    };
    sw::GameFlags flags;
    SW_EXPECT_EQUAL( sw::HeistTargetComponentTestAccess::computePlayerTake( flags, listCrew, 101 ), int64( 101 ) );
    flags.setFlag( first );
    flags.setFlag( second );
    SW_EXPECT_EQUAL( sw::HeistTargetComponentTestAccess::computePlayerTake( flags, listCrew, 101 ), int64( 51 ) );
    SW_EXPECT_EQUAL( sw::HeistTargetComponentTestAccess::computePlayerTake( flags, listCrew, 0 ), int64( 0 ) );
}

SW_TEST_FILE_END()
