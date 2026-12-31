#include "pch.h"

#include "Dev/Tools/Client/DebugDraw/DebugDrawOcclusion.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"

namespace sw
{
    DebugDrawOcclusion::DebugDrawOcclusion( const DebugDrawQueueSubsystem& queue, shared_ptr<const OcclusionTileSnapshot> pSnapshot )
        : _queue{ queue }
        , _pSnapshot{ pSnapshot != nullptr && pSnapshot->isValid() ? std::move( pSnapshot ) : nullptr }
        , _uniqueOccludedCategory{ queue.getOccludedCategories() }
    {
    }

    shared_ptr<const OcclusionTileSnapshot> DebugDrawOcclusion::findMainViewSnapshot()
    {
        const FrameRenderer* const pRenderer = engine::EngineScopeUtil::findSubsystem<FrameRenderer>();
        return pRenderer != nullptr ? pRenderer->getGPUCulling().getOcclusion().getSnapshot() : nullptr;
    }

    void DebugDrawOcclusion::appendVisibleSegments( ViewDimension dimension, vector<DebugLine>& outListLine ) const
    {
        if ( _pSnapshot == nullptr || _uniqueOccludedCategory.empty() )
        {
            _queue.appendVisibleSegments( dimension, outListLine );
            return;
        }
        vector<DebugLine> listLine;
        _queue.appendVisibleSegments( dimension, listLine );
        outListLine.reserve( outListLine.size() + listLine.size() );
        for ( const DebugLine& line : listLine )
        {
            if ( ContainerUtil::contains( _uniqueOccludedCategory, line._category ) )
                appendVisibleParts( line, outListLine );
            else
                outListLine.push_back( line );
        }
    }

    bool DebugDrawOcclusion::isOccluded( const hashed_string& category, const float3& position ) const
    {
        return _pSnapshot != nullptr && ContainerUtil::contains( _uniqueOccludedCategory, category ) && OcclusionTileSnapshot::isSphereOccluded( *_pSnapshot, position, 0.0f );
    }

    void DebugDrawOcclusion::appendVisibleParts( const DebugLine& line, vector<DebugLine>& outListLine ) const
    {
        const OcclusionTileSnapshot& snapshot = *_pSnapshot;
        float2                       screenFrom;
        float2                       screenTo;
        if ( SceneViewQuery::projectSegment( snapshot._viewProj, line._from, line._to, float2{ 0.0f, 0.0f }, float2{ snapshot._depthWidth, snapshot._depthHeight }, screenFrom, screenTo ) == false )
            return; // 카메라 뒤다
        // shortcut: 가려진 경계가 타일(16 px)만큼 거칠고, 타일의 가장 먼 깊이로 재 물체 윤곽 근처는 보인다. 픽셀 단위가 필요하면 캔버스에 깊이 테스트를 더한다.
        const float32 tileCount = ( screenTo - screenFrom ).getLength() / static_cast<float32>( snapshot._tileSize );
        const uint32  partCount = static_cast<uint32>( MathUtil::min( tileCount, static_cast<float32>( snapshot._columns + snapshot._rows ) ) ) + 1u; // 화면을 가로지르는 선이 지나는 타일 수보다 잘게 나누지 않는다
        const float3  step      = ( line._to - line._from ) * ( 1.0f / static_cast<float32>( partCount ) );
        bool          bJoined   = false; // 앞 토막이 보였다 — 이어 붙여 선분 수를 늘리지 않는다
        for ( uint32 partIndex = 0; partIndex < partCount; ++partIndex )
        {
            const float3 from = line._from + step * static_cast<float32>( partIndex );
            if ( OcclusionTileSnapshot::isSphereOccluded( snapshot, from + step * 0.5f, 0.0f ) )
            {
                bJoined = false;
                continue;
            }
            if ( bJoined == false )
            {
                DebugLine& part = outListLine.emplace_back( line );
                part._from      = from;
            }
            outListLine.back()._to = partIndex + 1 == partCount ? line._to : from + step;
            bJoined                = true;
        }
    }
} // namespace sw
