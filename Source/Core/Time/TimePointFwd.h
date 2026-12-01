/**
 * @file TimePointFwd.h
 * @brief 시각 형식(`TimePoint`)의 전방 선언과 구체 형식 별칭입니다. 리플렉션 내장 표(`ReflectedValue.h`)처럼 이름만 쓰는 헤더가 읽는다.
 */
#pragma once
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 유닉스 시계(UTC) 태그입니다. 서버 루프의 `nowMs` 와 `WallClock` 이 이 시계다. */
    struct UnixClockTag;
    /** @brief 단조 시계 태그입니다. 기준점이 없어 두 시각의 차이나 같은 시계로 만든 만료 시각과의 비교로만 쓴다. */
    struct MonotonicClockTag;
    /** @brief 파일 시계 태그입니다. 기준점이 1601-01-01 UTC 인 파일 쓰기 시각(Windows `FILETIME`)이라 유닉스 시각과 섞지 않는다. */
    struct FileClockTag;

    template <typename TClockTag, int64 kTickNanoseconds>
    class TimePoint;

    /** @brief 유닉스 시각(UTC, 밀리초)입니다. 서버 루프의 `nowMs` 와 `WallClock` 이 이 시각입니다. */
    using UnixMilliseconds = TimePoint<UnixClockTag, constant::time::kNanosecondsPerMillisecond>;
    /** @brief 단조 시각(밀리초)입니다. 기준점이 없어 두 시각의 차이나 같은 시계로 만든 만료 시각과의 비교로만 씁니다. */
    using MonotonicMilliseconds = TimePoint<MonotonicClockTag, constant::time::kNanosecondsPerMillisecond>;
    /** @brief 단조 시각(나노초)입니다. 시계 계약 `IClock::now` 가 돌려준다(`std::chrono::steady_clock::time_point` 자리). */
    using MonotonicNanoseconds = TimePoint<MonotonicClockTag, 1>;
    /** @brief 파일 시각(밀리초, 1601 기원)입니다. `std::filesystem::file_time_type` 자리이고 같은 기계 안에서만 비교합니다(`FileUtil::toFileTimeMilliseconds`). */
    using FileTimeMilliseconds = TimePoint<FileClockTag, constant::time::kNanosecondsPerMillisecond>;
} // namespace sw
