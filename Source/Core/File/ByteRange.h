/**
 * @file ByteRange.h
 * @brief 파일(항목) 안의 바이트 구간입니다 — 동기 · 비동기 읽기 입구가 파일 전체와 구간을 이 값 하나로 받습니다.
 * @details 읽기 입구(`AssetIO` · `PackManager` · `AsyncFileIOSubsystem`)가 모두 쓰고 호출하는 곳이 많아 비동기 큐 헤더 밖에 둔다 — 값만 쓰는 쪽이 큐 헤더를 끌어오지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @struct ByteRange
     * @brief 파일 안의 바이트 구간 [`_offset`, `_offset + _size`) 입니다. 읽기 입구는 파일 전체 · 구간을 이름으로 나누지 않고 이 값 하나로 받습니다.
     * @details `whole()`(크기 `kToEnd`)는 파일 전체, 크기가 `kToEnd` 인 구간은 `_offset` 부터 파일 끝까지입니다. 언리얼 `IAsyncReadFileHandle::ReadRequest( Offset, BytesToRead )` 가 BytesToRead = -1 로 끝까지를 뜻하는 것과 같은 자리다.
     */
    struct ByteRange
    {
        static constexpr uint64 kToEnd = ~uint64{ 0 }; ///< 크기로 주면 파일(항목) 끝까지

        uint64 _offset{ 0 };
        uint64 _size{ kToEnd };

        /** @brief 파일 전체입니다. */
        static constexpr ByteRange whole() { return ByteRange{ 0, kToEnd }; }
        /** @brief 파일 전체를 가리키면 true 입니다. */
        constexpr bool isWhole() const { return _offset == 0 && _size == kToEnd; }
        /**
         * @brief 크기 @p fileSize 인 파일에서 읽을 바이트 수를 @p outSize 에 담습니다. 구간이 파일 끝을 넘거나 그 수가 `size_t` 에 담기지 않으면 false 이고 짧게 읽어 주지 않는다.
         * @details 동기 · 비동기 읽기 입구가 모두 이 판정 하나를 쓴다. `_offset + _size` 는 넘칠 수 있어 뺄셈으로 잰다.
         *          읽기 버퍼는 `size_t` 로 잡으므로 wasm32 에서 4 GiB 넘는 구간은 여기서 진다(잘린 크기로 읽고 성공하지 않게).
         */
        [[nodiscard]] constexpr bool tryResolveSize( const uint64 fileSize, uint64& outSize ) const
        {
            const bool bSizePastEnd = _size != kToEnd && _size > fileSize - _offset;
            if ( _offset > fileSize || bSizePastEnd )
                return false;
            const uint64 size = _size == kToEnd ? fileSize - _offset : _size;
            if ( static_cast<uint64>( static_cast<size_t>( size ) ) != size )
                return false;
            outSize = size;
            return true;
        }
    };
} // namespace sw
