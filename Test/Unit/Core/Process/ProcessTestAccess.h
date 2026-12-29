/**
 * @file ProcessTestAccess.h
 * @brief 테스트가 `Process` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Process/Process.h"

#if defined( SW_SHIPPING )
    #error "ProcessTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ProcessTestAccess @brief `Process` 의 비공개 함수 · 값 · 중첩 형식(`ControlGroup` · `JobObjectLimit`)의 판정을 테스트에 엽니다. */
    struct ProcessTestAccess
    {
        using ReadFileDelegate = Process::ControlGroup::ReadFileDelegate;

        static constexpr uint32 kFullCPURate = Process::JobObjectLimit::kFullCPURate;

        static bool isOpenableURL( string_view url ) { return Process::isOpenableURL( url ); }
        static void closeInput( Process& self ) { self.closeInput(); }
        static bool isValidEnvironmentName( string_view name ) { return Process::isValidEnvironmentName( name ); }

        static optional<uint64> findControlGroupMemoryLimit( string_view procSelfText, const ReadFileDelegate& readFile )
        {
            return Process::ControlGroup::findMemoryLimit( procSelfText, readFile );
        }
        static optional<uint32> findControlGroupProcessorLimit( string_view procSelfText, const ReadFileDelegate& readFile )
        {
            return Process::ControlGroup::findProcessorLimit( procSelfText, readFile );
        }
        static optional<uint32> findJobObjectProcessorLimit( uint32 cpuRate, uint32 totalProcessorCount )
        {
            return Process::JobObjectLimit::findProcessorLimit( cpuRate, totalProcessorCount );
        }
    };
} // namespace sw
