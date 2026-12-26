/**
 * @file Int32MemoryCallbacks.h
 * @brief 크기를 `int` 로 주고받는 C 라이브러리(SQLite `sqlite3_mem_methods`)에 넘기는 할당 함수 한 벌입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @brief `Memory` 를 `int` 크기로 부르는 함수입니다. 해제는 `Memory::free` 를 그대로 넘깁니다.
     * @details 라이브러리는 건 함수를 프로세스 끝까지 쥐는데 쓰는 키트는 핫 리로드로 내려간다. 함수가 키트에 있으면 내려간 모듈의 주소가 남아 Core 에 둔다.
     */
    struct SW_API Int32MemoryCallbacks
    {
        /** @brief @p size 바이트를 잡습니다. 0 이하이거나 실패하면 nullptr 입니다. */
        static void* allocate( int32 size );
        /** @brief 블록의 크기를 바꿉니다. @p newSize 가 0 이하이거나 실패하면 nullptr 이고 옛 블록은 그대로입니다. */
        static void* reallocate( void* pBlock, int32 newSize );
        /** @brief 블록에 쓸 수 있는 바이트 수입니다. */
        static int32 getAllocationSize( void* pBlock );
        /** @brief 요청 크기를 8 의 배수로 올립니다. 올린 값이 `int` 를 넘으면 0(할당 거절)입니다. */
        static int32 roundUpSize( int32 size );
        /** @brief 할당기는 이미 서 있어 할 일이 없습니다. 성공(0)입니다. */
        static int32 initialize( void* pUserData );
        /** @brief 할당기는 라이브러리보다 오래 살아 할 일이 없습니다. */
        static void shutdown( void* pUserData );
    };
} // namespace sw
