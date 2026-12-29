/**
 * @file RHIAlignedWrite.h
 * @brief 정렬 단위의 배수 몸통과 0 으로 채운 꼬리 한 단위로 나눠 쓰는 공통 도우미입니다. WebGPU 큐 쓰기(4 B)와 D3D11 상수 버퍼 부분 갱신(16 B)이 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /** @brief 정렬 단위가 있는 쓰기를 몸통과 꼬리로 나눕니다. */
    struct RHIAlignedWrite
    {
        /**
         * @brief 몸통은 입력에서 바로, 남은 꼬리는 0 으로 채운 `kAlignment` 바이트로 @p write( 상대 오프셋, 포인터, 바이트 ) 를 부릅니다.
         * @details 꼬리 한 단위는 쓸 수 있는 칸(@p capacityBytes, 오프셋부터 슬롯 끝까지) 안에 들어야 한다(단언). 칸이 정렬 단위의 배수이고 @p sizeBytes 이상이면 늘 든다 —
         *          WebGPU 버퍼 생성은 4 배수로 올린 크기, 상수 구간은 256 배수 칸(`ConstantBufferSlotAllocator`)이다.
         */
        template <uint32 kAlignment, class WriteFunction>
        static void writeWithPaddedTail( const void* pData, uint64 sizeBytes, uint64 capacityBytes, WriteFunction&& write )
        {
            const uint64 bodyBytes = sizeBytes - sizeBytes % kAlignment;
            const uint32 tailBytes = static_cast<uint32>( sizeBytes - bodyBytes );
            if ( bodyBytes != 0 )
                write( uint64{ 0 }, pData, static_cast<uint32>( bodyBytes ) );
            if ( tailBytes != 0 )
            {
                // 꼬리가 칸을 넘으면 부르는 쪽의 결함이다 — 조용히 건너뛰면 받는 쪽 바이트가 사라진다.
                SW_ASSERT( bodyBytes + kAlignment <= capacityBytes );
                uint8 arrTail[kAlignment]{};
                Memory::copy( arrTail, static_cast<const uint8*>( pData ) + bodyBytes, tailBytes );
                write( bodyBytes, static_cast<const void*>( arrTail ), kAlignment );
            }
        }
    };
} // namespace sw
