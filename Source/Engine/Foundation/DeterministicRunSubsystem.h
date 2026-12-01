/**
 * @file Engine/Foundation/DeterministicRunSubsystem.h
 * @brief 결정적 실행 정책 — 시간 · 디스크 · 스레드 도착 순서에 달린 런타임 동작을 프레임에 묶을지 정하는 한 묶음입니다. 런타임은 이 정책만 읽습니다.
 * @details 채우는 쪽은 개발 장치다: 자동화 시나리오 세션(`Automation/Runner` — 배포 구성에 없다)이 에셋 도착 · 클립 대기를 켜고, 개발 스위치
 *          (`DevTools/Diagnostics/EnvironmentFreezeSubsystem.cpp` 의 `-gv_environmentAnimate=0`)가 환경 시간을 멈춘다. 배포본에는 채우는 쪽이 없어 늘 기본값(모두 꺼짐)이다.
 *          예전에는 런타임 파일마다 테스트용 전역 변수(`gv_finishAssetWorkEachFrame` · `gv_animationWaitForClips` · `gv_environmentAnimate`)를 직접 읽었고,
 *          시나리오 세션이 그 이름을 문자열로 넣었다. 언리얼 자동화의 `FlushAsyncLoading` · `FApp::UseFixedTimeStep`(엔진 전역 한 자리를 테스트 틀이 켠다),
 *          유니티 테스트 프레임워크가 `Time.captureDeltaTime` 으로 시간을 묶는 자리와 같다. 칸을 늘릴 때는 이 구조체에 private 칸 하나와 setter, 읽는 주인(friend)을 더한다.
 *          정책은 엔진 서비스 범위의 서브시스템이 든다(예전 함수 정적은 엔진을 다시 세워도 앞 실행의 정책이 남았다). 프레임 고정 시간(`_fixedFrameDelta`)도 여기 있다 —
 *          자동화 실행기 · 시나리오 재생기가 직접 넣고(예전에는 `gv_fixedFrameDelta` 를 이름으로 찾아 넣었다), App 은 읽기만 한다. 사람이 주는 `-gv_fixedFrameDelta` 는
 *          개발 스위치(`DevTools/Diagnostics/FixedFrameDeltaSubsystem.cpp`)가 기동 때 옮긴다.
 */
#pragma once
#include "Core/Foundation/Duration.h"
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
     * @details 칸은 모두 private 이다. 채우는 쪽은 setter 를 부르고, 읽기는 그 뜻의 주인(friend)만 한다. 읽는 곳마다 칸을 직접 읽거나 다른 구조체에
     *          사본을 두면 같은 뜻을 두 곳이 따로 판단한다. 칸 뜻과 주인:
     *          - 에셋 일 끝내기: `FrameJobCompletion`(예산 · 상한 · 기다림)
     *          - 클립 기다림: `SkeletalAnimatorComponent::onBeginPlay`
     *          - 환경 시간 멈춤: `SceneEnvironmentSubsystem::isEnvironmentTimeFrozen`(바람 · 파도)
     *          - 로딩 화면 최소 시간 건너뛰기: `LoadingScreenMinimumTime`(GameFramework 의 `LoadingScreenSubsystem` 이 부른다. friend 는 Engine 안 형식만 둔다)
     *          - 프레임 고정 시간 · 벽시계 상한: `FrameTimeMode`(App · 렌더러 · 페이서 · 자동화)
     *          - 게임 시한의 시계: `DeterministicRunSubsystem::getClock`
     */
    struct SW_API DeterministicRunPolicy
    {
        DeterministicRunPolicy();

        /** @brief 프레임 경계마다 걸린 에셋 로드 · IO · 업로드 · PSO · 컴포넌트 등록을 끝낼지 정합니다(도착이 벽시계 · 워커 순서에 달리지 않게). */
        void setFinishAssetJobsEachFrame( const bool bFinish ) { _bFinishAssetJobsEachFrame = bFinish ? SW_TRUE : SW_FALSE; }
        /** @brief 애니메이터가 시작 때 비동기로 읽는 클립을 `onBeginPlay` 에서 기다릴지 정합니다(첫 포즈가 디스크 지연에 달리지 않게). */
        void setWaitForAnimationClips( const bool bWait ) { _bWaitForAnimationClips = bWait ? SW_TRUE : SW_FALSE; }
        /** @brief 바람 · 파도 시간을 0 에 멈출지 정합니다(백엔드끼리 사진 비교 · 결정적 측정). */
        void setFreezeEnvironmentTime( const bool bFreeze ) { _bFreezeEnvironmentTime = bFreeze ? SW_TRUE : SW_FALSE; }
        /** @brief 로딩 화면의 최소 표시 시간을 건너뛸지 정합니다. 로드가 끝나면 바로 닫는다(그동안 게임 시간은 멈춰 있어 결과는 같고 시나리오 시간만 준다). */
        void setSkipLoadingScreenMinimum( const bool bSkip ) { _bSkipLoadingScreenMinimum = bSkip ? SW_TRUE : SW_FALSE; }
        /** @brief 0 보다 크면 프레임마다 벽시계 대신 이 시간을 흘립니다(시나리오 · 픽셀 비교 · 재현). 0 이하면 벽시계이고, 배포본은 늘 0 입니다. */
        void setFixedFrameDelta( const Duration delta ) { _fixedFrameDelta = delta > Duration::zero() ? delta : Duration::zero(); }
        /** @brief 0 보다 크면 벽시계로 흐르되 초당 이 프레임을 넘지 않습니다(`realTime` 시나리오에서 시한의 프레임 환산이 초와 맞게). 이때 고정 시간은 0 이다. */
        void setRealTimeFrameRate( const int32 framesPerSecond ) { _realTimeFrameRate = framesPerSecond > 0 ? framesPerSecond : 0; }
        /** @brief 게임 시한이 읽을 시계를 빌려줍니다(테스트 · 자동화의 `ManualClock`). 시계는 정책을 되돌릴 때까지 살아야 합니다. */
        void setClock( const IClock& clock ) { _pClock = &clock; }

        /** @brief 칸 모두의 해시입니다. 테스트 사이에 정책이 새지 않았는지 보는 진단(`TestCaseStateSnapshot`)이 씁니다. */
        [[nodiscard]] uint64 makeHash() const;

    private:
        friend class FrameJobCompletion;
        friend class FrameTimeMode;
        friend class SkeletalAnimatorComponent;
        friend class SceneEnvironmentSubsystem;
        friend class LoadingScreenMinimumTime;
        friend class DeterministicRunSubsystem; ///< 엔진 시계(`getClock` · `advanceFrameClock`)

        uint8    _bFinishAssetJobsEachFrame : 1;
        uint8    _bWaitForAnimationClips    : 1;
        uint8    _bFreezeEnvironmentTime    : 1;
        uint8    _bSkipLoadingScreenMinimum : 1;
        int32    _realTimeFrameRate;
        Duration _fixedFrameDelta;
        /// 게임 · 키트의 시한(준비 · 재연결 · 턴 릴레이)이 읽는 시계. 널이 아니다. 기본은 운영 시계(`SystemMonotonicClock::get()`)
        /// (게임 코드는 OS 시계 헤더를 볼 수 없다 — TargetLayers.toml 가드). 언리얼 `FApp::GetCurrentTime` 이 고정 스텝(`FApp::UseFixedTimeStep`)과 한 자리에 있는 것과 같다.
        const IClock* _pClock;
    };

    /**
     * @class LoadingScreenMinimumTime
     * @brief 로딩 화면의 최소 표시 시간을 지킬지입니다. 결정적 실행이면 건너뛴다(`FrameJobCompletion` 과 같은 꼴).
     * @details 읽는 곳은 GameFramework 의 로딩 화면이다. 위 층 형식을 정책의 friend 로 두지 않으려고 Engine 에 이 형식을 둔다.
     *          엔진 서비스가 묶이지 않은 테스트 · 도구는 최소 시간을 지킨다.
     */
    class SW_API LoadingScreenMinimumTime
    {
    public:
        /** @brief 최소 시간을 지킵니다(배포본 · 평소 실행). */
        constexpr LoadingScreenMinimumTime() noexcept
            : _bSkip{ SW_FALSE }
        {
        }

        /** @brief 지금 엔진의 결정적 실행 정책을 읽습니다. 엔진 서비스가 묶이지 않았으면 최소 시간을 지킵니다. */
        [[nodiscard]] static LoadingScreenMinimumTime current() noexcept;
        /** @brief @p policy 사본을 읽습니다. */
        [[nodiscard]] static LoadingScreenMinimumTime fromPolicy( const DeterministicRunPolicy& policy ) noexcept;

        /** @brief 최소 표시 시간을 건너뛰고 로드가 끝나면 바로 닫아야 하면 true 입니다. */
        [[nodiscard]] bool shouldSkip() const noexcept { return _bSkip == SW_TRUE; }

    private:
        uint8 _bSkip : 1;
    };

    /**
     * @class FrameTimeMode
     * @brief 프레임 시간이 흐르는 방식입니다. 고정 시간(`getFixedFrameDelta` > 0), 상한 있는 벽시계(`getRealTimeFrameRate` > 0), 그냥 벽시계(둘 다 0) 중 하나다.
     * @details App 프레임 시계 · 렌더러 시계 · 페이서 상한 · 자동화 실행기가 모두 이 형식으로 정책을 읽는다(`FrameJobCompletion` 과 같은 꼴).
     *          언리얼 `FApp::UseFixedTimeStep` · `FApp::GetFixedDeltaTime` 자리다. 엔진 서비스가 묶이지 않은 테스트 · 도구는 벽시계다.
     */
    class SW_API FrameTimeMode
    {
    public:
        /** @brief 벽시계입니다(배포본 · 평소 실행). */
        constexpr FrameTimeMode() noexcept
            : _fixedFrameDelta{}
            , _realTimeFrameRate{ 0 }
        {
        }

        /** @brief 지금 엔진의 결정적 실행 정책을 읽습니다. 엔진 서비스가 묶이지 않았으면 벽시계입니다. */
        [[nodiscard]] static FrameTimeMode current() noexcept;
        /** @brief @p policy 사본을 읽습니다. */
        [[nodiscard]] static FrameTimeMode fromPolicy( const DeterministicRunPolicy& policy ) noexcept;

        /** @brief 프레임마다 흘릴 고정 시간입니다. 0 이면 벽시계입니다. */
        [[nodiscard]] Duration getFixedFrameDelta() const noexcept { return _fixedFrameDelta; }
        /** @brief 벽시계 실행의 초당 프레임 상한입니다. 0 이면 상한이 없습니다. */
        [[nodiscard]] int32 getRealTimeFrameRate() const noexcept { return _realTimeFrameRate; }

    private:
        Duration _fixedFrameDelta;
        int32    _realTimeFrameRate;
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
