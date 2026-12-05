/**
 * @file WebGPUConstantRingPolicy.h
 * @brief WebGPU 상수 링의 칸 크기, 다시 쓸 링 고르기, 링 수 상한입니다. WebGPU 형식을 쓰지 않아 장치 없이 테스트한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /**
     * @struct WebGPUConstantRingPolicy
     * @brief `WebGPURHIDevice` 의 상수 링(기록 중 상수 갱신을 받는 업로드 링)이 따르는 규칙입니다.
     */
    struct WebGPUConstantRingPolicy
    {
        static constexpr uint64 kRingBytes = uint64{ 4 } * 1024u * 1024u; ///< 링 하나의 기본 크기(칸 하나가 더 크면 그 크기)
        static constexpr uint64 kAlignment = 256;                         ///< 상수 버퍼 바인딩 오프셋 정렬(기본 한도 minUniformBufferOffsetAlignment)
        /**
         * @brief 링 수 상한입니다. 끝난 링을 다시 쓰므로 링 수는 앞서가는 프레임 수 × 프레임당 링 수에서 멈춘다.
         * @details 이 수를 넘으면 프레임마다 상수가 새는 결함이라 오류로 멈춘다(언리얼 업로드 링도 상한을 넘으면 치명 오류다).
         */
        static constexpr uint32 kMaxRingCount = 16;

        /**
         * @brief 칸 하나가 링에서 차지하는 바이트입니다. 묶는 크기 @p bindBytes 를 정렬로 올린 값입니다.
         * @details 쓰는 바이트 @p size 가 묶는 크기보다 크면 부르는 쪽의 결함이라 단언한다. 배포 구성에서도 다음 칸을 덮지 않게 큰 쪽으로 잡는다.
         */
        static uint64 getSliceStride( uint32 size, uint64 bindBytes )
        {
            SW_ASSERT( size <= bindBytes );
            return MathUtil::align( MathUtil::max( static_cast<uint64>( size ), bindBytes ), kAlignment );
        }

        /**
         * @brief GPU 가 다 읽은(`_retireSerial <= completedSerial`) 링 가운데 용량이 @p minCapacity 이상인 첫 링의 번호입니다. 없으면 링 수입니다.
         * @details 이번 프레임에 쓴 링은 `_retireSerial` 이 이번 프레임이라 고르지 않는다.
         */
        template <typename TRingList>
        static uint32 findReusableRing( const TRingList& listRing, uint64 completedSerial, uint64 minCapacity )
        {
            const uint32 count = static_cast<uint32>( listRing.size() );
            for ( uint32 ringIndex = 0; ringIndex < count; ++ringIndex )
            {
                if ( listRing[ringIndex]._retireSerial <= completedSerial && listRing[ringIndex]._capacity >= minCapacity )
                    return ringIndex;
            }
            return count;
        }
    };
} // namespace sw
