#include "pch.h"

#include "GameFramework/Runtime/World/Spline/SplineRoadComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "GameFramework/Runtime/World/Spline/SplineComponent.h"

namespace sw
{
    namespace
    {
        struct SplineRoadComponentInternal
        {
            static constexpr float32 kMinLength = 1.0e-4f;
            /** @brief 단면 꺾은선의 점 수입니다(선분 아홉). 정점은 선분마다 두 개다(`SplineRoadComponent::kProfileVertexCount`). */
            static constexpr uint32 kProfilePointCount = 10;
            /** @brief 머티리얼 슬롯의 메시 구간 이름입니다. */
            static constexpr const utf8* kArrSlotName[SplineRoadShape::kMaxMaterialSlotCount] = { "slot0", "slot1", "slot2", "slot3", "slot4", "slot5", "slot6", "slot7" };

            /** @brief 단면 꺾은선의 점(옆 비킴, 높이)입니다. 왼쪽 경계석 바깥 아래에서 오른쪽 경계석 바깥 아래까지 간다. */
            static void makeProfile( const SplineRoadProfile& profile, float2 ( &outArrPoint )[kProfilePointCount] )
            {
                const float32 half                         = profile._width * 0.5f;
                const float32 shoulder                     = half + profile._shoulderWidth;
                const float32 outer                        = shoulder + profile._borderWidth;
                const float32 height                       = profile._borderHeight;
                const float2  arrPoint[kProfilePointCount] = {
                    {   -outer,   0.0f},
                    {   -outer, height},
                    {-shoulder, height},
                    {-shoulder,   0.0f},
                    {    -half,   0.0f},
                    {     half,   0.0f},
                    { shoulder,   0.0f},
                    { shoulder, height},
                    {    outer, height},
                    {    outer,   0.0f}
                };
                for ( uint32 index = 0; index < kProfilePointCount; ++index )
                {
                    outArrPoint[index] = arrPoint[index];
                }
            }

            /** @brief 진행 방향 @p tangent 에 수평으로 직각인 오른쪽 단위 벡터입니다(카트 트랙과 같은 (tz, 0, -tx)). 수직 접선이면 +X 입니다. */
            static float3 makeFlatRight( const float3& tangent )
            {
                const float32 length = MathUtil::sqrt( tangent._x * tangent._x + tangent._z * tangent._z );
                if ( length < kMinLength )
                    return float3{ 1.0f, 0.0f, 0.0f };
                return float3{ tangent._z / length, 0.0f, -tangent._x / length };
            }

            static MeshVertex makeVertex( const float3& position, const float3& normal, float32 u, float32 v )
            {
                MeshVertex vertex{};
                vertex._arrPosition[0] = position._x;
                vertex._arrPosition[1] = position._y;
                vertex._arrPosition[2] = position._z;
                vertex._arrNormal[0]   = normal._x;
                vertex._arrNormal[1]   = normal._y;
                vertex._arrNormal[2]   = normal._z;
                vertex._arrUV[0]       = u;
                vertex._arrUV[1]       = v;
                for ( float32& channel : vertex._arrColor )
                {
                    channel = 1.0f;
                }
                return vertex;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool SplineRoadSection::contains( float32 fraction ) const
    {
        if ( _to - _from >= 1.0f )
            return true;
        if ( _from <= _to )
            return _from <= fraction && fraction <= _to;
        return fraction >= _from || fraction <= _to; // 끝을 넘어 감긴 구간
    }

    bool SplineRoadShape::hasOrderedBankPoints() const
    {
        for ( size_t index = 1; index < _listBankPoint.size(); ++index )
        {
            if ( _listBankPoint[index]._at < _listBankPoint[index - 1]._at )
                return false;
        }
        return true;
    }

    float32 SplineRoadShape::computeBankAngle( float32 fraction, bool bClosed ) const
    {
        const size_t count = _listBankPoint.size();
        if ( count == 0 )
            return 0.0f;
        size_t next = 0;
        while ( next < count && _listBankPoint[next]._at <= fraction )
        {
            ++next;
        }
        const bool bBeforeFirst = next == 0;
        const bool bAfterLast   = next == count;
        if ( ( bBeforeFirst || bAfterLast ) && ( bClosed == false || count == 1 ) )
            return _listBankPoint[bBeforeFirst ? 0 : count - 1]._angle.radians();
        // 닫힌 곡선은 마지막 점에서 한 바퀴 뒤의 첫 점으로 섞는다.
        const SplineRoadBankPoint& from   = _listBankPoint[bBeforeFirst || bAfterLast ? count - 1 : next - 1];
        const SplineRoadBankPoint& to     = _listBankPoint[bBeforeFirst || bAfterLast ? 0 : next];
        const float32              fromAt = bBeforeFirst ? from._at - 1.0f : from._at;
        const float32              toAt   = bAfterLast ? to._at + 1.0f : to._at;
        const float32              span   = toAt - fromAt;
        const float32              alpha  = span > SplineRoadComponentInternal::kMinLength ? MathUtil::saturate( ( fraction - fromAt ) / span ) : 0.0f;
        return MathUtil::lerp( from._angle.radians(), to._angle.radians(), alpha );
    }

    uint32 SplineRoadShape::findMaterialSlot( float32 fraction ) const
    {
        for ( const SplineRoadSection& section : _listSection )
        {
            if ( section.contains( fraction ) )
                return MathUtil::min( section._materialSlot, kMaxMaterialSlotCount - 1 );
        }
        return 0;
    }

    const SplineRoadSection* SplineRoadShape::findSection( hashed_string id ) const
    {
        for ( const SplineRoadSection& section : _listSection )
        {
            if ( section._id == id )
                return &section;
        }
        return nullptr;
    }

    SplineRoadComponent::SplineRoadComponent()
        : _shape{}
        , _bFlattenTerrain{ false }
        , _terrainFalloff{ 4.0f }
        , _lastRevision{ 0 }
        , _listBaseHeight{}
        , _bReportedMissing{ false }
    {
        setCanEverTick( true );
    }

    void SplineRoadComponent::onPostLoad()
    {
        Component::onPostLoad();
        rebuildMesh();
        flattenTerrain();
    }

    void SplineRoadComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        rebuildMesh();
        flattenTerrain();
    }

    void SplineRoadComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameObject* const      pOwner  = getOwner();
        const SplineComponent* const pSpline = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
        if ( pSpline == nullptr || pSpline->getPathRevision() == _lastRevision )
            return;
        // 메시 컴포넌트 · 지형에 쓰는 일이라 틱 뒤로 미룬다(지형 쓰기는 틱 밖에서만).
        context.deferPostTickOnComponent( *this,
                                          []( SplineRoadComponent& road )
        {
            road.rebuildMesh();
            road.flattenTerrain();
        } );
    }

    void SplineRoadComponent::setShape( const SplineRoadShape& shape )
    {
        _shape = shape;
        rebuildMesh();
        flattenTerrain();
    }

    void SplineRoadComponent::rebuildMesh()
    {
        const GameObject* const      pOwner  = getOwner();
        const SplineComponent* const pSpline = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
        if ( pSpline == nullptr )
        {
            if ( _bReportedMissing == false )
            {
                _bReportedMissing = true;
                SW_LOG_ERROR_ID( "SplineRoadComponent.SplineMissing", "A SplineComponent is required on the same object - the road mesh is not built" );
            }
            return;
        }
        _lastRevision = pSpline->getPathRevision();
        MeshAssetData data;
        if ( buildMesh( pSpline->getLocalPath(), _shape, data ) == false )
        {
            if ( _bReportedMissing == false )
            {
                _bReportedMissing = true;
                SW_LOG_ERROR_ID( "SplineRoadComponent.ShapeUnusable", "The spline has no usable curve, or the road width, spacing or UV tiling is not above 0, or the bank points are out of order - the road mesh is not built" );
            }
            return;
        }
        _bReportedMissing           = false;
        const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        if ( mesh->setGeometry( std::move( data._listVertex ), std::move( data._listIndex ) ) == false || mesh->setSections( std::move( data._listSection ) ) == false )
            return; // 까닭은 메시가 남겼다
        // 같은 메시를 나눠 쓰고, 컴포넌트마다 자기 구간(`slot<k>`)을 자기 머티리얼로 그린다.
        pOwner->forEachComponentOfType<MeshComponent>( [&mesh]( MeshComponent* pMesh )
        { pMesh->setMesh( mesh ); } );
    }

    void SplineRoadComponent::flattenTerrain()
    {
        const GameObject* const      pOwner   = getOwner();
        const SplineComponent* const pSpline  = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
        const GameObjectManager*     pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( _bFlattenTerrain == false || pSpline == nullptr || pManager == nullptr || pSpline->getWorldPath().isValid() == false )
            return;
        const SplineSample      start    = pSpline->getWorldPath().sampleAtDistance( 0.0f );
        TerrainComponent* const pTerrain = TerrainComponent::findTerrainAt( *pManager, start._position._x, start._position._z );
        if ( pTerrain == nullptr )
            return; // 길 아래 지형이 없다
        const TerrainHeightfield& heightfield = pTerrain->getHeightfield();
        if ( _listBaseHeight.size() != heightfield.getHeightSamples().size() )
            _listBaseHeight = heightfield.getHeightSamples(); // 처음 깎을 때의 땅이 원본이다
        vector<float32>   listHeight;
        TerrainSampleRect rect;
        if ( flattenTerrainHeights( pSpline->getWorldPath(), _shape, _terrainFalloff, heightfield, _listBaseHeight, listHeight, rect ) == false || rect.isEmpty() )
            return;
        // 옛 자리를 원래 땅으로 돌리려면 사각형이 아니라 전체를 써야 한다(깎은 사본은 원본 위에서 다시 만들었다).
        TerrainSampleRect fullRect;
        fullRect.include( 0, 0 );
        fullRect.include( heightfield.getResolution() - 1, heightfield.getResolution() - 1 );
        (void)pTerrain->writeHeights( listHeight, fullRect ); // 실패는 지형이 남겼다
    }

    bool SplineRoadComponent::buildMesh( const SplinePath& path, const SplineRoadShape& shape, MeshAssetData& outData )
    {
        using Internal     = SplineRoadComponentInternal;
        outData            = MeshAssetData{};
        const bool bUsable = path.isValid() && path.getLength() > Internal::kMinLength && shape._sampleSpacing > 0.0f && shape._uvTileLength > 0.0f && shape._profile._width > 0.0f &&
                             shape.hasOrderedBankPoints();
        if ( bUsable == false )
            return false;

        float2 arrPoint[Internal::kProfilePointCount];
        Internal::makeProfile( shape._profile, arrPoint );
        float32 arrU[Internal::kProfilePointCount];
        arrU[0] = 0.0f;
        for ( uint32 index = 1; index < Internal::kProfilePointCount; ++index )
        {
            arrU[index] = arrU[index - 1] + float2::getDistance( arrPoint[index - 1], arrPoint[index] ) / shape._uvTileLength;
        }

        // 고리를 같은 간격으로 놓는다. 닫힌 곡선의 마지막 고리는 거리 = 길이(첫 고리와 같은 자리)라 v 가 끊기지 않는다.
        const float32 length    = path.getLength();
        const uint32  spanCount = static_cast<uint32>( MathUtil::max( 1.0f, MathUtil::ceil( length / shape._sampleSpacing ) ) );
        const float32 step      = length / static_cast<float32>( spanCount );
        const uint32  ringCount = spanCount + 1;
        outData._listVertex.reserve( static_cast<size_t>( ringCount ) * kProfileVertexCount );
        for ( uint32 ring = 0; ring < ringCount; ++ring )
        {
            const float32      distance  = step * static_cast<float32>( ring );
            const SplineSample sample    = path.sampleAtDistance( distance );
            const float3       flatRight = Internal::makeFlatRight( sample._tangent );
            const float3       flatUp    = sample._tangent.cross( flatRight ).normalize();
            const float32      angle     = shape.computeBankAngle( distance / length, path.isClosed() );
            const float3       right     = flatRight * MathUtil::cos( angle ) + flatUp * MathUtil::sin( angle );
            const float3       up        = flatUp * MathUtil::cos( angle ) - flatRight * MathUtil::sin( angle );
            const float32      v         = distance / shape._uvTileLength;
            for ( uint32 segment = 0; segment + 1 < Internal::kProfilePointCount; ++segment )
            {
                // 선분 (dx, dy) 의 바깥 노멀은 (-dy, dx) 이다. 위 면은 up, 경계석 옆면은 ±right 가 된다.
                const float2  delta         = arrPoint[segment + 1] - arrPoint[segment];
                const float32 segmentLength = delta.getLength();
                const float3  normal        = segmentLength > Internal::kMinLength ? ( right * ( -delta._y / segmentLength ) + up * ( delta._x / segmentLength ) ) : up;
                for ( uint32 end = 0; end < 2; ++end )
                {
                    const float2& point = arrPoint[segment + end];
                    outData._listVertex.push_back( Internal::makeVertex( sample._position + right * point._x + up * point._y, normal, arrU[segment + end], v ) );
                }
            }
        }

        // 삼각형은 슬롯마다 모은다. 감김은 (b - a) x (c - a) 가 면 노멀이다(진행 방향 x 단면 방향).
        vector<uint32> arrListSlotIndex[SplineRoadShape::kMaxMaterialSlotCount];
        for ( uint32 span = 0; span < spanCount; ++span )
        {
            const uint32    slot      = shape.findMaterialSlot( ( static_cast<float32>( span ) + 0.5f ) * step / length );
            vector<uint32>& listIndex = arrListSlotIndex[slot];
            for ( uint32 segment = 0; segment + 1 < Internal::kProfilePointCount; ++segment )
            {
                const uint32 a = span * kProfileVertexCount + segment * 2;
                const uint32 c = a + 1;
                const uint32 b = a + kProfileVertexCount;
                const uint32 d = b + 1;
                listIndex.insert( listIndex.end(), { a, b, c, c, b, d } );
            }
        }
        for ( uint32 slot = 0; slot < SplineRoadShape::kMaxMaterialSlotCount; ++slot )
        {
            if ( arrListSlotIndex[slot].empty() )
                continue;
            MeshSection section;
            section._name       = hashed_string( Internal::kArrSlotName[slot] );
            section._firstIndex = static_cast<uint32>( outData._listIndex.size() );
            section._indexCount = static_cast<uint32>( arrListSlotIndex[slot].size() );
            outData._listSection.push_back( section );
            outData._listIndex.insert( outData._listIndex.end(), arrListSlotIndex[slot].begin(), arrListSlotIndex[slot].end() );
        }
        return true;
    }

    bool SplineRoadComponent::flattenTerrainHeights( const SplinePath& worldPath, const SplineRoadShape& shape, float32 falloffWidth, const TerrainHeightfield& heightfield,
                                                     const vector<float32>& listBaseHeight, vector<float32>& outListHeight, TerrainSampleRect& outRect )
    {
        using Internal          = SplineRoadComponentInternal;
        using TablePoint        = SplinePath::TablePoint;
        outRect                 = TerrainSampleRect{};
        const uint32 resolution = heightfield.getResolution();
        const bool   bUsable    = heightfield.isValid() && listBaseHeight.size() == static_cast<size_t>( resolution ) * resolution && worldPath.isValid() &&
                             worldPath.getLength() > Internal::kMinLength && shape.hasOrderedBankPoints();
        if ( bUsable == false )
            return false;
        outListHeight = listBaseHeight;

        const float32 halfExtent = shape._profile.getHalfExtent();
        const float32 falloff    = MathUtil::max( 0.0f, falloffWidth );
        const float32 reach      = halfExtent + falloff;
        const float3& origin     = heightfield.getOrigin();
        const float2& cellSize   = heightfield.getCellSize();
        // 샘플마다 가장 가까운 구간의 (수평 거리², 옆 비킴, 가운데 높이, 비율)을 고른다.
        vector<float32> listBestDistSq( listBaseHeight.size(), MathUtil::kMaxFloat );
        vector<float3>  listBest( listBaseHeight.size() );

        const vector<TablePoint>& listPoint = worldPath.getTablePoints();
        const size_t              spanCount = worldPath.isClosed() ? listPoint.size() : listPoint.size() - 1;
        const float32             length    = worldPath.getLength();
        for ( size_t spanIndex = 0; spanIndex < spanCount; ++spanIndex )
        {
            const bool        bClosing   = spanIndex + 1 == listPoint.size();
            const TablePoint& from       = listPoint[spanIndex];
            const TablePoint& to         = listPoint[bClosing ? 0 : spanIndex + 1];
            const float32     toDistance = bClosing ? length : to._distance;
            const float32     deltaX     = to._position._x - from._position._x;
            const float32     deltaZ     = to._position._z - from._position._z;
            const float32     lengthSq   = deltaX * deltaX + deltaZ * deltaZ;
            if ( lengthSq < Internal::kMinLength )
                continue;
            const float32 spanLength = MathUtil::sqrt( lengthSq );
            const float32 minX       = MathUtil::min( from._position._x, to._position._x ) - reach;
            const float32 maxX       = MathUtil::max( from._position._x, to._position._x ) + reach;
            const float32 minZ       = MathUtil::min( from._position._z, to._position._z ) - reach;
            const float32 maxZ       = MathUtil::max( from._position._z, to._position._z ) + reach;
            const int32   lastSample = static_cast<int32>( resolution ) - 1;
            const int32   fromX      = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( minX - origin._x ) / cellSize._x ) ), 0, lastSample );
            const int32   toX        = MathUtil::clamp( static_cast<int32>( MathUtil::ceil( ( maxX - origin._x ) / cellSize._x ) ), 0, lastSample );
            const int32   fromZ      = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( minZ - origin._z ) / cellSize._y ) ), 0, lastSample );
            const int32   toZ        = MathUtil::clamp( static_cast<int32>( MathUtil::ceil( ( maxZ - origin._z ) / cellSize._y ) ), 0, lastSample );
            for ( int32 sampleZ = fromZ; sampleZ <= toZ; ++sampleZ )
            {
                for ( int32 sampleX = fromX; sampleX <= toX; ++sampleX )
                {
                    const float3  position = heightfield.getSamplePosition( static_cast<uint32>( sampleX ), static_cast<uint32>( sampleZ ) );
                    const float32 rawAlpha = ( ( position._x - from._position._x ) * deltaX + ( position._z - from._position._z ) * deltaZ ) / lengthSq;
                    // 열린 곡선의 양 끝 너머는 깎지 않는다.
                    const bool bPastStart = worldPath.isClosed() == false && spanIndex == 0 && rawAlpha < 0.0f;
                    const bool bPastEnd   = worldPath.isClosed() == false && spanIndex + 1 == spanCount && rawAlpha > 1.0f;
                    if ( bPastStart || bPastEnd )
                        continue;
                    const float32 alpha  = MathUtil::saturate( rawAlpha );
                    const float32 nearX  = from._position._x + deltaX * alpha;
                    const float32 nearZ  = from._position._z + deltaZ * alpha;
                    const float32 distSq = ( position._x - nearX ) * ( position._x - nearX ) + ( position._z - nearZ ) * ( position._z - nearZ );
                    const size_t  index  = static_cast<size_t>( sampleZ ) * resolution + static_cast<size_t>( sampleX );
                    if ( distSq > reach * reach || distSq >= listBestDistSq[index] )
                        continue;
                    const float32 lateral = ( ( position._x - nearX ) * deltaZ - ( position._z - nearZ ) * deltaX ) / spanLength; // 오른쪽 (dz, -dx) 이 +
                    listBestDistSq[index] = distSq;
                    listBest[index]       = float3{ lateral, MathUtil::lerp( from._position._y, to._position._y, alpha ), MathUtil::lerp( from._distance, toDistance, alpha ) / length };
                }
            }
        }

        for ( uint32 sampleZ = 0; sampleZ < resolution; ++sampleZ )
        {
            for ( uint32 sampleX = 0; sampleX < resolution; ++sampleX )
            {
                const size_t index = static_cast<size_t>( sampleZ ) * resolution + sampleX;
                if ( listBestDistSq[index] == MathUtil::kMaxFloat )
                    continue;
                const float3& best       = listBest[index];
                const float32 side       = MathUtil::abs( best._x );
                const float32 edge       = MathUtil::clamp( best._x, -halfExtent, halfExtent );
                const float32 roadHeight = best._y + edge * MathUtil::tan( shape.computeBankAngle( best._z, worldPath.isClosed() ) );
                const float32 weight     = side <= halfExtent || falloff <= 0.0f ? 1.0f : 1.0f - MathUtil::smoothstep( 0.0f, 1.0f, ( side - halfExtent ) / falloff );
                outListHeight[index]     = MathUtil::lerp( listBaseHeight[index], roadHeight, weight );
                outRect.include( sampleX, sampleZ );
            }
        }
        return true;
    }
} // namespace sw
