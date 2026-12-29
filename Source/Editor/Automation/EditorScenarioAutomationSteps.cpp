/**
 * @file EditorScenarioAutomationSteps.cpp
 * @brief 자동화 시나리오의 에디터 단계를 구현합니다. 단계는 `EditorClick`, `EditorText`, `EditorKey`, `EditorExpectObject`, `EditorExpectDockLayout` 입니다. 에디터 감시 값(`Editor.*`)은 각 패널 · 기능 폴더의 `*Watches.cpp` 가 등록합니다.
 * @details 에디터 패널 입력은 엔진 입력 레이어가 아니라 ImGui 가 받으므로 ImGui 이벤트로 넣는다. 게임 뷰 입력은 가상 입력 장치(`<Tap>` 등)로,
 *          에디터 패널 입력은 이 단계로 넣으며, 두 방식을 한 시나리오 파일에서 함께 쓸 수 있다. 에디터 모듈이 로드된 실행(`-EnableEditor`)에서만 등록되므로,
 *          에디터 없이 이 단계나 감시 값을 쓰면 시작할 때 읽기 오류가 난다. 플레이, 저장, 열기 같은 에디터 명령은 엔진 `DevCommand` 단계로 호출한다(`play`, `stop`, `editor <커맨드 id>`, `scene.saveAs`).
 */
#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/DevToolsArguments.h"

#include "Editor/Automation/EditorScenarioStepValidation.h"
#include "Editor/Automation/EditorSelfTestRunner.h"
#include "Editor/Automation/EditorStabilityWait.h"
#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/EditorExtensionHostSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    /** @brief `EditorDropFiles` 의 인자입니다 — OS 파일 끌어 놓기 흉내(`EditorAutomationInput::dropFiles`). */
    REFLECT()
    struct EditorDropFilesParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _mark{}; ///< 놓을 자리(레이블 가운데)
        PROPERTY( Required )
        string _files{}; ///< `;` 로 나눈 원본 파일 — 에셋 id(`dev/engine/automation/engine/…`) 또는 절대 경로(`asset.import` 와 같은 읽기). 없는 파일도 그대로 놓는다(받는 쪽이 거른다)
    };

    /** @brief `EditorText` 의 인자입니다. */
    REFLECT()
    struct EditorTextParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _value{}; ///< 칠 글. 에셋은 `guid:<32자>` 로 적고 치기 전에 지금 경로로 푼다
    };

    /** @brief `EditorSelfTest` 의 인자입니다. */
    REFLECT()
    struct EditorSelfTestParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "everyBackend" )
        bool _bEveryBackend{ false }; ///< 판정이 백엔드에 달렸는지(`AutomationEveryBackendParams` 와 같은 칸). 적지 않으면 한 백엔드에서만 조용히 돌아 GPU 수명 결함을 놓치므로 필수다
        PROPERTY( Required )
        string _filter{}; ///< `TestRunner` 거르개. 에디터 프레임이 있어야 하는 케이스 모두는 `[editorApp]`(`EditorSelfTestCase::kDefaultFilter`)
    };

    /** @brief `EditorExpectObject` 의 인자입니다. 적지 않으면 한 개, 선택 검사 없음입니다. */
    REFLECT()
    struct EditorExpectObjectParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        uint32 _count{ 1 };
        PROPERTY()
        string _component{};
        PROPERTY( Max = 1 )
        uint32 _selected{ 0 }; ///< 1 이면 그 오브젝트가 선택돼 있어야 한다
    };

    /** @brief `EditorExpectDockLayout` 의 인자입니다. 0 이면 기본 최소 변입니다. */
    REFLECT()
    struct EditorDockLayoutParams
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _minNodeSize{ 0 };
    };

    /** @brief 인자가 없는 에디터 단계의 스키마입니다. */
    REFLECT()
    struct EditorNoParams
    {
        REFLECT_BODY();
    };

    namespace
    {
        /**
         * @class EditorSelfTestStepSubsystem
         * @brief 시나리오 단계 `EditorSelfTest` 가 시작시킨 실행의 단계입니다. 단계는 한 번에 하나만 돈다(자체 테스트 실행도 하나뿐이다).
         * @details 에디터 서브시스템이라 컨텍스트와 함께 생기고 사라진다 — 정적 칸이면 컨텍스트를 새로 만들어도 지난 단계 주소가 남는다.
         */
        class EditorSelfTestStepSubsystem final : public EditorSubsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "EditorSelfTestStepSubsystem", MemoryTag::Editor );
            static constexpr int32 kSubsystemOrder = 9510; ///< 자체 테스트 세션(9500) 뒤

            const AutomationStep* _pRequestedStep{ nullptr };                                  ///< 실행을 청한 단계(빌림 — 시나리오가 단계를 든다)
            void                  resetToFreshEditor() override { _pRequestedStep = nullptr; } // 앞 시나리오의 단계는 이미 사라졌다
        };

        struct EditorScenarioAutomationStepsInternal
        {
            /** @brief `EditorExpectDockLayout` 의 도크 노드 최소 변(px) 기본값입니다. 이보다 좁은 노드는 탭 글자도 담지 못합니다. */
            static constexpr float32 kDefaultMinDockNodeSide = 24.0f;
            /** @brief 창과 도크 사각형을 비교할 때의 픽셀 허용치입니다. */
            static constexpr float32 kPixelTolerance = 1.0f;

            using Validation = EditorScenarioStepValidation;
            using PressState = EditorPressState;

            /**
             * @brief 위젯 레이블 기록을 시작합니다(모든 에디터 단계의 준비 함수). 레이블은 기록을 켠 뒤에 그린 위젯만 기록됩니다.
             * @details 시나리오는 첫 에디터 프레임 앞에 시작하므로 켜는 곳(`EditorAutomationInputSubsystem`)은 컨텍스트와 함께 이미 있어야 한다. 없으면(에디터가 꺼진 실행) 오류로 멈춘다.
             */
            [[nodiscard]] static expected<void> prepareMarks( IAutomationStepContext& /*runner*/, const AutomationStep& /*step*/ )
            {
                if ( EditorAutomationTags::setEnabled( true ) )
                    return {};
                return unexpected( Error{ Error::Type::Unsupported, "needs the editor (no editor context to record widget marks - run with -EnableEditor)" } );
            }

            // ------------------------------------------------------------------------------
            // EditorClick, EditorText, EditorKey: ImGui 입력
            // ------------------------------------------------------------------------------
            /** @brief `mods` 마스크(`ModifierKey`)를 ImGui 수정자 키 목록으로 바꿉니다. 읽기와 모르는 이름 검사는 `Validation::parseModifiers` 가 한다. */
            [[nodiscard]] static vector<int32> makeImGuiModifiers( ModifierKey modifierMask )
            {
                vector<int32> listKey;
                if ( EnumUtil::hasAnyFlag( modifierMask, ModifierKey::Ctrl ) )
                    listKey.push_back( ImGuiKey_LeftCtrl );
                if ( EnumUtil::hasAnyFlag( modifierMask, ModifierKey::Shift ) )
                    listKey.push_back( ImGuiKey_LeftShift );
                if ( EnumUtil::hasAnyFlag( modifierMask, ModifierKey::Alt ) )
                    listKey.push_back( ImGuiKey_LeftAlt );
                return listKey;
            }

            /** @brief "그런 레이블의 위젯이 없다" 실패를 남깁니다. @p pDetail 은 뒤에 붙일 글(없으면 nullptr)입니다. 레이블을 찾는 단계가 모두 같은 문장을 쓴다. */
            static void recordMissingTag( IAutomationStepContext& runner, const AutomationStep& step, string_view mark, const utf8* pDetail = nullptr )
            {
                runner.recordFailureFormat( step, "no editor widget is marked '%#' (was it drawn in the last frame?)%#", mark, pDetail != nullptr ? pDetail : "" );
            }

            /** @brief 레이블 @p mark 를 찾아 @p outFound 에 담습니다. 없으면 실패를 남기고 false 입니다. */
            [[nodiscard]] static bool tryGetTag( IAutomationStepContext& runner, const AutomationStep& step, const string& mark, EditorAutomationTags::Tag& outFound )
            {
                if ( EditorAutomationTags::tryGet( mark, outFound ) )
                    return true;
                recordMissingTag( runner, step, mark );
                return false;
            }

            /**
             * @brief @p mark 가 그린 창의 보이는 영역 밖(스크롤 아래 · 접힌 위)이면 실패로 알리고 true 를 반환합니다.
             * @details 잘린 위젯의 사각형을 누르면 그 위치에 보이는 다른 위젯이나 빈 곳이 받아, 단계는 성공하고 뒤의 기대만 엉뚱하게 진다.
             */
            static bool reportClippedMark( IAutomationStepContext& runner, const AutomationStep& step, const string& mark )
            {
                EditorAutomationTags::Tag found{};
                if ( EditorAutomationTags::tryGet( mark, found ) == false || found._bClipped == false )
                    return false;
                runner.recordFailureFormat( step, "editor widget '%#' is still outside the visible area of its window after scrolling it into view (a collapsed header or a non-scrolling window hides it)", mark );
                return true;
            }

            /**
             * @brief 레이블에 포인터를 두고(`EditorAutomationInput::hoverMark`) 그 점이 레이블에 닿지 않으면 실패로 알리고 true 를 반환합니다. 누르기 · 호버 전에 부른다.
             * @details 잘림 검사는 창 밖으로 잘린 것만 잡았다 — 씬 뷰 하단 툴바(같은 창의 자식 오버레이)가 기즈모를 덮어 끌기가 툴바를 눌렀는데 단계는 성공했다(editor.gizmo_top_level).
             *          아직 판정이 없으면 누르지 않는다(조준 붙잡기는 시한에 시나리오를 끝내므로 지키는 줄이다) — 옛 좌표로 누르면 엉뚱한 것을 누른다.
             */
            static bool reportUnreachableMark( IAutomationStepContext& runner, const AutomationStep& step, const string& mark, const float2& anchor )
            {
                string             coverName;
                const EditorTagHit hit = EditorAutomationInput::hoverMark( mark, anchor, coverName );
                if ( hit == EditorTagHit::Reachable )
                    return false;
                EditorAutomationInput::releaseMouseHold();
                if ( hit == EditorTagHit::Missing )
                    recordMissingTag( runner, step, mark );
                else if ( hit == EditorTagHit::Covered )
                    runner.recordFailureFormat( step, "editor widget '%#' is covered by window '%#' at the press point - the press would go there (move the camera/target or the overlay)", mark, coverName );
                else
                    runner.recordFailureFormat( step, "the pointer has not reached editor widget '%#' yet (it kept moving) - not pressing at a stale point", mark );
                return true;
            }

            /** @brief 입력 단계가 대상이 자리 잡기를 기다리는 최대 프레임 수입니다. 넘기면 시나리오가 `WaitTimeout` 으로 끝난다(`waitForInputTarget`). */
            static constexpr uint32 kStabilityWaitFrames = 60;

            /**
             * @brief 입력 단계의 대상 대기 한 프레임입니다. 아직이면 붙잡고, `kStabilityWaitFrames` 를 다 기다리면 `WaitTimeout` 으로 시나리오를 끝냅니다(Skip, 단계는 돌지 않는다).
             * @details 대상이 준비되지 않으면 단계를 실행하지 않고 시나리오를 끝낸다. 그래야 오래된 좌표로 입력하거나 입력을 버린 채 다음 단계로 진행하지 않는다.
             *          진척을 낼 수 없는 프레임 대기라 시한만 본다. 시한(60)이 정지 시한(`_stallFrames`)보다 짧아 진척을 세도 먼저 닿는 것은 시한이다.
             * @param target 반복 실패 차단의 열쇠 꼬리(레이블 이름 · 받을 곳) — 열쇠는 `<단계 종류> <target>` 이다
             */
            template <typename TDescribe>
            static AutomationStepReadiness waitForInputTargetDescribed( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input, bool bReady, TDescribe&& describe,
                                                                        string_view target )
            {
                // 까닭 글은 실행기가 글을 쓸 차례(`isWaitingForDue`)와 시한 실패 문구가 쓸 때만 짓는다 - 나머지 프레임은 앞 글이 남는다.
                fixed_string<constant::buffer::kMax256> buffer;
                const AutomationStepReadiness           hold = runner.waitUntilReady( step, input, bReady, kStabilityWaitFrames, runner.isWaitingForDue() ? describe( buffer ) : string_view{} );
                if ( hold != AutomationStepReadiness::Run || bReady )
                    return hold;
                runner.giveUpAfterFrames( step, AutomationFailureType::WaitTimeout, target, kStabilityWaitFrames, describe( buffer ) );
                return AutomationStepReadiness::Skip;
            }

            /** @brief 고정 글을 까닭으로 쓰는 `waitForInputTargetDescribed` 입니다. */
            static AutomationStepReadiness waitForInputTarget( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input, bool bReady, string_view waitingFor,
                                                               string_view target )
            {
                return waitForInputTargetDescribed( runner, step, input, bReady, [waitingFor]( fixed_string<constant::buffer::kMax256>& )
                { return waitingFor; }, target );
            }

            /** @brief 레이블 @p mark 가 그려졌는지 · 자리 잡았는지 봅니다. 잘려 있으면 그 창을 스크롤해 보이게 하고 자리 잡지 않은 것으로 센다. 빈 글(적지 않은 칸)은 둘 다 참입니다. */
            static void updateMarkState( const string& mark, bool& inoutbDrawn, bool& inoutbStable )
            {
                if ( mark.empty() )
                    return;
                EditorAutomationTags::Tag found{};
                const bool                bDrawn = EditorAutomationTags::tryGet( mark, found );
                if ( bDrawn && found._bClipped )
                    EditorAutomationTags::requestScrollIntoView( mark );
                inoutbDrawn  = inoutbDrawn && bDrawn;
                inoutbStable = inoutbStable && bDrawn && found.isStable() && found._bClipped == false;
            }

            /** @brief 누른 채 둔 버튼 · 키를 놓는 단계(`state="Up"`)나 호버를 푸는 단계(`release`)면 true 입니다 — 기다리면 누른 시간이 길어진다(뷰포트 비행이 더 간다). */
            [[nodiscard]] static bool isRelease( const EditorClickParams& params ) { return params._state == PressState::Up; }
            [[nodiscard]] static bool isRelease( const EditorDragParams& /*params*/ ) { return false; }
            [[nodiscard]] static bool isRelease( const EditorHoverParams& params ) { return params._release.has_value(); }
            [[nodiscard]] static bool isRelease( const EditorKeyParams& params ) { return params._state == PressState::Up; }

            /**
             * @brief 클릭 · 끌기 · 호버는 포인터를 레이블에 옮기고, 포인터가 거기 있는 상태로 레이블이 멈추고 그 점의 최상위 창이 판정될 때까지 시나리오 시계를 붙잡습니다.
             * @details 사람의 클릭과 같다: 포인터가 먼저 도착한다. 포인터가 오면 호버 때문에 배치가 바뀌기도 하므로(선택 동기화 · 툴팁) 옛 좌표를 큐에 넣어 누르면
             *          엉뚱한 칸을 누른다. 지난 프레임 자리로 답하는 쪽(ImGuizmo::IsOver)도 포인터가 한 프레임 먼저 와 있어야 맞게 답한다. 언리얼 Automation Driver 의 "이동 후 클릭" 과 같은 자리다.
             *          그 점의 창 판정(`EditorAutomationInput::hoverMark`)은 포인터가 닿은 프레임이 끝나야 나온다 — 단계(`runClick` · `runDrag` · `runHover`)가 가려졌으면 누르지 않고 실패로 적는다.
             *          끌기는 `toMark` 도 자리 잡기를 기다린다(클릭에는 그 속성이 없어 빈칸이다).
             */
            template <typename TParams>
            static AutomationStepReadiness waitUntilHoverReady( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input )
            {
                // 기록을 쓰는 단계가 직접 다시 켠다. 백엔드 교체 · 모듈 리로드가 에디터 범위를 새로 만들면 새 저장소는 꺼져 있고, 시나리오 준비는 한 번뿐이라 다시 오지 않는다.
                // 켤 범위가 없으면 단계가 돌며 실패를 적는다. 호버 풀기 · 누른 것 놓기는 누를 곳이 없어 기다리지 않는다.
                if ( EditorAutomationTags::setEnabled( true ) == false )
                    return AutomationStepReadiness::Run;
                const TParams& params = AutomationHeldProperties<TParams>::read( runner, step ); // 프레임마다 다시 풀지 않는다 — 참조는 이 함수가 돌아올 때까지 산다
                if ( isRelease( params ) )
                    return runner.waitUntilReady( step, input, true, 0, {} ); // 바로 놓는다 — 맡긴 속성 상태도 함께 걷힌다
                bool bDrawn  = true;
                bool bStable = true;
                updateMarkState( params._mark, bDrawn, bStable );
                if constexpr ( std::is_same_v<TParams, EditorDragParams> )
                    updateMarkState( params._toMark, bDrawn, bStable );
                const bool bInputFlushed = EditorAutomationInput::hasPendingEvents() == false;
                // 플랫폼이 다음 프레임에 실제 커서를 다시 넣으므로 옮기기 한 번으로는 머물지 않는다 - 입구가 프레임마다 붙잡는다. 단계가 놓는다.
                string             coverName;
                const EditorTagHit hit      = EditorAutomationInput::hoverMark( params._mark, params._anchor, coverName );
                const bool         bReady   = bStable && bInputFlushed && hit != EditorTagHit::Pending && hit != EditorTagHit::Missing;
                const auto         describe = [&]( fixed_string<constant::buffer::kMax256>& waitingFor )
                {
                    formatstring( waitingFor, "the pointer to reach editor widget '%#%#", params._mark, bDrawn ? "' and it to settle" : "' (not drawn yet)" );
                    return waitingFor.view();
                };
                return waitForInputTargetDescribed( runner, step, input, bReady, describe, params._mark );
            }

            /** @brief `EditorWaitStable` 가 붙잡은 동안의 상태입니다(`EditorStabilityWait` — 자체 테스트의 정지 대기와 같은 재료 · 판정). */
            struct StabilityWaitState final : IAutomationStepState
            {
                EditorStabilityWait _wait;
            };

            /**
             * @brief 에디터가 멈출 때까지(정지 상태) 시나리오 시계를 붙잡습니다 — 앞 단계가 낳은 일이 다 끝나 새 입력 없이는 더 바뀔 것이 없는 상태(`EditorStabilityWait`).
             * @details 고정 프레임 수 대신 정지 상태에서 판정한다. 배경 일(시계 잡기 조건)은 실행기가 단계 전에 이미 붙잡는다. 할 일 없이 화면이 계속 움직이면
             *          `WaitStalled` 로 시나리오를 끝내 뒤 단계가 같은 상태를 다시 기다리지 않게 한다.
             */
            static AutomationStepReadiness waitUntilScreenStable( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input )
            {
                if ( EditorAutomationTags::setEnabled( true ) == false )
                    return AutomationStepReadiness::Run; // 에디터 범위가 없다 — 준비가 이미 막았다
                StabilityWaitState* pState = static_cast<StabilityWaitState*>( runner.findHeldStepState( step ) );
                if ( pState == nullptr )
                    pState = static_cast<StabilityWaitState*>( &runner.setHeldStepState( step, make_unique<StabilityWaitState>() ) );
                const AutomationReadiness readiness = pState->_wait.advance( runner.findActiveObjectManager() );
                if ( readiness.isWaiting() && pState->_wait.isStalled() )
                {
                    // 포기는 상태를 지운다 — 까닭을 먼저 복사해 넘긴다.
                    const string reason = pState->_wait.describeOscillation();
                    runner.giveUpWait( step, AutomationFailureType::WaitStalled, ScreenStabilityState::kConditionName, reason );
                    return AutomationStepReadiness::Skip;
                }
                // 진행 중인 일에는 시한이 없다(`ScreenStabilityState`) — 끝나지 않으면 시나리오 벽시계 상한이 까닭과 함께 잡는다.
                // Run 이면 실행기가 상태를 지운다 — 까닭을 먼저 복사해 넘긴다.
                // 까닭 글은 실행기가 글을 쓸 차례(`isWaitingForDue`)에만 짓는다 - 나머지 프레임은 앞 글이 남는다.
                const string waitingFor = runner.isWaitingForDue() ? pState->_wait.describeWait() : string{};
                return runner.waitUntilReady( step, input, readiness.isWaiting() == false, std::numeric_limits<uint32>::max(), waitingFor );
            }

            /**
             * @brief 키 · 글 단계는 받을 곳(키보드 초점)이 두 프레임 연속 같고 앞 단계의 입력이 다 들어갈 때까지 시나리오 시계를 붙잡습니다(최대 `kStabilityWaitFrames`).
             * @details 클릭한 입력 칸이나 팝업이 초점을 잡을 때까지 기다린다. 놓기(`state="Up"`)는 기다리지 않는다.
             */
            static AutomationStepReadiness waitUntilKeyboardStable( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input )
            {
                if ( EditorAutomationTags::setEnabled( true ) == false )
                    return AutomationStepReadiness::Run;
                if ( isRelease( AutomationHeldProperties<EditorKeyParams>::read( runner, step ) ) )
                    return runner.waitUntilReady( step, input, true, 0, {} );
                const bool bReady = EditorAutomationInput::hasPendingEvents() == false && EditorAutomationInput::isKeyboardTargetStable();
                return waitForInputTarget( runner, step, input, bReady, "the keyboard focus to settle (no pending input)", "KeyboardFocus" );
            }

            /**
             * @brief 글 단계는 글을 받을 칸이 활성일 때까지 시나리오 시계를 붙잡습니다. 칸이 끝내 없으면 시나리오가 `WaitTimeout` 으로 끝납니다.
             * @details ImGui 는 활성 입력 칸이 없는 프레임의 글자를 버린다. 앞 단계(핀 놓기 · 우클릭)가 연 팝업은 입력이 끝난 뒤 몇 프레임 지나서야 열려,
             *          기다리지 않으면 글자가 조용히 사라지고 다음 Enter 가 거르지 않은 맨 위 줄을 고른다. Playwright 의 "입력 가능할 때까지" 와 같은 자리다.
             */
            static AutomationStepReadiness waitUntilTextTarget( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input )
            {
                if ( EditorAutomationTags::setEnabled( true ) == false )
                    return AutomationStepReadiness::Run;
                const bool bReady = EditorAutomationInput::hasPendingEvents() == false && EditorAutomationInput::isKeyboardTargetStable() && ImGui::GetIO().WantTextInput;
                return waitForInputTarget( runner, step, input, bReady, "a text field to take the keyboard focus (no pending input - the text would be lost)", "TextField" );
            }

            /** @brief 레이블 가운데(또는 `anchor` 위치)로 마우스를 옮기고 누른 뒤 뗍니다. ImGui 입력 큐가 누름과 뗌을 프레임에 나눠 넣습니다. 레이블이 없으면 실패를 기록합니다. */
            static bool runClick( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const EditorClickParams params = step.readValidatedProperties<EditorClickParams>();
                const string&           mark   = params._mark;
                ModifierKey             modifierMask{ ModifierKey::None };
                (void)Validation::parseModifiers( params._mods, modifierMask ); // 시작 때 검사했다
                const int32         button       = params._button;
                const float2        anchor       = params._anchor;
                const vector<int32> listModifier = makeImGuiModifiers( modifierMask );
                const PressState    state        = params._state;
                if ( reportClippedMark( runner, step, mark ) )
                    return true;
                // 누름과 뗌을 두 프레임으로 나누고, 뗌 앞에서 다시 레이블 위로 옮긴다. 그 사이에 플랫폼이 실제 커서를 넣기 때문이다.
                // 수정자(Ctrl+클릭 다중 선택 등)는 누르기 전에 누르고, 놓은 뒤에 해제한다.
                // state="Down" 은 누른 채로 두고(드래그, 뷰포트 비행), state="Up" 은 그 버튼을 놓는다. 그 사이 프레임에 다른 단계(키를 누른 채)를 넣을 수 있다.
                if ( state == PressState::Up )
                {
                    if ( EditorAutomationInput::releaseTag( mark, anchor, button ) == false )
                        recordMissingTag( runner, step, mark, " - released where the pointer was" );
                    EditorAutomationInput::releaseMouseHold();
                    return true;
                }
                // 누를 점이 레이블에 닿는지 입구가 판정한다(포인터는 조준 붙잡기가 이미 거기 두었다 — 누른 프레임의 이동량이 0 이라 뷰포트 비행이 시점을 돌리지 않는다).
                if ( reportUnreachableMark( runner, step, mark, anchor ) )
                    return true;
                if ( state != PressState::Down )
                    EditorAutomationInput::releaseMouseHold(); // 아래 이동과 누름 이벤트가 이어받는다
                for ( const int32 modifier : listModifier )
                {
                    EditorAutomationInput::setKey( modifier, true );
                }
                string coverName;
                (void)EditorAutomationInput::pressMark( mark, anchor, button, coverName ); // 바로 위에서 닿는다고 판정했다
                if ( state == PressState::Down )
                    return true;
                EditorAutomationInput::waitNextFrame();
                // 누른 뒤 위젯이 사라졌으면(닫힌 팝업) 그 자리에서 놓는다 — 그래도 놓아야 버튼이 눌린 채로 남지 않는다.
                if ( EditorAutomationInput::releaseTag( mark, anchor, button ) == false )
                    SW_LOG_INFO_ID( "EditorScenarioSteps.EditorWidgetGoneWhen", "[Scenario] editor widget '%#' was gone when the click released", mark.c_str() );
                if ( params._count == 2 )
                {
                    // 더블클릭의 둘째 누름 — 첫 클릭과 같은 점에서 다음 프레임에 잇는다(ImGui 더블클릭 시간 · 거리 안).
                    EditorAutomationInput::waitNextFrame();
                    (void)EditorAutomationInput::pressMark( mark, anchor, button, coverName );
                    EditorAutomationInput::waitNextFrame();
                    (void)EditorAutomationInput::releaseTag( mark, anchor, button );
                }
                for ( const int32 modifier : listModifier )
                {
                    EditorAutomationInput::setKey( modifier, false );
                }
                return true;
            }

            /**
             * @brief OS 파일 끌어 놓기를 흉내 냅니다 — 레이블 가운데에 `files` 를 놓는다(창 처리기와 같은 입구 `EditorFileDrop`). 받는 창은 다음 그리기에서 꺼낸다.
             * @details 원본은 에셋 id 나 절대 경로로 적고(`EditorAssetFileCommands::readSourceFileArgument`), 풀리지 않는 글은 그대로 놓는다 — 받는 쪽의 거르기가 판정 대상이다.
             */
            static bool runDropFiles( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const EditorDropFilesParams params = step.readValidatedProperties<EditorDropFilesParams>();
                EditorAutomationTags::Tag   found{};
                if ( tryGetTag( runner, step, params._mark, found ) == false )
                    return true;
                vector<string> listPath;
                for ( const string_view token : StringUtil::split( params._files, ";", StringUtil::kSplitDropEmpty ) )
                {
                    const expected<AbsolutePath, DevCommandFailure> absolutePath = EditorAssetFileCommands::readSourceFileArgument( string( token ) );
                    listPath.push_back( absolutePath.has_value() ? absolutePath->str() : string( token ) );
                }
                const float2 center{ ( found._min._x + found._max._x ) * 0.5f, ( found._min._y + found._max._y ) * 0.5f };
                EditorAutomationInput::dropFiles( listPath, center );
                return true;
            }

            /**
             * @brief 레이블 가운데(또는 `anchor` 위치)를 누르고 (dx, dy) 픽셀만큼 드래그해 놓습니다. 키와 핸들 드래그에 씁니다. 프레임마다 커서를 다시 넣으며, 넣지 않은 프레임에는 플랫폼이 실제 커서를 넣습니다.
             * @details 누름, 절반 이동, 끝 이동, 놓기를 네 프레임에 나눈다. 수정자는 누르기 전에 누르고 놓은 뒤에 해제한다.
             */
            static bool runDrag( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const EditorDragParams    params = step.readValidatedProperties<EditorDragParams>();
                const string&             mark   = params._mark;
                EditorAutomationTags::Tag found{};
                if ( tryGetTag( runner, step, mark, found ) == false )
                    return true;
                if ( reportClippedMark( runner, step, mark ) || reportUnreachableMark( runner, step, mark, params._anchor ) )
                    return true;
                EditorAutomationInput::releaseMouseHold(); // 조준 붙잡기를 놓는다 — 아래 누름 · 이동이 끌기 경로를 넣는다
                ModifierKey modifierMask{ ModifierKey::None };
                (void)Validation::parseModifiers( params._mods, modifierMask ); // 시작 때 검사했다
                float64             deltaX       = static_cast<float64>( params._dx.value_or( 0.0f ) );
                float64             deltaY       = static_cast<float64>( params._dy.value_or( 0.0f ) );
                const int32         button       = params._button;
                const vector<int32> listModifier = makeImGuiModifiers( modifierMask );
                // `anchor` 는 누르기 시작할 자리를 레이블 안 비율로 잡는다 — 넓은 캔버스(씬 뷰)의 빈 구석에서 끄는 상자 선택처럼 가운데가 아닌 곳에서 시작할 때.
                const float2 start{ found._min._x + ( found._max._x - found._min._x ) * params._anchor._x, found._min._y + ( found._max._y - found._min._y ) * params._anchor._y };
                // `toMark` 는 끝을 다른 위젯의 가운데로 잡는다 — 끌어 놓기(Hierarchy 행을 다른 행에, 에셋을 슬롯에)의 받는 쪽을 픽셀 거리로 세지 않는다.
                if ( params._toMark.empty() == false )
                {
                    EditorAutomationTags::Tag target{};
                    if ( tryGetTag( runner, step, params._toMark, target ) == false )
                        return true;
                    deltaX = static_cast<float64>( ( target._min._x + target._max._x ) * 0.5f - start._x );
                    deltaY = static_cast<float64>( ( target._min._y + target._max._y ) * 0.5f - start._y );
                }
                // 끌기 경로는 판정한 점(`start`)에서 잰다 — 레이블 좌표로 손 옮기는 공개 함수는 없다.
                const float2 middle{ static_cast<float32>( deltaX ) * 0.5f, static_cast<float32>( deltaY ) * 0.5f };
                const float2 end{ static_cast<float32>( deltaX ), static_cast<float32>( deltaY ) };
                (void)EditorAutomationInput::moveByOffset( float2{} ); // 위 reportUnreachableMark 가 `start` 를 Reachable 로 판정했다
                for ( const int32 modifier : listModifier )
                {
                    EditorAutomationInput::setKey( modifier, true );
                }
                EditorAutomationInput::waitNextFrame();
                string coverName;
                (void)EditorAutomationInput::pressMark( mark, params._anchor, button, coverName, true ); // 위에서 닿는다고 판정했다 — 누르는 점은 `start` 다. 끌기는 앞 클릭과 잇지 않는다
                EditorAutomationInput::waitNextFrame();
                (void)EditorAutomationInput::moveByOffset( middle );
                EditorAutomationInput::waitNextFrame();
                (void)EditorAutomationInput::moveByOffset( end );
                EditorAutomationInput::waitNextFrame();
                (void)EditorAutomationInput::moveByOffset( end );
                EditorAutomationInput::setMouseButton( button, false );
                for ( const int32 modifier : listModifier )
                {
                    EditorAutomationInput::setKey( modifier, false );
                }
                return true;
            }

            /**
             * @brief 버튼을 누르지 않고 커서를 레이블 위치(`anchor`)에 붙잡아 둡니다(호버). `release="true"` 가 나올 때까지 프레임마다 그 위치를 다시 넣으며,
             *        넣지 않은 프레임에는 플랫폼이 실제 커서를 넣습니다. 레이블이 없으면 실패를 기록합니다.
             */
            static bool runHover( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const EditorHoverParams params = step.readValidatedProperties<EditorHoverParams>();
                if ( params._release.has_value() )
                {
                    EditorAutomationInput::releaseMouseHold();
                    return true;
                }
                (void)reportUnreachableMark( runner, step, params._mark, params._anchor ); // 닿으면 입구가 붙잡은 채로 둔다 — 가려졌으면 덮은 창의 툴팁을 기대와 견주지 않게 실패로 적는다
                return true;
            }

            /** @brief 글을 칩니다. 글 안의 에셋 참조(`guid:<32자>`)는 사람이 치는 지금 경로로 풀어 넣고, 풀 수 없으면 치지 않고 실패로 적습니다. */
            static bool runText( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const expected<string> text = AssetIndex::expandReferenceTexts( step.readValidatedProperties<EditorTextParams>()._value );
                if ( text.has_value() == false )
                {
                    runner.recordFailure( step, StringUtil::toString( text.error() ) );
                    return true;
                }
                EditorAutomationInput::typeText( *text );
                return true;
            }

            /** @brief "Ctrl+Z" 를 ImGuiKey 목록으로 해석합니다. 마지막이 키이고 앞은 수정자입니다. 모르는 이름이면 false 입니다(낱말 가르기는 `Validation::splitKeyChord`). */
            [[nodiscard]] static bool parseKeyChord( string_view chord, vector<int32>& outListKey )
            {
                outListKey.clear();
                vector<string_view> listToken;
                if ( Validation::splitKeyChord( chord, listToken ) == false )
                    return false;
                for ( const string_view token : listToken )
                {
                    int32 key = 0;
                    if ( EditorAutomationInput::tryGetKeyByName( token, key ) == false )
                        return false;
                    outListKey.push_back( key );
                }
                return true;
            }

            /** @brief `EditorKey` 의 인자입니다. */
            struct KeyArgs
            {
                vector<int32> _listKey{};
                PressState    _state{ PressState::Tap };
            };

            [[nodiscard]] static expected<KeyArgs> parseKey( const AutomationStep& step )
            {
                const expected<EditorKeyParams> read = step.readProperties<EditorKeyParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                const EditorKeyParams& params = *read;
                KeyArgs                args;
                args._state = params._state;
                if ( parseKeyChord( params._key, args._listKey ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "unknown key (ImGui key names, e.g. Enter · Escape · F5 · Ctrl+Z)", params._key } );
                return args;
            }

            /** @brief 키 단계의 준비 함수입니다 - 위젯 기록을 켜고, 키 이름이 ImGui 가 아는 이름인지 봅니다(속성과 낱말 모양은 `Validation::validateKey` 가 이미 봤다). */
            [[nodiscard]] static expected<void> prepareKey( IAutomationStepContext& runner, const AutomationStep& step )
            {
                expected<void> marks = prepareMarks( runner, step );
                if ( marks.has_value() == false )
                    return marks;
                const expected<KeyArgs> args = parseKey( step );
                if ( args.has_value() == false )
                    return unexpected( args.error() );
                return {};
            }

            /** @brief 수정자를 누르고 키를 눌렀다 놓은 뒤 수정자를 거꾸로 해제합니다. ImGui 가 이벤트를 프레임에 나눠 처리하므로 한 단계로 충분합니다. */
            static bool runKey( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const expected<KeyArgs> args = parseKey( step );
                if ( args.has_value() == false )
                {
                    runner.recordFailure( step, StringUtil::toString( args.error() ) ); // 검사 뒤 단계가 바뀌었다(핫 리로드)
                    return true;
                }
                const vector<int32>& listKey = args->_listKey;
                const PressState     state   = args->_state;
                if ( state != PressState::Up )
                {
                    for ( const int32 key : listKey )
                    {
                        EditorAutomationInput::setKey( key, true );
                    }
                }
                if ( state == PressState::Down )
                    return true;
                for ( size_t index = listKey.size(); index > 0; --index )
                {
                    EditorAutomationInput::setKey( listKey[index - 1], false );
                }
                return true;
            }

            // ------------------------------------------------------------------------------
            // EditorExpectObject: 활성 씬에 그 이름의 오브젝트가 몇 개인지 센다. 그 컴포넌트를 가진 것만 셀 수도 있다
            // ------------------------------------------------------------------------------
            /** @brief 개수 단계의 준비 함수입니다 - 위젯 기록을 켜고, `component` 가 아는 컴포넌트 타입인지 봅니다(속성과 수 형식은 단계 검사가 이미 봤다). */
            [[nodiscard]] static expected<void> prepareExpectObject( IAutomationStepContext& runner, const AutomationStep& step )
            {
                expected<void> marks = prepareMarks( runner, step );
                if ( marks.has_value() == false )
                    return marks;
                const string component = step.readValidatedProperties<EditorExpectObjectParams>()._component;
                if ( component.empty() )
                    return {};
                if ( editor::EditorSubsystem::getSubsystem<TypeRegistry>().findType( hashed_string( component ) ) == nullptr )
                    return unexpected( Error{ Error::Type::NotFound, "unknown component type", component } );
                return {};
            }

            static bool runExpectObject( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const EditorExpectObjectParams params        = step.readValidatedProperties<EditorExpectObjectParams>();
                const uint32                   expectedCount = params._count;
                const uint32                   bSelected     = params._selected;
                const hashed_string            name( params._name );
                GameObjectManager*             pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr )
                {
                    runner.recordFailure( step, "no active scene" );
                    return true;
                }

                vector<GameObject*> listObject;
                if ( params._component.empty() == false )
                    EditorSceneCommands::collectObjectsWithComponent( *pManager, editor::EditorSubsystem::getSubsystem<TypeRegistry>().findType( hashed_string( params._component ) ), listObject );
                else
                    pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );

                uint32 foundCount = 0;
                uint32 pickCount  = 0;
                for ( const GameObject* pObject : listObject )
                {
                    const bool bNameMismatch = pObject == nullptr || pObject->isPendingDestroy() || pObject->getName().isEqual( name, TextCase::Exact ) == false;
                    if ( bNameMismatch )
                        continue;
                    ++foundCount;
                    if ( editor::EditorFocusUtil::getMainSceneSelection().hasObject( pObject ) )
                        ++pickCount;
                }
                if ( foundCount != expectedCount )
                {
                    runner.recordFailureFormat( step, "found %# object(s), expected %#", foundCount, expectedCount );
                    return true;
                }
                if ( bSelected != 0 && pickCount == 0 )
                    runner.recordFailure( step, "the object is not selected" );
                return true;
            }

            // ------------------------------------------------------------------------------
            // EditorExpectDockLayout: 메인 뷰포트가 창과 같고, 보이는 도크 노드가 모두 화면 안에 있고 최소 변 이상이며, 창이 최소 크기 이상인지 검사한다
            // ------------------------------------------------------------------------------

            static bool runDockLayout( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const uint32  minNodeSide = step.readValidatedProperties<EditorDockLayoutParams>()._minNodeSize; // 0 이면 아래의 기본 최소 변
                const float32 minSide     = minNodeSide > 0 ? static_cast<float32>( minNodeSide ) : kDefaultMinDockNodeSide;

                const MainWindowSubsystem* const pWindowHost = editor::EditorSubsystem::findSubsystem<MainWindowSubsystem>();
                const GenericWindow*             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
                if ( pWindow == nullptr || ImGui::GetCurrentContext() == nullptr )
                {
                    runner.recordFailure( step, "no window or ImGui context" );
                    return true;
                }
                const bool bAboveMinimum = pWindow->getWidth() >= pWindow->getMinimumClientWidth() && pWindow->getHeight() >= pWindow->getMinimumClientHeight();
                if ( bAboveMinimum == false )
                    runner.recordFailureFormat( step, "the window (%#x%#) shrank below the editor minimum size", pWindow->getWidth(), pWindow->getHeight() );

                const ImGuiViewport* pMain         = ImGui::GetMainViewport();
                const float32        widthDelta    = pMain->Size.x - static_cast<float32>( pWindow->getWidth() );
                const float32        heightDelta   = pMain->Size.y - static_cast<float32>( pWindow->getHeight() );
                const bool           bSameAsWindow = -kPixelTolerance <= widthDelta && widthDelta <= kPixelTolerance && -kPixelTolerance <= heightDelta &&
                                                     heightDelta <= kPixelTolerance;
                if ( bSameAsWindow == false )
                    runner.recordFailure( step, "the main viewport does not match the window client size" );

                const ImGuiDockNode* pRoot            = EditorDockLayout::findMainDockspace();
                const bool           bNoDockspaceArea = pRoot == nullptr || pRoot->Size.x <= 0.0f || pRoot->Size.y <= 0.0f;
                if ( bNoDockspaceArea )
                {
                    runner.recordFailure( step, "no main dockspace" );
                    return true;
                }
                vector<const ImGuiDockNode*> listLeaf;
                EditorDockLayout::collectVisibleLeaves( pRoot, listLeaf );
                const ImVec2 workMax{ pMain->WorkPos.x + pMain->WorkSize.x, pMain->WorkPos.y + pMain->WorkSize.y };
                for ( const ImGuiDockNode* pLeaf : listLeaf )
                {
                    const bool  bInside     = pMain->WorkPos.x - kPixelTolerance <= pLeaf->Pos.x && pMain->WorkPos.y - kPixelTolerance <= pLeaf->Pos.y &&
                                              pLeaf->Pos.x + pLeaf->Size.x <= workMax.x + kPixelTolerance && pLeaf->Pos.y + pLeaf->Size.y <= workMax.y + kPixelTolerance;
                    const utf8* pWindowName = ( pLeaf->VisibleWindow != nullptr ) ? pLeaf->VisibleWindow->Name : "(empty)";
                    if ( bInside == false )
                        runner.recordFailureFormat( step, "dock node '%#' lies outside the main viewport", pWindowName );
                    if ( pLeaf->Size.x < minSide || pLeaf->Size.y < minSide )
                        runner.recordFailureFormat( step, "dock node '%#' is %#x%# px - below the minimum side", pWindowName, pLeaf->Size.x, pLeaf->Size.y );
                }
                return true;
            }

            // ------------------------------------------------------------------------------
            // EditorSelfTest 는 시나리오의 백엔드 행렬과 로그 게이트를 함께 사용한다.
            // ------------------------------------------------------------------------------

            /**
             * @brief 이 단계가 돌릴 거르개(`TestRunner` 거르개 문법)입니다. 명령줄 `-test-filter=<거르개>` 가 있으면 그것, 없으면 시나리오 값입니다.
             * @details 진 케이스 하나를 다시 볼 때 시나리오 사본을 만들지 않는다(언리얼 `-ExecCmds="Automation RunTests <필터>"`, 유니티 `-testFilter` 자리). 단위 테스트 실행과 같은 인자다.
             */
            static string getSelfTestFilter( const AutomationStep& step )
            {
                string filter;
                editor::EditorSubsystem::getSubsystem<CommandLine>().overrideIfGiven( DevToolsArguments::kTestFilter, filter );
                return filter.empty() ? step.readValidatedProperties<EditorSelfTestParams>()._filter : filter;
            }

            /**
             * @brief 첫 차례에 실행을 청하고, 실행이 끝날 때까지 시나리오 시계를 붙잡습니다. 청할 수 없으면 돌려 실패를 적게 합니다.
             * @details 실행의 길이는 테스트 수 · Debug 에 달려 시한이 없다(`UINT32_MAX`) — 끝나지 않으면 벽시계 상한이 지금 테스트 · 단계와 함께 잡는다.
             */
            static AutomationStepReadiness waitUntilSelfTestsEnd( IAutomationStepContext& runner, const AutomationStep& step, InputSubsystem& input )
            {
                EditorSelfTestStepSubsystem* const pState = EditorSubsystem::findSubsystem<EditorSelfTestStepSubsystem>();
                if ( pState == nullptr )
                    return AutomationStepReadiness::Run; // 에디터 범위가 없다 - 단계가 결과 없음으로 진다
                if ( pState->_pRequestedStep != &step )
                {
                    if ( EditorSelfTestRunner::requestRun( getSelfTestFilter( step ) ) == false )
                        return AutomationStepReadiness::Run; // 에디터가 없거나 다른 실행(Test Runner 창)이 돈다 - 단계가 결과 없음으로 진다
                    pState->_pRequestedStep = &step;
                }
                const bool bReady = EditorSelfTestRunner::isRunning() == false;
                // 진행 글은 실행기가 글을 쓸 차례(`isWaitingForDue`)에만 짓는다(빈 글이면 실행기가 앞 글을 둔다). 놓이는 프레임은 글을 쓰지 않는다.
                string waitingFor;
                if ( bReady == false && runner.isWaitingForDue() )
                {
                    // 진행 글(지금 케이스 · 그 안의 기다림)은 길이에 끝이 없어 고정 버퍼에 서식하면 넘침 멈춤으로 에디터가 죽었다(282 자) — 힙 글로 잇는다
                    waitingFor = "editor self tests (";
                    waitingFor += EditorSelfTestRunner::describeProgress();
                    waitingFor += ")";
                }
                return runner.waitUntilReady( step, input, bReady, std::numeric_limits<uint32>::max(), waitingFor );
            }

            static bool runSelfTest( IAutomationStepContext& runner, const AutomationStep& step )
            {
                EditorSelfTestStepSubsystem* const pState     = EditorSubsystem::findSubsystem<EditorSelfTestStepSubsystem>();
                const bool                         bRequested = pState != nullptr && pState->_pRequestedStep == &step;
                if ( pState != nullptr )
                    pState->_pRequestedStep = nullptr;
                const vector_reference<const EditorSelfTestRunner::Result> listResult = EditorSelfTestRunner::getResults();
                if ( bRequested == false || listResult.empty() )
                {
                    runner.recordFailureFormat( step, "no editor self test ran for filter '%#' (no editor, a run already active, or no match)", getSelfTestFilter( step ) );
                    return true;
                }
                for ( const EditorSelfTestRunner::Result& result : listResult )
                {
                    if ( result._bPassed == false )
                        runner.recordFailureFormat( step, "self test %#: %#", result._id, result._reason );
                }
                return true;
            }
        };
    } // namespace

    SW_EDITOR_SUBSYSTEM( EditorSelfTestStepSubsystem, EditorSelfTestStepSubsystem::kSubsystemOrder );

    SW_AUTOMATION_STEP( editorClick, "EditorClick", &EditorScenarioAutomationStepsInternal::runClick, AutomationStepSchema::of<EditorClickParams>( &EditorScenarioStepValidation::validateClick ), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ).withStepReadiness( &EditorScenarioAutomationStepsInternal::waitUntilHoverReady<EditorClickParams> ).withStableWait(), Render );
    SW_AUTOMATION_STEP( editorDrag, "EditorDrag", &EditorScenarioAutomationStepsInternal::runDrag, AutomationStepSchema::of<EditorDragParams>( &EditorScenarioStepValidation::validateDrag ), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ).withStepReadiness( &EditorScenarioAutomationStepsInternal::waitUntilHoverReady<EditorDragParams> ).withStableWait(), Render );
    SW_AUTOMATION_STEP( editorDropFiles, "EditorDropFiles", &EditorScenarioAutomationStepsInternal::runDropFiles, AutomationStepSchema::of<EditorDropFilesParams>(), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ), Render );
    SW_AUTOMATION_STEP( editorHover, "EditorHover", &EditorScenarioAutomationStepsInternal::runHover, AutomationStepSchema::of<EditorHoverParams>( &EditorScenarioStepValidation::validateHover ), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ).withStepReadiness( &EditorScenarioAutomationStepsInternal::waitUntilHoverReady<EditorHoverParams> ).withStableWait(), Render );
    SW_AUTOMATION_STEP( editorText, "EditorText", &EditorScenarioAutomationStepsInternal::runText, AutomationStepSchema::of<EditorTextParams>(), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ).withStepReadiness( &EditorScenarioAutomationStepsInternal::waitUntilTextTarget ), Simulation );
    SW_AUTOMATION_STEP( editorKey, "EditorKey", &EditorScenarioAutomationStepsInternal::runKey, AutomationStepSchema::of<EditorKeyParams>( &EditorScenarioStepValidation::validateKey ), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareKey ).withStepReadiness( &EditorScenarioAutomationStepsInternal::waitUntilKeyboardStable ), Simulation );
    SW_AUTOMATION_STEP( editorExpectObject, "EditorExpectObject", &EditorScenarioAutomationStepsInternal::runExpectObject, AutomationStepSchema::of<EditorExpectObjectParams>(), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareExpectObject ), Simulation );
    SW_AUTOMATION_STEP( editorExpectDockLayout, "EditorExpectDockLayout", &EditorScenarioAutomationStepsInternal::runDockLayout, AutomationStepSchema::of<EditorDockLayoutParams>(), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ), Simulation );
    SW_AUTOMATION_STEP( editorWaitStable, "EditorWaitStable", nullptr, AutomationStepSchema::of<EditorNoParams>(), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ).withStepReadiness( &EditorScenarioAutomationStepsInternal::waitUntilScreenStable ).withStableWait(), Render );
    SW_AUTOMATION_STEP( editorSelfTest, "EditorSelfTest", &EditorScenarioAutomationStepsInternal::runSelfTest, AutomationStepSchema::of<EditorSelfTestParams>(), AutomationStepDesc{}.withPrepare( &EditorScenarioAutomationStepsInternal::prepareMarks ).withStepReadiness( &EditorScenarioAutomationStepsInternal::waitUntilSelfTestsEnd ), Simulation );

} // namespace sw::editor

#include "EditorScenarioAutomationSteps.cpp.gen.inl"
