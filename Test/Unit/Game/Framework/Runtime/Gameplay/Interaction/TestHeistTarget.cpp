#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/HeistTargetComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestHeistTarget )

SW_TEST_CASE( HeistTarget, OnlyFinishedPreparationsForTheApproachCount )
{
    const sw::FlagName quiet = sw::test::declareTestFlag( "heistTest.quiet" );
    const sw::FlagName loud  = sw::test::declareTestFlag( "heistTest.loud" );
    const sw::FlagName scout = sw::test::declareTestFlag( "heistTest.scout" );
    const sw::FlagName bomb  = sw::test::declareTestFlag( "heistTest.bomb" );
    const sw::vector<sw::HeistPreparation> listPreparation{
        sw::HeistPreparation{ scout, sw::FlagName{}, 1 },
        sw::HeistPreparation{ bomb, loud, 2 },
    };
    sw::GameFlags flags;
    SW_EXPECT_EQUAL( sw::HeistTargetComponent::computeScore( flags, listPreparation, quiet ), 0 );
    flags.setFlag( scout );
    flags.setFlag( bomb );
    SW_EXPECT_EQUAL( sw::HeistTargetComponent::computeScore( flags, listPreparation, quiet ), 1 );
    SW_EXPECT_EQUAL( sw::HeistTargetComponent::computeScore( flags, listPreparation, loud ), 3 );
}

SW_TEST_FILE_END()
