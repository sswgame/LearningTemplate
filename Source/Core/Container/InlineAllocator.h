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
     *          std 벡터는 이 할당자를 옮길 수 없어(버퍼가 할당자 안에 있다) `small_vector` 는 `SW_ENABLE_STL_CONTAINER` 구성에서도 자체 구현(`sw::native::vector`)입니다(vector.h).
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

        InlineAllocator()                                        = default;
        InlineAllocator( const InlineAllocator& )                = default;
        InlineAllocator( InlineAllocator&& ) noexcept            = default;
        InlineAllocator& operator=( const InlineAllocator& )     = default;
        InlineAllocator& operator=( InlineAllocator&& ) noexcept = default;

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
