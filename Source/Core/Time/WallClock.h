/**
 * @file WallClock.h
 * @brief UTC 벽시계 — 유닉스 시각(1970-01-01 00:00 UTC 부터) 밀리초입니다. 서버의 기간 · 만료 · 기록 시각처럼 기준점(epoch)이 있어야 하는 값에 씁니다.
 * @details 시스템 시계는 거꾸로 갈 수 있다(NTP 보정) — 경과 시간 · 시한은 `MonotonicClock` 으로 측정한다. 서비스 코드는 이 값을 직접 읽지 않고
 *          `now` 매개변수로 받는다(테스트가 가짜 시각을 넣는다). `std::chrono::system_clock` 을 읽는 곳은 이 파일 하나다.
 *
 *          지역 시각 달력(로그 줄의 날짜, 스크린샷 파일 이름)도 여기 `toLocalCalendar` 하나가 바꾼다. C 라이브러리의 `localtime` 은 프로세스에
 *          하나뿐인 정적 버퍼에 써서 여러 스레드가 부르면 데이터 레이스다 — 호출하는 쪽마다 플랫폼 분기를 적으면 한쪽이 그것을 고른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @struct LocalCalendarTime
     * @brief 이 기계의 시간대로 본 달력 시각입니다(월 · 일은 1 부터).
     * @details 글 두 꼴(파일 이름 `yyyyMMdd-HHmmss`, 로그 · 보고 `yyyy-MM-dd HH:mm:ss`)도 여기서만 짓는다. Core/Time 층은 서식 함수(Core/String)를 볼 수 없어 자릿수를 직접 쓴다.
     */
    struct SW_API LocalCalendarTime
    {
        int32 _year{ 0 };
        int32 _month{ 0 };
        int32 _day{ 0 };
        int32 _hour{ 0 };
        int32 _minute{ 0 };
        int32 _second{ 0 };

        /** @brief `yyyyMMdd-HHmmss` 의 글자 수입니다(널 제외). */
        static constexpr size_t kFileNameTextLength = 15;
        /** @brief `yyyy-MM-dd HH:mm:ss` 의 글자 수입니다(널 제외). */
        static constexpr size_t kDisplayTextLength = 19;

        /** @brief 파일 · 폴더 이름의 시각 `yyyyMMdd-HHmmss` 를 널로 끝나게 씁니다(스크린샷 · BugReport · MemorySnapshot). 칸이 자릿수를 넘으면 낮은 자리만 써 길이는 늘 같다. */
        void writeFileNameText( utf8 ( &outText )[kFileNameTextLength + 1] ) const noexcept;
        /** @brief 사람이 읽는 시각 `yyyy-MM-dd HH:mm:ss` 를 널로 끝나게 씁니다(로그 줄 · 자동화 보고). 자릿수 규칙은 `writeFileNameText` 와 같다. */
        void writeDisplayText( utf8 ( &outText )[kDisplayTextLength + 1] ) const noexcept;
    };
} // namespace sw

namespace sw
{
    /**
     * @struct WallClock
     * @brief UTC 벽시계입니다.
     */
    struct SW_API WallClock
    {
        /** @brief 지금 UTC 유닉스 시각(밀리초)입니다. 형식이 유닉스 시각이라 단조 시각(`MonotonicMilliseconds`) 자리에 넣으면 컴파일이 안 됩니다. */
        static UnixMilliseconds nowUnixMilliseconds() noexcept;

        /**
         * @brief 유닉스 시각(초)을 이 기계의 지역 시각 달력으로 바꿉니다. 여러 스레드에서 같이 불러도 됩니다(스레드마다 결과 버퍼).
         * @return 바꿨으면 true. 플랫폼이 그 시각을 달력으로 나타내지 못하면 false 이고 @p outCalendar 는 건드리지 않습니다.
         */
        [[nodiscard]] static bool toLocalCalendar( int64 unixSeconds, LocalCalendarTime& outCalendar ) noexcept;
        /** @brief 지금의 지역 시각 달력입니다(스크린샷 · 버그 보고 · 메모리 스냅숏 이름). 바꾸지 못하면 0 날짜라 이름에서 눈에 띕니다. */
        static LocalCalendarTime getLocalCalendarNow() noexcept;
    };
} // namespace sw
