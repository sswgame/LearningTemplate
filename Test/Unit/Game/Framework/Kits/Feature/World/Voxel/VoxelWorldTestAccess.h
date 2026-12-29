/**
 * @file VoxelWorldTestAccess.h
 * @brief 테스트가 `VoxelWorld` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

#if defined( SW_SHIPPING )
    #error "VoxelWorldTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VoxelWorldTestAccess @brief `VoxelWorld` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VoxelWorldTestAccess
    {
        static bool loadChunk( VoxelWorld& self, int32 chunkX, int32 chunkZ ) { return self.loadChunk( chunkX, chunkZ ); }
        static void unloadChunk( VoxelWorld& self, int32 chunkX, int32 chunkZ ) { self.unloadChunk( chunkX, chunkZ ); }
        static bool isChunkResident( const VoxelWorld& self, int32 chunkX, int32 chunkZ ) { return self.isChunkResident( chunkX, chunkZ ); }
        static bool setBlock( VoxelWorld& self, int32 x, int32 y, int32 z, VoxelBlockIndex block ) { return self.setBlock( x, y, z, block ); }
    };
} // namespace sw
