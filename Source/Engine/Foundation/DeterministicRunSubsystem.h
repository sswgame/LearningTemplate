/**
 * @file Engine/Foundation/DeterministicRunSubsystem.h
 * @brief 결정적 실행 정책 — 시간 · 디스크 · 스레드 도착 순서에 달린 런타임 동작을 프레임에 묶을지 정하는 한 묶음입니다. 런타임은 이 정책만 읽습니다.
 * @details 채우는 쪽은 개발 장치다: 자동화 시나리오 세션(`Automation/Runner` — 배포 구성에 없다)이 에셋 도착 · 클립 대기를 켜고, 개발 스위치
 *          (`DevTools/Diagnostics/EnvironmentFreezeSubsystem.cpp` 의 `-gv_environmentAnimate=0`)가 환경 시간을 멈춘다. 배포본에는 채우는 쪽이 없어 늘 기본값(모두 꺼짐)이다.
 *          예전에는 런타임 파일마다 테스트용 전역 변수(`gv_finishAssetWorkEachFrame` · `gv_animationWaitForClips` · `gv_environmentAnimate`)를 직접 읽었고,
 *          시나리오 세션이 그 이름을 문자열로 넣었다. 언리얼 자동화의 `FlushAsyncLoading` · `FApp::UseFixedTimeStep`(엔진 전역 한 자리를 테스트 틀이 켠다),
 *          유니티 테스트 프레임워크가 `Time.captureDeltaTime` 으로 시간을 묶는 자리와 같다 — 칸을 늘릴 때는 이 구조체에 한 칸을 더한다(변수마다 setter 를 두지 않는다).
 *          정책은 엔진 서비스 범위의 서브시스템이 든다(예전 함수 정적은 엔진을 다시 세워도 앞 실행의 정책이 남았다). 프레임 고정 시간(`_fixedFrameDelta`)도 여기 있다 —
 *          자동화 실행기 · 시나리오 재생기가 직접 넣고(예전에는 `gv_fixedFrameDelta` 를 이름으로 찾아 넣었다), App 은 읽기만 한다. 사람이 주는 `-gv_fixedFrameDelta` 는
 *          개발 스위치(`DevTools/Diagnostics/FixedFrameDeltaSubsystem.cpp`)가 기동 때 옮긴다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/IClock.h"

namespace sw
{
    /**
     * @struct DeterministicRunPolicy
     * @brief 결정적 실행의 칸들입니다. 기본(생성자)은 모두 꺼짐 — 배포본과 평소 실행의 동작입니다.
     */
    struct SW_API DeterministicRunPolicy
    {
        uint8   _bFinishAssetJobsEachFrame : 1; ///< 프레임 경계마다 걸린 에셋 로드 · IO · 업로드 · PSO · 컴포넌트 등록을 끝낸다(도착이 벽시계 · 워커 순서에 달리지 않게)
        uint8   _bWaitForAnimationClips    : 1; ///< 애니메이터가 시작 때 비동기로 읽는 클립을 `onBeginPlay` 에서 기다린다(첫 포즈가 디스크 지연에 달리지 않게)
        uint8   _bFreezeEnvironmentTime    : 1; ///< 바람 · 파도 시간을 0 에 멈춘다(백엔드끼리 사진 비교 · 결정적 측정)
        uint8   _bSkipLoadingScreenMinimum : 1; ///< 로딩 화면의 최소 표시 시간을 건너뛴다(로드가 끝나면 바로 닫는다 — 그동안 게임 시간은 멈춰 있어 결과가 같다, 시나리오 시간만 준다)
        int32   _realTimeFrameRate;             ///< 0 보다 크면 벽시계로 흐르되 초당 이 프레임을 넘지 않는다(`realTime` 시나리오 — 시한의 프레임 환산이 초와 맞는다). 이때 `_fixedFrameDelta` 는 0 이다
        float32 _fixedFrameDelta;               ///< 0 보다 크면 프레임마다 벽시계 대신 이 시간(초)을 흘린다(시나리오 · 픽셀 비교 · 재현). 0 이면 벽시계 — 배포본은 늘 0
        /// 게임 · 키트의 시한(준비 · 재연결 · 턴 릴레이)이 읽는 시계. 널이 아니다. 기본은 운영 시계(`SystemMonotonicClock::get()`), 테스트 · 자동화는 `ManualClock` 을 빌려준다
        /// (게임 코드는 OS 시계 헤더를 볼 수 없다 — TargetLayers.toml 가드). 언리얼 `FApp::GetCurrentTime` 이 고정 스텝(`FApp::UseFixedTimeStep`)과 한 자리에 있는 것과 같다.
        const IClock* _pClock;

        DeterministicRunPolicy();

        /** @brief 게임 시한이 읽을 시계를 빌려줍니다. 시계는 정책을 되돌릴 때까지 살아야 합니다. */
        void setClock( const IClock& clock ) { _pClock = &clock; }
    };

    /**
     * @class DeterministicRunSubsystem
     * @brief 결정적 실행 정책을 드는 엔진 서비스 서브시스템입니다(`engine::getSubsystem<DeterministicRunSubsystem>()`). 정책은 게임 스레드에서 프레임 사이에 바꾸고, 어느 스레드에서나 읽습니다(칸 하나를 읽을 뿐이다).
     */
    class SW_API DeterministicRunSubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "DeterministicRunSubsystem";

        DeterministicRunSubsystem();

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /** @brief 지금 정책입니다. 아무도 채우지 않았으면(배포본) 기본값입니다. */
        [[nodiscard]] const DeterministicRunPolicy& getPolicy() const { return _policy; }
        /** @brief 정책을 통째로 바꿉니다. 한 칸만 바꾸는 쪽은 `getPolicy` 의 사본을 고쳐 넘긴다. 게임 스레드에서만 부릅니다. */
        void setPolicy( const DeterministicRunPolicy& policy ) { _policy = policy; }
        /** @brief 게임 시한이 읽는 시계입니다(`DeterministicRunPolicy::_pClock`). 빌려준 시계는 정책을 되돌릴 때까지 살아야 합니다. */
        [[nodiscard]] const IClock& getClock() const { return *_policy._pClock; }
        /**
         * @brief 프레임 시작에 한 번 부릅니다(App). 고정 프레임 시간(`_fixedFrameDelta`)이 있으면 엔진 시계를 이 서브시스템의 수동 시계로 두고 그 시간만큼 밉니다.
         * @details 프레임 시계(`FrameClock::advance`)와 같은 박자라 게임 시한이 벽시계가 아니라 프레임 수로 끝난다. 고정 시간이 0 이 되면 운영 시계로 돌아간다.
         *          테스트가 다른 시계를 빌려줬으면 그대로 둔다. 채우는 쪽(자동화 실행기 · 재생기 · 개발 스위치)마다 시계를 두지 않고 고정 시간을 읽는 이 한 곳이 민다.
         */
        void advanceFrameClock();

    private:
        DeterministicRunPolicy _policy;
        ManualClock            _fixedStepClock; ///< 고정 프레임 시간으로 도는 동안의 엔진 시계

        SW_SUBSYSTEM_SLOT( DeterministicRunSubsystem, Required );
    };
} // namespace sw
