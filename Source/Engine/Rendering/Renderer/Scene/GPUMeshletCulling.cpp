#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUMeshletCulling.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/View/LODView.h"

namespace sw
{
    uint32 GPUMeshletDrawJob::getArgsElementCount() const
    {
        // 스크래치는 마스크 낱말과 시작 자리 낱말 둘이다. 인자 버퍼가 원소(20 바이트) 단위라 올림한다.
        constexpr uint32 kElementBytes = static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) );
        const uint32     scratchBytes  = 2u * getMaskWordCount() * static_cast<uint32>( sizeof( uint32 ) );
        return 1u + getMaxDrawCount() + ( scratchBytes + kElementBytes - 1u ) / kElementBytes;
    }

    optional<uint32> GPUMeshletCulling::findViewIndex( uint32 cullSlot, uint32 mainSlot, uint32 sunSlotBase, uint32 sunSlotCount )
    {
        if ( cullSlot == mainSlot )
            return 0u;
        const uint32 sunViews = MathUtil::min( sunSlotCount, kViewCount - 1u );
        if ( sunSlotBase <= cullSlot && cullSlot < sunSlotBase + sunViews )
            return 1u + cullSlot - sunSlotBase;
        return nullopt;
    }

    float4 GPUMeshletCulling::makeConeView( const float4x4& viewProj, const float3& eye )
    {
        float32 arrDepthRow[4];
        float32 scaleY = 0.0f;
        LODView::computeProjectionTerms( viewProj, arrDepthRow, scaleY );
        const float32 depthSlopeSquared = arrDepthRow[0] * arrDepthRow[0] + arrDepthRow[1] * arrDepthRow[1] + arrDepthRow[2] * arrDepthRow[2];
        if ( depthSlopeSquared > MathUtil::kEpsilon )
            return float4{ eye, 1.0f };
        // 직교 투영의 클립 z 열이 시선 방향이다(표준 깊이 — 멀수록 크다).
        const float3 direction{ viewProj._13, viewProj._23, viewProj._33 };
        if ( direction.getLengthSquared() <= MathUtil::kEpsilon * MathUtil::kEpsilon )
            return float4{ eye, 0.0f };
        return float4{ direction.normalized(), 2.0f };
    }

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
        const uint64 drawCount = static_cast<uint64>( capacity ) * meshletCount;
        if ( drawCount > kMaxDrawsPerBatch )
            return false;
        GPUMeshletDrawJob job{};
        job._batchIndex        = batchIndex;
        job._meshletCount      = meshletCount;
        job._capacity          = capacity;
        job._argsOffset        = _argsCount;
        job._sectionFirstIndex = sectionFirstIndex;
        if ( _argsCount + job.getArgsElementCount() > kMaxArgsElements )
            return false;

        // 같은 자리에서 시작해도 길이가 다른 배치(메시 전체와 첫 구간)가 있다 — 담아 둔 것보다 길면 새로 담는다.
        MeshletRange& range = _mapMeshletRange[listMeshlet.data()];
        if ( range._count < meshletCount )
        {
            range = MeshletRange{ static_cast<uint32>( _listMeshlet.size() ), meshletCount };
            _listMeshlet.insert( _listMeshlet.end(), listMeshlet.begin(), listMeshlet.end() );
        }

        job._meshletBase = range._base;
        _listJob.push_back( job );
        _argsCount += job.getArgsElementCount();
        return true;
    }
} // namespace sw
