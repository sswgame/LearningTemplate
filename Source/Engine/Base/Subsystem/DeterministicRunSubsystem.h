/**
 * @file DeterministicRunSubsystem.h
 * @brief 결정적 실행 정책 — 시간 · 디스크 · 스레드 도착 순서에 달린 런타임 동작을 프레임에 묶을지 정하는 한 묶음입니다. 런타임은 이 정책만 읽습니다.
 * @details 채우는 쪽은 개발 장치다: 자동화 시나리오 세션(`Automation/Runner` — 배포 구성에 없다)이 에셋 도착 · 클립 대기를 켜고, 개발 스위치
 *          (`Dev/Tools/Diagnostics/DeterministicRunSwitchSubsystem.cpp` 의 `-gv_environmentAnimate=0`)가 환경 시간을 멈춘다. 배포본에는 채우는 쪽이 없어 늘 기본값(모두 꺼짐)이다.
 *          예전에는 런타임 파일마다 테스트용 전역 변수를 직접 읽었고,
 *          시나리오 세션이 그 이름을 문자열로 넣었다. 언리얼 자동화의 `FlushAsyncLoading` · `FApp::UseFixedTimeStep`(엔진 전역 한 자리를 테스트 틀이 켠다),
 *          유니티 테스트 프레임워크가 `Time.captureDeltaTime` 으로 시간을 묶는 자리와 같다. 칸을 늘릴 때는 이 구조체에 private 칸 하나와 setter, 읽는 주인(friend)을 더한다.
 *          정책은 엔진 서비스 범위의 서브시스템이 든다(예전 함수 정적은 엔진을 다시 세워도 앞 실행의 정책이 남았다). 프레임 고정 시간(`_fixedFrameDelta`)도 여기 있다 —
 *          자동화 실행기 · 시나리오 재생기가 직접 넣고(예전에는 `gv_fixedFrameDelta` 를 이름으로 찾아 넣었다), App 은 읽기만 한다. 사람이 주는 `-gv_fixedFrameDelta` 는
 *          같은 개발 스위치(`DeterministicRunSwitchSubsystem`)가 기동 때 옮긴다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Frame/IFrameBarrier.h"

namespace sw
{
    /**
     * @struct DeterministicRunPolicy
     * @brief 결정적 실행의 칸들입니다. 기본(생성자)은 모두 꺼짐 — 배포본과 평소 실행의 동작입니다.
     * @details 채우는 쪽은 setter 를 부르고, 읽는 쪽은 그때마다 `DeterministicRunUtil::getRunPolicy()` 의 getter 를 부른다(사본을 두면 프레임 사이에 바뀐 정책을 놓친다).
     *          게임 · 네트워크 시한의 시계는 `getClock` 이다.
     */
    struct SW_API DeterministicRunPolicy
    {
        DeterministicRunPolicy();

        /** @brief 걸린 비동기 일(에셋 로드 · IO · 업로드 · 셀 읽기 · 굽기 · PSO)을 이번 프레임 경계에서 기다려 끝내야 하면 true 입니다(언리얼 자동화의 `FlushAsyncLoading`). 프레임 장벽이 있으면 늘 true 다 — 시뮬레이션 시각이 벽시계보다 빨라, 기다리지 않으면 로드 하나 사이에 몇십 초가 지난다. */
        [[nodiscard]] bool shouldFinishAssetJobsEachFrame() const noexcept { return _bFinishAssetJobsEachFrame == SW_TRUE || _pFrameBarrier != nullptr; }
        /** @brief 애니메이터가 시작 때 읽는 클립을 `onBeginPlay` 에서 기다려야 하면 true 입니다. 프레임 장벽이 있으면 늘 true 다(같은 까닭). */
        [[nodiscard]] bool shouldWaitForAnimationClips() const noexcept { return _bWaitForAnimationClips == SW_TRUE || _pFrameBarrier != nullptr; }
        /** @brief 바람 · 파도 시간을 0 에 멈춰야 하면 true 입니다. */
        [[nodiscard]] bool shouldFreezeEnvironmentTime() const noexcept { return _bFreezeEnvironmentTime == SW_TRUE; }
        /** @brief 로딩 화면의 최소 표시 시간을 건너뛰고 로드가 끝나면 바로 닫아야 하면 true 입니다. */
        [[nodiscard]] bool shouldSkipLoadingScreenMinimum() const noexcept { return _bSkipLoadingScreenMinimum == SW_TRUE; }
        /** @brief 프레임마다 흘릴 고정 시간입니다. 0 이면 벽시계입니다(언리얼 `FApp::GetFixedDeltaTime`). 프레임 장벽이 있으면 0 이 아니다 — 벽시계로 흐르는 참가자는 시각을 맞출 수 없다. */
        [[nodiscard]] Duration getFixedFrameDelta() const noexcept
        {
            if ( _pFrameBarrier != nullptr && _fixedFrameDelta <= Duration::zero() )
                return Duration::fromSeconds( constant::time::kDefaultFixedStepSeconds );
            return _fixedFrameDelta;
        }
        /** @brief 여러 프로세스가 프레임을 맞추는 장벽입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] IFrameBarrier* getFrameBarrier() const noexcept { return _pFrameBarrier; }
        /** @brief 게임 · 네트워크 시한이 읽는 시계입니다. 빌려준 시계는 정책을 되돌릴 때까지 살아야 합니다. */
        [[nodiscard]] const IClock& getClock() const noexcept { return _pClock != nullptr ? *_pClock : static_cast<const IClock&>( _systemClock ); }
        /** @brief 게임 · 서버 규칙이 읽는 유닉스 시각입니다. 고정 걸음 시계로 도는 동안은 그 시계와 같은 박자로 흐르고, 아니면 벽시계입니다. */
        [[nodiscard]] UnixMilliseconds nowUnixMilliseconds() const noexcept;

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
        /** @brief 프레임 장벽을 겁니다(빌려 쓴다, nullptr 은 뗀다). 장벽은 정책에서 뗄 때까지 살아야 합니다. */
        void setFrameBarrier( IFrameBarrier* pBarrier ) { _pFrameBarrier = pBarrier; }
        /** @brief 게임 시한이 읽을 시계를 빌려줍니다(테스트 · 자동화의 `ManualClock`). 시계는 정책을 되돌릴 때까지 살아야 합니다. 유닉스 시각은 벽시계다. */
        void setClock( const IClock& clock )
        {
            _pClock = &clock;
            _unixStart.reset();
        }

        /** @brief 칸 모두의 해시입니다. 테스트 사이에 정책이 새지 않았는지 보는 진단(`TestCaseStateSnapshot`)이 씁니다. */
        [[nodiscard]] uint64 makeHash() const;

    private:
        friend class DeterministicRunSubsystem; ///< 엔진 시계(`startFixedStepClock` · `advanceFrameClock`)

        uint8                               _bFinishAssetJobsEachFrame : 1;
        uint8                               _bWaitForAnimationClips    : 1;
        uint8                               _bFreezeEnvironmentTime    : 1;
        uint8                               _bSkipLoadingScreenMinimum : 1;
        Duration                            _fixedFrameDelta;
        build::PresentInDev<IFrameBarrier*> _pFrameBarrier; ///< 거는 쪽은 개발 도구뿐이라 배포는 컴파일 때 nullptr 이다
        /// 시계를 빌려주지 않은 정책이 내주는 운영 시계(상태가 없다). 빌리는 쪽은 정책의 주인(엔진 서브시스템)만큼 산다
        SystemMonotonicClock _systemClock;
        /// 게임 · 키트의 시한(준비 · 재연결 · 턴 릴레이)이 읽는 시계. nullptr 은 운영 시계(`_systemClock`)이고 기본값이다
        /// (게임 코드는 OS 시계 헤더를 볼 수 없다 — TargetLayers.toml 가드). 언리얼 `FApp::GetCurrentTime` 이 고정 스텝(`FApp::UseFixedTimeStep`)과 한 자리에 있는 것과 같다.
        const IClock*              _pClock;
        MonotonicNanoseconds       _clockStart; ///< 고정 걸음 시계가 `_unixStart` 이던 시각
        optional<UnixMilliseconds> _unixStart;  ///< 고정 걸음 시계로 바꾼 때의 유닉스 시각. 없으면 유닉스 시각은 벽시계다
    };

    /** @brief 지금 걸린 결정적 실행 정책을 읽습니다. */
    struct DeterministicRunUtil
    {
        /** @brief 지금 엔진의 결정적 실행 정책입니다. 엔진 서비스가 묶이지 않은 테스트 · 도구는 기본값(모두 꺼짐)을 읽습니다. */
        [[nodiscard]] SW_API static const DeterministicRunPolicy& getRunPolicy() noexcept;
        /**
         * @brief 만료 · 기간 · 하루 갱신을 재는 유닉스 시각입니다(`DeterministicRunPolicy::nowUnixMilliseconds`).
         * @details 게임 · 서버 규칙은 벽시계(`WallClock`)를 직접 읽지 않는다 — 배속 실행에서 프레임은 앞서 가는데 만료만 실제 속도로 끝난다. 언리얼이 `FDateTime::UtcNow` 대신 서버 시각을 한 자리에서 주는 것과 같다.
         */
        [[nodiscard]] SW_API static UnixMilliseconds nowUnixMilliseconds() noexcept;
        /** @brief 오래 빌려 둘 엔진 시계입니다. 읽을 때마다 지금 정책의 시계(`getClock`)를 따르고 프로세스 내내 산다. 정책의 시계를 직접 빌리면 정책이 시계를 바꾼 뒤에도 앞 시계를 읽는다. */
        [[nodiscard]] SW_API static const IClock& getRunClock() noexcept;
    };

    /**
     * @class DeterministicRunSubsystem
     * @brief 결정적 실행 정책을 드는 엔진 서비스 서브시스템입니다(`engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>()`). 정책은 게임 스레드에서 프레임 사이에 바꾸고, 어느 스레드에서나 읽습니다(칸 하나를 읽을 뿐이다).
     */
    class SW_API DeterministicRunSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "DeterministicRunSubsystem", MemoryTag::EngineMisc );

        DeterministicRunSubsystem();

        /** @brief 지금 정책입니다. 아무도 채우지 않았으면(배포본) 기본값입니다. */
        [[nodiscard]] const DeterministicRunPolicy& getPolicy() const { return _policy; }
        /** @brief 정책을 통째로 바꿉니다. 한 칸만 바꾸는 쪽은 `getPolicy` 의 사본을 고쳐 넘긴다. 게임 스레드에서만 부릅니다. */
        void setPolicy( const DeterministicRunPolicy& policy ) { _policy = policy; }
        /** @brief 게임 시한이 읽는 시계입니다(`DeterministicRunPolicy::getClock`). 빌려준 시계는 정책을 되돌릴 때까지 살아야 합니다. */
        [[nodiscard]] const IClock& getClock() const { return _policy.getClock(); }
        /**
         * @brief 엔진 시계를 이 서브시스템의 수동 시계로 바꿉니다. 단조 시각은 지금 시계에서 잇고, 유닉스 시각은 @p unixStart 에서 시작해 같은 박자로 흐릅니다.
         * @details 프레임 장벽에 붙은 프로세스는 조정자가 준 시각으로 부른다 — 모두 같은 시각에서 같은 걸음으로 흘러 토큰 만료 · 예약 기한이 프로세스마다 갈리지 않는다. 혼자 도는 실행은 `advanceFrameClock` 이 지금 벽시계로 부른다.
         */
        void startFixedStepClock( UnixMilliseconds unixStart );
        /**
         * @brief 프레임 시작에 한 번 부릅니다(App · 장벽이 있는 서버). 고정 프레임 시간(`getFixedFrameDelta`)이 있으면 엔진 시계를 이 서브시스템의 수동 시계로 두고 그 시간만큼 밉니다.
         * @details 프레임 시계(`FrameClock::advance`)와 같은 박자라 게임 시한이 벽시계가 아니라 프레임 수로 끝난다. 고정 시간이 0 이 되면 운영 시계로 돌아간다.
         *          테스트가 다른 시계를 빌려줬으면 그대로 둔다. 채우는 쪽(자동화 실행기 · 재생기 · 개발 스위치)마다 시계를 두지 않고 고정 시간을 읽는 이 한 곳이 민다.
         *          프레임 장벽이 있으면 끝낸 프레임을 알리고, 다른 참가자가 그 시각을 끝낼 때까지 false 를 반환한다(잠깐 잠든 뒤). false 면 이번에는 프레임을 돌지 않고 다시 부른다.
         */
        [[nodiscard]] bool advanceFrameClock();

    private:
        DeterministicRunPolicy _policy;
        ManualClock            _fixedStepClock;     ///< 고정 프레임 시간으로 도는 동안의 엔진 시계
        Duration               _pendingDelta;       ///< 지난 장벽 보고 뒤 흘린 시뮬레이션 시간
        uint8                  _bFrameReported : 1; ///< 보고하고 해제를 기다리는 중

        SW_SUBSYSTEM_SLOT( DeterministicRunSubsystem, Required, GameVisible );
    };
} // namespace sw
