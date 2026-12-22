/**
 * @file EditorCaptureAutomationSteps.cpp
 * @brief 자동화 시나리오 단계 `CaptureEditorUI` 를 구현합니다. 에디터 UI 전체(패널 + 플로팅 창)를 PNG 로 찍고 튼튼한 지표를 단언합니다.
 * @details `<CaptureEditorUI file="ui/hierarchy.png" maxMagentaFraction="0" maxClippedWindows="0"/>`. 경로는 시나리오 출력 폴더 기준이다(`<Screenshot>` 과 같다).
 *          단계는 차례가 오면 에디터가 멈출 때까지(`EditorStabilityWait` — `<EditorWaitStable/>` 와 같은 판정: 창 배치 · 씬 · 에셋 · 에디터 백그라운드 잡 · 뒤에 끝날 일),
 *          이어서 창 내용이 자리 잡을 때까지(보이는 창의 위치 · 크기 · 내용 크기 · 스크롤이 연속 `kLayoutStableFrames` 프레임 같을 때까지) 기다린 뒤
 *          캡처를 요청하고, 파일이 써질 때까지 시나리오 시계를 붙잡는다(`holdUntilReady`). 패널 배치에 맞춘 임의의 프레임 대기 없이 실제 준비 상태를 기다린다
 *          (언리얼 Automation Driver · Playwright 의 자동 대기와 같은 방식).
 *          지표는 둘이다.
 *          - `maxMagentaFraction`: 마젠타 픽셀 비율 상한(적지 않으면 0). 빠진 텍스처 · 디버그 색이 UI 에 섞이면 오른다.
 *            비율은 쓰기 워커가 내므로 판정은 시나리오 끝(`<Pass/>`)에서 한다 - 실패 줄은 그 단계를 가리키지만 시나리오 끝에 적힌다.
 *          - `maxClippedWindows`: 내용이 창보다 큰데 스크롤바가 없어 잘린 창 수 상한. 어느 창인지는 실패 줄에 이름으로 남는다.
 *          `everyBackend="true"` 는 판정이 아니라 나누기다 — 찍은 그림이 렌더러에서 나와(미리보기 · 썸네일 · 씬 뷰) 모든 백엔드에서 볼 값이 있는 캡처에만 적는다.
 *          이미지 자체(골든)는 비교하지 않는다. 글꼴 래스터와 DPI 가 기계마다 달라 같은 기계 · 같은 설정에서만 의미가 있다. 결과 파일은 같은 기계에서 `docs/agents/EditorUI.md` 체크리스트로 직접 본다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

#include "Editor/Automation/EditorScenarioStepValidation.h"
#include "Editor/Automation/EditorStabilityWait.h"
#include "Editor/Common/Backend/EditorUICaptureSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorCaptureStepsInternal
        {
            /** @brief 레이아웃이 자리 잡을 때까지와 캡처가 써질 때까지 붙잡는 최대 프레임입니다. 렌더 큐 깊이와 GPU 읽기보다 넉넉하다. 넘기면 시나리오가 `WaitTimeout` 으로 끝난다(`giveUpCapture`). */
            static constexpr uint32 kCaptureWaitFrames = 120;
            /** @brief 이 프레임 수만큼 레이아웃 지문이 바뀌지 않으면 자리 잡은 것으로 본다(ImGui 는 새 창 · 자동 크기를 한두 프레임에 걸쳐 맞춘다). */
            static constexpr uint32 kLayoutStableFrames = 2;

            /** @brief 차례가 온 단계의 상태입니다. UI 스레드 전용이고, 단계가 돌면 지운다. */
            struct PendingCapture
            {
                const AutomationStep* _pStep{ nullptr };
                AbsolutePath          _runFolder{}; ///< 요청한 실행의 산출물 폴더(실행마다 다르다). 단계 주소만으로 찾으면 붙잡는 도중 끝난 실행의 항목을 다음 실행이 같은 주소의 단계로 이어받는다
                EditorStabilityWait   _stability{}; ///< 먼저 에디터가 멈추기를 기다린다(패널이 "Loading..." 을 그리는 동안 찍지 않는다)
                bool                  _bStable{ false };
                uint32                _phaseFrameCount{ 0 };   ///< 정지 뒤 지금 단계(내용 자리 잡기 · 결과 기다리기)에서 붙잡은 프레임 — 정지 대기는 시한이 없어 실행기의 붙잡기 수와 따로 센다
                uint64                _layoutHash{ 0 };        ///< 지난 프레임의 레이아웃 지문
                uint32                _stableFrameCount{ 0 };  ///< 지문이 그대로인 연속 프레임 수
                bool                  _bRequested{ SW_FALSE }; ///< 캡처를 요청했다(그 뒤로는 결과만 기다린다)
                uint32                _ticket{ 0 };
            };

            /** @brief 직전 프레임에 그린 창들의 위치 · 크기 · 내용 크기 · 스크롤 지문입니다. 잘린 창 세기(`EditorUICaptureSubsystem`)와 같은 창을 본다. */
            static uint64 computeLayoutHash()
            {
                const ImGuiContext* pContext = ImGui::GetCurrentContext();
                Hasher              hasher;
                if ( pContext == nullptr )
                    return hasher.finish();
                for ( const ImGuiWindow* pWindow : pContext->Windows )
                {
                    const bool bDrawn = pWindow != nullptr && pWindow->WasActive && pWindow->Hidden == false && pWindow->Collapsed == false;
                    if ( bDrawn == false )
                        continue;
                    const float arrValue[] = { pWindow->Pos.x, pWindow->Pos.y, pWindow->Size.x, pWindow->Size.y,
                                               pWindow->ContentSize.x, pWindow->ContentSize.y, pWindow->Scroll.x, pWindow->Scroll.y };
                    hasher.add( pWindow->ID );
                    for ( const float value : arrValue )
                    {
                        hasher.add( value );
                    }
                }
                return hasher.finish();
            }

            /**
             * @struct Session
             * @brief 위 목록의 값입니다. 주인은 `EditorStateSubsystem` 라 컨텍스트와 함께 생기고 사라진다.
             * @details 단계 함수는 상태를 받지 못하는 함수 포인터라 `findSubsystem` 으로 저장소를 찾는다. 정적 변수에 두면 서비스 접근 게이트가 못 보고, 컨텍스트가 바뀌어도 이전 요청 번호가 남는다.
             *          저장소는 컨텍스트와 함께 이미 있다 — `SW_EDITOR_SUBSYSTEM` 은 첫 에디터 프레임 앞에야 생겨 시나리오의 첫 프레임 단계가 못 찾았다.
             *          이 형은 이 파일 밖에서 찾을 수 없다(익명 이름공간).
             */
            struct Session
            {
                vector<PendingCapture> _listPending;
            };

            /** @brief 지금 에디터 범위의 세션입니다. 에디터 범위가 없으면 nullptr 입니다. */
            static Session* findSession()
            {
                return findEditorState<Session>();
            }

            static PendingCapture* findPending( const IAutomationStepContext& runner, const AutomationStep& step )
            {
                Session* pSession = findSession();
                if ( pSession == nullptr )
                    return nullptr;
                for ( PendingCapture& pending : pSession->_listPending )
                {
                    if ( pending._pStep == &step && pending._runFolder.isSamePath( runner.getOutputFolder() ) )
                        return &pending;
                }
                return nullptr;
            }

            /**
             * @brief 캡처 대기가 `kCaptureWaitFrames` 에 닿았다. 대기 항목을 지우고 `WaitTimeout` 으로 시나리오를 끝냅니다(Skip, 단계는 돌지 않는다).
             * @details 대기 항목을 여기서 제거해야 같은 실행기 컨텍스트를 쓰는 다음 시나리오에 남지 않는다.
             * @param phase 반복 실패 차단 열쇠의 꼬리(`<단계 종류> <phase>`)
             */
            static AutomationStepHold giveUpCapture( IAutomationStepContext& runner, const AutomationStep& step, PendingCapture& pending, string_view reason, string_view phase )
            {
                vector<PendingCapture>& listPending = findSession()->_listPending; // 항목이 있으므로 세션이 있다
                VectorUtil::removeAt( listPending, static_cast<size_t>( &pending - listPending.data() ) );
                runner.giveUpAfterFrames( step, AutomationFailureKind::WaitTimeout, phase, kCaptureWaitFrames, reason );
                return AutomationStepHold::Skip;
            }

            /** @brief 처음 차례가 오면 캡처를 요청하고, 결과가 나올 때까지 붙잡습니다. */
            static AutomationStepHold holdCapture( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input )
            {
                EditorUICaptureSubsystem* const pCapture = findSubsystem<EditorUICaptureSubsystem>();
                Session* const                  pSession = findSession();
                if ( pCapture == nullptr || pSession == nullptr )
                    return AutomationStepHold::Run; // 단계가 돌며 실패를 적는다
                // 다른 실행의 항목은 붙잡는 도중 끝난 실행이 남긴 것이다 — 그 요청 번호 · 정지 상태를 이어받지 않게 거둔다.
                const AbsolutePath& runFolder = runner.getOutputFolder();
                (void)VectorUtil::removeIf( pSession->_listPending, [&runFolder]( const PendingCapture& pending )
                { return pending._runFolder.isSamePath( runFolder ) == false; } );
                PendingCapture* pPending = findPending( runner, step );
                if ( pPending == nullptr )
                {
                    PendingCapture pending{};
                    pending._pStep     = &step;
                    pending._runFolder = runFolder;
                    pSession->_listPending.push_back( std::move( pending ) );
                    pPending = &pSession->_listPending.back();
                }
                if ( pPending->_bStable == false )
                {
                    const AutomationReadiness readiness = pPending->_stability.advance( runner.findActiveObjectManager() );
                    const bool                bStalled  = readiness.isWaiting() && pPending->_stability.isStalled();
                    if ( bStalled )
                        runner.recordFailure( step, pPending->_stability.describeOscillation() ); // 포기하지 않고 찍는다 — 진동하는 배치가 결과 파일에 남아야 어느 창이 움직였는지 눈으로 본다(실패는 적었다)
                    if ( readiness.isWaiting() && bStalled == false )
                    {
                        // 까닭 글은 실행기가 글을 쓸 차례(`isWaitingForDue`)에만 짓는다 - 나머지 프레임은 앞 글이 남는다.
                        fixed_string<constant::buffer::kMax512> waitingFor;
                        if ( runner.isWaitingForDue() )
                            formatTruncated( waitingFor, "%# before the UI capture", pPending->_stability.describeWait() );
                        return runner.holdUntilReady( step, input, false, std::numeric_limits<uint32>::max(), waitingFor );
                    }
                    pPending->_bStable = true;
                }
                if ( pPending->_bRequested == false )
                {
                    const uint64 layoutHash     = computeLayoutHash();
                    pPending->_stableFrameCount = layoutHash == pPending->_layoutHash ? pPending->_stableFrameCount + 1 : 0;
                    pPending->_layoutHash       = layoutHash;
                    // 자리 잡지 못한 채 `kCaptureWaitFrames` 가 지나면 포기한다.
                    if ( pPending->_stableFrameCount < kLayoutStableFrames )
                    {
                        if ( ++pPending->_phaseFrameCount >= kCaptureWaitFrames )
                            return giveUpCapture( runner, step, *pPending, "the editor window contents to hold still before the UI capture", "LayoutStill" );
                        return runner.holdUntilReady( step, input, false, std::numeric_limits<uint32>::max(), "the editor window contents to hold still before the UI capture" );
                    }
                    pPending->_ticket          = pCapture->request( runner.resolveOutputPath( step.readValidatedProperties<EditorCaptureParams>()._file ) );
                    pPending->_bRequested      = SW_TRUE;
                    pPending->_phaseFrameCount = 0;
                }
                EditorUICaptureResult result{};
                const bool            bHasResult = pCapture->findResult( pPending->_ticket, result );
                if ( bHasResult == false && ++pPending->_phaseFrameCount >= kCaptureWaitFrames )
                    return giveUpCapture( runner, step, *pPending, "the editor UI capture to be read back", "ReadBack" );
                return runner.holdUntilReady( step, input, bHasResult, std::numeric_limits<uint32>::max(), "the editor UI capture to be read back" );
            }

            /**
             * @brief 속성 @p attributeName 의 상한을 읽습니다. 속성이 없으면 @p defaultLimit 입니다. 둘 다 비었거나 읽지 못하면(검사가 거른다) false - 보지 않는다.
             * @param outDescription 실패 줄의 앞머리(`CaptureEditorUI <속성> <상한>`)
             */
            static bool parseLimit( const AutomationStep& step, string_view attributeName, string_view defaultLimit, float64& outLimit, string& outDescription )
            {
                const string* pAttribute = step.findAttribute( attributeName ); // 상한의 글을 실패 줄에 그대로 적는다(값은 스키마가 이미 봤다)
                const string  limitText  = pAttribute != nullptr ? *pAttribute : string( defaultLimit );
                float32       limit{ 0.0f };
                if ( limitText.empty() || StringUtil::parseFloat( limitText, limit ) == false )
                    return false;
                outLimit       = static_cast<float64>( limit );
                outDescription = "CaptureEditorUI ";
                outDescription.append( attributeName );
                outDescription.append( " " );
                outDescription.append( limitText );
                return true;
            }

            /** @brief 속성 @p attributeName 의 상한을 넘으면 실패를 남깁니다. 속성이 없으면 @p defaultLimit(비면 보지 않음)입니다. */
            static void expectAtMost( IAutomationStepContext& runner, const AutomationStep& step, string_view attributeName, float64 value, string_view detail,
                                      string_view defaultLimit = {} )
            {
                float64 limit = 0.0;
                string  message;
                if ( parseLimit( step, attributeName, defaultLimit, limit, message ) == false )
                    return;
                if ( value <= limit )
                    return;
                StringBuilder<constant::buffer::kMax256> number;
                number.appendFormat( "%#", value );
                message.append( ", got " );
                message.append( number.c_str() );
                if ( detail.empty() == false )
                {
                    message.append( " (" );
                    message.append( detail );
                    message.append( ")" );
                }
                runner.recordFailure( step, message );
            }

            static bool runCapture( IAutomationStepContext& runner, const AutomationStep& step )
            {
                EditorUICaptureSubsystem* const pCapture = findSubsystem<EditorUICaptureSubsystem>();
                PendingCapture* const           pPending = findPending( runner, step );
                EditorUICaptureResult           result{};
                const bool                      bHasResult = pCapture != nullptr && pPending != nullptr && pPending->_bRequested && pCapture->findResult( pPending->_ticket, result );
                if ( pPending != nullptr )
                {
                    vector<PendingCapture>& listPending = findSession()->_listPending; // 항목을 찾았으므로 세션이 있다
                    VectorUtil::removeAt( listPending, static_cast<size_t>( pPending - listPending.data() ) );
                }

                if ( bHasResult == false || result._bCaptured == SW_FALSE )
                {
                    runner.recordFailure( step, bHasResult ? "the editor UI capture could not be read" : "the editor UI capture never completed (is the editor on?)" );
                    return true;
                }
                // 마젠타(빠진 텍스처 · 디버그 색)는 어느 화면에서든 결함이라 문턱을 적지 않으면 0 이다 — 일부러 빠진 텍스처를 보이는 캡처만 문턱을 적어 푼다.
                // 비율은 쓰기 워커가 내므로 판정은 `<Pass/>` 로 미룬다(`<ExpectImage>` 와 같다) - 끝 차단 조건(아래 `getCaptureFileWritesReadiness`)이 그때까지 쓰기를 기다린다.
                float64 magentaLimit = 0.0;
                string  magentaDescription;
                if ( parseLimit( step, "maxMagentaFraction", "0", magentaLimit, magentaDescription ) )
                    runner.deferExpectAtMost( step, std::move( magentaDescription ), magentaLimit, result._pMagentaFraction );
                expectAtMost( runner, step, "maxClippedWindows", static_cast<float64>( result._job._clippedWindowCount ), result._job._clippedWindowNames );
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 캡처의 파일 쓰기(워커)가 남았으면 시나리오 끝을 미룬다 - 단계 사이에는 막지 않는다. 다음 단계가 파일을 지우거나 쓰기 실패 로그가 다음 시나리오에 떨어지지 않게 한다. */
    static AutomationReadiness getCaptureFileWritesReadiness()
    {
        const EditorUICaptureSubsystem* pCapture = findSubsystem<EditorUICaptureSubsystem>(); // 선택: 편집기를 켜지 않은 실행에는 없다
        if ( pCapture == nullptr )
            return AutomationReadiness::notApplicable();
        return pCapture->isWritingFiles() ? AutomationReadiness::waiting( 0, "editor UI capture files are being written" ) : AutomationReadiness::ready();
    }
} // namespace sw::editor

namespace sw
{
    SW_AUTOMATION_BLOCKER( editorUICaptureWrites, "EditorUICaptureWrites", &editor::getCaptureFileWritesReadiness, Finish );
} // namespace sw

namespace sw::editor
{
    SW_AUTOMATION_STEP( editorCaptureUI, "CaptureEditorUI", &EditorCaptureStepsInternal::runCapture, &EditorScenarioStepValidation::validateCapture, AutomationStepDesc{}.withHold( &EditorCaptureStepsInternal::holdCapture ).withWallBudget( EditorScenarioStepValidation::kCaptureWallSeconds ), Render );
} // namespace sw::editor
