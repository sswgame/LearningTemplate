/**
 * @file InlineAllocator.h
 * @brief SBO(Small Buffer Optimization)용 인라인 버퍼 할당자입니다.
 */
#pragma once
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /**
     * @brief 내부 버퍼를 가진 할당자입니다.
     * @details sw::vector 가 이 할당자를 알아보고 SBO 를 켭니다. 버퍼가 모자라면 컨테이너 기본 할당자(`ContainerAllocator`)로 힙에서 잡습니다.
     *          std 벡터는 이 할당자를 옮길 수 없어(버퍼가 할당자 안에 있다) `small_vector` 는 `SW_ENABLE_STL_CONTAINER` 구성에서 인라인 버퍼 없는 `vector<T>` 별칭입니다(vector.h).
     */
    template <typename T, size_t N>
    struct InlineAllocator
    {
        using value_type = T;

        template <class U>
        struct rebind
        {
            using other = InlineAllocator<U, N>;
        };
        alignas( T ) uint8 _buffer[N * sizeof( T )];
        bool _isUsed = false;

        // 버퍼를 건드리지 않는다. 원소는 vector 가 원소 수만큼 옮긴다. `= default` 면 복사 · 이동마다 N 칸을 통째로 베끼고(`get_allocator()` 를 거쳐 두 번),
        // 값 초기화 `Allocator()`(vector 생성자)가 버퍼를 0 으로 채운다(StreamNetTransport 의 패킷 버퍼면 보낼 때마다 1.4 KB).
        // NOLINTNEXTLINE(modernize-use-equals-default, cppcoreguidelines-pro-type-member-init) — 위 이유로 버퍼를 비워 둔다
        InlineAllocator() noexcept {}
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init, bugprone-copy-constructor-init) — 새 버퍼는 비어 있다(원소는 vector 가 옮긴다)
        InlineAllocator( const InlineAllocator& ) noexcept {}
        InlineAllocator& operator=( const InlineAllocator& ) noexcept { return *this; }

        T* allocate( size_t n )
        {
            if ( _isUsed == false && n <= N )
            {
                _isUsed = true;
                return reinterpret_cast<T*>( _buffer );
            }
            return ContainerAllocator<T>().allocate( n );
        }

        void deallocate( T* p, size_t n ) noexcept
        {
            if ( p == reinterpret_cast<T*>( _buffer ) )
                _isUsed = false;
            else
                ContainerAllocator<T>().deallocate( p, n );
        }

        // sw::vector 가 SBO 여부를 알아볼 수 있도록 버퍼 포인터를 내준다
        T*     get_inline_buffer() { return reinterpret_cast<T*>( _buffer ); }
        size_t get_inline_capacity() const { return N; }
    };
} // namespace sw
