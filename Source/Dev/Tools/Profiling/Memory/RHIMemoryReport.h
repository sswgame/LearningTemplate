/**
 * @file RHIMemoryReport.h
 * @brief GPU 메모리 추적기(`RHIMemoryTracker`)의 항목별 표를 로그로 남깁니다. 프레임 측정 창(`-gv_profileFrames`)의 보고가 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"

namespace sw
{
    /** @struct RHIMemoryReport @brief GPU 메모리 표의 로그 보고와 항목 순서입니다. */
    struct SW_DEV_TOOLS_API RHIMemoryReport
    {
        /**
         * @brief 지금 값을 Info 로그 표로 남깁니다.
         * @details 항목별(바이트가 큰 순서)로 살아 있는 바이트, 비율, 개수, 크기 모름 수와 드라이버 사용량, 예산, 남은 양, 엔진 밖을 적는다. 모르는 값은 "모름" 으로 찍는다.
         * @param pBackendName 표 머리에 적을 백엔드 이름입니다.
         */
        static void logTypeTable( const RHIMemoryTracker& tracker, const utf8* pBackendName );
        /** @brief 항목을 바이트가 큰 순서로 늘어놓습니다(같으면 enum 순서). 로그 보고 · HUD · 에디터 프로파일러 창이 같은 순서를 씁니다. */
        static array<RHIMemoryType, kEnumCount<RHIMemoryType>> makeTypeOrderByLiveBytes( const RHIMemoryTracker& tracker );
    };
} // namespace sw
