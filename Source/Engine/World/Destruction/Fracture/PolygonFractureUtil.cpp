#include "pch.h"

#include "Engine/World/Destruction/Fracture/PolygonFractureUtil.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/pair.h"
#include "Core/Math/AABB2D.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/PolygonTriangulationUtil.h"

#include "Engine/World/Destruction/DestructionRandom.h"
#include "Engine/World/Destruction/Fracture/FractureAsset.h"
#include "Engine/World/Destruction/Fracture/FractureGraph.h"
#include "Engine/World/Destruction/Fracture/FractureSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct PolygonFractureUtilInternal
        {
            static constexpr float32 kHalfDistanceSquareScale = 0.25f; ///< (d / 2)² = d² / 4 — 두 자리의 가운데까지 거리의 제곱
            static constexpr float32 kCentroidMomentDivisor   = 3.0f;  ///< 다각형 무게중심 = Σ(p + q)·cross / (3 · 2A)
            static constexpr float32 kMinPieceArea            = 1.0e-10f;
            static constexpr float32 kMinTwiceArea            = 1.0e-12f;

            static constexpr int32 kOuterTag = -1;

            /** @brief 점들의 경계 상자입니다. 점이 없으면 `AABB2D::empty()` 입니다. */
            static AABB2D computeBounds( vector_reference<const float2> listPoint )
            {
                AABB2D bounds = AABB2D::empty();
                for ( const float2& point : listPoint )
                {
                    bounds._min = float2::min( bounds._min, point );
                    bounds._max = float2::max( bounds._max, point );
                }
                return bounds;
            }

            /** @brief 다각형 꼭짓점 하나와, 그 꼭짓점에서 다음 꼭짓점으로 가는 변을 만든 이웃 시드(바깥 변은 -1)입니다. */
            struct Corner
            {
                float2 _point;
                int32  _tag;
            };

            static bool isInside( vector_reference<const float2> listBorder, const float2& point )
            {
                bool         bInside = false;
                const size_t count   = listBorder.size();
                for ( size_t index = 0, previous = count - 1; index < count; previous = index++ )
                {
                    const float2& from = listBorder[index];
                    const float2& to   = listBorder[previous];
                    if ( ( from._y > point._y ) != ( to._y > point._y ) && point._x < ( to._x - from._x ) * ( point._y - from._y ) / ( to._y - from._y ) + from._x )
                        bInside = bInside == false;
                }
                return bInside;
            }

            /** @brief 반평면 n·x ≤ c 쪽만 남깁니다. 자른 변은 @p tag 를 받습니다. */
            static void clip( const vector<Corner>& listInput, const float2& normal, float32 offset, int32 tag, vector<Corner>& outListOutput )
            {
                outListOutput.clear();
                const size_t count = listInput.size();
                for ( size_t index = 0; index < count; ++index )
                {
                    const Corner& current     = listInput[index];
                    const Corner& next        = listInput[( index + 1 ) % count];
                    float32       currentDist = normal._x * current._point._x + normal._y * current._point._y - offset;
                    float32       nextDist    = normal._x * next._point._x + normal._y * next._point._y - offset;
                    currentDist               = MathUtil::abs( currentDist ) <= MathUtil::kEpsilon ? 0.0f : currentDist;
                    nextDist                  = MathUtil::abs( nextDist ) <= MathUtil::kEpsilon ? 0.0f : nextDist;
                    const bool bCurrentKept   = currentDist <= 0.0f;
                    const bool bNextKept      = nextDist <= 0.0f;
                    if ( bCurrentKept )
                        outListOutput.push_back( current );
                    if ( bCurrentKept != bNextKept )
                    {
                        const float32 t     = currentDist / ( currentDist - nextDist );
                        const float2  point = current._point + ( next._point - current._point ) * t;
                        // 나가는 점에서 들어오는 점까지는 자른 변(tag)이고, 들어오는 점에서 다음 꼭짓점까지는 원래 변(current 의 tag)이다.
                        outListOutput.push_back( Corner{ point, bCurrentKept ? tag : current._tag } );
                    }
                }
                // 겹친 점을 뺀다.
                vector<Corner> listClean;
                for ( const Corner& corner : outListOutput )
                {
                    if ( listClean.empty() == false && float2::isWithinDistance( listClean.back()._point, corner._point, MathUtil::kEpsilon ) )
                    {
                        listClean.back()._tag = corner._tag;
                        continue;
                    }
                    listClean.push_back( corner );
                }
                while ( listClean.size() > 1 && float2::isWithinDistance( listClean.back()._point, listClean.front()._point, MathUtil::kEpsilon ) )
                {
                    listClean.pop_back();
                }
                outListOutput = std::move( listClean );
            }

            static void placeSites( vector_reference<const float2> listBorder, const FractureSettings& settings, vector<float2>& outListSite )
            {
                const AABB2D      bounds    = computeBounds( listBorder );
                const float2&     boundsMin = bounds._min;
                const float2      extent    = bounds._max - bounds._min;
                DestructionRandom random{ settings._seed };
                const auto        isInsideBorder = [&listBorder]( const float2& point )
                { return isInside( listBorder, point ); };
                if ( settings._pattern == FracturePattern::Slices )
                {
                    const uint32  countX = MathUtil::max( settings._arrSliceCount[0], 1u );
                    const uint32  countY = MathUtil::max( settings._arrSliceCount[1], 1u );
                    const float32 jitter = MathUtil::clamp( settings._sliceJitter, 0.0f, 0.5f );
                    for ( uint32 cellY = 0; cellY < countY; ++cellY )
                    {
                        for ( uint32 cellX = 0; cellX < countX; ++cellX )
                        {
                            const float32 offsetX = 0.5f + ( countX > 1 ? random.nextRange( -jitter, jitter ) : 0.0f );
                            const float32 offsetY = 0.5f + ( countY > 1 ? random.nextRange( -jitter, jitter ) : 0.0f );
                            const float2  point{ boundsMin._x + extent._x * ( static_cast<float32>( cellX ) + offsetX ) / static_cast<float32>( countX ),
                                                 boundsMin._y + extent._y * ( static_cast<float32>( cellY ) + offsetY ) / static_cast<float32>( countY ) };
                            FractureSiteUtil::addIfInside( outListSite, point, isInsideBorder );
                        }
                    }
                    return;
                }
                const uint32 target     = MathUtil::max( settings._pieceCount, 1u );
                uint32       nearTarget = 0;
                if ( settings._pattern == FracturePattern::Clustered )
                    nearTarget = MathUtil::roundToInt<uint32>( static_cast<float32>( target ) * MathUtil::saturate( settings._clusterFraction ) );
                const float2 impact{ settings._impactPoint._x, settings._impactPoint._y };
                for ( uint32 attempt = 0; outListSite.size() < nearTarget && attempt < nearTarget * FractureSiteUtil::kAttemptFactor; ++attempt )
                {
                    const float32 angle  = random.nextRange( 0.0f, MathUtil::kPi * 2.0f );
                    const float32 radius = MathUtil::sqrt( random.nextFloat() ) * settings._clusterRadius;
                    const float2  point  = impact + float2{ MathUtil::cos( angle ) * radius, MathUtil::sin( angle ) * radius };
                    FractureSiteUtil::addIfInside( outListSite, point, isInsideBorder );
                }
                for ( uint32 attempt = 0; outListSite.size() < target && attempt < target * FractureSiteUtil::kAttemptFactor; ++attempt )
                {
                    const float2 point{ boundsMin._x + extent._x * random.nextFloat(), boundsMin._y + extent._y * random.nextFloat() };
                    FractureSiteUtil::addIfInside( outListSite, point, isInsideBorder );
                }
            }

            static MeshVertex makeVertex( const float2& point, float32 normalZ, const float2& boundsMin, const float2& extent )
            {
                const float2 uv{ extent._x > 0.0f ? ( point._x - boundsMin._x ) / extent._x : 0.0f, extent._y > 0.0f ? 1.0f - ( point._y - boundsMin._y ) / extent._y : 0.0f };
                return MeshVertex::make( float3::fromPlanar( point ), float3{ 0.0f, 0.0f, normalZ }, uv );
            }

            /** @brief 셀 꼭짓점의 위치만 모읍니다. */
            static void collectPoints( const vector<Corner>& listCorner, vector<float2>& outListPoint )
            {
                outListPoint.clear();
                for ( const Corner& corner : listCorner )
                {
                    outListPoint.push_back( corner._point );
                }
            }

            /** @brief 시드 하나의 셀을 가까운 이웃부터 이등분 직선으로 자릅니다. 셀이 사라지면(꼭짓점 3 개 미만) 빈 목록입니다. */
            static vector<Corner> cutCell( uint32 site, const vector<float2>& listSite, const vector<Corner>& listSource, vector<Corner>& inoutListScratch,
                                           vector<pair<float32, uint32>>& inoutListNear )
            {
                const uint32   siteCount  = static_cast<uint32>( listSite.size() );
                vector<Corner> listCorner = listSource;
                inoutListNear.clear();
                for ( uint32 other = 0; other < siteCount; ++other )
                {
                    if ( other != site )
                        inoutListNear.emplace_back( float2::getDistanceSquared( listSite[site], listSite[other] ), other );
                }
                VectorUtil::sort( inoutListNear );
                for ( const pair<float32, uint32>& entry : inoutListNear )
                {
                    float32 radiusSquared = 0.0f;
                    for ( const Corner& corner : listCorner )
                    {
                        radiusSquared = MathUtil::max( radiusSquared, float2::getDistanceSquared( corner._point, listSite[site] ) );
                    }
                    if ( entry.first * PolygonFractureUtilInternal::kHalfDistanceSquareScale > radiusSquared )
                        break;
                    const float2  delta  = listSite[entry.second] - listSite[site];
                    const float2  normal = delta / MathUtil::sqrt( entry.first );
                    const float2  middle = ( listSite[entry.second] + listSite[site] ) * 0.5f;
                    const float32 offset = normal._x * middle._x + normal._y * middle._y;
                    clip( listCorner, normal, offset, static_cast<int32>( entry.second ), inoutListScratch );
                    listCorner.swap( inoutListScratch );
                    if ( listCorner.size() < 3 )
                    {
                        listCorner.clear();
                        break;
                    }
                }
                return listCorner;
            }

            /** @brief 넓이가 0 이 아닌 조각만 번호를 매기고 그래프 노드(무게중심 · 넓이)를 만듭니다. */
            static void numberPieces( const vector<vector<Corner>>& listCell, FracturePieceSet& outPieces )
            {
                const uint32   siteCount = static_cast<uint32>( listCell.size() );
                vector<float2> listPoint;
                outPieces._listPieceOfSite.assign( siteCount, constant::invalid_index::kUint32 );
                for ( uint32 site = 0; site < siteCount; ++site )
                {
                    collectPoints( listCell[site], listPoint );
                    float2        pieceCentroid{};
                    const float32 area = listPoint.size() >= 3 ? PolygonFractureUtilInternal::computeArea( listPoint, pieceCentroid ) : 0.0f;
                    if ( area <= kMinPieceArea )
                        continue;
                    outPieces._listPieceOfSite[site] = static_cast<uint32>( outPieces._listSiteOfPiece.size() );
                    outPieces._listSiteOfPiece.push_back( site );
                    FractureGraph::Node node;
                    node._centroid = float3::fromPlanar( pieceCentroid );
                    node._volume   = area;
                    outPieces._graph._listNode.push_back( node );
                }
                outPieces._graph._leafCount = static_cast<uint32>( outPieces._listSiteOfPiece.size() );
            }

            /** @brief 연결: 조각 i 에서 j 쪽 직선이 만든 변 길이와 그 반대 방향 변 길이 중 짧은 것을 씁니다. */
            static void linkPieces( const vector<vector<Corner>>& listCell, FracturePieceSet& inoutPieces )
            {
                const uint32    pieceCount = static_cast<uint32>( inoutPieces._listSiteOfPiece.size() );
                vector<float32> listLength( static_cast<size_t>( pieceCount ) * pieceCount, 0.0f );
                for ( uint32 piece = 0; piece < pieceCount; ++piece )
                {
                    const vector<Corner>& listCorner = listCell[inoutPieces._listSiteOfPiece[piece]];
                    for ( size_t index = 0; index < listCorner.size(); ++index )
                    {
                        const Corner& corner = listCorner[index];
                        if ( corner._tag < 0 || inoutPieces._listPieceOfSite[static_cast<uint32>( corner._tag )] == constant::invalid_index::kUint32 )
                            continue;
                        const uint32 other = inoutPieces._listPieceOfSite[static_cast<uint32>( corner._tag )];
                        listLength[static_cast<size_t>( piece ) * pieceCount + other] += float2::getDistance( corner._point, listCorner[( index + 1 ) % listCorner.size()]._point );
                    }
                }
                for ( uint32 pieceA = 0; pieceA < pieceCount; ++pieceA )
                {
                    for ( uint32 pieceB = pieceA + 1; pieceB < pieceCount; ++pieceB )
                    {
                        const float32 length = MathUtil::min( listLength[static_cast<size_t>( pieceA ) * pieceCount + pieceB], listLength[static_cast<size_t>( pieceB ) * pieceCount + pieceA] );
                        if ( length > 0.0f )
                            inoutPieces._graph._listLink.push_back( FractureGraph::Link{ pieceA, pieceB, length } );
                    }
                }
                FractureGraph::normalizeLinks( inoutPieces._graph._listLink );
            }

            /** @brief 잎 조각 하나(번호 @p leaf)의 앞뒤 면 삼각형 · 경계 · 껍질 점을 에셋에 더합니다. */
            static void appendPiece( const vector<Corner>& listCorner, uint32 leaf, const float2& boundsMin, const float2& extent, FractureAsset& inoutAsset )
            {
                vector<float2> listPoint;
                collectPoints( listCorner, listPoint );
                vector<uint32> listLoop( listPoint.size() );
                for ( uint32 index = 0; index < static_cast<uint32>( listLoop.size() ); ++index )
                {
                    listLoop[index] = index;
                }
                vector<uint32> listIndex;
                (void)PolygonTriangulationUtil::triangulate( listPoint, vector<vector<uint32>>{ listLoop }, listIndex ); // 실패하면 빈 목록이라 조각이 그려지지 않고, 아래 검증이 알린다

                FractureAsset::Piece piece;
                piece._firstVertex = static_cast<uint32>( inoutAsset._listVertex.size() );
                for ( size_t index = 0; index + 2 < listIndex.size(); index += 3 )
                {
                    // 앞면(+Z)은 반시계 그대로, 뒷면(-Z)은 뒤집어 만든다. 어느 쪽에서 보아도 보인다.
                    const float2& a = listPoint[listIndex[index]];
                    const float2& b = listPoint[listIndex[index + 1]];
                    const float2& c = listPoint[listIndex[index + 2]];
                    for ( const float2* pPoint : { &a, &b, &c } )
                    {
                        inoutAsset._listVertex.push_back( makeVertex( *pPoint, 1.0f, boundsMin, extent ) );
                    }
                    for ( const float2* pPoint : { &a, &c, &b } )
                    {
                        inoutAsset._listVertex.push_back( makeVertex( *pPoint, -1.0f, boundsMin, extent ) );
                    }
                    inoutAsset._listTriangleSlot.push_back( static_cast<uint8>( FractureSurfaceSlot::Outer ) );
                    inoutAsset._listTriangleSlot.push_back( static_cast<uint8>( FractureSurfaceSlot::Outer ) );
                }
                piece._vertexCount        = static_cast<uint32>( inoutAsset._listVertex.size() ) - piece._firstVertex;
                piece._firstHullPoint     = static_cast<uint32>( inoutAsset._listHullPoint.size() );
                const float3& pieceCenter = inoutAsset._graph._listNode[leaf]._centroid;
                for ( const float2& point : listPoint )
                {
                    inoutAsset._listHullPoint.push_back( float3::fromPlanar( point ) - pieceCenter );
                }
                const AABB2D pieceBounds = computeBounds( listPoint );
                piece._hullPointCount    = static_cast<uint32>( listPoint.size() );
                piece._boundsMin         = float3::fromPlanar( pieceBounds._min );
                piece._boundsMax         = float3::fromPlanar( pieceBounds._max );
                inoutAsset._listPiece.push_back( piece );
            }

            /** @brief 다각형의 넓이(부호 없음)와 무게 중심을 반환합니다. */
            static float32 computeArea( vector_reference<const float2> listPolygon, float2& outCentroid )
            {
                float32      twiceArea = 0.0f;
                float2       moment{};
                const size_t count = listPolygon.size();
                for ( size_t index = 0; index < count; ++index )
                {
                    const float2& from  = listPolygon[index];
                    const float2& to    = listPolygon[( index + 1 ) % count];
                    const float32 cross = from._x * to._y - to._x * from._y;
                    twiceArea += cross;
                    moment += ( from + to ) * cross;
                }
                outCentroid = MathUtil::abs( twiceArea ) > PolygonFractureUtilInternal::kMinTwiceArea ? moment / ( PolygonFractureUtilInternal::kCentroidMomentDivisor * twiceArea ) : ( count > 0 ? listPolygon[0] : float2{} );
                return MathUtil::abs( twiceArea ) * 0.5f;
            }
        };
    } // namespace

    expected<void> PolygonFractureUtil::fracture( vector_reference<const float2> listBorder, const FractureSettings& settings, FractureAsset& outAsset )
    {
        using Internal = PolygonFractureUtilInternal;
        using Corner   = Internal::Corner;
        outAsset.clear();
        if ( settings.isWithinLimits() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "too many pieces, slices or cluster levels (FractureSettings::kMaxPieceCount, kMaxLevelCount)" } );
        vector<float2> listShape( listBorder.begin(), listBorder.end() );
        float2         centroid{};
        const bool     bNonFinitePoint = ContainerUtil::containsIf( listShape, []( const float2& point )
        { return MathUtil::isFinite( point._x ) == false || MathUtil::isFinite( point._y ) == false; } );
        const bool     bBadOutline     = listShape.size() < 3 || bNonFinitePoint;
        if ( bBadOutline || ( PolygonFractureUtilInternal::computeArea( listShape, centroid ) > 0.0f ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the outline needs at least three points and an area" } );
        vector<uint32> listOrder( listShape.size() );
        for ( uint32 index = 0; index < static_cast<uint32>( listOrder.size() ); ++index )
        {
            listOrder[index] = index;
        }
        if ( PolygonTriangulationUtil::computeSignedArea( listShape, listOrder ) < 0.0f )
            VectorUtil::reverse( listShape );

        vector<float2> listSite;
        Internal::placeSites( listShape, settings, listSite );
        if ( listSite.empty() )
            listSite.push_back( centroid );
        const uint32 siteCount = static_cast<uint32>( listSite.size() );

        vector<Corner> listSource;
        for ( const float2& point : listShape )
        {
            listSource.push_back( Corner{ point, Internal::kOuterTag } );
        }
        vector<vector<Corner>>        listCell( siteCount );
        vector<Corner>                listScratch;
        vector<pair<float32, uint32>> listNear;
        for ( uint32 site = 0; site < siteCount; ++site )
        {
            listCell[site] = Internal::cutCell( site, listSite, listSource, listScratch, listNear );
        }

        FracturePieceSet pieces;
        Internal::numberPieces( listCell, pieces );
        if ( pieces._listSiteOfPiece.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "no piece has area" } );
        Internal::linkPieces( listCell, pieces );
        vector<uint32> listLeafOrder;
        FractureGraph::populateHierarchy( pieces._graph, settings._listLevelCount, listLeafOrder );

        const AABB2D bounds = Internal::computeBounds( listShape );
        outAsset._graph     = std::move( pieces._graph );
        outAsset._seed      = settings._seed;
        outAsset._boundsMin = float3::fromPlanar( bounds._min );
        outAsset._boundsMax = float3::fromPlanar( bounds._max );
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( pieces._listSiteOfPiece.size() ); ++leaf )
        {
            Internal::appendPiece( listCell[pieces._listSiteOfPiece[listLeafOrder[leaf]]], leaf, bounds._min, bounds._max - bounds._min, outAsset );
        }
        const expected<void> valid = ValidationContext::validateToExpected( outAsset, {} );
        if ( valid.has_value() == false )
        {
            outAsset.clear();
            return unexpected( Error{ Error::Type::InvalidArgument, "polygon fracture produced an invalid asset", valid.error() } );
        }
        return {};
    }
} // namespace sw
