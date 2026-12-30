#include "pch.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGameInputView )

using namespace sw;

namespace
{
    /** @struct GameInputViewTestAccess @brief `GameInputView` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameInputViewTestAccess
    {
        static constexpr const utf8* kIsActionBlocked = "isActionBlocked";

        static bool isActionBlocked( const GameInputView& self, const hashed_string& action ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kIsActionBlocked, action ); }
    };

    /** @brief 답을 정해 둔 입력 포획 질의입니다. */
    struct GameInputViewTestUtil final : public IInputCaptureQuery
    {
        bool _bGameInputCaptured{ false }; //
        bool _bActionCaptured{ false };    //

        bool isGameInputCaptured() const override { return _bGameInputCaptured; }
        bool isActionCaptured( const InputMap& inputMap, const hashed_string& action ) const override
        {
            (void)inputMap;
            (void)action;
            return _bActionCaptured;
        }
        bool shouldShowCursor() const override { return false; }
    };

    /**
     * @brief 처음 @p capturedFrames 프레임 동안 게임 입력이 막힌 채 프레임 0 에 적은 네 프레임 누름을 흘리고, 게임이 본 발동 수를 돌려줍니다.
     * @param bHoldStart 막힌 프레임에 시작하는 누름을 자동화 실행기(`AutomationRunner::holdClockForBlockers`)처럼 한 프레임씩 밉니다.
     */
    uint32 countTriggersAfterCapture( uint32 capturedFrames, bool bHoldStart )
    {
        InputSubsystem input;
        if ( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) == false )
            return 0;
        const hashed_string endTurn( "EndTurn" );
        input.getInputMap().editDef()->bind( endTurn, InputKey::fromKey( Key::E ), ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
        VirtualInputScript    script;
        const bool            bAdded     = script.addTap( 0, InputKey::fromKey( Key::E ), 4 );
        Subscription          attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive );
        GameInputViewTestUtil capture;
        const GameInputView   view( input.getInputMap(), &capture );
        uint32                triggerCount = 0;
        for ( uint32 frame = 0; bAdded && frame < capturedFrames + 8; ++frame )
        {
            capture._bGameInputCaptured = frame < capturedFrames;
            const uint32 virtualFrame   = input.getVirtualFrameIndex( script );
            const bool   bHoldsFrame    = bHoldStart && capture._bGameInputCaptured;
            if ( bHoldsFrame && script.hasControlStartingAt( virtualFrame ) )
                script.delayEventsFrom( virtualFrame, 1 );
            input.beginFrame( RealSeconds{ 0.016f } );
            triggerCount += view.wasActionTriggered( endTurn ) ? 1u : 0u;
            input.endFrame();
        }
        attachment.reset();
        InputSubsystemTestAccess::shutdown( input );
        return triggerCount;
    }
} // namespace

/**
 * @brief [GameInputViewTest] 질의가 없으면 거르지 않고, 액션을 먹었거나 게임 입력이 막혔으면 막는다
 */
SW_TEST_CASE( GameInputViewTest, BlocksOnlyWhatTheCaptureQueryReports )
{
    const InputMap      inputMap;
    const hashed_string action( "Jump" );
    SW_EXPECT_FALSE( GameInputViewTestAccess::isActionBlocked( GameInputView( inputMap, nullptr ), action ) );

    GameInputViewTestUtil capture;
    SW_EXPECT_FALSE( GameInputViewTestAccess::isActionBlocked( GameInputView( inputMap, &capture ), action ) );

    capture._bActionCaptured = true;
    SW_EXPECT_TRUE( GameInputViewTestAccess::isActionBlocked( GameInputView( inputMap, &capture ), action ) );

    capture._bActionCaptured    = false;
    capture._bGameInputCaptured = true;
    SW_EXPECT_TRUE( GameInputViewTestAccess::isActionBlocked( GameInputView( inputMap, &capture ), action ) );
}

/**
 * @brief [GameInputViewTest] 로딩 화면이 막은 프레임에 시작한 누름은 막힘이 풀린 뒤 쥔 채여도 발동하지 않고, 막힌 동안 시작을 밀면 풀린 첫 프레임에 한 번 발동한다
 * @details 회귀: 겹친 미니게임에서 돌아온 씬이 선 프레임에는 로딩 화면이 한두 프레임 더 떠 있어, 바로 적은 시나리오의 누름이 사라졌다(card_room).
 */
SW_TEST_CASE( GameInputViewTest, PressStartedWhileCapturedNeverTriggers )
{
    SW_EXPECT_EQUAL( 1u, countTriggersAfterCapture( 0, false ) );
    SW_EXPECT_EQUAL( 0u, countTriggersAfterCapture( 1, false ) );
    SW_EXPECT_EQUAL( 1u, countTriggersAfterCapture( 1, true ) );
    SW_EXPECT_EQUAL( 1u, countTriggersAfterCapture( 3, true ) );
}

SW_TEST_FILE_END()
