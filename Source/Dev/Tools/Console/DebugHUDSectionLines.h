/**
 * @file DebugHUDSectionLines.h
 * @brief 디버그 HUD 섹션 하나의 줄을 모두 적는 곳입니다 — 줄 본문과 그 섹션의 감시 값 묶음. 게임 HUD · 에디터 씬 뷰 HUD · `hud.print` 가 함께 씁니다.
 * @details 감시 값 층(`Dev/Engine/Diagnostics/Automation`)이 HUD 레지스트리(`Dev/Engine/System/Console`)보다 위라 둘을 잇는 곳이 여기다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

namespace sw
{
    class DebugHUDSectionWriter;

    struct CSVTable;
    struct DebugHUDSectionRegistration;

    /** @struct DebugHUDSectionLines @brief 파일 머리말 참고. */
    struct SW_DEV_TOOLS_API DebugHUDSectionLines
    {
        /** @brief @p section 의 줄 본문을 부르고 감시 값 묶음을 뒤에 적습니다(@p writer 는 부르는 쪽이 비운다). 게임 스레드에서 부릅니다. */
        static void write( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer );
        /** @brief 줄 이름에 @p filter 가 들어 있으면(대소문자 무시, 빈 거르기는 모두) true 입니다. */
        static bool matchesFilter( string_view label, string_view filter );
        /** @brief 폴더 구분자 · 드라이브 · 앞 점이 없는 파일 이름이면 true 입니다(`hud.csv` 가 `DebugStats/` 밖에 쓰지 않게). */
        static bool isPlainFileName( string_view fileName );
        /** @brief @p writer 의 줄을 CSV 표(Section · Line · Value · Warning)로 바꿉니다. */
        static CSVTable makeTable( string_view sectionName, const DebugHUDSectionWriter& writer, string_view filter );

    private:
        static void writeWatches( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer );
    };
} // namespace sw
