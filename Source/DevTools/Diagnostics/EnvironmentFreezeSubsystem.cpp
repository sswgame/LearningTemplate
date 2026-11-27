/**
 * @file DevTools/Diagnostics/EnvironmentFreezeSubsystem.cpp
 * @brief `-gv_environmentAnimate=0` — 바람 · 파도 시간을 0 에 멈추는 개발 스위치입니다. 값을 결정적 실행 정책(`DeterministicRunPolicy::_bFreezeEnvironmentTime`)에 옮깁니다.
 * @details 개발 도구 소스다(DevTools — 배포 구성이 짓지 않는다. 언리얼 Developer 모듈 자리). 물 · 풀 틱은 이 파일을 모르고 정책만 읽는다. 시나리오가 `<Variable>` · `<Launch>` 로 이 이름을 건다
 *          (백엔드끼리 사진을 견주는 시나리오 — 벽시계 시간이 실행마다 달라 같은 프레임도 다른 그림이 된다).
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Foundation/DeterministicRunSubsystem.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    /** @brief `-gv_environmentAnimate=0` 이면 바람과 파도 시간을 0 에서 멈춥니다(백엔드 스크린샷 비교와 결정적 측정에 씁니다). */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_environmentAnimate, 1, "바람 · 파도 시간이 흐른다 (0=멈춤, 스크린샷 비교용)" );

    namespace
    {
        struct EnvironmentFreezeSubsystemInternal
        {
            static constexpr const utf8* kVariableName = "gv_environmentAnimate";

            /** @brief 지금 값을 정책에 옮깁니다. */
            static void applyToPolicy()
            {
                DeterministicRunPolicy policy  = engine::getSubsystem<DeterministicRunSubsystem>().getPolicy();
                policy._bFreezeEnvironmentTime = gv_environmentAnimate == 0 ? SW_TRUE : SW_FALSE;
                engine::getSubsystem<DeterministicRunSubsystem>().setPolicy( policy );
            }

            static void onVariableChanged( GlobalVariableInfo* pVariable )
            {
                (void)pVariable;
                applyToPolicy();
            }
        };
    } // namespace

    /**
     * @class EnvironmentFreezeSubsystem
     * @brief 기동 때 지금 값(실행 인자)을 정책에 옮기고, 그 뒤의 변경(시나리오 `<Variable>` · 콘솔 · 에디터 목록)을 변경 콜백으로 받습니다.
     */
    class EnvironmentFreezeSubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "EnvironmentFreezeSubsystem";

        SubsystemInitResult initializeSubsystem() override
        {
            GlobalVariableInfo* const pVariable = engine::getSubsystem<GlobalVariableManager>().findVariable( EnvironmentFreezeSubsystemInternal::kVariableName );
            if ( pVariable == nullptr )
            {
                SW_LOG_ERROR_ID( "EnvironmentFreezeSubsystem.VariableMissing", "The environment freeze switch found no '%#' registration", EnvironmentFreezeSubsystemInternal::kVariableName );
                return SubsystemInitResult::Failed;
            }
            _variableSubscription = pVariable->bindOnValueChanged( SW_DELEGATE_FUNCTION( GlobalVariableChangedDelegate, &EnvironmentFreezeSubsystemInternal::onVariableChanged ) );
            EnvironmentFreezeSubsystemInternal::applyToPolicy();
            return SubsystemInitResult::Succeeded;
        }

        void shutdownSubsystem() override { _variableSubscription.reset(); }

        const utf8* getSubsystemName() const override { return kSubsystemName; }

    private:
        Subscription _variableSubscription; ///< 변경 콜백의 구독(변수가 먼저 사라져도 무효가 될 뿐이다)
    };

    // 기동 단계 — 서비스 단계 초기화 중에는 엔진 서비스(GlobalVariableManager 조회)가 아직 묶이지 않았다(--test 가 시작 중 멈췄다).
    SW_ENGINE_SUBSYSTEM( EnvironmentFreezeSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        (void)scope.emplaceSubsystem<EnvironmentFreezeSubsystem>();
    } );
} // namespace sw
