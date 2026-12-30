/**
 * @file DevCounter.h
 * @brief 개발 구성에서만 세는 누적 카운터 칸(`SW_DEV_COUNTER`)입니다 — 배포(`SW_SHIPPING`)는 static 칸이라 객체 크기에 들지 않고 증가 비용도 없으며 읽으면 늘 0 입니다.
 * @details 감시 값 · 회귀 테스트만 읽는 횟수(풀 적중 · 실패, 실시간 구간 위반, 진단 적용 수)를 런타임 클래스의 `uint32` 칸 · 접근자로 두면 배포에도 증가와
 *          API 가 남는다. 그 칸을 `SW_DEV_COUNTER _x;` 로 두면 구성 스위치는 여기 한 곳이고(쓰는 곳마다 `#if` 를 두지 않는다), 감시 값 처리 함수는 배포에서도
 *          컴파일되어(`SW_AUTOMATION_WATCH` 의 배포 정의가 함수를 붙잡는다) 썩지 않는다. 언리얼 `INC_DWORD_STAT`(STATS=0 인 Shipping 에서 사라짐)과 같은 자리다.
 *          프레임마다 비우는 값 · 시간은 이것이 아니라 프로파일러 계측(`SW_PROFILE_COUNT` · `SW_PROFILE_SCOPE`)이다 — 이 칸은 계측을 켜지 않은 자동화
 *          실행에서도 프레임을 넘어 쌓이는 횟수 자리다. 증가는 relaxed 원자 하나라 어느 스레드에서나 부른다.
 *
 *          빈 형식도 비정적 멤버면 객체마다 1 바이트 이상이 남는다. 배포의 `DevCounter` 는 기본 생성이 막혀 `DevCounter _x;` 로 직접 둔 칸은 컴파일되지 않는다.
 *          배포의 칸은 static 이라 생성자 초기화 목록에 적지 않는다(선언의 `{}` 는 된다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"

namespace sw
{
    /**
     * @class DevCounter
     * @brief 개발 구성 전용 누적 카운터입니다. 멤버는 `SW_DEV_COUNTER` 로 선언합니다. 파일 머리말 참고.
     */
    class DevCounter
    {
    public:
        /** @brief 센 수를 옮겨 담습니다 — 칸을 든 형식(스트림 창 · 바인딩 묶음)이 복사 · 이동될 수 있어 원자처럼 막지 않는다. */
        DevCounter( const DevCounter& other ) { add( other.get() ); }
        DevCounter& operator=( const DevCounter& other )
        {
            reset();
            add( other.get() );
            return *this;
        }

        /** @brief @p count 를 더합니다. const 메서드도 셉니다(`mutable` 칸은 배포의 static 에 붙일 수 없다). */
        void add( [[maybe_unused]] uint64 count = 1 ) const
        {
#if !defined( SW_SHIPPING )
            _value.fetch_add( count, std::memory_order_relaxed );
#endif
        }
        /** @brief 지금까지 센 수입니다(배포는 0). */
        uint64 get() const
        {
#if !defined( SW_SHIPPING )
            return _value.load( std::memory_order_relaxed );
#else
            return 0;
#endif
        }
        /** @brief 센 수를 꺼내고 0 으로 되돌립니다(한 번의 exchange 라 그 사이에 더한 몫을 잃지 않는다). 프레임마다 꺼내 프로파일 카운터로 넘기는 칸이 쓴다. 배포는 0 입니다. */
        uint64 take()
        {
#if !defined( SW_SHIPPING )
            return _value.exchange( 0, std::memory_order_relaxed );
#else
            return 0;
#endif
        }
        /** @brief 0 으로 되돌립니다(판 · 세션 단위로 세는 칸). */
        void reset() { (void)take(); }

#if defined( SW_SHIPPING )
    protected:
        DevCounter() = default; // `DevCounterStatic` 만 만든다
#else
        DevCounter() = default;

    private:
        mutable atomic<uint64> _value{ 0 };
#endif
    };

#if defined( SW_SHIPPING )
    /** @brief 배포의 칸 형식입니다. `SW_DEV_COUNTER` 만 씁니다. */
    class DevCounterStatic final : public DevCounter
    {
    public:
        // `= default` 면 C++17 집합체가 되어 선언의 `{}` 가 막힌 기반 생성자를 바깥에서 부른다.
        constexpr DevCounterStatic() {}
    };
    /** @brief `DevCounter` 멤버 선언입니다(`SW_DEV_COUNTER _x;`). 개발 구성은 비정적 멤버, 배포는 객체 크기에 들지 않는 static 칸입니다. */
    #define SW_DEV_COUNTER static inline ::sw::DevCounterStatic
#else
    // 형식 글이 그대로 남게 이름을 붙이지 않는다(리플렉션 파서가 선언에서 읽는다). 칸을 두는 곳은 모두 `sw` 안이다.
    #define SW_DEV_COUNTER DevCounter
#endif
} // namespace sw
