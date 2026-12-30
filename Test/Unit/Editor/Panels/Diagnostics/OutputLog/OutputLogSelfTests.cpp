/**
 * @file OutputLogSelfTests.cpp
 * @brief Output Log(콘솔) 창의 에디터 자체 테스트입니다. 태그 필터와 입력란 개발 명령이 대상입니다.
 */
#include "pch.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/DevConsole.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Diagnostics/OutputLog/OutputLogPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"

#include "Unit/Editor/Panels/Diagnostics/OutputLog/OutputLogPanelTestAccess.h"
#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"

#include <imgui.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( OutputLogSelfTests )

    namespace
    {
        struct OutputLogSelfTestsInternal
        {
            static constexpr const utf8* kProbeTag = "SelfTestDevTools";

            // ------------------------------------------------------------------------------
            // console.tagFilter: 숨긴 태그의 로그 행은 Output Log 에 나오지 않고, 다시 켜면 나온다
            // ------------------------------------------------------------------------------
            static test::TestStep runConsoleTagFilter( test::TestStepContext& context )
            {
                constexpr const utf8* kProbeMessage = "console tag filter probe";
                (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<OutputLogPanel>( true );
                OutputLogPanel* pConsole = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<OutputLogPanel>();
                if ( context.expect( pConsole != nullptr, "no console panel" ) == false )
                    return test::TestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    // 스냅숏은 패널을 그릴 때 채운다 — 케이스 순서가 섞이면 앞 케이스가 같은 도크의 다른 탭을 앞에 둘 수 있어 이 패널을 앞으로 띄운다.
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( pConsole->getPanelTitle() ).c_str() );
                    sw::editor::OutputLogPanelTestAccess::getTagFilter( *pConsole ).setTagVisible( kProbeTag, false );
                    SW_LOG_INFO_ID( "SelfTestDevTools.Probe", "%#", kProbeMessage );
                    return test::TestStep::Continue;
                }
                // 로거는 비동기이므로 행이 패널에 도착할 때까지 기다린다.
                if ( sw::editor::OutputLogPanelTestAccess::isMessageInSnapshot( *pConsole, kProbeMessage ) == false && stepIndex < EditorSelfTestUtil::kMaxWaitFrame )
                    return test::TestStep::Continue;
                if ( sw::editor::OutputLogPanelTestAccess::getTagFilter( *pConsole ).isTagVisible( kProbeTag ) == false )
                {
                    (void)context.expect( sw::editor::OutputLogPanelTestAccess::isMessageInSnapshot( *pConsole, kProbeMessage ), "the probe log line never reached the console" );
                    (void)context.expect( sw::editor::OutputLogPanelTestAccess::isMessageVisible( *pConsole, kProbeMessage ) == false, "a hidden tag's line is still listed" );
                    sw::editor::OutputLogPanelTestAccess::getTagFilter( *pConsole ).setTagVisible( kProbeTag, true );
                    return test::TestStep::Continue;
                }
                (void)context.expect( sw::editor::OutputLogPanelTestAccess::isMessageVisible( *pConsole, kProbeMessage ), "showing the tag again did not bring its line back" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // console.rowsFollowSnapshot: 새 줄이 그리기용 복사본을 바꾼 프레임에도 툴바는 새 복사본으로 지은 보이는 목록을 읽는다.
            // 복사본(deque)이 커지거나 앞줄을 빼면 옛 주소가 풀린다. 툴바가 그 프레임에 옛 목록을 읽으면 `drawConsoleToolbar` 의 단언이 진다.
            // ------------------------------------------------------------------------------
            static test::TestStep runConsoleRowsFollowSnapshot( test::TestStepContext& context )
            {
                constexpr const utf8* kLastMessage = "console rows follow snapshot probe last";
                constexpr uint32      kBurstCount  = 64; // 복사본이 한 번은 저장소를 키우도록 여러 줄을 한 프레임에 보낸다
                (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<OutputLogPanel>( true );
                OutputLogPanel* pConsole = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<OutputLogPanel>();
                if ( context.expect( pConsole != nullptr, "no console panel" ) == false )
                    return test::TestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( pConsole->getPanelTitle() ).c_str() ); // 스냅숏은 패널을 그릴 때 채운다
                    for ( uint32 index = 0; index < kBurstCount; ++index )
                    {
                        SW_LOG_INFO_ID( "SelfTestDevTools.Burst", "console rows follow snapshot probe %#", index );
                    }
                    SW_LOG_INFO_ID( "SelfTestDevTools.Burst", "%#", kLastMessage );
                    return test::TestStep::Continue;
                }
                // 로거는 비동기다. 마지막 줄이 보이는 목록에 들 때까지 그린다.
                const bool bVisible = sw::editor::OutputLogPanelTestAccess::isMessageVisible( *pConsole, kLastMessage );
                if ( bVisible == false && stepIndex < EditorSelfTestUtil::kMaxWaitFrame )
                    return test::TestStep::Continue;
                (void)context.expect( bVisible, "the burst's last line never reached the console's visible rows" );
                return test::TestStep::Done;
            }

            // ------------------------------------------------------------------------------
            // console.devCommands: Output Log 의 입력란 콘솔이 개발 명령을 실행하고, 에디터가 등록한 명령이 레지스트리에 있으며, 응답이 로그에 보인다
            // ------------------------------------------------------------------------------
            static test::TestStep runConsoleDevCommands( test::TestStepContext& context )
            {
                (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<OutputLogPanel>( true );
                OutputLogPanel* pConsole = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<OutputLogPanel>();
                if ( context.expect( pConsole != nullptr, "no console panel" ) == false )
                    return test::TestStep::Done;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    ImGui::SetWindowFocus( EditorPanelTitles::makeWindowID( pConsole->getPanelTitle() ).c_str() ); // 스냅숏은 패널을 그릴 때 채운다
                    (void)context.expect( editor::EditorSubsystem::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "select.tag" ) != nullptr, "the editor module did not register its dev commands" );
                    (void)context.expect( sw::editor::OutputLogPanelTestAccess::getDevConsole( *pConsole ).submit( "timescale 0.75" ) == DevConsoleResult::Ok, "timescale failed in the editor console" );
                    // 정한 배율을 본다 — 멈춘 편집기는 첫 Play 까지 로딩 화면의 정지 요청이 남아 실효 배율(`get`)이 0 이다.
                    (void)context.expect( editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().getSetting() == 0.75f, "the console command did not change the time scale" );
                    editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().set( 1.0f );
                    return test::TestStep::Continue;
                }
                const bool bPaused = editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().isPaused(); // 멈춘 편집기에서는 바뀌지 않는다
                const bool bShown  = sw::editor::OutputLogPanelTestAccess::isMessageInSnapshot( *pConsole, bPaused ? "> timescale 0.75 : time scale = 0.75 (paused)" : "> timescale 0.75 : time scale = 0.75" );
                if ( bShown == false && stepIndex < EditorSelfTestUtil::kMaxWaitFrame )
                    return test::TestStep::Continue;
                (void)context.expect( bShown, "the console reply never reached the Output Log" );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( console, tagFilter, &OutputLogSelfTestsInternal::runConsoleTagFilter )
    SW_EDITOR_SELF_TEST( console, devCommands, &OutputLogSelfTestsInternal::runConsoleDevCommands )
    SW_EDITOR_SELF_TEST( console, rowsFollowSnapshot, &OutputLogSelfTestsInternal::runConsoleRowsFollowSnapshot )

    SW_TEST_FILE_END()
} // namespace sw::editor
