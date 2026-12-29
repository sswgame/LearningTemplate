/**
 * @file MemorySnapshotSourcesTestAccess.h
 * @brief 테스트가 `MemorySnapshotSources` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MemorySnapshotSourcesTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MemorySnapshotSourcesTestAccess @brief `MemorySnapshotSources` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemorySnapshotSourcesTestAccess
    {
        static constexpr const utf8* kCollect = "collect";

        static MemorySnapshot collect( const MemorySnapshotSources& self, string_view label, string_view source ) { return test::ReflectedMethod<MemorySnapshot( string_view, string_view )>::call( self, kCollect, label, source ); }
    };
} // namespace sw
