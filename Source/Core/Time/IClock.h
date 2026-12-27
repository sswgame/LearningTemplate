/**
 * @file IClock.h
 * @brief 시각을 직접 읽지 않고 받아 쓰는 객체가 받는 시계 계약(`IClock`)과 두 구현 — 운영(`SystemMonotonicClock`)과 수동(`ManualClock`)입니다.
 * @details 매 틱 `now` 인자를 받는 서비스는 이 계약이 필요 없다. 이것은 틱 밖에서도 시각을 읽는 객체(임시 저장소의 만료 · 요청 시한 ·
 *          다시 연결 백오프, I/O 스레드)가 받는다. 운영은 `SystemMonotonicClock`, 테스트는 `ManualClock` 을 주고 손으로 민다 — 실제로 잠들지 않는다.
 *          "0 이면 실제 시계" 같은 폴백은 두지 않는다. 시계는 생성자에서 참조로 받으므로 없을 수 없다.
 *          언리얼 `FApp::GetCurrentTime` + 자동화 테스트의 고정 시각, 유니티 `Time` + 테스트 프레임워크의 시간 고정과 같은 갈래다.
 */
#pragma once
// 게임 코드(GameFramework · 키트 · 게임)가 모두 이 헤더를 본다. OS 시계(`MonotonicClock.h`)를 include 하지 않아야 가드(TargetLayers.toml)가 게임 층에서 그 헤더를 막는다.
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class IClock
     * @brief 단조 시각(나노초)을 주는 시계입니다. 기준점은 구현마다 다르므로 두 시각의 차이나 같은 시계로 만든 만료 시각과의 비교로만 씁니다.
     */
    class IClock
    {
    public:
        IClock()          = default;
        virtual ~IClock() = default;

        IClock( const IClock& )            = default;
        IClock& operator=( const IClock& ) = default;

        /** @brief 지금 시각입니다. 여러 스레드에서 같이 불러도 됩니다. 두 시각의 차이는 `Duration` 이다. */
        virtual MonotonicNanoseconds now() const noexcept = 0;

        /** @brief 지금 시각(밀리초)입니다. 단조 시각 형식이라 유닉스 시각을 받는 자리(`UnixMilliseconds`)에 넣으면 컴파일이 안 됩니다. */
        MonotonicMilliseconds nowMilliseconds() const noexcept { return MonotonicMilliseconds{ now().count() / constant::time::kNanosecondsPerMillisecond }; }
    };

    /** @brief 운영 시계입니다. 실제 단조 시계(`MonotonicClock`)를 읽습니다. 상태가 없어 어디서 만들어도 같은 시각을 줍니다 — 시각만 읽는 자리는 `MonotonicClock::now()`, 그 헤더를 볼 수 없는 게임 코드는 `SystemMonotonicClock{}.now()` 다. 정의는 MonotonicClock.cpp 에 둔다(가상 호출이라 인라인 이득이 없다). */
    class SW_API SystemMonotonicClock final : public IClock
    {
    public:
        MonotonicNanoseconds now() const noexcept override;

        /**
         * @brief 이 스레드를 실제 시간으로 @p duration 만큼 재웁니다(`MonotonicClock::sleepUntil`). 실제 스레드 · 소켓을 기다리는 폴링 루프가 쓴다.
         * @details 게임 코드는 OS 시계 헤더를 볼 수 없어 이 이름으로 잔다. `ThreadUtil::sleep`(`std::this_thread::sleep_for`)는 Windows 에서 타이머 해상도(15.6 ms)에 걸려 1 ms 폴링이 느려진다.
         */
        static void sleep( Duration duration ) noexcept;
    };

    /** @brief 손으로 미는 시계입니다(테스트 · 가짜 시각으로 도는 서버). 미는 쪽과 읽는 쪽이 다른 스레드여도 됩니다. */
    class ManualClock final : public IClock
    {
    public:
        /** @param start 처음 시각입니다. 단조 시각 형식이라 유닉스 시각(`UnixMilliseconds`)을 넣으면 컴파일이 안 됩니다. */
        explicit ManualClock( MonotonicMilliseconds start ) noexcept
            : _nowNanoseconds{ start.count() * constant::time::kNanosecondsPerMillisecond }
        {
        }

        MonotonicNanoseconds now() const noexcept override { return MonotonicNanoseconds{ _nowNanoseconds.load() }; }

        /** @brief 시각을 @p now 로 옮깁니다. 테스트가 가짜 경과 시간을 정할 때 씁니다. */
        void setMilliseconds( MonotonicMilliseconds now ) noexcept { _nowNanoseconds.store( now.count() * constant::time::kNanosecondsPerMillisecond ); }
        /** @brief 시각을 @p delta 만큼 앞으로 밉니다. */
        void advance( Duration delta ) noexcept { (void)_nowNanoseconds.fetch_add( delta.toNanoseconds() ); }

    private:
        atomic<int64> _nowNanoseconds;
    };

    /**
     * @class ClockReference
     * @brief 시각을 읽을 시계 하나입니다 — 빌린 시계(`IClock&`, 이 값보다 오래 살아야 한다)이거나 실제 단조 시계(`realTime`)입니다.
     * @details 실제 시계는 상태가 없어 빌릴 객체가 필요 없다. 시계를 드는 형식이 이것을 값으로 들면 운영 시계 객체를 어딘가에 살려 둘 일도, 그것을 찾는 전역도 없다.
     *          비어 있을 수 없다 — 실제 시계는 `realTime` 으로 이름 지어 고른다.
     */
    class ClockReference
    {
    public:
        /** @brief 실제 단조 시계입니다. 실제 스레드 · 장치 · 소켓을 기다리는 시한이 쓴다. */
        static ClockReference realTime() noexcept { return ClockReference{}; }

        /** @brief @p clock 을 빌립니다. 시계를 받는 자리에 `IClock` 을 그대로 넘기게 변환 생성자다. */
        ClockReference( const IClock& clock ) noexcept // NOLINT(misc-explicit-constructor): 시계를 받는 자리에 `IClock` 을 그대로 넘긴다(위 주석)
            : _pClock{ &clock }
        {
        }
        /** @brief 임시 시계는 빌릴 수 없습니다(문장이 끝나면 사라진다). 실제 시계는 `realTime` 이다. */
        ClockReference( const IClock&& clock ) = delete;

        MonotonicNanoseconds now() const noexcept { return _pClock != nullptr ? _pClock->now() : SystemMonotonicClock{}.now(); }

    private:
        ClockReference() noexcept
            : _pClock{ nullptr }
        {
        }

    private:
        const IClock* _pClock; ///< 빌린 시계. nullptr 은 실제 단조 시계(`realTime`)다
    };

    /**
     * @class Deadline
     * @brief "이 시각까지" 기다리는 루프의 기한입니다. 기다림은 횟수가 아니라 시간으로 묶는다(느린 머신에서 횟수 상한은 정상을 실패로 만든다).
     * @details 만들 때 받은 시계로 잰다. 실제 스레드 · 장치를 기다리면 `ClockReference::realTime()`, 게임 시한은 엔진 시계(`DeterministicRunSubsystem::getClock`)나 주입받은 시계를 준다.
     *          시계는 빌려 쓰므로 기한보다 오래 살아야 한다. 언리얼이 `FPlatformTime::Seconds() + Timeout` 을 호출부마다 비교하는 자리를 형식 하나로 묶었다.
     */
    class Deadline
    {
    public:
        /** @brief @p clock 의 지금부터 @p duration 뒤가 기한입니다. */
        static Deadline after( ClockReference clock, Duration duration ) noexcept { return Deadline{ clock, clock.now() + duration }; }

        /** @brief 기한이 지났으면 true 입니다. */
        bool isExpired() const noexcept { return _clock.now() >= _deadline; }
        /** @brief 기한까지 남은 시간(지났으면 0)입니다. */
        Duration getRemaining() const noexcept
        {
            const Duration remaining = _deadline - _clock.now();
            return remaining > Duration::zero() ? remaining : Duration::zero();
        }

    private:
        Deadline( ClockReference clock, MonotonicNanoseconds deadline ) noexcept
            : _clock{ clock }
            , _deadline{ deadline }
        {
        }

    private:
        ClockReference       _clock; ///< 기한을 재는 시계
        MonotonicNanoseconds _deadline;
    };
} // namespace sw
