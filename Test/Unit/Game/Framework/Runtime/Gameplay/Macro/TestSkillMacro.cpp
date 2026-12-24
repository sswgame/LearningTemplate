#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Macro/SkillMacro.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSkillMacro )

// SkillMacroTest — 차례 · 우선순위 실행, 정책(금지 · 한 번 누름에 하나), 중단 조건, 저장 · 공유 글.

namespace
{
    class FakeMacroSink : public sw::IMacroActionSink
    {
    public:
        sw::vector<sw::hashed_string> _listAction{};
        sw::hashed_string             _blocked{};
        sw::float32                   _health{ 1.0f };

        sw::optional<sw::float32> getHealthRatio() const override { return _health; }
        sw::optional<sw::float32> getAttribute( const sw::hashed_string& /*attribute*/ ) const override { return 0.0f; }
        bool                      hasTarget() const override { return false; }
        bool                      canPerform( const sw::QuickSlotEntry& action ) const override { return action._id != _blocked; }
        bool                      perform( const sw::QuickSlotEntry& action ) override
        {
            _listAction.push_back( action._id );
            return true;
        }
    };

    const sw::hashed_string kSlash{ "slash" };
    const sw::hashed_string kBurst{ "burst" };
    const sw::hashed_string kName{ "combo" };

    sw::SkillMacro makeCombo( const sw::MacroPolicy& policy )
    {
        sw::SkillMacro macro;
        macro._name = kName;
        SW_REQUIRE_TRUE( macro.addStep( sw::QuickSlotEntry{ sw::QuickSlotKind::Ability, kSlash }, policy ) );
        SW_REQUIRE_TRUE( macro.addStep( sw::QuickSlotEntry{ sw::QuickSlotKind::Ability, kBurst }, policy ) );
        return macro;
    }

    constexpr sw::float32 kLongStep = 1.0f;
} // namespace

/**
 * @brief [SkillMacroTest] 차례 실행은 지연마다 하나씩 내고 정한 바퀴 뒤에 멈춘다
 */
SW_TEST_CASE( SkillMacroTest, SequenceRunsInOrderThenStops )
{
    const sw::MacroPolicy policy;
    const sw::SkillMacro  macro = makeCombo( policy );
    FakeMacroSink         sink;
    sw::SkillMacroRunner  runner;
    runner.start( kName );

    runner.advance( sw::GameSeconds{ 0.0f }, macro, policy, sink );
    runner.advance( sw::GameSeconds{ 0.01f }, macro, policy, sink ); // 지연 중
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), sink._listAction.size() );

    runner.advance( sw::GameSeconds{ kLongStep }, macro, policy, sink );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), sink._listAction.size() );
    SW_EXPECT_TRUE( sink._listAction[0] == kSlash );
    SW_EXPECT_TRUE( sink._listAction[1] == kBurst );
    SW_EXPECT_FALSE( runner.isRunning() );
}

/**
 * @brief [SkillMacroTest] 우선순위 실행은 늘 위에서부터 처음 되는 단계를 낸다
 */
SW_TEST_CASE( SkillMacroTest, PriorityPicksFirstPerformableStep )
{
    const sw::MacroPolicy policy;
    sw::SkillMacro        macro = makeCombo( policy );
    macro._mode                 = sw::MacroRunMode::Priority;
    macro._repeat               = 0;
    FakeMacroSink        sink;
    sw::SkillMacroRunner runner;
    sink._blocked = kSlash;
    runner.start( kName );

    runner.advance( sw::GameSeconds{ 0.0f }, macro, policy, sink );
    sink._blocked = sw::hashed_string{};
    runner.advance( sw::GameSeconds{ kLongStep }, macro, policy, sink );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), sink._listAction.size() );
    SW_EXPECT_TRUE( sink._listAction[0] == kBurst );
    SW_EXPECT_TRUE( sink._listAction[1] == kSlash );
}

/**
 * @brief [SkillMacroTest] 한 번 누름에 행동 하나면 다음 누름이 이어서 하고, 금지된 게임은 아무것도 내지 않는다
 */
SW_TEST_CASE( SkillMacroTest, PolicyLimitsOrForbidsMacros )
{
    sw::MacroPolicy policy;
    policy._bOneActionPerPress = true;
    const sw::SkillMacro macro = makeCombo( policy );
    FakeMacroSink        sink;
    sw::SkillMacroRunner runner;

    runner.start( kName );
    runner.advance( sw::GameSeconds{ 0.0f }, macro, policy, sink );
    SW_EXPECT_FALSE( runner.isRunning() );
    runner.start( kName );
    runner.advance( sw::GameSeconds{ kLongStep }, macro, policy, sink );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), sink._listAction.size() );
    SW_EXPECT_TRUE( sink._listAction[1] == kBurst );

    policy._bAllowed = false;
    runner.start( kName );
    runner.advance( sw::GameSeconds{ kLongStep }, macro, policy, sink );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), sink._listAction.size() );
}

/**
 * @brief [SkillMacroTest] 체력 중단 조건 · 쓰러짐은 도는 매크로를 끝낸다
 */
SW_TEST_CASE( SkillMacroTest, StopsOnLowHealthOrDown )
{
    const sw::MacroPolicy policy;
    sw::SkillMacro        macro = makeCombo( policy );
    FakeMacroSink         sink;
    sw::SkillMacroRunner  runner;

    macro._stopHealthRatio = 0.5f;
    sink._health           = 0.4f;
    runner.start( kName );
    runner.advance( sw::GameSeconds{ 0.0f }, macro, policy, sink );
    SW_EXPECT_FALSE( runner.isRunning() );

    macro._stopHealthRatio = 0.0f;
    sink._health           = 0.0f;
    runner.start( kName );
    runner.advance( sw::GameSeconds{ 0.0f }, macro, policy, sink );
    SW_EXPECT_FALSE( runner.isRunning() );
    SW_EXPECT_TRUE( sink._listAction.empty() );
}

/**
 * @brief [SkillMacroTest] 공유 글은 왕복해도 같고 틀린 글은 거절한다
 */
SW_TEST_CASE( SkillMacroTest, TextRoundTripRejectsBadInput )
{
    const sw::MacroPolicy policy;
    sw::SkillMacro        macro      = makeCombo( policy );
    macro._listStep[0]._attribute    = sw::hashed_string{ "mana" };
    macro._listStep[0]._minAttribute = 10.0f;
    macro._listStep[1]._bNeedsTarget = true;

    const sw::optional<sw::SkillMacro> read = sw::SkillMacro::fromText( macro.toText() );
    SW_REQUIRE_TRUE( read.has_value() );
    SW_EXPECT_TRUE( read->toText() == macro.toText() );
    SW_EXPECT_TRUE( read->isValid( policy ) );

    SW_EXPECT_FALSE( sw::SkillMacro::fromText( "name=a|step=Ability:slash,evil=1" ).has_value() );
    SW_EXPECT_FALSE( sw::SkillMacro::fromText( "name=a|repeat=-1|step=Ability:slash" ).has_value() );
    SW_EXPECT_FALSE( sw::SkillMacro::fromText( "name=a" ).has_value() );
    // 매크로 안의 매크로는 부를 수 없다(재귀).
    const sw::optional<sw::SkillMacro> nested = sw::SkillMacro::fromText( "name=a|step=Macro:a" );
    SW_REQUIRE_TRUE( nested.has_value() );
    SW_EXPECT_FALSE( nested->isValid( policy ) );
}

SW_TEST_FILE_END()
