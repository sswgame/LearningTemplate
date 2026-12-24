#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUMeshletCulling.h"

namespace sw
{
    void GPUMeshletCulling::clear()
    {
        _listJob.clear();
        _listMeshlet.clear();
        _mapMeshletRange.clear();
        _argsCount = 0;
    }

    bool GPUMeshletCulling::tryAddJob( uint32 batchIndex, uint32 capacity, uint32 sectionFirstIndex, span<const shadermath::GPUMeshlet> listMeshlet )
    {
        const uint32 meshletCount = static_cast<uint32>( listMeshlet.size() );
        if ( capacity == 0 || meshletCount == 0 )
            return false;
        // 곱은 64 비트로 — 큰 배치에서 감겨 상한 아래로 보이지 않게 한다.
        const uint64 drawCount       = static_cast<uint64>( capacity ) * meshletCount;
        const bool   bOverBatchLimit = drawCount > kMaxDrawsPerBatch;
        const bool   bOverTotalLimit = _argsCount + drawCount + 1u > kMaxDraws;
        if ( bOverBatchLimit || bOverTotalLimit )
            return false;

        // 같은 자리에서 시작해도 길이가 다른 배치(메시 전체와 첫 구간)가 있다 — 담아 둔 것보다 길면 새로 담는다.
        MeshletRange& range = _mapMeshletRange[listMeshlet.data()];
        if ( range._count < meshletCount )
        {
            range = MeshletRange{ static_cast<uint32>( _listMeshlet.size() ), meshletCount };
            _listMeshlet.insert( _listMeshlet.end(), listMeshlet.begin(), listMeshlet.end() );
        }

        GPUMeshletDrawJob job{};
        job._batchIndex        = batchIndex;
        job._meshletBase       = range._base;
        job._meshletCount      = meshletCount;
        job._capacity          = capacity;
        job._argsOffset        = _argsCount;
        job._sectionFirstIndex = sectionFirstIndex;
        _listJob.push_back( job );
        _argsCount += 1u + job.getMaxDrawCount();
        return true;
    }
} // namespace sw
