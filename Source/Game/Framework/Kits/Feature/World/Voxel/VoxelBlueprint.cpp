#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlueprint.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

namespace sw
{
    VoxelBlueprint::VoxelBlueprint()
        : _listCell{}
    {
    }

    uint32 VoxelBlueprint::capture( const VoxelWorld& world, const VoxelCoord& anchor, int32 radius, int32 height )
    {
        _listCell.clear();
        // 아래에서 위로 담아 붙여넣을 때 모래 같은 떨어지는 블록이 받침 뒤에 놓인다.
        for ( int32 offsetY = 0; offsetY < height; ++offsetY )
        {
            for ( int32 offsetZ = -radius; offsetZ <= radius; ++offsetZ )
            {
                for ( int32 offsetX = -radius; offsetX <= radius; ++offsetX )
                {
                    const VoxelCoord      offset{ offsetX, offsetY, offsetZ };
                    const VoxelBlockIndex block = world.getBlock( anchor + offset );
                    if ( block != kVoxelAirBlock )
                        _listCell.push_back( VoxelBlueprintCell{ offset, block } );
                }
            }
        }
        return static_cast<uint32>( _listCell.size() );
    }
} // namespace sw
