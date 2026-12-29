/**
 * @file GPUMeshVertexPoolTestAccess.h
 * @brief 테스트가 `GPUMeshVertexPool` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshVertexPool.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GPUMeshVertexPoolTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 정점 풀의 복사 대기 목록을 `PROPERTY( Transient )` 칸으로 읽습니다. */
    struct GPUMeshVertexPoolTestAccess
    {
        static constexpr const utf8* kLiveVertexCountField = "_liveVertexCount";
        static constexpr const utf8* kGetCapacity = "getCapacity";

        static constexpr const utf8* kPendingCopyListField = "_listPendingCopy";

        static uint32 getPendingCopyCount( const GPUMeshVertexPool& pool )
        {
            return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<GPUMeshVertexPool::PendingCopy>>( pool, kPendingCopyListField ).size() );
        }
        static uint32 getVertexCount( const GPUMeshVertexPool& self ) { return test::ReflectedFieldRead::read<uint32>( self, kLiveVertexCountField ); }
        static uint32 getCapacity( const GPUMeshVertexPool& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetCapacity ); }
    };
} // namespace sw
