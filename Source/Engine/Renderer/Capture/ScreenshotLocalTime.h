/**
 * @file ScreenshotLocalTime.h
 * @brief 실행 중 스크린샷(`ScreenshotRequestQueueSubsystem::requestScreenshot`)의 기본 파일 경로와 개발 명령 `screenshot` 입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"

#include "Engine/Base/EngineMinimal.h"

namespace sw
{
    struct LocalCalendarTime;

    /** @brief 지역 시각(`LocalCalendarTime`)으로 짓는 스크린샷 경로입니다. */
    struct SW_API ScreenshotLocalTime
    {
        // 스크린샷 기본 경로 `Saved/Screenshots/<yyyyMMdd-HHmmss>.png` 를 만듭니다(언리얼 HighResShot, 유니티 Game view 스크린샷과 같은 PNG).
        /** @brief 저장 폴더(`constant::path::kSavedFolder`) 아래 스크린샷 폴더 이름입니다. */
        static constexpr const utf8* kScreenshotFolderName = "Screenshots";

        /** @brief @p localTime 의 기본 경로입니다. */
        static AbsolutePath makeDefaultPath( const LocalCalendarTime& localTime );
        /** @brief 지금 지역 시각의 기본 경로를 빈 파일로 잡아 돌려줍니다(같은 초면 `-2` …). 잡지 못하면 빈 글입니다(이유는 로그). */
        static AbsolutePath makeDefaultPathNow();
    };
} // namespace sw
