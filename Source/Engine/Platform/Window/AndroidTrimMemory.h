/**
 * @file AndroidTrimMemory.h
 * @brief Android `ComponentCallbacks2.onTrimMemory` 의 단계를 엔진의 두 세기(`MemoryLow` · `MemoryCritical`)로 가르는 규칙입니다.
 * @details 플랫폼 헤더가 없는 순수 코드라 데스크톱 단위 테스트가 Android 없이 본다. 단계 값은 세기 순서가 아니다 — 전경의 `RUNNING_CRITICAL`(15)이 배경의 `UI_HIDDEN`(20)보다 급하다.
 *          API 34 부터는 `UI_HIDDEN` · `BACKGROUND` 만 온다(`onLowMemory` 도 오지 않는다). 둘 다 앱을 숨길 때마다 오는 알림이라 `Critical` 로 치지 않는다 —
 *          `Critical` 은 품질 예산을 낮춘다. 값과 판 조건: https://developer.android.com/reference/android/content/ComponentCallbacks2
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @struct AndroidTrimMemory @brief `onTrimMemory` 단계의 해석입니다. */
    struct AndroidTrimMemory
    {
        static constexpr int32 kRunningCritical = 15; ///< `TRIM_MEMORY_RUNNING_CRITICAL`(전경, API 33 까지)
        static constexpr int32 kUIHidden        = 20; ///< `TRIM_MEMORY_UI_HIDDEN` — 이 값부터는 배경 단계다
        static constexpr int32 kModerate        = 60; ///< `TRIM_MEMORY_MODERATE` — 배경 목록의 가운데(API 33 까지)

        /** @brief 곧 프로세스를 죽일 만큼 모자란다는 단계면 true 입니다. */
        static constexpr bool isCritical( int32 level ) { return level >= kModerate || ( kRunningCritical <= level && level < kUIHidden ); }
    };
} // namespace sw
