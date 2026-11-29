/**
 * @file Clock.h
 * @brief 시각을 직접 읽지 않고 받아 쓰는 객체가 받는 시계 계약(`IClock`)과 두 구현 — 운영(`SystemMonotonicClock`)과 수동(`ManualClock`)입니다.
 * @details 매 틱 `nowMs` 인자를 받는 서비스는 이 계약이 필요 없다. 이것은 틱 밖에서도 시각을 읽는 객체(임시 저장소의 만료 · 요청 시한 ·
 *          다시 연결 백오프, I/O 스레드)가 받는다. 운영은 `SystemMonotonicClock`, 테스트는 `ManualClock` 을 주고 손으로 민다 — 실제로 잠들지 않는다.
 *          "0 이면 실제 시계" 같은 폴백은 두지 않는다. 시계는 생성자에서 참조로 받으므로 없을 수 없다.
 *          언리얼 `FApp::GetCurrentTime` + 자동화 테스트의 고정 시각, 유니티 `Time` + 테스트 프레임워크의 시간 고정과 같은 갈래다.
 */
#pragma once
// 게임 코드(GameFramework · 키트 · 게임)가 모두 이 헤더를 본다. OS 시계(`MonotonicClock.h`)를 include 하지 않아야 가드(TargetLayers.toml)가 게임 층에서 그 헤더를 막는다.
#include "Core/Concurrency/atomic.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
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

        /** @brief 지금 시각(나노초)입니다. 여러 스레드에서 같이 불러도 됩니다. */
        virtual int64 nowNanoseconds() const noexcept = 0;

        /** @brief 지금 시각(밀리초)입니다. 단조 시각 형식이라 유닉스 시각을 받는 자리(`UnixMilliseconds`)에 넣으면 컴파일이 안 됩니다. */
        MonotonicMilliseconds nowMilliseconds() const noexcept { return MonotonicMilliseconds{ nowNanoseconds() / constant::time::kNanosecondsPerMillisecond }; }

        /** @brief 설정 · 시한의 초(@p seconds)를 시계의 나노초 폭으로 바꿉니다(소수 아래는 버린다). 변환식을 호출부마다 두지 않는다. */
        static constexpr int64 secondsToNanoseconds( float64 seconds ) noexcept { return static_cast<int64>( seconds * static_cast<float64>( constant::time::kNanosecondsPerSecond ) ); }
        /** @brief 나노초 폭(@p nanoseconds)을 초(실수)로 바꿉니다. 경과 · 지연 측정값을 초로 내는 곳(히스토그램 · 프로파일)이 `* 1e-9` 를 따로 적지 않는다. */
        static constexpr float64 nanosecondsToSeconds( int64 nanoseconds ) noexcept { return static_cast<float64>( nanoseconds ) / static_cast<float64>( constant::time::kNanosecondsPerSecond ); }
    };
} // namespace sw

namespace sw
{
    /** @brief 운영 시계입니다. 실제 단조 시계(`MonotonicClock`)를 읽습니다. 상태가 없어 어디서 만들어도 같은 시각을 줍니다. 정의는 MonotonicClock.cpp 에 둔다(가상 호출이라 인라인 이득이 없다). */
    class SW_API SystemMonotonicClock final : public IClock
    {
    public:
        int64 nowNanoseconds() const noexcept override;

        /**
         * @brief 상태 없는 운영 시계 하나입니다. 시계를 받지 않고 만드는 프레임 시계(`FrameClock()`)와 실제 스레드 · 장치를 기다리는 시한이 빌린다.
         * @details 상수 객체라 가변 전역(감춘 싱글턴)이 아니다. 함수 정적이라 다른 정적 객체의 생성자가 먼저 불러도 이미 만들어져 있다.
         */
        static const SystemMonotonicClock& get() noexcept;

        /**
         * @brief 이 스레드를 실제 시간으로 @p milliseconds 만큼 재웁니다(`MonotonicClock::sleepUntilNanoseconds`). 실제 스레드 · 소켓을 기다리는 폴링 루프가 쓴다.
         * @details 게임 코드는 OS 시계 헤더를 볼 수 없어 이 이름으로 잔다. `ThreadUtil::sleepForMilliseconds`(`std::this_thread::sleep_for`)는 Windows 에서 타이머 해상도(15.6 ms)에 걸려 1 ms 폴링이 느려진다.
         */
        static void sleepForMilliseconds( int64 milliseconds ) noexcept;
    };
} // namespace sw

namespace sw
{
    /** @brief 손으로 미는 시계입니다(테스트 · 가짜 시각으로 도는 서버). 미는 쪽과 읽는 쪽이 다른 스레드여도 됩니다. */
    class ManualClock final : public IClock
    {
    public:
        /** @param start 처음 시각입니다. 단조 시각 형식이라 유닉스 시각(`UnixMilliseconds`)을 넣으면 컴파일이 안 됩니다. */
        explicit ManualClock( MonotonicMilliseconds start ) noexcept
            : _nowNanoseconds{ start.count() * constant::time::kNanosecondsPerMillisecond }
        {
        }

        int64 nowNanoseconds() const noexcept override { return _nowNanoseconds.load(); }

        /** @brief 시각을 @p now 로 옮깁니다. 테스트가 가짜 경과 시간을 정할 때 씁니다. */
        void setMilliseconds( MonotonicMilliseconds now ) noexcept { _nowNanoseconds.store( now.count() * constant::time::kNanosecondsPerMillisecond ); }
        /** @brief 시각을 @p deltaMilliseconds 만큼 앞으로 밉니다. */
        void advanceMilliseconds( int64 deltaMilliseconds ) noexcept { (void)_nowNanoseconds.fetch_add( deltaMilliseconds * constant::time::kNanosecondsPerMillisecond ); }
        /** @brief 시각을 @p deltaNanoseconds 만큼 앞으로 밉니다(1/60 초 같은 프레임 시간은 밀리초로 떨어지지 않는다). */
        void advanceNanoseconds( int64 deltaNanoseconds ) noexcept { (void)_nowNanoseconds.fetch_add( deltaNanoseconds ); }

    private:
        atomic<int64> _nowNanoseconds;
    };
} // namespace sw

namespace sw
{
    /**
     * @class Deadline
     * @brief "이 시각까지" 기다리는 루프의 기한입니다. 기다림은 횟수가 아니라 시간으로 묶는다(느린 머신에서 횟수 상한은 정상을 실패로 만든다).
     * @details 만들 때 받은 시계로 잰다. 실제 스레드 · 장치를 기다리면 `SystemMonotonicClock::get()`, 게임 시한은 엔진 시계(`DeterministicRunSubsystem::getClock`)나 주입받은 시계를 준다.
     *          시계는 빌려 쓰므로 기한보다 오래 살아야 한다. 언리얼이 `FPlatformTime::Seconds() + Timeout` 을 호출부마다 비교하는 자리를 형식 하나로 묶었다.
     */
    class Deadline
    {
    public:
        /** @brief @p clock 의 지금부터 @p milliseconds 뒤가 기한입니다. */
        static Deadline afterMilliseconds( const IClock& clock, int64 milliseconds ) noexcept { return Deadline{ clock, clock.nowNanoseconds() + milliseconds * constant::time::kNanosecondsPerMillisecond }; }
        /** @brief @p clock 의 지금부터 @p seconds 초 뒤입니다. */
        static Deadline afterSeconds( const IClock& clock, int64 seconds ) noexcept { return Deadline{ clock, clock.nowNanoseconds() + seconds * constant::time::kNanosecondsPerSecond }; }

        /** @brief 기한이 지났으면 true 입니다. */
        bool isExpired() const noexcept { return _pClock->nowNanoseconds() >= _deadlineNanoseconds; }
        /** @brief 기한까지 남은 시간(밀리초, 지났으면 0)입니다. */
        int64 getRemainingMilliseconds() const noexcept
        {
            const int64 remaining = _deadlineNanoseconds - _pClock->nowNanoseconds();
            return remaining > 0 ? remaining / constant::time::kNanosecondsPerMillisecond : 0;
        }

    private:
        Deadline( const IClock& clock, int64 deadlineNanoseconds ) noexcept
            : _pClock{ &clock }
            , _deadlineNanoseconds{ deadlineNanoseconds }
        {
        }

    private:
        const IClock* _pClock; ///< 기한을 재는 시계(빌려 쓴다)
        int64         _deadlineNanoseconds;
    };
} // namespace sw
