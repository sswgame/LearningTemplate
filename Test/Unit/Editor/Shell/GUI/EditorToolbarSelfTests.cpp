/**
 * @file EditorToolbarSelfTests.cpp
 * @brief 상단 툴바와 명령 팔레트가 쓰는 등록 줄의 에디터 자체 테스트입니다. 자동 플레이 버튼과 등록 항목 커맨드 예제(`selftest.ping`)가 대상입니다.
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Diagnostics/Interface/GameAutoplay.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"

#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"
#include "Unit/Editor/Shell/GUI/Model/EditorPlayToolbarViewModelTestAccess.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( EditorToolbarSelfTests )

    namespace
    {
        // ------------------------------------------------------------------------------
        // toolbar.autoplayButton: 게임이 자동 플레이를 등록하면 상단 툴바에 버튼이 생기고, 스위치가 그 게임의 값을 켠다
        // ------------------------------------------------------------------------------
        struct AutoplayTestState
        {
            static test::TestStep runAutoplayButton( test::TestStepContext& context )
            {
                AutoplayTestState& testState     = context.getTestState<AutoplayTestState>();
                const uint32       stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    testState._registration._pValue = &testState._value;
                    testState._pAutoRegister        = make_unique<GameAutoplayRegistration::AutoRegister>( &testState._registration );
                    return test::TestStep::Continue;
                }
                const bool bDrawn = sw::editor::EditorPlayToolbarViewModelTestAccess::getUIState( EditorSubsystem::getInEditorScope<EditorMainFrameSubsystem>().getPlayToolbar() )._bAutoplayOffered != SW_FALSE;
                if ( bDrawn == false && stepIndex < EditorSelfTestUtil::kMaxWaitFrame )
                    return test::TestStep::Continue;
                (void)context.expect( bDrawn, "the editor toolbar never offered the autoplay button for a registered game" );
                testState._registration.setEnabled( true );
                (void)context.expect( static_cast<int32>( testState._value ) == 1, "the autoplay switch did not turn the game's variable on" );
                testState._pAutoRegister.reset();
                testState._value = 0;
                return test::TestStep::Done;
            }

        private:
            GlobalValue<int32>                _value{ 0 };
            GameAutoplayRegistration          _registration{ "SelfTestGame", "AI plays the self test", "gv_selfTestAutoPlay", nullptr };
            unique_ptr<GameAutoplayRegistration::AutoRegister> _pAutoRegister;
        };

        /** @brief 등록 항목 커맨드(`selftest.ping`)의 동작입니다. 로그 한 줄을 남기며, 시나리오 `command_palette` 가 이 로그를 확인합니다. */
        void runPingCommand()
        {
            SW_LOG_INFO_ID( "SelfTest.RegistrationRan", "Self-test registration command ran" );
        }
    } // namespace

    SW_EDITOR_SELF_TEST( toolbar, autoplayButton, &AutoplayTestState::runAutoplayButton )
    // 등록 항목 커맨드의 예제다. 한 줄로 추가한 커맨드가 팔레트에 나온다. 메뉴를 정하지 않으면 팔레트와 단축키만 쓴다.
    SW_EDITOR_COMMAND( SelfTestPing, "selftest.ping", "Self Test Ping", "A command used by self-tests and scenarios - writes one log line",
                       EditorCommandInfo( "SelfTest", SW_EDITOR_ICON_NAME( "Bug" ) ), &runPingCommand, nullptr, NoScene, nullptr );

    SW_TEST_FILE_END()
} // namespace sw::editor
