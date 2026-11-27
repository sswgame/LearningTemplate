#include "pch.h"

#include "GameFramework/Developer/World/Spline/SplineRoadBuilder.h"

#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "GameFramework/Runtime/World/Spline/SplineComponent.h"
#include "GameFramework/Runtime/World/Spline/SplinePath.h"
#include "GameFramework/Runtime/World/Spline/SplineRoadComponent.h"

// 개발 구성에만 있다(GameFrameworkDev 모듈, 매니페스트가 배포에서 끈다). 배포의 길은 쿠킹이 구운 메시만 읽는다.
namespace sw
{
    namespace
    {
        struct SplineRoadBuilderInternal
        {
            static constexpr float32 kMinLength = 1.0e-4f;
            /** @brief 단면 꺾은선의 점 수입니다(선분 아홉). 정점은 선분마다 두 개다(`SplineRoadBuilder::kProfileVertexCount`). */
            static constexpr uint32 kProfilePointCount = 10;
            /** @brief 머티리얼 슬롯의 메시 구간 이름입니다. */
            static constexpr const utf8* kArrSlotName[SplineRoadShape::kMaxMaterialSlotCount] = { "slot0", "slot1", "slot2", "slot3", "slot4", "slot5", "slot6", "slot7" };
            /** @brief 길 엔티티를 가르는 원소 이름(타입 이름)입니다. 쿠킹 변환과 곁 출력이 같은 엔티티를 고른다. */
            static constexpr const utf8* kRoadTypeName   = "SplineRoadComponent";
            static constexpr const utf8* kSplineTypeName = "SplineComponent";
            /** @brief 쿠킹이 더하는 충돌 컴포넌트의 이름입니다(오브젝트 안의 컴포넌트 키). */
            static constexpr const utf8* kCollisionComponentName = "SplineRoadCollision";
            /** @brief 충돌 컴포넌트가 스플라인에서 옮겨 적는 자세 칸입니다 — 길 메시는 스플라인 로컬이다. */
            static constexpr const utf8* kArrPoseAttribute[] = { "_localPosition", "_localRotation", "_localScale", "_attachOwner", "_attachOwnerID", "_attachComponent" };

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

            /** @brief 엔티티 상태에 길 컴포넌트가 있으면 true 입니다(짓지 않고 글만 본다). */
            static bool isRoadNode( const SceneDocument::SceneObjectNode& node ) { return node._sceneInstance.empty() && node._embeddedXML.find( kRoadTypeName ) != string::npos; }

            /** @brief 길 하나의 메시 @p road 를 @p inoutBaked 뒤에 붙입니다. 구간은 길 전체(@p sectionName)와 슬롯마다(`<이름>_slot<k>`)입니다. */
            static void appendRoad( const MeshAssetData& road, const hashed_string& sectionName, MeshAssetData& inoutBaked )
            {
                const uint32 vertexBase = static_cast<uint32>( inoutBaked._listVertex.size() );
                const uint32 indexBase  = static_cast<uint32>( inoutBaked._listIndex.size() );
                inoutBaked._listVertex.insert( inoutBaked._listVertex.end(), road._listVertex.begin(), road._listVertex.end() );
                for ( const uint32 index : road._listIndex )
                {
                    inoutBaked._listIndex.push_back( vertexBase + index );
                }
                MeshSection whole;
                whole._name       = sectionName;
                whole._firstIndex = indexBase;
                whole._indexCount = static_cast<uint32>( road._listIndex.size() );
                inoutBaked._listSection.push_back( whole );
                for ( const MeshSection& slot : road._listSection )
                {
                    StringBuilder<constant::buffer::kMax128> name;
                    name.appendFormat( "%#_%#", sectionName.view(), slot._name.view() );
                    MeshSection section = slot;
                    section._name       = hashed_string( name.view() );
                    section._firstIndex = indexBase + slot._firstIndex;
                    inoutBaked._listSection.push_back( section );
                }
            }
        };

        /**
         * @class SplineRoadPreview
         * @brief 구운 메시가 없는 길을 그 자리에서 짓는 개발 구현입니다(`ISplineRoadPreview`). 상태가 없다 — 길마다의 상태는 길이 든다(`SplineRoadPreviewState`).
         */
        class SplineRoadPreview final : public ISplineRoadPreview
        {
        public:
            void rebuild( SplineRoadComponent& road ) override
            {
                rebuildMesh( road );
                flattenTerrain( road );
            }

            void onTick( SplineRoadComponent& road, TickContext& context ) override
            {
                const GameObject* const      pOwner  = road.getOwner();
                const SplineComponent* const pSpline = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
                if ( pSpline == nullptr )
                    return;
                const SplineRoadPreviewState& state = road.getPreviewState();
                // 지형이 늦게 읽혔거나 다시 읽혔으면(세대가 바뀌었으면) 레이어를 다시 넣는다. 깎기를 끈 길은 곡선 번호만 본다.
                const TerrainComponent* const pTerrain      = road.isTerrainFlattened() ? findTerrain( road ) : nullptr;
                const bool                    bTerrainStale = pTerrain != nullptr && ( pTerrain != state._pLayerTerrain || pTerrain->getHeightfieldGeneration() != state._layerTerrainGeneration );
                if ( pSpline->getPathRevision() == state._lastRevision && bTerrainStale == false )
                    return;
                // 메시 컴포넌트 · 지형에 쓰는 일이라 틱 뒤로 미룬다(지형 쓰기는 틱 밖에서만). 지형만 바뀌었으면 메시는 그대로다.
                if ( pSpline->getPathRevision() == state._lastRevision )
                {
                    context.deferPostTickOnComponent( road, []( SplineRoadComponent& target )
                    { flattenTerrain( target ); } );
                    return;
                }
                context.deferPostTickOnComponent( road, []( SplineRoadComponent& target )
                {
                    rebuildMesh( target );
                    flattenTerrain( target );
                } );
            }

            void release( SplineRoadComponent& road, GameObjectManager& manager ) override
            {
                (void)TerrainComponent::removeHeightLayerExcept( manager, &road, nullptr ); // 넣은 적이 없는 지형은 뺄 것이 없다
                road.getPreviewState()._pLayerTerrain = nullptr;
            }

        private:
            /** @brief 같은 오브젝트의 스플라인 로컬 곡선으로 메시를 짓고 같은 오브젝트의 메시 컴포넌트에 겁니다. 스플라인이 없으면 오류를 한 번 남깁니다. */
            static void rebuildMesh( SplineRoadComponent& road )
            {
                SplineRoadPreviewState&      state   = road.getPreviewState();
                const GameObject* const      pOwner  = road.getOwner();
                const SplineComponent* const pSpline = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
                if ( pSpline == nullptr )
                {
                    if ( state._bReportedMissing == false )
                    {
                        state._bReportedMissing = true;
                        SW_LOG_ERROR_ID( "SplineRoadComponent.SplineMissing", "A SplineComponent is required on the same object - the road mesh is not built" );
                    }
                    return;
                }
                state._lastRevision = pSpline->getPathRevision();
                MeshAssetData data;
                if ( SplineRoadBuilder::buildMesh( pSpline->getLocalPath(), road.getShape(), data ) == false )
                {
                    if ( state._bReportedMissing == false )
                    {
                        state._bReportedMissing = true;
                        SW_LOG_ERROR_ID( "SplineRoadComponent.ShapeUnusable", "The spline has no usable curve, or the road width, spacing or UV tiling is not above 0, or the bank points are out of order - the road mesh is not built" );
                    }
                    return;
                }
                state._bReportedMissing     = false;
                const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
                if ( mesh->setGeometry( std::move( data._listVertex ), std::move( data._listIndex ) ) == false || mesh->setSections( std::move( data._listSection ) ) == false )
                    return; // 까닭은 메시가 남겼다
                // 같은 메시를 나눠 쓰고, 컴포넌트마다 자기 구간(`slot<k>`)을 자기 머티리얼로 그린다.
                pOwner->forEachComponentOfType<MeshComponent>( [&mesh]( MeshComponent* pMesh )
                { pMesh->setMesh( mesh ); } );
            }

            /** @brief 지형 깎기를 켰으면 길 아래 지형에 이 길의 높이 레이어를 넣고(바꾸고), 껐으면 뺍니다. 지형의 원본 높이는 건드리지 않습니다. */
            static void flattenTerrain( SplineRoadComponent& road )
            {
                SplineRoadPreviewState&        state    = road.getPreviewState();
                const GameObject* const        pOwner   = road.getOwner();
                const SplineComponent* const   pSpline  = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
                const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
                TerrainComponent* const        pTerrain = road.isTerrainFlattened() ? findTerrain( road ) : nullptr;
                // 길이 다른 지형으로 옮겨 갔거나 깎기를 껐으면 덮는 지형 밖의 모든 지형에서 이 길의 레이어를 뺀다. 원본은 그대로라 옛 자리는 원래 땅이다.
                if ( pManager != nullptr )
                    (void)TerrainComponent::removeHeightLayerExcept( *pManager, &road, pTerrain ); // 넣은 적이 없는 지형은 뺄 것이 없다
                state._pLayerTerrain = nullptr;
                if ( pSpline == nullptr || pTerrain == nullptr )
                    return;
                TerrainHeightLayer layer;
                if ( SplineRoadBuilder::buildTerrainLayer( pSpline->getWorldPath(), road.getShape(), road.getTerrainFalloff(), pTerrain->getHeightfield(), layer ) == false )
                    return;
                layer._pSource = &road;
                if ( pTerrain->setHeightLayer( std::move( layer ) ) == false )
                    return; // 까닭은 지형이 남겼다
                state._pLayerTerrain          = pTerrain;
                state._layerTerrainGeneration = pTerrain->getHeightfieldGeneration();
            }

            /** @brief 길 시작점을 덮는 지형입니다. 없으면 nullptr 입니다. */
            static TerrainComponent* findTerrain( const SplineRoadComponent& road )
            {
                const GameObject* const        pOwner   = road.getOwner();
                const SplineComponent* const   pSpline  = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
                const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
                if ( pSpline == nullptr || pManager == nullptr || pSpline->getWorldPath().isValid() == false )
                    return nullptr;
                const SplineSample start = pSpline->getWorldPath().sampleAtDistance( 0.0f );
                return TerrainComponent::findTerrainAt( *pManager, start._position._x, start._position._z );
            }
        };

        SplineRoadPreview                   s_splineRoadPreview;
        const ISplineRoadPreview::Registrar s_splineRoadPreviewRegistrar{ s_splineRoadPreview };
        const SceneCookTransformRegistrar   s_splineRoadCookRegistrar{ SplineRoadBuilder::kCookTransformName, SplineRoadBuilder::kBakedMeshSuffix, &SplineRoadBuilder::bakeSceneDocument,
                                                                     &SplineRoadBuilder::writeBakedMesh };
    } // namespace
} // namespace sw

namespace sw
{
    bool SplineRoadBuilder::isInSection( const SplineRoadSection& section, float32 fraction )
    {
        if ( section._to - section._from >= 1.0f )
            return true;
        if ( section._from <= section._to )
            return section._from <= fraction && fraction <= section._to;
        return fraction >= section._from || fraction <= section._to; // 끝을 넘어 감긴 구간
    }

    bool SplineRoadBuilder::hasOrderedBankPoints( const SplineRoadShape& shape )
    {
        for ( size_t index = 1; index < shape._listBankPoint.size(); ++index )
        {
            if ( shape._listBankPoint[index]._at < shape._listBankPoint[index - 1]._at )
                return false;
        }
        return true;
    }

    float32 SplineRoadBuilder::computeBankAngle( const SplineRoadShape& shape, float32 fraction, bool bClosed )
    {
        const vector<SplineRoadBankPoint>& listPoint = shape._listBankPoint;
        const size_t                       count     = listPoint.size();
        if ( count == 0 )
            return 0.0f;
        size_t next = 0;
        while ( next < count && listPoint[next]._at <= fraction )
        {
            ++next;
        }
        const bool bBeforeFirst = next == 0;
        const bool bAfterLast   = next == count;
        if ( ( bBeforeFirst || bAfterLast ) && ( bClosed == false || count == 1 ) )
            return listPoint[bBeforeFirst ? 0 : count - 1]._angle.radians();
        // 닫힌 곡선은 마지막 점에서 한 바퀴 뒤의 첫 점으로 섞는다.
        const SplineRoadBankPoint& from   = listPoint[bBeforeFirst || bAfterLast ? count - 1 : next - 1];
        const SplineRoadBankPoint& to     = listPoint[bBeforeFirst || bAfterLast ? 0 : next];
        const float32              fromAt = bBeforeFirst ? from._at - 1.0f : from._at;
        const float32              toAt   = bAfterLast ? to._at + 1.0f : to._at;
        const float32              span   = toAt - fromAt;
        const float32              alpha  = span > SplineRoadBuilderInternal::kMinLength ? MathUtil::saturate( ( fraction - fromAt ) / span ) : 0.0f;
        return MathUtil::lerp( from._angle.radians(), to._angle.radians(), alpha );
    }

    uint32 SplineRoadBuilder::findMaterialSlot( const SplineRoadShape& shape, float32 fraction )
    {
        for ( const SplineRoadSection& section : shape._listSection )
        {
            if ( isInSection( section, fraction ) )
                return MathUtil::min( section._materialSlot, SplineRoadShape::kMaxMaterialSlotCount - 1 );
        }
        return 0;
    }

    bool SplineRoadBuilder::buildMesh( const SplinePath& path, const SplineRoadShape& shape, MeshAssetData& outData )
    {
        using Internal     = SplineRoadBuilderInternal;
        outData            = MeshAssetData{};
        const bool bUsable = path.isValid() && path.getLength() > Internal::kMinLength && shape._sampleSpacing > 0.0f && shape._uvTileLength > 0.0f && shape._profile._width > 0.0f &&
                             hasOrderedBankPoints( shape );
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
            const float32      angle     = computeBankAngle( shape, distance / length, path.isClosed() );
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
            const uint32    slot      = findMaterialSlot( shape, ( static_cast<float32>( span ) + 0.5f ) * step / length );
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

    bool SplineRoadBuilder::buildTerrainLayer( const SplinePath& worldPath, const SplineRoadShape& shape, float32 falloffWidth, const TerrainHeightfield& heightfield, TerrainHeightLayer& outLayer )
    {
        using Internal          = SplineRoadBuilderInternal;
        using TablePoint        = SplinePath::TablePoint;
        outLayer                = TerrainHeightLayer{};
        const uint32 resolution = heightfield.getResolution();
        const bool   bUsable    = heightfield.isValid() && worldPath.isValid() && worldPath.getLength() > Internal::kMinLength && hasOrderedBankPoints( shape );
        if ( bUsable == false )
            return false;
        const size_t sampleCount = static_cast<size_t>( resolution ) * resolution;
        outLayer._blend          = TerrainHeightBlend::Replace;
        outLayer._listHeight.assign( sampleCount, 0.0f );
        outLayer._listWeight.assign( sampleCount, 0.0f );

        const float32 halfExtent = shape._profile.getHalfExtent();
        const float32 falloff    = MathUtil::max( 0.0f, falloffWidth );
        const float32 reach      = halfExtent + falloff;
        const float3& origin     = heightfield.getOrigin();
        const float2& cellSize   = heightfield.getCellSize();
        // 샘플마다 가장 가까운 구간의 (수평 거리², 옆 비킴, 가운데 높이, 비율)을 고른다.
        vector<float32> listBestDistSq( sampleCount, MathUtil::kMaxFloat );
        vector<float3>  listBest( sampleCount );

        const vector<TablePoint>& listPoint = worldPath.getTablePoints();
        const uint32              spanCount = worldPath.getTableSpanCount();
        const float32             length    = worldPath.getLength();
        for ( uint32 spanIndex = 0; spanIndex < spanCount; ++spanIndex )
        {
            const TablePoint& from       = listPoint[spanIndex];
            const TablePoint& to         = listPoint[spanIndex + 1 == listPoint.size() ? 0 : spanIndex + 1];
            const float32     minX       = MathUtil::min( from._position._x, to._position._x ) - reach;
            const float32     maxX       = MathUtil::max( from._position._x, to._position._x ) + reach;
            const float32     minZ       = MathUtil::min( from._position._z, to._position._z ) - reach;
            const float32     maxZ       = MathUtil::max( from._position._z, to._position._z ) + reach;
            const int32       lastSample = static_cast<int32>( resolution ) - 1;
            const int32       fromX      = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( minX - origin._x ) / cellSize._x ) ), 0, lastSample );
            const int32       toX        = MathUtil::clamp( static_cast<int32>( MathUtil::ceil( ( maxX - origin._x ) / cellSize._x ) ), 0, lastSample );
            const int32       fromZ      = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( minZ - origin._z ) / cellSize._y ) ), 0, lastSample );
            const int32       toZ        = MathUtil::clamp( static_cast<int32>( MathUtil::ceil( ( maxZ - origin._z ) / cellSize._y ) ), 0, lastSample );
            for ( int32 sampleZ = fromZ; sampleZ <= toZ; ++sampleZ )
            {
                for ( int32 sampleX = fromX; sampleX <= toX; ++sampleX )
                {
                    const float3           position = heightfield.getSamplePosition( static_cast<uint32>( sampleX ), static_cast<uint32>( sampleZ ) );
                    const SplineProjection hit      = worldPath.projectFlatOnSpan( position, spanIndex );
                    // 열린 곡선의 양 끝 너머는 깎지 않는다.
                    const bool   bPastStart = worldPath.isClosed() == false && spanIndex == 0 && hit._spanAlpha < 0.0f;
                    const bool   bPastEnd   = worldPath.isClosed() == false && spanIndex + 1 == spanCount && hit._spanAlpha > 1.0f;
                    const size_t index      = static_cast<size_t>( sampleZ ) * resolution + static_cast<size_t>( sampleX );
                    if ( bPastStart || bPastEnd || hit._distanceSq > reach * reach || hit._distanceSq >= listBestDistSq[index] )
                        continue;
                    listBestDistSq[index] = hit._distanceSq;
                    listBest[index]       = float3{ hit.computeOffset( position ), hit._position._y, hit._distance / length };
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
                const float3& best          = listBest[index];
                const float32 side          = MathUtil::abs( best._x );
                const float32 edge          = MathUtil::clamp( best._x, -halfExtent, halfExtent );
                const float32 roadHeight    = best._y + edge * MathUtil::tan( computeBankAngle( shape, best._z, worldPath.isClosed() ) );
                const float32 weight        = side <= halfExtent || falloff <= 0.0f ? 1.0f : 1.0f - MathUtil::smoothstep( 0.0f, 1.0f, ( side - halfExtent ) / falloff );
                outLayer._listHeight[index] = roadHeight;
                outLayer._listWeight[index] = weight;
                outLayer._rect.include( sampleX, sampleZ );
            }
        }
        return true;
    }

    hashed_string SplineRoadBuilder::makeBakedSectionName( uint64 fileID )
    {
        StringBuilder<constant::buffer::kMax64> builder;
        builder.appendFormat( "road%#", fileID );
        return hashed_string( builder.view() );
    }

    bool SplineRoadBuilder::bakeSceneDocument( SceneDocument& inoutDoc, string_view outputID )
    {
        using Internal = SplineRoadBuilderInternal;
        for ( SceneDocument::SceneObjectNode& node : inoutDoc._listSceneObjectNode )
        {
            if ( Internal::isRoadNode( node ) == false )
                continue;
            XMLDocument state;
            if ( state.parse( node._embeddedXML ) == false )
            {
                SW_LOG_ERROR_ID( "SplineRoadBuilder.RoadStateUnreadable", "Spline road cook: the state of '%#' could not be read back", node._name );
                return false;
            }
            const XMLNode listComponent = state.getRoot().findChild( "_listComponent" );
            const XMLNode road          = listComponent.findChild( Internal::kRoadTypeName );
            if ( road.isValid() == false )
                continue; // 다른 글자리에 이름만 있다(길 컴포넌트가 아니다)
            const hashed_string section = makeBakedSectionName( node._fileID );
            road.setAttribute( "_bakedMesh", outputID );
            road.setAttribute( "_bakedSection", section.view() );

            // 충돌은 구운 메시의 이 길 구간이다. 길 메시는 스플라인 로컬이라 자세는 스플라인의 것을 옮겨 적는다.
            const XMLNode collision = listComponent.appendChild( "RigidBodyComponent" );
            collision.setAttribute( "_componentName", Internal::kCollisionComponentName );
            collision.setAttribute( "_bActive", "true" );
            const XMLNode spline = listComponent.findChild( Internal::kSplineTypeName );
            for ( const utf8* pAttribute : Internal::kArrPoseAttribute )
            {
                optional<string> value;
                if ( spline.isValid() && spline.readOptionalAttribute( pAttribute, value ) && value.has_value() )
                    collision.setAttribute( pAttribute, string_view( *value ) );
            }
            collision.setAttribute( "_bodyType", "Static" );
            const XMLNode shape = collision.appendChild( "_listShape" ).appendChild( "PhysicsShapeDesc3D" );
            shape.setAttribute( "_type", "TriangleMesh" );
            shape.setAttribute( "_meshPath", outputID );
            shape.setAttribute( "_meshSection", section.view() );
            node._embeddedXML = state.getRoot().toString();
        }
        return true;
    }

    SceneCookOutputResult SplineRoadBuilder::writeBakedMesh( const SceneEngineSubsystems& services, const AbsolutePath& scenePath, const AbsolutePath& outputPath )
    {
        using Internal = SplineRoadBuilderInternal;
        SceneDocument doc{};
        if ( doc.loadXMLFromDiskFile( scenePath ) == false )
        {
            SW_LOG_ERROR_ID( "SplineRoadBuilder.SceneUnreadable", "Spline road cook failed to read '%#'", scenePath.str() );
            return SceneCookOutputResult::Failed;
        }
        // 길 엔티티만 짓는다 — 메시는 스플라인 로컬이라 다른 엔티티가 필요 없다.
        SceneDocument roadDoc{};
        roadDoc._name = doc._name;
        for ( const SceneDocument::SceneObjectNode& node : doc._listSceneObjectNode )
        {
            if ( Internal::isRoadNode( node ) )
                roadDoc._listSceneObjectNode.push_back( node );
        }
        if ( roadDoc._listSceneObjectNode.empty() )
            return SceneCookOutputResult::Skipped;
        Scene scene{ "SplineRoadBuilder.Bake", services };
        scene.setBuildAllDataLayers();
        if ( scene.instantiate( roadDoc ) == false )
        {
            SW_LOG_ERROR_ID( "SplineRoadBuilder.RoadsNotBuilt", "Spline road cook: the roads of '%#' could not be built", scenePath.str() );
            return SceneCookOutputResult::Failed;
        }
        unordered_map<uint64, GameObject*> mapObjectByFileID;
        scene.collectObjectsByFileID( mapObjectByFileID );

        MeshAssetData baked{};
        for ( const SceneDocument::SceneObjectNode& node : roadDoc._listSceneObjectNode )
        {
            const auto                       objectIt = mapObjectByFileID.find( node._fileID );
            const GameObject* const          pObject  = objectIt != mapObjectByFileID.end() ? objectIt->second : nullptr;
            const SplineRoadComponent* const pRoad    = pObject != nullptr ? pObject->getComponent<SplineRoadComponent>() : nullptr;
            const SplineComponent* const     pSpline  = pObject != nullptr ? pObject->getComponent<SplineComponent>() : nullptr;
            MeshAssetData                    road{};
            if ( pRoad == nullptr )
                continue; // 다른 글자리에 이름만 있다(문서 고치기와 같은 판정)
            if ( pSpline == nullptr || buildMesh( pSpline->getLocalPath(), pRoad->getShape(), road ) == false )
            {
                SW_LOG_ERROR_ID( "SplineRoadBuilder.RoadNotBaked", "Spline road cook: '%#' in '%#' has no SplineComponent or an unusable shape - not baked", node._name, scenePath.str() );
                return SceneCookOutputResult::Failed;
            }
            Internal::appendRoad( road, makeBakedSectionName( node._fileID ), baked );
        }
        if ( baked._listSection.empty() )
            return SceneCookOutputResult::Skipped;
        if ( MeshAssetFormat::saveToFile( outputPath, baked ) == false )
        {
            SW_LOG_ERROR_ID( "SplineRoadBuilder.MeshNotWritten", "Spline road cook failed to write '%#'", outputPath.str() );
            return SceneCookOutputResult::Failed;
        }
        SW_LOG_INFO_ID( "SplineRoadBuilder.Baked", "Cooked spline roads '%#' (%# sections, %# triangles)", outputPath.str(), static_cast<uint32>( baked._listSection.size() ),
                        static_cast<uint32>( baked._listIndex.size() / 3 ) );
        return SceneCookOutputResult::Written;
    }
} // namespace sw
