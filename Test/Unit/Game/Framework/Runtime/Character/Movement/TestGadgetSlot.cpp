#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/GadgetSlot.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGadgetSlot )

using namespace sw;

SW_TEST_CASE( GadgetSlotTest, JetBurnsFuelAndRefillsOnGround )
{
    const GadgetRules rules{};
    GadgetSlot        slot;
    slot.equip( GadgetType::Jet, rules );
    SW_EXPECT_NEAR( rules._jetLiftSpeed, slot.updateJet( rules, GameSeconds{ 1.0f }, true, false ), 0.001f );
    (void)slot.updateJet( rules, GameSeconds{ 1.0f }, true, false );
    SW_EXPECT_NEAR( 0.0f, slot.updateJet( rules, GameSeconds{ 0.1f }, true, false ), 0.001f );
    (void)slot.updateJet( rules, GameSeconds{ 0.1f }, false, true );
    SW_EXPECT_NEAR( 1.2f, slot.getFuel(), 0.001f );
}

SW_TEST_CASE( GadgetSlotTest, ArmNeedsReachAndCooldown )
{
    const GadgetRules rules{};
    GadgetSlot        slot;
    SW_EXPECT_FALSE( slot.punch( rules, 1.0f ) );
    slot.equip( GadgetType::ExtendArm, rules );
    SW_EXPECT_FALSE( slot.punch( rules, 7.0f ) );
    SW_EXPECT_TRUE( slot.punch( rules, 5.0f ) );
    SW_EXPECT_FALSE( slot.punch( rules, 5.0f ) );
    (void)slot.updateJet( rules, GameSeconds{ 0.6f }, false, true );
    SW_EXPECT_TRUE( slot.punch( rules, 5.0f ) );
}

SW_TEST_FILE_END()
