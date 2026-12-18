#include "pch.h"

#include "Core/Time/WallClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWallClock )

/**
 * @brief [WallClockTest] UTC 벽시계는 유닉스 밀리초다
 * @details 서버의 만료 · 기록 시각이 이 값이다 — 초나 100 ns 틱을 돌려주면 시한이 1000 배 · 10000 배 어긋난다. 2020-01-01 과 2200-01-01 사이면 단위가 밀리초다.
 */
SW_TEST_CASE( WallClockTest, ReturnsUnixMilliseconds )
{
    constexpr int64 kYear2020Ms = 1577836800000;
    constexpr int64 kYear2200Ms = 7258118400000;
    const int64     now         = sw::WallClock::nowUnixMilliseconds().count();
    SW_EXPECT_TRUE( kYear2020Ms < now && now < kYear2200Ms );
}

/**
 * @brief [WallClockTest] 지역 달력 글 두 꼴은 칸마다 0 을 채운 고정 폭이다
 * @details 로그 줄 날짜가 `2026-1-5 3:4:5` 로 찍히면 글자 차례 정렬이 시간 차례와 어긋난다. 바꾸지 못한 0 날짜 · 음수 칸도 같은 길이다.
 */
SW_TEST_CASE( WallClockTest, LocalCalendarTextIsZeroPadded )
{
    const sw::LocalCalendarTime calendar{ 2026, 1, 5, 3, 4, 5 };
    utf8                        arrFileName[sw::LocalCalendarTime::kFileNameTextLength + 1];
    utf8                        arrDisplay[sw::LocalCalendarTime::kDisplayTextLength + 1];
    calendar.writeFileNameText( arrFileName );
    calendar.writeDisplayText( arrDisplay );
    SW_EXPECT_EQUAL( sw::string_view( arrFileName ), sw::string_view( "20260105-030405" ) );
    SW_EXPECT_EQUAL( sw::string_view( arrDisplay ), sw::string_view( "2026-01-05 03:04:05" ) );

    const sw::LocalCalendarTime zeroDate{ 0, 0, 0, -1, 0, 0 };
    zeroDate.writeFileNameText( arrFileName );
    SW_EXPECT_EQUAL( sw::string_view( arrFileName ), sw::string_view( "00000000-000000" ) );
}

SW_TEST_FILE_END()
