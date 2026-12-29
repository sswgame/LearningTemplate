/**
 * @file AutomationStepValidation.h
 * @brief 시나리오 단계를 실행기 없이 검사할 때, 검사(`AutomationStepRegistration::_schema`)가 답할 수 있는 단계인지 가립니다.
 * @details 검사 함수는 순수 함수(단계 → 참 · 거짓과 이유)라 실행기 없이 부를 수 있다. 다만 두 가지가 이 프로세스에 모듈이 올라와 있어야 답이 나온다.
 *          (1) 단계 종류 자체 — 단계는 그것을 등록하는 모듈(에디터 · DevTools)이 올라와야 등록되고, 검사 함수는 그 등록(`SW_AUTOMATION_STEP`)에만 적는다.
 *              검사만 따로 올리는 길은 두지 않는다. 같은 종류를 두 목록에 적으면 한쪽만 고치게 된다(언리얼 Automation 도 등록 매크로 하나다).
 *          (2) 감시 값 이름 · 전역 변수 이름 · 개발 명령 이름 — 등록표를 묻는다. 그런 단계를 부르면 "틀렸다" 와 "이 프로세스가 모른다" 가 같은 거짓으로 섞이므로,
 *              부르기 전에 `findUnresolvedDependency` 로 먼저 가른다. 모르는 단계는 통과로 세지 않고 "못 본 단계" 로 따로 센다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AutomationStep;

    class AutomationScenario;

    /**
     * @brief 단계의 검사가 기대는 이름 가운데, 이 프로세스에 등록돼 있지 않아 답을 낼 수 없는 것의 종류입니다. 멤버마다 보고에 적는 이름을 든다.
     * @details 종류는 이 이름을 고르는 데만 쓰여 서수 열거를 두지 않는다 — 종류를 더할 때 고치는 곳은 멤버 한 줄이고, 종류 값은 멤버를 가리킨다(`&AutomationStepDependencies::_pWatch`).
     *          엔진 서비스 없이도 도는 검사라 반사 글(`ENUMERATOR( Text )`)을 쓰지 않는다.
     */
    struct AutomationStepDependencies
    {
        const utf8* _pResolved{ "resolved" };                                                 ///< 모두 등록돼 있습니다. 검사 함수를 불러도 됩니다.
        const utf8* _pStepType{ "step type not registered in this process" };                 ///< 단계 종류가 이 프로세스에 등록돼 있지 않습니다(그 단계를 등록하는 모듈이 올라오지 않았다).
        const utf8* _pWatch{ "watch not registered in this process" };                        ///< `watch` 속성의 감시 값이 등록돼 있지 않습니다.
        const utf8* _pGlobalVariable{ "global variable not registered in this process" };     ///< `Variable` 의 `name` 이 등록된 전역 변수가 아닙니다(엔진 서비스가 묶이지 않은 경우 포함).
        const utf8* _pDevCommand{ "dev command not registered in this process" };             ///< `DevCommand` 의 첫 낱말이 등록된 개발 명령이 아닙니다(Shipping 처럼 개발 명령이 없는 구성 포함).
        const utf8* _pInputKey{ "input slot names need the engine services (TypeRegistry)" }; ///< 입력 단계의 `slot` 이름(키 · 마우스 버튼)을 풀 리플렉션 enum 표가 없습니다(엔진 서비스가 묶이지 않았다).
    };
    using AutomationStepDependency = const utf8* AutomationStepDependencies::*;

    /** @struct AutomationStepValidation @brief 단계를 실행 없이 검사하기 전의 확인 모음입니다. 검사는 `AutomationStepRegistry::find( type )->_schema.validate( step )` 이다. */
    REFLECT( DevReflect )
    struct SW_DEV_TOOLS_API AutomationStepValidation
    {
        REFLECT_BODY( DevReflect );

        /**
         * @brief 데스크톱 전역 상태를 쓰는 단계(`AutomationStepRegistration::_bUsesDesktop`)나 루트 `requireForeground="true"` 가 혼합 입력(`input="mixed"`)이 아닌 시나리오에 있으면 그 이유입니다(대상은 그 단계 위치).
         * @details 그런 단계(OS 커서 클립 · 화면 복사 `CaptureWindow` 등)와 전경 요구(OS 에 전경 창은 하나뿐이다)는 겹쳐 도는 다른 프로세스의 창과 서로 방해해서 `<타깃>_Desktop` 에서 혼자 도는 시나리오(혼합 입력)에서만 쓸 수 있다.
         *          표시를 시나리오 이름이 아니라 단계 등록에 두었으므로 새 데스크톱 단계는 등록 때 한 번 표시하면 모든 시나리오에 걸린다. 이 프로세스에 등록되지 않은 단계는 모르는 것이라 건너뛴다
         *          (그 판단은 `findUnresolvedDependency`).
         */
        [[nodiscard]] static expected<void> validateDesktopSteps( const AutomationScenario& scenario );
        /**
         * @brief 같은 파일을 두 번 찍는 `<Screenshot>` 을 거절합니다. `<ExpectImage>` 는 시나리오 끝에서 판정하므로(`AutomationEvaluator::deferExpectImage`)
         *        앞 사진을 덮으면 앞 단언이 뒤 그림을 본다.
         */
        [[nodiscard]] static expected<void> validateScreenshotFiles( const AutomationScenario& scenario );
        /**
         * @brief 같은 프레임에서 씬 틱 뒤 단계(`<Expect>` 등) 아래에 적힌 프레임 시작 단계(입력 · `_bBeforeInput`)를 거절합니다.
         * @details 프레임 시작 단계는 그 프레임의 입력 재생 · 게임 틱 전에, 틱 뒤 단계는 틱 뒤에 돈다 — 그래서 `<Expect/><Press/>` 의 단언은 적힌 순서와 달리 누른 뒤의 틱을 본다.
         *          적은 순서가 곧 도는 순서라는 형식의 약속을 지키게, 둘 사이에 `<AdvanceSimulation frames="1"/>` 를 두게 한다. 이 프로세스에 등록되지 않은 단계는 모르는 것이라 건너뛴다.
         */
        [[nodiscard]] static expected<void> validateStepPhaseOrder( const AutomationScenario& scenario );
        /**
         * @brief `<ExpectImagesDiffer>` 가 견주는 두 `<Screenshot>` 이 렌더 정착 뒤 다른 차례로 찍히면 거절합니다.
         * @details 정착은 지터 위상 0 에서 선다. 그래서 찍는 프레임의 TAA 상태는 정착 뒤에 도는 단계(`camera.cut` · `WaitUntil Assets.Pending`)와 그 프레임 수,
         *          사진의 `stability` 가 정한다. `stability="Render"` 는 `<WaitRenderStable/>` 다음 프레임의 `stability="Assets"` 와 같은 프레임에 찍는다(`holdScreenshot`).
         *          정착하지 않는 사진(정착 대기 없이 찍는 `Assets` · `None`, 정착과 사진 사이에 다른 단계가 낀 것)은 쓰는 사람이 고른 모양이라 보지 않는다.
         *          언리얼 스크린샷 비교는 지연 · 옵션을 테스트 속성으로 들어 두 장의 조건이 같다. 여기서는 단계 차례가 그 조건이라 읽을 때 맞춰 본다.
         */
        [[nodiscard]] static expected<void> validateComparedScreenshotStability( const AutomationScenario& scenario );

    private:
        /**
         * @brief @p step 의 검사가 기대는 이름 가운데 이 프로세스에 등록되지 않은 첫 번째의 종류를 반환합니다. 모두 있으면 `Resolved` 입니다.
         * @param outName 등록되지 않은 이름(단계 종류 · 감시 값 · 변수 · 개발 명령)입니다. 모두 있으면 단계 종류를 적습니다.
         * @details 이름을 묻는 검사 함수는 `validateWatchReference` · `parseSlotStep`(`AutomationRunnerSteps.cpp`)과 `validateDevCommand`(`AutomationEnvironmentSteps.cpp`)다.
         *          그 검사에 이름을 묻는 곳이 늘면 여기에도 더한다 — 빠뜨리면 실행기 없는 검사가 "틀렸다" 로 드러나 알려 준다(조용히 통과하지 않는다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static AutomationStepDependency findUnresolvedDependency( const AutomationStep& step, string& outName );
    };
} // namespace sw
