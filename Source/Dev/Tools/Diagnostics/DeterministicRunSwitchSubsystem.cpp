/**
 * @file DeterministicRunSwitchSubsystem.cpp
 * @brief 사람이 실행 인자 · 콘솔 · 시나리오 `<Variable>` 로 주는 결정적 실행 스위치를 정책(`DeterministicRunPolicy`)에 옮기는 개발 서브시스템입니다.
 * @details - `-gv_environmentAnimate=0` : 바람 · 파도 시간을 0 에 멈춘다(`setFreezeEnvironmentTime`). 백엔드끼리 사진을 견주는 시나리오가 쓴다(벽시계 시간이 실행마다 달라 같은 프레임도 다른 그림이 된다)
 *          - `-gv_fixedFrameDelta=<초>` : 프레임마다 그 시간을 흘린다(`setFixedFrameDelta`)
 *          - `-gv_frameBarrierAddress` · `-gv_frameBarrierName` · `-gv_frameBarrierUnixTime` : 여러 프로세스가 프레임 · 시각을 맞추는 장벽에 붙는다(`setFrameBarrier` · `startFixedStepClock`)
 *          개발 도구 소스다(DevTools, 배포 구성이 짓지 않는다. 언리얼 Developer 모듈 자리). 런타임은 이 파일을 모르고 정책만 읽는다.
 *          자동화 실행기 · 시나리오 재생기는 이 변수를 거치지 않고 정책에 직접 넣는다. 기동 때 지금 값을 옮기고, 그 뒤의 변경은 변수마다의 변경 콜백으로 받는다.
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Dev/Tools/Diagnostics/FrameBarrierClient.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    /** @brief `-gv_environmentAnimate=0` 이면 바람과 파도 시간을 0 에서 멈춥니다(백엔드 스크린샷 비교와 결정적 측정에 씁니다). */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_environmentAnimate, 1, "바람 · 파도 시간이 흐른다 (0=멈춤, 스크린샷 비교용)" );
    /**
     * @brief `-gv_fixedFrameDelta=<초>`: 0 보다 크면 프레임마다 실제 시계 대신 그 시간을 흘립니다(재현 · 픽셀 비교). 0 이면 실시간입니다.
     * @details 고정 스텝(물리, fixedUpdate)도 이 시간으로 나뉩니다. 1/60 이면 프레임마다 정확히 한 스텝입니다.
     */
    SW_TEST_GLOBAL_VARIABLE( float32, gv_fixedFrameDelta, 0.0f, "프레임마다 흘릴 고정 시간(초, 0=실시간) — 결정적 실행" );

    /** @brief `-gv_frameBarrierAddress=<주소:포트>`: 프레임 장벽 조정자 주소입니다. 여러 프로세스 세션 스크립트가 줍니다. 비면 장벽 없이 돕니다. */
    SW_TEST_GLOBAL_VARIABLE( GlobalString, gv_frameBarrierAddress, "", "프레임 장벽 조정자 주소 (주소:포트, 비면 장벽 없음) — 여러 프로세스 실행" );
    /** @brief `-gv_frameBarrierName=<이름>`: 조정자가 이 프로세스를 부르는 이름입니다. */
    SW_TEST_GLOBAL_VARIABLE( GlobalString, gv_frameBarrierName, "", "프레임 장벽의 참가자 이름" );
    /** @brief `-gv_frameBarrierUnixTime=<밀리초>`: 이 프로세스가 붙는 시뮬레이션 시각의 유닉스 시각입니다(조정자가 정한다). 정수 변수는 32 비트라 글로 받습니다. */
    SW_TEST_GLOBAL_VARIABLE( GlobalString, gv_frameBarrierUnixTime, "", "프레임 장벽에 붙는 시각의 유닉스 밀리초" );

    /** @class DeterministicRunSwitchSubsystem @brief 스위치 변수마다 변경 콜백을 걸고, 기동 때 지금 값(실행 인자)을 정책에 옮깁니다. */
    class DeterministicRunSwitchSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "DeterministicRunSwitchSubsystem", MemoryTag::EngineMisc );
        SW_SUBSYSTEM_SLOT( DeterministicRunSwitchSubsystem, Optional, ScopeOnly );

        SubsystemInitResult initializeSubsystem() override
        {
            GlobalVariableInfo* const pEnvironment = findSwitchVariable( gv_environmentAnimate, SW_GLOBAL_VARIABLE_NAME( gv_environmentAnimate ) );
            GlobalVariableInfo* const pFixedDelta  = findSwitchVariable( gv_fixedFrameDelta, SW_GLOBAL_VARIABLE_NAME( gv_fixedFrameDelta ) );
            if ( pEnvironment == nullptr || pFixedDelta == nullptr )
                return SubsystemInitResult::Failed;
            applyEnvironmentFreeze();
            if ( gv_fixedFrameDelta > 0.0f )
                applyFixedFrameDelta(); // 사람이 준 값만 옮긴다. 0 이면 정책(자동화가 넣었을 수 있다)을 덮지 않는다
            const SubsystemInitResult joined = joinFrameBarrier();
            if ( joined != SubsystemInitResult::Succeeded )
                return joined;
            // 실패한 초기화 뒤에는 `shutdownSubsystem` 이 불리지 않으므로 콜백은 성공이 정해진 뒤에 건다.
            pEnvironment->registerValueChanged( SW_DELEGATE_FUNCTION( GlobalVariableChangedDelegate, &DeterministicRunSwitchSubsystem::onEnvironmentAnimateChanged ) );
            pFixedDelta->registerValueChanged( SW_DELEGATE_FUNCTION( GlobalVariableChangedDelegate, &DeterministicRunSwitchSubsystem::onFixedFrameDeltaChanged ) );
            return joined;
        }

        void shutdownSubsystem() override
        {
            GlobalVariableManager& variables = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
            variables.findVariableOf( gv_environmentAnimate )->unregisterValueChanged();
            variables.findVariableOf( gv_fixedFrameDelta )->unregisterValueChanged();
            if ( _barrier != nullptr )
            {
                setFrameBarrier( nullptr );
                _barrier.reset();
            }
        }

    private:
        /** @brief `gv_frameBarrierAddress` 가 있으면 조정자에 붙어 장벽을 겁니다. 못 붙으면 벽시계로 대신 돌지 않고 실패합니다. */
        [[nodiscard]] SubsystemInitResult joinFrameBarrier()
        {
            const string address = gv_frameBarrierAddress.get();
            if ( address.empty() )
                return SubsystemInitResult::Succeeded;
            const string name             = gv_frameBarrierName.get();
            const string unixText         = gv_frameBarrierUnixTime.get();
            int64        unixMilliseconds = 0;
            if ( StringUtil::parseInt64( unixText, unixMilliseconds ) == false || unixMilliseconds <= 0 )
            {
                SW_LOG_ERROR_ID( "DeterministicRunSwitchSubsystem.FrameBarrierTimeMissing", "프레임 장벽에 붙으려면 gv_frameBarrierUnixTime 에 유닉스 밀리초가 있어야 합니다(받은 값 '%#')", unixText.c_str() );
                return SubsystemInitResult::Failed;
            }
            _barrier = make_unique<FrameBarrierClient>();
            if ( _barrier->initialize( address, name ) == false )
            {
                SW_LOG_ERROR_ID( "DeterministicRunSwitchSubsystem.FrameBarrierUnreachable", "프레임 장벽 조정자 '%#' 에 '%#' 이름으로 붙지 못했습니다", address.c_str(), name.c_str() );
                _barrier.reset();
                return SubsystemInitResult::Failed;
            }
            setFrameBarrier( _barrier.get() );
            // 첫 프레임이 아니라 붙는 순간부터 흐른다 — 서버는 첫 틱 앞의 초기화에서 이미 기한을 정한다.
            engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().startFixedStepClock( UnixMilliseconds{ unixMilliseconds } );
            return SubsystemInitResult::Succeeded;
        }

        /** @brief 정책의 장벽 칸을 바꿉니다. */
        static void setFrameBarrier( IFrameBarrier* pBarrier )
        {
            DeterministicRunSubsystem& run    = engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>();
            DeterministicRunPolicy     policy = run.getPolicy();
            policy.setFrameBarrier( pBarrier );
            run.setPolicy( policy );
        }

        /** @brief `gv_environmentAnimate` 의 지금 값을 정책에 옮깁니다. */
        static void applyEnvironmentFreeze()
        {
            DeterministicRunSubsystem& run    = engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>();
            DeterministicRunPolicy     policy = run.getPolicy();
            policy.setFreezeEnvironmentTime( gv_environmentAnimate == 0 );
            run.setPolicy( policy );
        }

        /** @brief `gv_fixedFrameDelta` 의 지금 값을 정책에 옮깁니다. 나노초 범위를 넘는 값은 오류로 알리고 정책을 그대로 둡니다. */
        static void applyFixedFrameDelta()
        {
            // 명령줄 · 콘솔 값이라 경계 변환을 쓴다. `fromSeconds` 는 범위를 보지 않아 1e30 초가 int64 로 넘치는 미정의 변환이 된다.
            Duration delta;
            if ( Duration::fromKeyUnit( static_cast<float32>( gv_fixedFrameDelta ), constant::time::kNanosecondsPerSecond, delta ) == false )
            {
                SW_LOG_ERROR_ID( "DeterministicRunSwitchSubsystem.DeltaOutOfRange", "고정 프레임 시간 '%#' 초가 범위를 넘어 정책을 바꾸지 않았습니다", static_cast<float32>( gv_fixedFrameDelta ) );
                return;
            }
            DeterministicRunSubsystem& run    = engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>();
            DeterministicRunPolicy     policy = run.getPolicy();
            policy.setFixedFrameDelta( delta );
            run.setPolicy( policy );
        }

        static void onEnvironmentAnimateChanged( GlobalVariableInfo* /*pVariable*/ ) { applyEnvironmentFreeze(); }
        static void onFixedFrameDeltaChanged( GlobalVariableInfo* /*pVariable*/ ) { applyFixedFrameDelta(); }

        /** @brief @p variable 의 등록 항목을 찾습니다. 등록이 없으면 @p pName 으로 오류를 남기고 nullptr 입니다. */
        template <typename TStorage>
        [[nodiscard]] static GlobalVariableInfo* findSwitchVariable( const TStorage& variable, const utf8* pName )
        {
            GlobalVariableInfo* const pVariable = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariableOf( variable );
            if ( pVariable == nullptr )
                SW_LOG_ERROR_ID( "DeterministicRunSwitchSubsystem.VariableMissing", "결정적 실행 스위치 '%#' 의 등록이 없다", pName );
            return pVariable;
        }

    private:
        unique_ptr<FrameBarrierClient> _barrier; ///< 정책에 건 장벽(없으면 nullptr)
    };

    // 기동 단계. 서비스 단계 초기화 중에는 엔진 서비스(GlobalVariableManager 조회)가 아직 묶이지 않았다(--test 가 시작 중 멈췄다).
    SW_ENGINE_SUBSYSTEM( DeterministicRunSwitchSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
