/**
 * @file TerrainComponentTestAccess.h
 * @brief 테스트가 `TerrainComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Engine/World/Environment/Terrain/TerrainComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TerrainComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 지형의 청크 목록 · 메시 만든 수를 `PROPERTY( Transient )` 칸으로 읽습니다. */
    struct TerrainComponentTestAccess
    {
        static constexpr const utf8* kListStaleChunkField = "_listStaleChunk";
        static constexpr const utf8* kGetChunkLOD = "getChunkLOD";
        static constexpr const utf8* kReloadTerrain = "reloadTerrain";

        static constexpr const utf8* kChunkListField      = "_listChunk";
        static constexpr const utf8* kMeshBuildCountField = "_chunkMeshBuildCount";

        static uint32 getChunkVertexCount( const TerrainComponent& terrain, uint32 chunkX, uint32 chunkZ )
        {
            const vector<TerrainComponent::Chunk>& listChunk = test::ReflectedFieldRead::readReference<vector<TerrainComponent::Chunk>>( terrain, kChunkListField );
            return listChunk[static_cast<size_t>( chunkZ ) * terrain.getChunkLayout()._chunkCountX + chunkX]._vertexCount;
        }
        /** @brief 지금까지 CPU 로 새로 만든 청크 메시 수입니다(들고 있던 메시를 꺼낸 것은 세지 않는다). */
        static uint64 getChunkMeshBuildCount( const TerrainComponent& terrain ) { return test::ReflectedFieldRead::readReference<DevCounter>( terrain, kMeshBuildCountField ).get(); }
        static uint32 getStaleChunkCount( const TerrainComponent& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<uint32>>( self, kListStaleChunkField ).size() ); }
        static uint32 getChunkLOD( const TerrainComponent& self, uint32 chunkX, uint32 chunkZ ) { return test::ReflectedMethod<uint32( uint32, uint32 )>::call( self, kGetChunkLOD, chunkX, chunkZ ); }
        static bool   reloadTerrain( TerrainComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kReloadTerrain ); }
    };
} // namespace sw
