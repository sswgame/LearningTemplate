#include "pch.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"
#include "Engine/Platform/Input/Map/InputTriggerEvaluator.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"

#include "sw/config/ShippingHostDefaults.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestInputTriggerEvaluator )

using namespace sw;

namespace
{
    /** @struct InputTriggerEvaluatorTestAccess @brief `InputTriggerEvaluator` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InputTriggerEvaluatorTestAccess
    {
        static constexpr const utf8* kGetRequiredTapCount = "getRequiredTapCount";

        static uint32 getRequiredTapCount( const ActionBinding& binding ) { return test::ReflectedMethod<uint32( const ActionBinding& )>::callStatic<InputTriggerEvaluator>( kGetRequiredTapCount, binding ); }
    };
} // namespace

using sw::test::InputTestUtil;

namespace
{
    struct InputTriggerTestUtil
    {
        static constexpr float32 kStep = 0.01f;

        static ActionBinding makeBinding( ActionTrigger trigger, float32 triggerTime = 0.0f )
        {
            ActionBinding binding{};
            binding._trigger     = trigger;
            binding._triggerTime = Duration::fromSeconds( triggerTime );
            return binding;
        }

        static ActionBinding makeMouseBinding( ActionTrigger trigger )
        {
            ActionBinding binding           = makeBinding( trigger );
            binding._arrSlot[0]._deviceType = InputDeviceType::Mouse;
            return binding;
        }

        /** @brief 보이는 바인딩에 한 프레임을 흘리고 발화 여부를 돌려줍니다. */
        static bool step( const InputTriggerEvaluator& rules, const ActionBinding& binding, InputBindingState& state, bool bDown, float32 deltaSeconds = kStep, int2 mousePosition = int2{} )
        {
            InputTriggerEvaluator::BindingSample sample{};
            sample._mousePosition = mousePosition;
            sample._bDown         = bDown;
            sample._bPhysicalDown = bDown;
            sample._bLive         = true;
            rules.advance( binding, state, deltaSeconds, sample );
            const bool bFired = state._bTriggered == SW_TRUE;
            InputTriggerEvaluator::endFrame( state );
            return bFired;
        }
    };
    using Util = InputTriggerTestUtil;
} // namespace

/** @brief [InputTriggerRulesTest] Pressed · Released · Down 은 각자의 프레임에 발화한다 */
SW_TEST_CASE( InputTriggerRulesTest, EdgesAndLevel )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    InputBindingState           pressed{};
    SW_EXPECT_TRUE( Util::step( rules, Util::makeBinding( ActionTrigger::Pressed ), pressed, true ) );
    SW_EXPECT_FALSE( Util::step( rules, Util::makeBinding( ActionTrigger::Pressed ), pressed, true ) );

    InputBindingState released{};
    (void)Util::step( rules, Util::makeBinding( ActionTrigger::Released ), released, true );
    SW_EXPECT_TRUE( Util::step( rules, Util::makeBinding( ActionTrigger::Released ), released, false ) );

    InputBindingState down{};
    SW_EXPECT_TRUE( Util::step( rules, Util::makeBinding( ActionTrigger::Down ), down, true ) );
    SW_EXPECT_TRUE( Util::step( rules, Util::makeBinding( ActionTrigger::Down ), down, true ) );
    SW_EXPECT_FALSE( Util::step( rules, Util::makeBinding( ActionTrigger::Down ), down, false ) );
}

/** @brief [InputTriggerRulesTest] 눌린 채 보이게 된 입력은 새 누름이 아니다 — 메뉴를 연 키가 메뉴 안 동작을 발화시키지 않는다 */
SW_TEST_CASE( InputTriggerRulesTest, HeldWhileBecomingLiveIsNotAPress )
{
    const InputTriggerEvaluator          rules{ InputTestUtil::makeSettings() };
    const ActionBinding                  binding = Util::makeBinding( ActionTrigger::Pressed );
    InputBindingState                    state{};
    InputTriggerEvaluator::BindingSample hidden{};
    hidden._bPhysicalDown = true; // 장치는 눌렸지만 레이어가 꺼져 게임에는 안 보인다
    rules.advance( binding, state, Util::kStep, hidden );
    SW_EXPECT_FALSE( state._bTriggered == SW_TRUE );

    SW_EXPECT_FALSE( Util::step( rules, binding, state, true ) );
    (void)Util::step( rules, binding, state, false );
    SW_EXPECT_TRUE( Util::step( rules, binding, state, true ) ); // 보인 뒤 뗐다 다시 누르면 새 누름이다
}

/** @brief [InputTriggerRulesTest] 홀드는 문턱을 넘은 뒤 발화하고, 바인딩 시간이 맵 값보다 먼저다 */
SW_TEST_CASE( InputTriggerRulesTest, HoldThresholdUsesBindingTimeFirst )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    const ActionBinding         binding = Util::makeBinding( ActionTrigger::HoldThreshold, 0.5f );
    SW_EXPECT_NEAR( 0.5f, rules.getEffectiveTriggerTime( binding ), 0.0001f );
    SW_EXPECT_NEAR( rules.getSettings()._holdThreshold.toSecondsFloat32(), rules.getEffectiveTriggerTime( Util::makeBinding( ActionTrigger::HoldThreshold ) ), 0.0001f );

    InputBindingState state{};
    SW_EXPECT_FALSE( Util::step( rules, binding, state, true, 0.4f ) );
    SW_EXPECT_TRUE( Util::step( rules, binding, state, true, 0.2f ) );
}

/** @brief [InputTriggerRulesTest] Tap 과 HoldAndRelease 는 뗀 순간 누른 시간으로 갈린다 */
SW_TEST_CASE( InputTriggerRulesTest, TapAndHoldAndReleaseSplitByDuration )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    const ActionBinding         tap     = Util::makeBinding( ActionTrigger::Tap, 0.2f );
    const ActionBinding         longKey = Util::makeBinding( ActionTrigger::HoldAndRelease, 0.2f );

    InputBindingState shortTap{};
    (void)Util::step( rules, tap, shortTap, true, 0.1f );
    SW_EXPECT_TRUE( Util::step( rules, tap, shortTap, false ) );
    InputBindingState longTap{};
    (void)Util::step( rules, tap, longTap, true, 0.3f );
    SW_EXPECT_FALSE( Util::step( rules, tap, longTap, false ) );

    InputBindingState shortHold{};
    (void)Util::step( rules, longKey, shortHold, true, 0.1f );
    SW_EXPECT_FALSE( Util::step( rules, longKey, shortHold, false ) );
    InputBindingState longHold{};
    (void)Util::step( rules, longKey, longHold, true, 0.3f );
    SW_EXPECT_TRUE( Util::step( rules, longKey, longHold, false ) );
}

/** @brief [InputTriggerRulesTest] Pulse 는 간격마다 한 번이다 — 간격을 넘긴 뒤 매 프레임 쏘지 않고, 긴 프레임에도 한 번이다 */
SW_TEST_CASE( InputTriggerRulesTest, PulseFiresOncePerInterval )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    const ActionBinding         binding = Util::makeBinding( ActionTrigger::Pulse, 0.1f );
    InputBindingState           state{};
    uint32                      fired{ 0 };
    for ( uint32 frame = 0; frame < 25; ++frame ) // 0.25 초면 두 번
    {
        fired += Util::step( rules, binding, state, true ) ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 2u, fired );

    InputBindingState slow{};
    SW_EXPECT_TRUE( Util::step( rules, binding, slow, true, 0.35f ) );
    SW_EXPECT_FALSE( Util::step( rules, binding, slow, true, 0.01f ) );
    (void)Util::step( rules, binding, slow, false );
    SW_EXPECT_NEAR( 0.0f, slow._pulseTimer, 0.0001f ); // 뗀 뒤에는 처음부터 다시 잰다
}

/** @brief [InputTriggerRulesTest] Repeat 는 누를 때 한 번, 지연 뒤 간격마다 한 번이다 */
SW_TEST_CASE( InputTriggerRulesTest, RepeatFiresOnPressThenAfterDelay )
{
    InputSettings settings   = InputTestUtil::makeSettings();
    settings._navRepeatDelay = Duration::fromSeconds( 0.2 );
    settings._navRepeatRate  = Duration::fromSeconds( 0.1 );
    const InputTriggerEvaluator rules{ settings };
    const ActionBinding         binding = Util::makeBinding( ActionTrigger::Repeat );
    InputBindingState           state{};
    SW_EXPECT_TRUE( Util::step( rules, binding, state, true, 0.05f ) );  // 누름
    SW_EXPECT_FALSE( Util::step( rules, binding, state, true, 0.05f ) ); // 0.10
    SW_EXPECT_FALSE( Util::step( rules, binding, state, true, 0.05f ) ); // 0.15
    SW_EXPECT_TRUE( Util::step( rules, binding, state, true, 0.06f ) );  // 0.21: 지연을 넘은 첫 프레임
    SW_EXPECT_FALSE( Util::step( rules, binding, state, true, 0.05f ) ); // 0.26
    SW_EXPECT_TRUE( Util::step( rules, binding, state, true, 0.05f ) );  // 0.31: 간격 하나
}

/** @brief [InputTriggerRulesTest] 연타는 간격 안의 누름만 센다 — 간격을 넘기면 처음부터다 */
SW_TEST_CASE( InputTriggerRulesTest, DoubleTapCountsPressesInsideTheWindow )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    const ActionBinding         binding = Util::makeBinding( ActionTrigger::DoubleTap, 0.3f );
    InputBindingState           quick{};
    SW_EXPECT_FALSE( Util::step( rules, binding, quick, true ) );
    (void)Util::step( rules, binding, quick, false, 0.1f );
    SW_EXPECT_TRUE( Util::step( rules, binding, quick, true ) );

    InputBindingState slow{};
    SW_EXPECT_FALSE( Util::step( rules, binding, slow, true ) );
    (void)Util::step( rules, binding, slow, false, 0.5f );
    SW_EXPECT_FALSE( Util::step( rules, binding, slow, true ) );
}

/** @brief [InputTriggerRulesTest] MultiTap 은 정한 횟수에 쏘고 다시 센다. 2 미만은 2 로 읽는다 */
SW_TEST_CASE( InputTriggerRulesTest, MultiTapFiresAtItsCountAndRestarts )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    ActionBinding               binding = Util::makeBinding( ActionTrigger::MultiTap, 0.3f );
    binding._tapCount                   = 1;
    SW_EXPECT_EQUAL( 2u, InputTriggerEvaluatorTestAccess::getRequiredTapCount( binding ) );
    binding._tapCount = 3;
    SW_EXPECT_EQUAL( 3u, InputTriggerEvaluatorTestAccess::getRequiredTapCount( binding ) );

    InputBindingState state{};
    uint32            fired{ 0 };
    for ( uint32 press = 0; press < 6; ++press )
    {
        fired += Util::step( rules, binding, state, true ) ? 1u : 0u;
        (void)Util::step( rules, binding, state, false );
    }
    SW_EXPECT_EQUAL( 2u, fired );
}

/** @brief [InputTriggerRulesTest] 마우스 연타는 위치도 본다 — 멀리 떨어진 두 번은 더블클릭이 아니다. 키는 위치를 보지 않는다 */
SW_TEST_CASE( InputTriggerRulesTest, MouseDoubleClickNeedsNearbyPresses )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    const ActionBinding         mouse = Util::makeMouseBinding( ActionTrigger::DoubleTap );
    InputBindingState           distant{};
    (void)Util::step( rules, mouse, distant, true, Util::kStep, int2{ 0, 0 } );
    (void)Util::step( rules, mouse, distant, false, Util::kStep, int2{ 0, 0 } );
    SW_EXPECT_FALSE( Util::step( rules, mouse, distant, true, Util::kStep, int2{ 100, 0 } ) );

    InputBindingState nearby{};
    (void)Util::step( rules, mouse, nearby, true, Util::kStep, int2{ 0, 0 } );
    (void)Util::step( rules, mouse, nearby, false, Util::kStep, int2{ 0, 0 } );
    SW_EXPECT_TRUE( Util::step( rules, mouse, nearby, true, Util::kStep, int2{ 2, 0 } ) );

    const ActionBinding key = Util::makeBinding( ActionTrigger::DoubleTap );
    InputBindingState   keyState{};
    (void)Util::step( rules, key, keyState, true, Util::kStep, int2{ 0, 0 } );
    (void)Util::step( rules, key, keyState, false, Util::kStep, int2{ 0, 0 } );
    SW_EXPECT_TRUE( Util::step( rules, key, keyState, true, Util::kStep, int2{ 100, 0 } ) );
}

/** @brief [InputTriggerRulesTest] 끌기 문턱을 넘은 누름은 Click 이 아니고, Drag 는 처음 넘은 프레임에 한 번이다 */
SW_TEST_CASE( InputTriggerRulesTest, DragAndClickSplitByThreshold )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    const ActionBinding         drag  = Util::makeMouseBinding( ActionTrigger::Drag );
    const ActionBinding         click = Util::makeMouseBinding( ActionTrigger::Click );

    InputBindingState dragState{};
    SW_EXPECT_FALSE( Util::step( rules, drag, dragState, true, Util::kStep, int2{ 0, 0 } ) );
    SW_EXPECT_FALSE( Util::step( rules, drag, dragState, true, Util::kStep, int2{ 3, 0 } ) );
    SW_EXPECT_TRUE( Util::step( rules, drag, dragState, true, Util::kStep, int2{ 30, 0 } ) );
    SW_EXPECT_FALSE( Util::step( rules, drag, dragState, true, Util::kStep, int2{ 60, 0 } ) );

    InputBindingState stayed{};
    (void)Util::step( rules, click, stayed, true, Util::kStep, int2{ 0, 0 } );
    SW_EXPECT_TRUE( Util::step( rules, click, stayed, false, Util::kStep, int2{ 3, 0 } ) );

    InputBindingState moved{};
    (void)Util::step( rules, click, moved, true, Util::kStep, int2{ 0, 0 } );
    (void)Util::step( rules, click, moved, true, Util::kStep, int2{ 30, 0 } );
    SW_EXPECT_FALSE( Util::step( rules, click, moved, false, Util::kStep, int2{ 30, 0 } ) );

    // 끌기 표시는 그 누름으로 끝난다 — 다음 클릭은 클릭이다
    (void)Util::step( rules, click, moved, true, Util::kStep, int2{ 30, 0 } );
    SW_EXPECT_TRUE( Util::step( rules, click, moved, false, Util::kStep, int2{ 30, 0 } ) );
}

/** @brief [InputTriggerRulesTest] 키 · 패드 슬롯은 끌 수 없다 — 포인터가 움직여도 Click 이고 Drag 는 쏘지 않는다 */
SW_TEST_CASE( InputTriggerRulesTest, KeySlotsCannotDrag )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    const ActionBinding         click = Util::makeBinding( ActionTrigger::Click );
    InputBindingState           state{};
    (void)Util::step( rules, click, state, true, Util::kStep, int2{ 0, 0 } );
    (void)Util::step( rules, click, state, true, Util::kStep, int2{ 300, 0 } );
    SW_EXPECT_TRUE( Util::step( rules, click, state, false, Util::kStep, int2{ 300, 0 } ) );

    const ActionBinding drag = Util::makeBinding( ActionTrigger::Drag );
    InputBindingState   dragState{};
    (void)Util::step( rules, drag, dragState, true, Util::kStep, int2{ 0, 0 } );
    SW_EXPECT_FALSE( Util::step( rules, drag, dragState, true, Util::kStep, int2{ 300, 0 } ) );
}

/** @brief [InputTriggerRulesTest] 시간 칸이 없는 트리거의 유효 시간은 0 이다 */
SW_TEST_CASE( InputTriggerRulesTest, TriggersWithoutTimeReportZero )
{
    const InputTriggerEvaluator rules{ InputTestUtil::makeSettings() };
    SW_EXPECT_NEAR( 0.0f, rules.getEffectiveTriggerTime( Util::makeBinding( ActionTrigger::Pressed, 1.0f ) ), 0.0001f );
    SW_EXPECT_NEAR( 0.0f, rules.getEffectiveTriggerTime( Util::makeBinding( ActionTrigger::Click, 1.0f ) ), 0.0001f );
    SW_EXPECT_NEAR( rules.getSettings()._tapMax.toSecondsFloat32(), rules.getEffectiveTriggerTime( Util::makeBinding( ActionTrigger::Tap ) ), 0.0001f );
    SW_EXPECT_NEAR( rules.getSettings()._pulseInterval.toSecondsFloat32(), rules.getEffectiveTriggerTime( Util::makeBinding( ActionTrigger::Pulse ) ), 0.0001f );
}

/**
 * @brief [InputTriggerRulesTest] 엔진 설정 `_input` 에 스틱 데드존 칸이 없으면 엔진 설정 읽기가 진다
 * @details 데드존을 적지 않은 스틱 바인딩은 이 값을 쓴다. 코드 기본값은 없다. 변이: 칸의 `Required` 를 빼면 둘째 단언이 진다.
 */
SW_TEST_CASE( InputTriggerRulesTest, EngineConfigWithoutStickDeadzoneFailsToRead )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( shipping_host::kEngineConfigJSON, "EngineConfig.json (configure-time copy)" ) );
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    EngineConfig config;
    SW_REQUIRE_TRUE( ConfigSubsystem::readConfigJSON( config, *text, "complete" ) );
    SW_EXPECT_TRUE( config._input._stickDeadzone > 0.0f );

    // 칸 이름을 바꿔 칸을 뺀다(문서 API 에 키 지우기가 없다).
    const string_view key      = "\"_stickDeadzone\"";
    const size_t      keyIndex = text->find( key.data() );
    SW_REQUIRE_TRUE( keyIndex != string::npos );
    string missing = text->substr( 0, keyIndex );
    missing.append( "\"_unusedStickDeadzone\"" );
    missing.append( text->substr( keyIndex + key.size() ) );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    EngineConfig missingConfig;
    SW_EXPECT_FALSE( ConfigSubsystem::readConfigJSON( missingConfig, missing, "missing" ) );
}

/**
 * @brief [InputTriggerRulesTest] 엔진 설정 `_input` 에 패드 트리거 · 가상 커서 · 활성 장치 · UI 스틱 문턱 칸이 하나라도 없으면 엔진 설정 읽기가 진다
 * @details 칸마다 이름을 바꿔 뺀 문서를 읽는다. 변이: 어느 칸의 `Required` 를 빼면 그 칸에서 단언이 진다.
 */
SW_TEST_CASE( InputTriggerRulesTest, EngineConfigWithoutTriggerOrVirtualCursorFieldFailsToRead )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( shipping_host::kEngineConfigJSON, "EngineConfig.json (configure-time copy)" ) );
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    EngineConfig config;
    SW_REQUIRE_TRUE( ConfigSubsystem::readConfigJSON( config, *text, "complete" ) );
    SW_EXPECT_TRUE( config._input._triggerPressThreshold > 0.0f );
    SW_EXPECT_TRUE( config._input._virtualCursorSpeed > 0.0f );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    for ( const string_view key : { "\"_triggerDeadzone\"", "\"_triggerPressThreshold\"", "\"_virtualCursorSpeed\"", "\"_virtualCursorDeadzone\"", "\"_virtualCursorExponent\"", "\"_activeDeviceStickMagnitude\"",
                                    "\"_activeDeviceTriggerMagnitude\"", "\"_uiNavigationAxisMagnitude\"", "\"_uiStickNavigateMagnitude\"", "\"_uiStickReleaseMagnitude\"" } )
    {
        const size_t keyIndex = text->find( key.data() );
        SW_REQUIRE_TRUE( keyIndex != string::npos );
        string missing = text->substr( 0, keyIndex );
        missing.append( "\"_unusedInputField\"" );
        missing.append( text->substr( keyIndex + key.size() ) );
        EngineConfig missingConfig;
        SW_EXPECT_FALSE( ConfigSubsystem::readConfigJSON( missingConfig, missing, "missing" ) );
    }
}

SW_TEST_FILE_END()
