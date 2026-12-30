#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestRunner.h"
#include "Unit/Dev/Tools/Automation/AutomationStepTestUtil.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestAutomationRunnerSteps )

using namespace sw;

namespace
{
    bool s_bLoadingShown = false;

    AutomationReadiness getTestLoadingReadiness()
    {
        return s_bLoadingShown ? AutomationReadiness::waiting( 0, "the test loading screen is shown" ) : AutomationReadiness::ready();
    }

    constexpr AutomationBlocker kTestLoadingScreen{ "TestLoadingScreen", &getTestLoadingReadiness, AutomationBlockScope::Start };

    /** @brief 첫 프레임에 판정 하나를 돌고 둘째 프레임에 @p body 를 시작하는 시나리오를 실제 실행기로 돌립니다. 로딩 화면은 시작 차단 조건으로 흉내 냅니다. */
    class RunnerUnderLoadingScreen
    {
    public:
        explicit RunnerUnderLoadingScreen( string_view body )
            : _domain{}
            , _blocker{ NamedEntryRegistry<AutomationBlocker>::subscribeEntry( &kTestLoadingScreen ) }
            , _input{}
            , _pRunner{ make_unique<AutomationRunner>( sw::make_shared<AutomationLogPolicy>() ) }
            , _bReady{ SW_FALSE }
            , _reserved{ 0 }
        {
            s_bLoadingShown = false;
            const bool bInputUp = InputSubsystemTestAccess::initialize( _input, sw::test::InputTestUtil::makeSettings() );
            _input.getInputMap().editDef()->bind( hashed_string( "EndTurn" ), InputKey::fromKey( Key::E ), ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
            string text = "<Scenario name=\"test.clock_hold\" fixedDelta=\"0.0166667\" startAfter=\"Immediately\">"
                          "<Expect watch=\"GlobalVariable.Value\" key=\"gv_scenarioWallScale\" equals=\"1\"/>";
            text += body;
            text += "<Pass/></Scenario>";
            _bReady = bInputUp && FileUtil::writeFile( _domain.makeDiskPath( "clock_hold.scenario.xml" ), text ).has_value() ? SW_TRUE : SW_FALSE;
            _pRunner->startFromPath( _domain.makeID( "clock_hold.scenario.xml" ), AbsolutePath{} );
        }

        ~RunnerUnderLoadingScreen()
        {
            _pRunner.reset(); // 가상 입력 붙임을 입력보다 먼저 푼다
            InputSubsystemTestAccess::shutdown( _input );
            s_bLoadingShown = false;
        }

        RunnerUnderLoadingScreen( const RunnerUnderLoadingScreen& )            = delete;
        RunnerUnderLoadingScreen& operator=( const RunnerUnderLoadingScreen& ) = delete;

        /** @brief 호스트 프레임 하나입니다. 게임이 `EndTurn` 누름을 봤으면 true 입니다. */
        bool runFrame( bool bLoadingShown )
        {
            s_bLoadingShown = bLoadingShown;
            _pRunner->onFrameBegin( _input );
            _input.beginFrame( RealSeconds{ 0.016f } );
            const bool bPressed = GameInputView( _input.getInputMap(), nullptr ).wasActionTriggered( hashed_string( "EndTurn" ) );
            (void)_pRunner->onFrameEnd( _input );
            _input.endFrame();
            return bPressed;
        }

        bool                    isReady() const { return _bReady == SW_TRUE && _pRunner->isActive(); }
        const AutomationRunner& getRunner() const { return *_pRunner; }

    private:
        test::ScopedScratchDomain    _domain; ///< 실행기는 에셋 id 만 받는다
        Subscription                 _blocker;
        InputSubsystem               _input;
        unique_ptr<AutomationRunner> _pRunner;
        uint8                        _bReady   : 1;
        [[maybe_unused]] uint8       _reserved : 7;
    };
} // namespace

/**
 * @brief [AutomationRunnerStepsTest] 로딩 화면이 뜬 프레임에 시작할 누름은 화면이 닫힌 프레임에 들어가고, 판정만 있는 프레임은 화면이 떠 있어도 센다
 * @details 회귀: 겹친 미니게임에서 돌아온 씬이 선 프레임에 로딩 화면이 게임 시간을 멈춰, 바로 적은 누름을 게임이 버렸다(card_room).
 */
SW_TEST_CASE( AutomationRunnerStepsTest, PressWaitsForTheLoadingScreen )
{
    RunnerUnderLoadingScreen run( "<Tap slot=\"Key.E\" hold=\"4\"/>" );
    SW_REQUIRE_TRUE( run.isReady() );
    SW_EXPECT_FALSE( run.runFrame( false ) );
    SW_EXPECT_EQUAL( 1u, run.getRunner().getFrameIndex() );
    SW_EXPECT_FALSE( run.runFrame( true ) );
    SW_EXPECT_EQUAL( 1u, run.getRunner().getFrameIndex() );
    SW_EXPECT_TRUE( run.runFrame( false ) );
    SW_EXPECT_EQUAL( 2u, run.getRunner().getFrameIndex() );
    SW_EXPECT_FALSE( run.runFrame( true ) );
    SW_EXPECT_EQUAL( 3u, run.getRunner().getFrameIndex() );
}

// 진행 구간은 게임이 흐른 프레임을 세는 것이라, 로딩 화면이 게임 시간을 멈춘 프레임에는 시작하지 않는다(그리는 진행 · 그리지 않는 진행 모두).
SW_TEST_CASE( AutomationRunnerStepsTest, AdvanceSimulationWaitsForTheLoadingScreen )
{
    for ( const utf8* pBody : { "<AdvanceSimulation frames=\"3\"/>", "<AdvanceSimulation frames=\"3\" render=\"true\"/><Screenshot file=\"a.ppm\" stability=\"None\"/>" } )
    {
        RunnerUnderLoadingScreen run( pBody );
        SW_REQUIRE_TRUE( run.isReady() );
        (void)run.runFrame( false );
        (void)run.runFrame( true );
        SW_EXPECT_TRUE( run.isReady() );
        SW_EXPECT_EQUAL( 1u, run.getRunner().getFrameIndex() );
    }
}

// 값이 하나도 없는 sequence 는 거칠 값이 없어 실행에서 늘 통과했다. 읽기에서 져야 한다.
SW_TEST_CASE( AutomationRunnerStepsTest, ExpectVisitedRejectsAnEmptySequence )
{
    using Util = AutomationStepTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\"a, b\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" is=\"a\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\"\"/>" ).has_value() );
    SW_EXPECT_FALSE( Util::validateSingleStep( "<ExpectVisited watch=\"GlobalVariable.Value\" key=\"x\" sequence=\" , \"/>" ).has_value() );
}

// 어느 시나리오도 쓰지 않는 단계 다섯 — 등록이 살아 있고 적어 둔 속성으로 읽히는지 본다(시나리오가 없어 이름이 바뀌거나 등록이 빠져도 드러나지 않았다).
SW_TEST_CASE( AutomationRunnerStepsTest, StepsWithoutAScenarioStillValidate )
{
    using Util = AutomationStepTestUtil;
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Wheel y=\"1\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Wheel x=\"0.5\" y=\"-1\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<CloseWindow within=\"2\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<CloseWindow/>" ).has_value() ); // 시한은 기본값이 있다
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Fail reason=\"not reached\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Fail/>" ).has_value() ); // 까닭은 적지 않아도 된다
    SW_EXPECT_TRUE( Util::validateSingleStep( "<Skip reason=\"no device\"/>" ).has_value() );
    SW_EXPECT_TRUE( Util::validateSingleStep( "<UILayoutDump file=\"layout.txt\"/>" ).has_value() );
}

SW_TEST_FILE_END()
