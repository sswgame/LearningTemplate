/**
 * @file IAutomationStepContext.h
 * @brief 시나리오 단계 함수가 실행기에서 쓰는 것만 담은 좁은 문맥 인터페이스를 정의합니다.
 * @details 단계를 등록하는 쪽(UI · GameFramework · Editor · App)은 이 헤더만 봅니다. 로그 게이트 · 보고 · 종료 코드(`AutomationRunner.h`)를 끌어오지 않는다.
 *          단계가 시나리오를 끝낼 때도 종료 코드(`AutomationResult`)가 아니라 단계 쪽 말(`AutomationStepEnd` · 대기 포기의 실패 종류 `AutomationFailureType`)로 말한다 — 어떤 코드로 번역할지는 실행기가 정한다.
 *          실행기(`AutomationRunner`)가 구현하고, 테스트는 가짜 문맥으로 단계 함수를 실행기 없이 부를 수 있다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    enum class AutomationStepReadiness : uint8;
    enum class AutomationFailureType : uint8;

    struct AutomationStep;

    class GameObjectManager;
    class AutomationDeferredValue;
    class AutomationFrameStats;
    class InputSubsystem;
    class VirtualInputScript;

    /** @brief 단계가 시나리오를 바로 끝낼 때의 까닭입니다. 실행기가 종료 코드로 번역한다. */
    ENUM()
    enum class AutomationStepEnd : uint8
    {
        Pass, ///< 통과로 끝냅니다(실패가 적혀 있으면 실패가 됩니다).
        Fail, ///< 실패로 끝냅니다.
        Skip, ///< 이 기계에서 돌 수 없어 건너뜀으로 끝냅니다.
    };

    /**
     * @class IAutomationStepState
     * @brief 시계를 붙잡는 단계 하나가 프레임을 넘어 드는 상태입니다(요청한 씬 로드의 답 …). 단계가 제 타입으로 상속해 문맥에 맡긴다.
     * @details 실행기가 이번 실행의 것으로 소유하고, 그 단계가 놓이면(`waitUntilReady` 가 Run) · 포기하면(`giveUpWait`) · 실행이 끝나면 지운다 — 단계 함수의 정적 목록이 실행을 넘어 남지 않는다.
     *          놓이거나 포기해도 그 대기 함수가 돌아올 때까지는 살아 있다(실행기가 함수가 돌아온 뒤에 지운다) — 함수 안에서는 `findHeldStepState` 가 돌려준 상태 · 그 안의 참조를 끝까지 쓴다.
     *          언리얼 latent 명령이 제 상태를 명령 객체에 들고 대기열이 그 수명을 쥐는 것과 같은 자리다.
     */
    class IAutomationStepState
    {
    public:
        virtual ~IAutomationStepState() = default;
    };

    /**
     * @class IAutomationStepContext
     * @brief 단계 함수(`AutomationStepFunction` · `AutomationStepPrepareFunction` · `AutomationStepReadinessFunction`)가 받는 문맥입니다. 게임 스레드에서만 씁니다.
     */
    class IAutomationStepContext
    {
    public:
        virtual ~IAutomationStepContext() = default;

        /** @brief 단언 실패를 적습니다(시나리오는 계속 진행하고 끝에서 실패가 됩니다). */
        virtual void recordFailure( const AutomationStep& step, string_view message ) = 0;
        /**
         * @brief 기다리는 대상이 아직이면(@p bReady 가 false) 시나리오 시계를 한 프레임 붙잡습니다(`WaitUntil` 과 같다).
         * @param waitingFor 지금 무엇을 기다리는지 한 줄(예: "the scene 'x' to become active"). 붙잡는 동안 실행기가 들고 있다가 바깥 그물(벽시계 상한 · 멈춤 감시)에
         *        걸리면 까닭에 붙인다 — 단계 이름만으로는 무엇이 끝나지 않았는지 모른다. 붙잡기를 시작하는 프레임(붙잡은 적 없는 첫 호출)에는 필수이고(비면 멈춘다),
         *        그 뒤 프레임에서 비어 있으면 앞 프레임의 글을 그대로 둔다 — 값이 바뀌는 글을 프레임마다 짓는 대기는 `isWaitingForDue` 가 참인 프레임에만 지어 넘긴다.
         * @return 붙잡았으면 Hold, 준비됐거나 @p timeoutFrames 를 다 기다렸으면 Run 입니다(그 단계가 돌며 실패를 적는다).
         */
        virtual AutomationStepReadiness waitUntilReady( const AutomationStep& step, InputSubsystem& input, bool bReady, uint32 timeoutFrames, string_view waitingFor ) = 0;
        /**
         * @brief `waitUntilReady` 의 벽시계판입니다 — 붙잡기를 시작한 뒤 @p wallTimeout(컴파일을 뺀 시계 · 기계 배율)이 지나면 Run 입니다. 게임 시간과 무관한 바깥 일(씬 로드 · 파일)을 기다릴 때 씁니다.
         */
        virtual AutomationStepReadiness waitUntilReadyWithin( const AutomationStep& step, InputSubsystem& input, bool bReady, Duration wallTimeout, string_view waitingFor ) = 0;
        /**
         * @brief 활성 씬의 에셋 일이 0 이 될 때까지 붙잡습니다 — `<WaitUntil watch="Assets.Pending" equals="0" timeoutWall>` 과 같다(붙잡는 동안 게임 시간을 멈추고, 멎거나 @p wallTimeout 을 넘기면 시나리오를 끝낸다).
         * @return 붙잡았으면 Wait, 0 이면 Run, 포기했으면 Skip 입니다.
         */
        [[nodiscard]] virtual AutomationStepReadiness waitUntilAssetsReady( const AutomationStep& step, InputSubsystem& input, Duration wallTimeout ) = 0;
        /**
         * @brief 이번 프레임에 `waitUntilReady` 의 @p waitingFor 글을 지어 넘길 차례이면 true 입니다(붙잡기를 시작하는 프레임과 그 뒤 일정 간격).
         * @details 그 밖의 프레임은 빈 글을 넘기면 앞 글이 남는다. 붙잡기가 놓이거나 시한이 나 실패 문구가 글을 쓰는 길은 그때 짓는다(대기 보고는 이만큼 묵은 글을 본다).
         */
        [[nodiscard]] virtual bool isWaitingForDue() const = 0;
        /**
         * @brief 붙잡고 있는 단계 @p step 의 상태입니다(`setHeldStepState` 로 맡긴 것). 맡긴 적이 없거나 다른 단계의 것이면 nullptr 입니다.
         * @details 맡긴 단계만 같은 타입으로 되돌려 읽는다(`static_cast`) — 상태 칸은 붙잡은 단계 하나의 것이다.
         */
        virtual IAutomationStepState* findHeldStepState( const AutomationStep& step ) const = 0;
        /** @brief 붙잡고 있는 단계 @p step 의 상태를 맡깁니다(앞 것은 지운다). 그 단계가 놓이거나 실행이 끝나면 실행기가 지운다. 맡긴 상태를 돌려줍니다. */
        virtual IAutomationStepState& setHeldStepState( const AutomationStep& step, unique_ptr<IAutomationStepState> state ) = 0;
        /**
         * @brief 대기가 시한(`WaitTimeout`) · 정지 시한(`WaitStalled`)에 걸렸다 — 실패를 적고 시나리오를 끝냅니다(포기는 그 시나리오의 끝이다). 부른 붙잡기 함수는 Skip 을 돌려준다.
         * @details 실패를 적고 다음 단계로 가면 뒤의 대기가 모두 다시 시한까지 기다린다. 단계가 붙잡기를 포기하는 길은 이것 하나다.
         *          반복 실패 차단 열쇠(`<단계 종류> <target>`)는 실행기가 짓는다. 같은 열쇠가 체인에서 되풀이되면 체인을 멈춘다.
         * @param target 기다린 대상 · 조건 이름(열쇠의 꼬리)
         */
        virtual void giveUpWait( const AutomationStep& step, AutomationFailureType type, string_view target, string_view reason ) = 0;
        /** @brief @p frameCount 프레임을 기다리고 포기합니다. 실패 줄은 `gave up after <frameCount> frame(s) waiting for <waitingFor>` 한 꼴이다(`giveUpWait`). */
        virtual void giveUpAfterFrames( const AutomationStep& step, AutomationFailureType type, string_view target, uint32 frameCount, string_view waitingFor ) = 0;
        /** @brief 시나리오를 바로 끝냅니다. 이미 끝났으면 무시합니다. */
        virtual void endScenario( AutomationStepEnd end, string_view reason ) = 0;
        /** @brief `recordFailure` 의 서식판입니다(`%#`). 글을 짓는 StringBuilder 를 단계마다 적지 않는다. */
        template <typename... Args>
        void recordFailureFormat( const AutomationStep& step, string_view format, Args&&... args )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( format, std::forward<Args>( args )... );
            recordFailure( step, text.view() );
        }
        /** @brief `endScenario` 의 서식판입니다(`%#`). */
        template <typename... Args>
        void endScenarioFormat( AutomationStepEnd end, string_view format, Args&&... args )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( format, std::forward<Args>( args )... );
            endScenario( end, text.view() );
        }
        /**
         * @brief 워커가 나중에 내는 값 @p pValue 가 @p limit 이하인지를 `<Pass/>` 에서 판정하도록 미룹니다(`<ExpectImage>` 와 같은 자리).
         * @details 판정이 다음 단계 진행에 쓰이지 않는 값(편집기 UI 캡처의 마젠타 비율)을 위해 프레임을 붙잡지 않는다. 값을 내는 일은 끝 차단 조건(`SW_AUTOMATION_BLOCKER`)으로
         *          `<Pass/>` 를 미뤄야 한다 - 그때도 값이 없으면 실패다. 실패 줄은 `<@p description>, got <값>` 이다.
         */
        virtual void deferExpectAtMost( const AutomationStep& step, string description, float64 limit, shared_ptr<const AutomationDeferredValue> pValue ) = 0;

        /**
         * @brief 단계가 덮어쓰기 전의 파일 글을 맡깁니다 — 시나리오가 끝날 때(통과 · 실패 · 시한 모두) 실행기가 되돌린다. 같은 파일은 처음 맡긴 글(원본)만 남긴다.
         * @details 실행 밖 파일(설정 · 빌드 트리의 판 머리)을 바꾸는 단계(`OverwriteConfig` · `RebuildModule`)의 짝이다. 되돌리기는 단계가 아니라 실행기의 끝 한 곳이라
         *          단계가 지거나 시나리오가 시한에 걸려도 빠지지 않는다(언리얼 자동화의 `AddCleanup` 자리).
         */
        virtual void restoreFileAtEnd( const AbsolutePath& absolutePath, string originalText ) = 0;
        /** @brief 맡긴 파일을 지금 모두 되돌리고 맡김을 비웁니다(`<RestoreOverwrites/>`). 하나라도 쓰지 못하면 false 입니다(오류는 쓰기가 남겼다). */
        [[nodiscard]] virtual bool restoreFilesNow() = 0;

        /** @brief 이 시나리오의 산출물 폴더입니다. */
        virtual const AbsolutePath& getOutputFolder() const = 0;
        /** @brief 상대 경로면 산출물 폴더 아래로 둡니다(단계가 파일을 쓸 때). */
        virtual AbsolutePath resolveOutputPath( string_view file ) const = 0;
        /** @brief 지금 시나리오 프레임(시작 전이면 0)입니다. */
        virtual uint32 getFrameIndex() const = 0;
        /** @brief 게임 시간 길이를 시나리오 프레임 수로 바꿉니다(고정 프레임 시간으로 반올림). */
        virtual uint32 convertToFrames( Duration gameTime ) const = 0;

        /** @brief 활성 씬의 오브젝트 매니저입니다(없으면 nullptr). */
        virtual GameObjectManager* findActiveObjectManager() const = 0;
        /** @brief 입력 단계가 이벤트를 넣는 가상 입력 원천입니다. */
        virtual VirtualInputScript& getInputScript() = 0;
        /** @brief 시나리오를 돌리는 입력 관리자입니다(시작 프레임부터, 그 전에는 nullptr). */
        virtual InputSubsystem* findInputManager() const = 0;
        /** @brief 프레임 시간 기록기입니다(`BeginFrameStats` · `EndFrameStats` — 실행기가 프레임 끝마다 쌓는다). */
        virtual AutomationFrameStats& getFrameStats() = 0;
        /** @brief 부하 시나리오(`<Load>`)의 측정 창(`<Load frames>`, `gv_profileFrames`)을 지금 프레임에 엽니다. `<Load>` 가 없으면 아무것도 하지 않습니다. */
        virtual void startLoadWindow() = 0;
    };
} // namespace sw
