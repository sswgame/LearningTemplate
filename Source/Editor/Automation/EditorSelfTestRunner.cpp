#include "pch.h"

#include "Editor/Automation/EditorSelfTestRunner.h"

#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Automation/EditorStabilityWait.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"

#include "Framework/HostFrameTestRun.h"
#include "Framework/TestResultLine.h"
#include "Framework/TestRunner.h"
#include "Framework/TestStepContext.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @class EditorSelfTestSessionSubsystem
         * @brief 에디터 자체 테스트 실행 하나와 그 결과의 소유자입니다. 에디터 서브시스템이라 에디터 범위와 함께 생기고 사라진다(`SW_EDITOR_SUBSYSTEM`).
         * @details 실행기(`test::TestRunner`)는 `test::HostFrameTestRun` 의 스레드에서 돌고, 이 서브시스템은 프레임마다 실행기가 맡긴 본문을 부른다.
         *          본문이 `TestStep::WaitStable` 을 돌려주면 에디터가 멈출 때까지(`EditorStabilityWait`) 다음 본문을 부르지 않는다. 첫 케이스 앞에서도 한 번 기다린다(기동 직후 패널 · 도킹이 자리 잡는다).
         *          실행기가 케이스 판정을 알리는 콜백(`_onCaseResult`)은 실행기 스레드에서 오지만, 그때 이 스레드는 `runPendingCall` 안에서 실행기를 기다리므로 결과 목록을 함께 만지지 않는다.
         */
        class EditorSelfTestSessionSubsystem final : public EditorSubsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "EditorSelfTestSessionSubsystem", MemoryTag::Editor );

            EditorSelfTestSessionSubsystem()
                : _pRun{}
                , _stabilityWait{}
                , _listResult{}
                , _filter{}
                , _passedCount{ 0 }
                , _failedCount{ 0 }
                , _skippedCount{ 0 }
                , _resultRevision{ 0 }
                , _bMarksWereEnabled{ SW_FALSE }
                , _bStableForPending{ SW_FALSE }
                , _bStopping{ SW_FALSE }
            {
            }

            bool                                        isRunning() const { return _pRun != nullptr; }
            const vector<EditorSelfTestRunner::Result>& getResults() const { return _listResult; }
            uint32                                      getResultRevision() const { return _resultRevision; }

            /** @brief 새 실행을 시작합니다. 도는 실행이 있거나 거르개가 비면 false 입니다. */
            bool requestRun( string_view filter )
            {
                if ( _pRun != nullptr || filter.empty() )
                    return false;
                _listResult.clear();
                ++_resultRevision;
                _filter            = string( filter );
                _passedCount       = 0;
                _failedCount       = 0;
                _skippedCount      = 0;
                _bStableForPending = SW_FALSE;
                // 테스트가 도는 동안 패널이 누를 위젯의 레이블을 적는다(EditorAutomationTags::note). 끝나면 시작 전 상태로 되돌린다.
                _bMarksWereEnabled = EditorAutomationTags::isEnabled() ? SW_TRUE : SW_FALSE;
                (void)EditorAutomationTags::setEnabled( true ); // 이 서브시스템이 있으니 에디터 범위도 있다
                SW_LOG_INFO_ID( "EditorSelfTest.RunningEditorSelfTests", "Running editor self tests matching '%#'", _filter.c_str() );

                test::TestRunParams params;
                params._filter        = _filter;
                params._sourceFolder  = EditorSelfTestCase::kSourceFolder;
                params._pCrashHandler = editor::EditorSubsystem::findSubsystem<CrashHandler>(); // 크래시 보고에 도는 케이스가 남는다
                params._onCaseResult  = Delegate<void( const test::TestRunParams::CaseResult& )>( [this]( const test::TestRunParams::CaseResult& caseResult )
                { recordResult( caseResult ); } );
                _pRun                 = make_unique<test::HostFrameTestRun>( std::move( params ) );
                // 첫 케이스 앞에서 에디터가 멈추기를 기다린다 — 기동 직후 패널이 처음 그려지고 기본 도킹이 자리 잡는다.
                _stabilityWait.emplace();
                return true;
            }

            /** @brief 사람이 읽는 진행 상태입니다(`EditorSelfTestRunner::describeProgress`). */
            string describeProgress() const
            {
                if ( _pRun == nullptr )
                    return "not running";
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%# case(s) finished", static_cast<uint32>( _listResult.size() ) );
                if ( _listResult.empty() == false )
                    textBuilder.appendFormat( ", last %#", _listResult.back()._id );
                const test::TestStepContext* pContext = test::TestStepContext::findRunningStepContext();
                if ( pContext != nullptr )
                    textBuilder.appendFormat( ", running case at step %#", pContext->getStepIndex() );
                if ( _stabilityWait.has_value() )
                    textBuilder.appendFormat( ", waiting for %#", _stabilityWait->describeWait() );
                return textBuilder.toString();
            }

            /** @brief 실행을 한 프레임 진행합니다. 실행이 없으면 아무것도 하지 않는다. */
            void advanceFrame()
            {
                if ( _pRun == nullptr )
                    return;

                // 정지를 기다리는 동안은 본문을 부르지 않는다. 진행 중인 일에는 시한이 없고(`ScreenStabilityState`), 할 일 없이 화면이 계속 움직이면 맡긴 케이스의 실패다.
                if ( _stabilityWait.has_value() )
                {
                    const AutomationReadiness readiness = _stabilityWait->advance( editor::EditorSceneUtil::getActiveObjectManager() );
                    const bool                bStalled  = readiness.isWaiting() && _stabilityWait->isStalled();
                    if ( readiness.isWaiting() && bStalled == false )
                        return;
                    // 실행기는 맡긴 본문을 기다리는 중이라 케이스가 열려 있다 — 실패가 그 케이스로 간다.
                    if ( bStalled )
                        (void)test::TestRunner::checkCondition( false, _stabilityWait->describeOscillation().c_str() );
                    _stabilityWait.reset();
                    _bStableForPending = SW_TRUE;
                }

                const optional<test::TestStep> wait = _pRun->findPendingWait();
                if ( wait.has_value() )
                {
                    if ( *wait == test::TestStep::WaitStable && _bStableForPending == SW_FALSE )
                    {
                        _stabilityWait.emplace();
                        return;
                    }
                    _bStableForPending = SW_FALSE;
                    _pRun->runPendingCall(); // 돌아오면 실행기가 다음 본문을 맡겼거나 끝났다
                    return;
                }
                if ( _pRun->isFinished() )
                    finish();
            }

            /**
             * @brief 시나리오 체인의 다음 단계 앞에서 결과를 비우고, 아직 도는 실행은 거둡니다(새 프로세스처럼).
             * @details 결과가 남으면 Test Runner 를 다루는 단계(`test_runner`)가 통과 수 0 에서 시작하지 못한다. 앞 단계가 시한에 걸려 실행이 남으면
             *          그 케이스가 다음 단계 동안 패널을 열고 닫아 뒤 단계가 지고, 남은 케이스의 실패 줄이 뒤 단계의 로그 게이트에 걸린다(cdc2a5d054 의 self_tests → sequencer_playback · shading_path_view · shadow_cascade_view).
             *          언리얼 Automation 도 테스트가 시한에 걸리면 남은 latent command 를 버린다. 거두는 동안 실행기가 알리는 남은 케이스는 기록하지 않는다 — 앞 단계는 이미 시간 초과로 졌다.
             */
            void resetToFreshEditor() override
            {
                if ( _pRun != nullptr )
                {
                    SW_LOG_INFO_ID( "EditorSelfTest.RunCancelled", "앞 단계가 남긴 에디터 자체 테스트 실행을 거둔다(%#)", describeProgress().c_str() );
                    // 도중인 케이스의 프로브 상태는 여기(호스트 스레드)서 놓는다. 실행기 스레드는 맡긴 본문을 기다리는 중이라 지금 만지지 않고,
                    // 그대로 두면 컨텍스트가 실행기 스레드에서 사라지며 프로브 소멸자가 호스트 쪽 콜백 · 등록을 그 스레드에서 되돌린다(`TestStepContext::clearTestState`).
                    if ( test::TestStepContext* pContext = test::TestStepContext::findRunningStepContext() )
                        pContext->clearTestState();
                    _bStopping = SW_TRUE;
                    _pRun.reset(); // 소멸자가 남은 본문을 부르지 않고 실행기 스레드를 끝까지 보낸 뒤 합류한다
                    _bStopping = SW_FALSE;
                    _stabilityWait.reset();
                    _bStableForPending = SW_FALSE;
                    (void)EditorAutomationTags::setEnabled( _bMarksWereEnabled == SW_TRUE );
                }
                _listResult.clear();
                ++_resultRevision;
            }

        private:
            /** @brief 케이스 판정 하나를 결과 목록과 로그에 남깁니다(실행기의 케이스 줄 꼴). 실패는 오류 로그라 `[Error]` 를 세는 쪽도 본다. */
            void recordResult( const test::TestRunParams::CaseResult& caseResult )
            {
                if ( _bStopping == SW_TRUE )
                    return; // 거두는 중이다(`resetToFreshEditor`) — 실행기 스레드가 부르지만 이 스레드는 합류를 기다리므로 깃발을 함께 만지지 않는다
                if ( caseResult._bSkipped )
                {
                    ++_skippedCount; // 통과 · 실패 어느 쪽으로도 세지 않는다(실행기가 까닭을 찍는다)
                    return;
                }
                EditorSelfTestRunner::Result result;
                result._id         = caseResult._pName;
                result._reason     = string( caseResult._firstFailure );
                result._frameCount = caseResult._stepCount;
                result._bPassed    = caseResult._bPassed;
                _listResult.push_back( result );
                ++_resultRevision;
                if ( caseResult._bPassed )
                {
                    ++_passedCount;
                    SW_LOG_INFO_ID( "EditorSelfTest.CaseLine", "[       OK ] %#", caseResult._pName );
                }
                else
                {
                    ++_failedCount;
                    SW_LOG_ERROR_ID( "EditorSelfTest.CaseFailed", "[  FAILED  ] %# - %#", caseResult._pName, result._reason.c_str() );
                }
            }

            /**
             * @brief 실행이 끝났다. 끝 줄 `EDITOR_TEST_RESULT=<PASSED|FAILED> run=… failed=… skipped=…`(`test::TestResultLine`)을 로그에 남긴다.
             * @details 맞는 케이스가 없거나 거르개가 틀린 실행(실행기가 진 실행)은 진 케이스가 없어도 `FAILED` 다. 이름을 잘못 적은 실행이 초록으로 보이면 안 된다.
             */
            void finish()
            {
                const bool bPassed = _pRun->hasPassed() && _failedCount == 0;
                _pRun.reset();
                (void)EditorAutomationTags::setEnabled( _bMarksWereEnabled == SW_TRUE );
                utf8 arrLine[constant::buffer::kMax256];
                test::TestResultLine::format( arrLine, constant::buffer::kMax256, test::TestResultLine::Type::EditorTest, bPassed ? "PASSED" : "FAILED",
                                              {
                                                  {    "run", _passedCount + _failedCount + _skippedCount},
                                                  { "failed",                                _failedCount},
                                                  {"skipped",                               _skippedCount}
                } );
                if ( bPassed )
                    SW_LOG_INFO_ID( "EditorSelfTest.CaseLine", "%#", arrLine );
                else
                    SW_LOG_ERROR_ID( "EditorSelfTest.CaseFailed", "%#", arrLine );
            }

        private:
            unique_ptr<test::HostFrameTestRun>   _pRun;          ///< 도는 실행. 없으면 실행이 없다
            optional<EditorStabilityWait>        _stabilityWait; ///< 에디터가 멈추기를 기다리는 중이면 있다(그동안 본문을 부르지 않는다)
            vector<EditorSelfTestRunner::Result> _listResult;
            string                               _filter;
            uint32                               _passedCount;
            uint32                               _failedCount;
            uint32                               _skippedCount;
            uint32                               _resultRevision;        ///< `_listResult` 가 바뀔 때마다 오른다(`EditorSelfTestRunner::getResultRevision`)
            uint8                                _bMarksWereEnabled : 1; ///< 시작 전 레이블 기록 상태(끝나면 되돌린다)
            uint8                                _bStableForPending : 1; ///< 맡긴 본문 앞의 정지 대기를 마쳤다(`WaitStable` 본문을 두 번 기다리지 않는다)
            uint8                                _bStopping         : 1; ///< 남은 실행을 거두는 중이다(그동안 알려 오는 케이스 판정은 버린다)
        };

        /** @brief 실행이 있으면 실행기가 맡긴 케이스 본문을 이번 프레임에 부릅니다. 끝났으면 결과를 남깁니다. ImGui 프레임 안에서 호출합니다. */
        void runFrame()
        {
            EditorSelfTestSessionSubsystem* pSession = EditorSubsystem::findSubsystem<EditorSelfTestSessionSubsystem>();
            if ( pSession != nullptr ) // 에디터 범위가 없으면 돌릴 실행도 없다
                pSession->advanceFrame();
        }
    } // namespace

    SW_EDITOR_SUBSYSTEM( EditorSelfTestSessionSubsystem );

    bool EditorSelfTestRunner::requestRun( string_view filter )
    {
        EditorSelfTestSessionSubsystem* pSession = EditorSubsystem::findSubsystem<EditorSelfTestSessionSubsystem>();
        return pSession != nullptr && pSession->requestRun( filter );
    }

    bool EditorSelfTestRunner::isRunning()
    {
        const EditorSelfTestSessionSubsystem* pSession = EditorSubsystem::findSubsystem<EditorSelfTestSessionSubsystem>();
        return pSession != nullptr && pSession->isRunning();
    }

    string EditorSelfTestRunner::describeProgress()
    {
        const EditorSelfTestSessionSubsystem* pSession = EditorSubsystem::findSubsystem<EditorSelfTestSessionSubsystem>();
        return pSession != nullptr ? pSession->describeProgress() : string( "not running" );
    }

    vector_reference<const EditorSelfTestRunner::Result> EditorSelfTestRunner::getResults()
    {
        const EditorSelfTestSessionSubsystem* pSession = EditorSubsystem::findSubsystem<EditorSelfTestSessionSubsystem>();
        if ( pSession == nullptr )
            return {};
        return pSession->getResults();
    }

    uint32 EditorSelfTestRunner::getResultRevision()
    {
        const EditorSelfTestSessionSubsystem* pSession = EditorSubsystem::findSubsystem<EditorSelfTestSessionSubsystem>();
        return pSession != nullptr ? pSession->getResultRevision() : 0u;
    }

    // 셸(EditorFrameSteps.cpp)이 자체 테스트를 모르게 이 단계는 자체 테스트 쪽이 등록한다(언리얼 Automation 이 Developer 모듈에서 틱을 거는 자리).
    SW_EDITOR_REGISTER( EditorFrameStepRegistration, SelfTest, { "selfTest", EditorFrameStepOrder::kSelfTest }, &runFrame );
} // namespace sw::editor
