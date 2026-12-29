/**
 * @file IClock.h
 * @brief 시각을 직접 읽지 않고 받아 쓰는 객체의 시계입니다 — 계약(`IClock`), 손으로 미는 구현(`ManualClock`), 받아 드는 값(`ClockReference`).
 * @details 매 틱 `now` 인자를 받는 서비스는 시계가 필요 없다. 이것은 틱 밖에서도 시각을 읽는 객체(임시 저장소의 만료 · 요청 시한 ·
 *          다시 연결 백오프, I/O 스레드)가 받는다. 그 객체는 `ClockReference` 를 받고, 운영은 `ClockReference::realTime()`, 테스트는 `ManualClock` 을 주고 손으로 민다 — 실제로 잠들지 않는다.
 *          "0 이면 실제 시계" 같은 폴백은 두지 않는다. 시각만 읽는 엔진 코드는 `MonotonicClock::now()` 를 부른다.
 *          언리얼 `FApp::GetCurrentTime` + 자동화 테스트의 고정 시각, 유니티 `Time` + 테스트 프레임워크의 시간 고정과 같은 갈래다.
 */
#pragma once
// 게임 코드(GameFramework · 키트 · 게임)가 모두 이 헤더를 본다. OS 시계(`MonotonicClock.h`)를 include 하지 않아야 가드(TargetLayers.toml)가 게임 층에서 그 헤더를 막는다.
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Time/Duration.h"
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
        MonotonicMilliseconds nowMilliseconds() const noexcept { return now().toMilliseconds(); }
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
     * @details 실제 시계는 상태가 없어 빌릴 객체가 필요 없다. 시계를 드는 형식이 이것을 값으로 들면 실제 시계 객체를 어딘가에 살려 둘 일도, 그것을 찾는 전역도 없다.
     *          비어 있을 수 없다 — 실제 시계는 `realTime` 으로 이름 지어 고른다.
     */
    class ClockReference
    {
    public:
        /** @brief 실제 단조 시계입니다. 실제 스레드 · 장치 · 소켓을 기다리는 시한과, OS 시계 헤더를 볼 수 없는 게임 코드의 측정이 쓴다. */
        static constexpr ClockReference realTime() noexcept { return ClockReference{}; }

        /** @brief @p clock 을 빌립니다. 시계를 받는 자리에 `IClock` 을 그대로 넘기게 변환 생성자다. */
        ClockReference( const IClock& clock ) noexcept // NOLINT(misc-explicit-constructor): 시계를 받는 자리에 `IClock` 을 그대로 넘긴다(위 주석)
            : _pClock{ &clock }
        {
        }
        /** @brief 임시 시계는 빌릴 수 없습니다(문장이 끝나면 사라진다). 실제 시계는 `realTime` 이다. */
        ClockReference( const IClock&& clock ) = delete;

        /** @brief 지금 시각입니다. 여러 스레드에서 같이 불러도 됩니다. */
        MonotonicNanoseconds now() const noexcept { return _pClock != nullptr ? _pClock->now() : readRealTime(); }
        /** @brief 지금 시각(밀리초)입니다. */
        MonotonicMilliseconds nowMilliseconds() const noexcept { return now().toMilliseconds(); }
        /** @brief 빌린 시계입니다. 실제 단조 시계면 nullptr 입니다. 어느 시계를 드는지 견주는 자리(결정적 실행 정책의 해시)가 쓴다. */
        constexpr const IClock* findBorrowedClock() const noexcept { return _pClock; }

    private:
        /** @brief `MonotonicClock::now()` 입니다. 이 헤더가 OS 시계 헤더를 include 하지 않게 정의를 MonotonicClock.cpp 에 둔다. */
        SW_API static MonotonicNanoseconds readRealTime() noexcept;

        constexpr ClockReference() noexcept
            : _pClock{ nullptr }
        {
        }

    private:
        const IClock* _pClock; ///< 빌린 시계. nullptr 은 실제 단조 시계(`realTime`)다
    };
} // namespace sw
