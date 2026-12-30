/**
 * @file ScreenshotPath.h
 * @brief 파일 이름을 주지 않은 스크린샷(개발 명령 `screenshot` · 에디터 툴바)의 기본 경로를 짓습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/CoreFwd.h"

namespace sw
{
    struct LocalCalendarTime;

    /** @struct ScreenshotPath @brief 스크린샷 기본 경로입니다. */
    struct SW_DEV_TOOLS_API ScreenshotPath
    {
        /** @brief 지금 지역 시각의 기본 경로를 빈 파일로 잡아 돌려줍니다(같은 초면 `-2` …). 잡지 못하면 빈 글입니다(이유는 로그). */
        static AbsolutePath reserve();
        /** @brief @p localTime 의 기본 경로 `Screenshots/<yyyyMMdd-HHmmss>.png` 입니다(언리얼 HighResShot, 유니티 Game view 스크린샷과 같은 PNG). */
        static AbsolutePath make( const LocalCalendarTime& localTime );
    };
} // namespace sw
