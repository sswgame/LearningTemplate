/**
 * @file CrowdGridLayout.h
 * @brief 부하 시나리오의 군중 스포너가 N 개를 상자 안 정사각 격자 칸 가운데에 세우는 배치입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /**
     * @struct CrowdGridLayout
     * @brief 반폭 `_halfExtent` 상자를 한 변 ceil(sqrt(N)) 칸으로 나눕니다. 칸 가운데에 세워 처음부터 겹치지 않는다(군중이 밀어내는 데 프레임을 쓰지 않는다).
     */
    struct CrowdGridLayout
    {
        float32 _halfExtent{ 0.0f };
        float32 _spacing{ 0.0f };
        uint32  _columns{ 0 };

        CrowdGridLayout( uint32 count, float32 halfExtent )
            : _halfExtent{ halfExtent }
            , _spacing{ 0.0f }
            , _columns{ MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( MathUtil::sqrt( static_cast<float32>( count ) ) ) ) }
        {
            if ( _columns > 0 )
                _spacing = ( 2.0f * _halfExtent ) / static_cast<float32>( _columns );
        }

        /** @brief @p index 번째 칸 가운데의 상자 가운데 기준 XZ 오프셋입니다(y 는 0). 개수가 0 인 배치에는 부르지 않는다. */
        float3 computeCellOffset( uint32 index ) const
        {
            const float32 offsetX = -_halfExtent + _spacing * ( static_cast<float32>( index % _columns ) + 0.5f );
            const float32 offsetZ = -_halfExtent + _spacing * ( static_cast<float32>( index / _columns ) + 0.5f );
            return float3{ offsetX, 0.0f, offsetZ };
        }
    };
} // namespace sw
