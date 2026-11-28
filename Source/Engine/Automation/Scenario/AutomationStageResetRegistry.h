/**
 * @file AutomationStageReset.h
 * @brief 체인의 다음 단계 앞에서 에디터가 자기 세션을 새 프로세스처럼 되돌리는 등록입니다(`SW_AUTOMATION_STAGE_RESET`).
 * @details 세션은 단계마다 전역 변수 · 사용자 설정을 되돌리고 게임을 다시 시작한다(`AutomationSessionSubsystem::startStage`) — 게임과 함께 사라질 엔진 · 모듈 상태는 등록 줄의 수명
 *          (`SubsystemLifetime::GameInstance`)이 비우므로 여기에 등록하지 않는다. 여기는 게임 인스턴스와 무관한 에디터 세션(패널 · 팝업 · 배치)만이다 — 되돌리지 않으면 앞 단계가 연 팝업 · 닫은 패널이 다음 단계의 클릭을 막았다
 *          (혼자 돌면 통과하는 시나리오가 체인에서 졌다). 언리얼 PIE 가 플레이마다 새 GameInstance 를 만드는 것과 같은 자리를 모듈 상태까지 넓힌다.
 */
#pragma once
#include "Core/Foundation/DevSourcePath.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

namespace sw
{
    /** @brief 단계 되돌리기 함수입니다. 게임 스레드에서 다음 단계의 실행기를 세우기 전에 부릅니다. */
    using AutomationStageResetFunction = void ( * )();

    /** @struct AutomationStageResetRegistration @brief 등록 항목 하나입니다. 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다. */
    struct AutomationStageResetRegistration
    {
        static constexpr const utf8* kEntryKind = "Automation stage reset";

        const utf8*                  _pName;     ///< 무엇을 되돌리는지(로그 · 중복 검사)
        AutomationStageResetFunction _pFunction; ///< 되돌리는 함수

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pFunction != nullptr; }
        /** @brief 등록 목록입니다(등록 순서, Engine 이미지의 함수 정적이라 모듈이 바뀌어도 남는다). 게임 스레드와 정적 초기화에서만 만진다. */
        SW_API static RegistrationList<const AutomationStageResetRegistration>& getEntries();
    };
} // namespace sw

namespace sw
{
    /**
     * @class AutomationStageResetRegistry
     * @brief 단계 되돌리기 레지스트리입니다. 모듈을 내리면 그 모듈의 항목도 빠집니다. 게임 스레드와 정적 초기화에서만 씁니다.
     */
    class AutomationStageResetRegistry : public NamedEntryRegistry<AutomationStageResetRegistration>
    {
    public:
        /** @brief 등록된 되돌리기를 등록 순서로 모두 부르고 부른 수를 돌려줍니다. */
        SW_API static uint32 resetAll();
    };

    /** @brief `SW_AUTOMATION_STAGE_RESET` 이 두는 정적 등록자입니다(거절된 등록은 내리지 않는다). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( AutomationStageResetRegistrar, AutomationStageResetRegistration );
} // namespace sw

#if !defined( SW_SHIPPING )

    /** @brief 단계 되돌리기를 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자입니다. */
    #define SW_AUTOMATION_STAGE_RESET( id, pName, pFunction )          \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_STAGE_RESET" ); \
        SW_STATIC_REGISTRATION( automationStageReset, ::sw::AutomationStageResetRegistration, ::sw::AutomationStageResetRegistrar, id, pName, pFunction )

#else

// 자동화를 뺀 배포본(`SW_SHIPPING`): 단계 되돌리기는 개발 전용 소스에만 둔다 — 배포가 짓는 TU 에 두면 컴파일되지 않는다.
    #define SW_AUTOMATION_STAGE_RESET( id, pName, pFunction ) static_assert( false, "SW_AUTOMATION_STAGE_RESET is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Tests/, DevTools or GameFrameworkDev) - shipping does not build those" )

#endif // !SW_SHIPPING
