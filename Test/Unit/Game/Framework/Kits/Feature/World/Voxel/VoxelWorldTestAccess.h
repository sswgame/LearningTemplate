/**
 * @file VoxelWorldTestAccess.h
 * @brief 테스트가 `VoxelWorld` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "VoxelWorldTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct VoxelWorldTestAccess @brief `VoxelWorld` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VoxelWorldTestAccess
    {
        static constexpr const utf8* kLoadChunk = "loadChunk";
        static constexpr const utf8* kUnloadChunk = "unloadChunk";
        static constexpr const utf8* kIsChunkResident = "isChunkResident";

        static bool loadChunk( VoxelWorld& self, int32 chunkX, int32 chunkZ ) { return test::ReflectedMethod<bool( int32, int32 )>::call( self, kLoadChunk, chunkX, chunkZ ); }
        static void unloadChunk( VoxelWorld& self, int32 chunkX, int32 chunkZ ) { test::ReflectedMethod<void( int32, int32 )>::call( self, kUnloadChunk, chunkX, chunkZ ); }
        static bool isChunkResident( const VoxelWorld& self, int32 chunkX, int32 chunkZ ) { return test::ReflectedMethod<bool( int32, int32 )>::call( self, kIsChunkResident, chunkX, chunkZ ); }
        static bool setBlock( VoxelWorld& self, int32 x, int32 y, int32 z, VoxelBlockIndex block ) { return self.setBlock( VoxelCoord{ x, y, z }, block ); }
    };
} // namespace sw
