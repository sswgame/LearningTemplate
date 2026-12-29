/**
 * @file MemoryTestAccess.h
 * @brief 테스트가 `Memory` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Memory/Memory.h"

#if defined( SW_SHIPPING )
    #error "MemoryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MemoryTestAccess @brief `Memory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemoryTestAccess
    {
        static uint64 getThreadAllocationCount() { return Memory::getThreadAllocationCount(); }
    };
} // namespace sw
