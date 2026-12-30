/**
 * @file SurfaceDeformGridTestAccess.h
 * @brief 표면 변형 격자(`SurfaceDeformGrid`)와 서브시스템의 비공개 칸을 테스트가 읽는 자리입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Surface/SurfaceDeformGrid.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"

namespace sw::test
{
    /** @brief 격자의 칸 목록을 `PROPERTY( NoSave )` 개발 구성 칸으로 읽습니다. */
    struct SurfaceDeformGridTestAccess
    {
        static constexpr const utf8* kTexelListField      = "_listTexel";
        static constexpr const utf8* kActiveTileListField = "_listActiveTile";

        /** @brief 자국이 남았다고 적힌 타일 수입니다(메우기가 읽는 타일). */
        static uint32 countActiveTiles( const SurfaceDeformGrid& grid )
        {
            uint32 tileCount = 0;
            for ( const uint8 bActive : ReflectedFieldRead::readReference<vector<uint8>>( grid, kActiveTileListField ) )
            {
                tileCount += bActive == SW_TRUE ? 1u : 0u;
            }
            return tileCount;
        }

        /** @brief 높이가 0 이 아닌 칸 수입니다. */
        static uint32 countActiveTexels( const SurfaceDeformGrid& grid )
        {
            uint32 activeCount = 0;
            for ( const SurfaceDeformGrid::Texel& texel : ReflectedFieldRead::readReference<vector<SurfaceDeformGrid::Texel>>( grid, kTexelListField ) )
            {
                activeCount += texel._height != 0.0f ? 1u : 0u;
            }
            return activeCount;
        }
        /** @brief 가장 깊은 꺼짐(m, 0 이상)입니다. */
        static float32 computeMaxDepth( const SurfaceDeformGrid& grid )
        {
            float32 deepest = 0.0f;
            for ( const SurfaceDeformGrid::Texel& texel : ReflectedFieldRead::readReference<vector<SurfaceDeformGrid::Texel>>( grid, kTexelListField ) )
            {
                deepest = MathUtil::max( deepest, -texel._height );
            }
            return deepest;
        }

        /** @brief 젖음이 0 이 아닌 칸 수입니다. */
        static uint32 countWetTexels( const SurfaceDeformGrid& grid )
        {
            uint32 wetCount = 0;
            for ( const SurfaceDeformGrid::Texel& texel : ReflectedFieldRead::readReference<vector<SurfaceDeformGrid::Texel>>( grid, kTexelListField ) )
            {
                wetCount += texel._wet > 0.0f ? 1u : 0u;
            }
            return wetCount;
        }

        /** @brief 물결의 높이가 0 이 아닌 칸 수입니다. 칸 가운데마다 `getRippleHeightAt` 을 읽는다. */
        static uint32 countRippleTexels( const SurfaceDeformGrid& grid )
        {
            const float32 texelSize   = grid.getExtent() / static_cast<float32>( grid.getResolution() );
            const float2  origin      = grid.getOrigin();
            uint32        activeCount = 0;
            for ( uint32 z = 0; z < grid.getResolution(); ++z )
            {
                for ( uint32 x = 0; x < grid.getResolution(); ++x )
                {
                    const float32 height = grid.getRippleHeightAt( origin._x + ( static_cast<float32>( x ) + 0.5f ) * texelSize, origin._y + ( static_cast<float32>( z ) + 0.5f ) * texelSize );
                    activeCount += height != 0.0f ? 1u : 0u;
                }
            }
            return activeCount;
        }
    };

    /** @brief 표면 변형 서브시스템의 비공개 칸을 읽습니다. */
    struct SurfaceDeformSubsystemTestAccess
    {
        static const SurfaceDeformGrid& getGrid( const SurfaceDeformSubsystem& deform ) { return ReflectedFieldRead::readReference<SurfaceDeformGrid>( deform, "_grid" ); }
        static uint32                   getRippleCount( const SurfaceDeformSubsystem& deform ) { return ReflectedFieldRead::read<uint32>( deform, "_rippleCount" ); }
    };
} // namespace sw::test
