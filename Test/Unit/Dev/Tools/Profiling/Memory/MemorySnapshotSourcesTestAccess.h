/**
 * @file MemorySnapshotSourcesTestAccess.h
 * @brief 테스트가 `MemorySnapshotSources` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#if defined( SW_SHIPPING )
    #error "MemorySnapshotSourcesTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MemorySnapshotSourcesTestAccess @brief `MemorySnapshotSources` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemorySnapshotSourcesTestAccess
    {
        static MemorySnapshot collect( const MemorySnapshotSources& self, string_view label, string_view source ) { return self.collect( label, source ); }
    };
} // namespace sw
