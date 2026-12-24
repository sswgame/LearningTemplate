#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelRayHit.h"

#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

namespace sw
{
    namespace
    {
        struct VoxelRaycastInternal
        {
            /** @brief 한 축의 걸음 준비 값입니다. 다음 셀 경계까지의 t 와 셀 하나를 건너는 t 를 가집니다. */
            static void prepareAxis( float32 origin, float32 direction, int32 cell, int32& outStep, float32& outNextT, float32& outDeltaT )
            {
                if ( MathUtil::abs( direction ) < 1.0e-8f )
                {
                    outStep   = 0;
                    outNextT  = MathUtil::kMaxFloat;
                    outDeltaT = MathUtil::kMaxFloat;
                    return;
                }
                outStep                = direction > 0.0f ? 1 : -1;
                const float32 boundary = direction > 0.0f ? static_cast<float32>( cell + 1 ) : static_cast<float32>( cell );
                outNextT               = ( boundary - origin ) / direction;
                outDeltaT              = MathUtil::abs( 1.0f / direction );
            }

            static bool isStopBlock( const VoxelWorld& world, VoxelBlockIndex block, bool bHitNonSolid )
            {
                if ( block == kVoxelAirBlock )
                    return false;
                if ( bHitNonSolid || world.getCatalog() == nullptr )
                    return true;
                const VoxelBlockDef* const pBlock = world.getCatalog()->findBlock( block );
                if ( pBlock == nullptr )
                    return false;
                // 몸은 지나가도 손으로 겨누는 블록(횃불 · 스위치 · 전선)에서 멈춘다. 물 · 용암은 부수지 못해 지나간다.
                const bool bHandled = pBlock->_signal != VoxelSignalRole::None || pBlock->_light > 0;
                return pBlock->_bSolid || ( pBlock->_bBreakable && bHandled );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool VoxelRayHit::raycast( const VoxelWorld& world, const float3& origin, const float3& direction, float32 maxDistance, VoxelRayHit& outHit, bool bHitNonSolid )
    {
        const float32 length = direction.getLength();
        if ( length < 1.0e-8f || maxDistance <= 0.0f )
            return false;
        const float3 dir = direction * ( 1.0f / length );

        VoxelCoord cell{ GridTopology::floorToCoordinate( origin._x ), GridTopology::floorToCoordinate( origin._y ),
                         GridTopology::floorToCoordinate( origin._z ) };
        int32      stepX  = 0;
        int32      stepY  = 0;
        int32      stepZ  = 0;
        float32    nextX  = 0.0f;
        float32    nextY  = 0.0f;
        float32    nextZ  = 0.0f;
        float32    deltaX = 0.0f;
        float32    deltaY = 0.0f;
        float32    deltaZ = 0.0f;
        VoxelRaycastInternal::prepareAxis( origin._x, dir._x, cell._x, stepX, nextX, deltaX );
        VoxelRaycastInternal::prepareAxis( origin._y, dir._y, cell._y, stepY, nextY, deltaY );
        VoxelRaycastInternal::prepareAxis( origin._z, dir._z, cell._z, stepZ, nextZ, deltaZ );

        VoxelCoord previous = cell;
        VoxelCoord normal{};
        float32    distance = 0.0f;
        while ( distance <= maxDistance )
        {
            const VoxelBlockIndex block = world.getBlock( cell );
            if ( VoxelRaycastInternal::isStopBlock( world, block, bHitNonSolid ) )
            {
                outHit._block      = cell;
                outHit._previous   = previous;
                outHit._normal     = normal;
                outHit._distance   = distance;
                outHit._blockIndex = block;
                return true;
            }
            previous = cell;
            if ( nextX <= nextY && nextX <= nextZ )
            {
                cell._x += stepX;
                distance = nextX;
                nextX += deltaX;
                normal = VoxelCoord{ -stepX, 0, 0 };
            }
            else if ( nextY <= nextZ )
            {
                cell._y += stepY;
                distance = nextY;
                nextY += deltaY;
                normal = VoxelCoord{ 0, -stepY, 0 };
            }
            else
            {
                cell._z += stepZ;
                distance = nextZ;
                nextZ += deltaZ;
                normal = VoxelCoord{ 0, 0, -stepZ };
            }
            // 월드의 위쪽이나 아래쪽으로 완전히 빠져나가면 더 볼 것이 없다.
            const bool bLeftBelow = cell._y < 0 && stepY < 0;
            const bool bLeftAbove = cell._y >= world.getSizeY() && stepY > 0;
            if ( bLeftBelow || bLeftAbove )
                return false;
        }
        return false;
    }
} // namespace sw
