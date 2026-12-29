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
            static AABB2D computeBounds( vector_reference<const float2> points )
            {
                AABB2D bounds = AABB2D::empty();
                for ( const float2& point : points )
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

            static bool isInside( vector_reference<const float2> borders, const float2& point )
            {
                bool         bInside = false;
                const size_t count   = borders.size();
                for ( size_t index = 0, previous = count - 1; index < count; previous = index++ )
                {
                    const float2& from = borders[index];
                    const float2& to   = borders[previous];
                    if ( ( from._y > point._y ) != ( to._y > point._y ) && point._x < ( to._x - from._x ) * ( point._y - from._y ) / ( to._y - from._y ) + from._x )
                        bInside = bInside == false;
                }
                return bInside;
            }

            /** @brief 반평면 n·x ≤ c 쪽만 남깁니다. 자른 변은 @p tag 를 받습니다. */
            static void clip( const vector<Corner>& inputs, const float2& normal, float32 offset, int32 tag, vector<Corner>& outOutputs )
            {
                outOutputs.clear();
                const size_t count = inputs.size();
                for ( size_t index = 0; index < count; ++index )
                {
                    const Corner& current     = inputs[index];
                    const Corner& next        = inputs[( index + 1 ) % count];
                    float32       currentDist = normal._x * current._point._x + normal._y * current._point._y - offset;
                    float32       nextDist    = normal._x * next._point._x + normal._y * next._point._y - offset;
                    currentDist               = MathUtil::abs( currentDist ) <= MathUtil::kEpsilon ? 0.0f : currentDist;
                    nextDist                  = MathUtil::abs( nextDist ) <= MathUtil::kEpsilon ? 0.0f : nextDist;
                    const bool bCurrentKept   = currentDist <= 0.0f;
                    const bool bNextKept      = nextDist <= 0.0f;
                    if ( bCurrentKept )
                        outOutputs.push_back( current );
                    if ( bCurrentKept != bNextKept )
                    {
                        const float32 t     = currentDist / ( currentDist - nextDist );
                        const float2  point = current._point + ( next._point - current._point ) * t;
                        // 나가는 점에서 들어오는 점까지는 자른 변(tag)이고, 들어오는 점에서 다음 꼭짓점까지는 원래 변(current 의 tag)이다.
                        outOutputs.push_back( Corner{ point, bCurrentKept ? tag : current._tag } );
                    }
                }
                // 겹친 점을 뺀다.
                vector<Corner> cleanList;
                for ( const Corner& corner : outOutputs )
                {
                    if ( cleanList.empty() == false && float2::isWithinDistance( cleanList.back()._point, corner._point, MathUtil::kEpsilon ) )
                    {
                        cleanList.back()._tag = corner._tag;
                        continue;
                    }
                    cleanList.push_back( corner );
                }
                while ( cleanList.size() > 1 && float2::isWithinDistance( cleanList.back()._point, cleanList.front()._point, MathUtil::kEpsilon ) )
                {
                    cleanList.pop_back();
                }
                outOutputs = std::move( cleanList );
            }

            static void placeSites( vector_reference<const float2> borders, const FractureSettings& settings, vector<float2>& outSites )
            {
                const AABB2D      bounds    = computeBounds( borders );
                const float2&     boundsMin = bounds._min;
                const float2      extent    = bounds._max - bounds._min;
                DestructionRandom random{ settings._seed };
                const auto        isInsideBorder = [&borders]( const float2& point )
                { return isInside( borders, point ); };
                if ( settings._pattern == FracturePattern::Slices )
                {
                    const uint32  countX = MathUtil::max( settings._sliceCounts[0], 1u );
                    const uint32  countY = MathUtil::max( settings._sliceCounts[1], 1u );
                    const float32 jitter = MathUtil::clamp( settings._sliceJitter, 0.0f, 0.5f );
                    for ( uint32 cellY = 0; cellY < countY; ++cellY )
                    {
                        for ( uint32 cellX = 0; cellX < countX; ++cellX )
                        {
                            const float32 offsetX = 0.5f + ( countX > 1 ? random.nextRange( -jitter, jitter ) : 0.0f );
                            const float32 offsetY = 0.5f + ( countY > 1 ? random.nextRange( -jitter, jitter ) : 0.0f );
                            const float2  point{ boundsMin._x + extent._x * ( static_cast<float32>( cellX ) + offsetX ) / static_cast<float32>( countX ),
                                                 boundsMin._y + extent._y * ( static_cast<float32>( cellY ) + offsetY ) / static_cast<float32>( countY ) };
                            FractureSiteUtil::addIfInside( outSites, point, isInsideBorder );
                        }
                    }
                    return;
                }
                const uint32 target     = MathUtil::max( settings._pieceCount, 1u );
                uint32       nearTarget = 0;
                if ( settings._pattern == FracturePattern::Clustered )
                    nearTarget = MathUtil::roundToInt<uint32>( static_cast<float32>( target ) * MathUtil::saturate( settings._clusterFraction ) );
                const float2 impact{ settings._impactPoint._x, settings._impactPoint._y };
                for ( uint32 attempt = 0; outSites.size() < nearTarget && attempt < nearTarget * FractureSiteUtil::kAttemptFactor; ++attempt )
                {
                    const float32 angle  = random.nextRange( 0.0f, MathUtil::kPi * 2.0f );
                    const float32 radius = MathUtil::sqrt( random.nextFloat() ) * settings._clusterRadius;
                    const float2  point  = impact + float2{ MathUtil::cos( angle ) * radius, MathUtil::sin( angle ) * radius };
                    FractureSiteUtil::addIfInside( outSites, point, isInsideBorder );
                }
                for ( uint32 attempt = 0; outSites.size() < target && attempt < target * FractureSiteUtil::kAttemptFactor; ++attempt )
                {
                    const float2 point{ boundsMin._x + extent._x * random.nextFloat(), boundsMin._y + extent._y * random.nextFloat() };
                    FractureSiteUtil::addIfInside( outSites, point, isInsideBorder );
                }
            }

            static MeshVertex makeVertex( const float2& point, float32 normalZ, const float2& boundsMin, const float2& extent )
            {
                const float2 uv{ extent._x > 0.0f ? ( point._x - boundsMin._x ) / extent._x : 0.0f, extent._y > 0.0f ? 1.0f - ( point._y - boundsMin._y ) / extent._y : 0.0f };
                return MeshVertex::make( float3::fromPlanar( point ), float3{ 0.0f, 0.0f, normalZ }, uv );
            }

            /** @brief 셀 꼭짓점의 위치만 모읍니다. */
            static void collectPoints( const vector<Corner>& corners, vector<float2>& outPoints )
            {
                outPoints.clear();
                for ( const Corner& corner : corners )
                {
                    outPoints.push_back( corner._point );
                }
            }

            /** @brief 시드 하나의 셀을 가까운 이웃부터 이등분 직선으로 자릅니다. 셀이 사라지면(꼭짓점 3 개 미만) 빈 목록입니다. */
            static vector<Corner> cutCell( uint32 site, const vector<float2>& sites, const vector<Corner>& sources, vector<Corner>& inoutScratchList,
                                           vector<pair<float32, uint32>>& inoutNearList )
            {
                const uint32   siteCount = static_cast<uint32>( sites.size() );
                vector<Corner> corners   = sources;
                inoutNearList.clear();
                for ( uint32 other = 0; other < siteCount; ++other )
                {
                    if ( other != site )
                        inoutNearList.emplace_back( float2::getDistanceSquared( sites[site], sites[other] ), other );
                }
                VectorUtil::sort( inoutNearList );
                for ( const pair<float32, uint32>& entry : inoutNearList )
                {
                    float32 radiusSquared = 0.0f;
                    for ( const Corner& corner : corners )
                    {
                        radiusSquared = MathUtil::max( radiusSquared, float2::getDistanceSquared( corner._point, sites[site] ) );
                    }
                    if ( entry.first * PolygonFractureUtilInternal::kHalfDistanceSquareScale > radiusSquared )
                        break;
                    const float2  delta  = sites[entry.second] - sites[site];
                    const float2  normal = delta / MathUtil::sqrt( entry.first );
                    const float2  middle = ( sites[entry.second] + sites[site] ) * 0.5f;
                    const float32 offset = normal._x * middle._x + normal._y * middle._y;
                    clip( corners, normal, offset, static_cast<int32>( entry.second ), inoutScratchList );
                    corners.swap( inoutScratchList );
                    if ( corners.size() < 3 )
                    {
                        corners.clear();
                        break;
                    }
                }
                return corners;
            }

            /** @brief 넓이가 0 이 아닌 조각만 번호를 매기고 그래프 노드(무게중심 · 넓이)를 만듭니다. */
            static void numberPieces( const vector<vector<Corner>>& cells, FracturePieceSet& outPieces )
            {
                const uint32   siteCount = static_cast<uint32>( cells.size() );
                vector<float2> points;
                outPieces._piecesOfSite.assign( siteCount, constant::invalid_index::kUint32 );
                for ( uint32 site = 0; site < siteCount; ++site )
                {
                    collectPoints( cells[site], points );
                    float2        pieceCentroid{};
                    const float32 area = points.size() >= 3 ? PolygonFractureUtilInternal::computeArea( points, pieceCentroid ) : 0.0f;
                    if ( area <= kMinPieceArea )
                        continue;
                    outPieces._piecesOfSite[site] = static_cast<uint32>( outPieces._sitesOfPiece.size() );
                    outPieces._sitesOfPiece.push_back( site );
                    FractureNode node;
                    node._centroid = float3::fromPlanar( pieceCentroid );
                    node._volume   = area;
                    outPieces._graph._nodes.push_back( node );
                }
                outPieces._graph._leafCount = static_cast<uint32>( outPieces._sitesOfPiece.size() );
            }

            /** @brief 연결: 조각 i 에서 j 쪽 직선이 만든 변 길이와 그 반대 방향 변 길이 중 짧은 것을 씁니다. */
            static void linkPieces( const vector<vector<Corner>>& cells, FracturePieceSet& inoutPieces )
            {
                const uint32    pieceCount = static_cast<uint32>( inoutPieces._sitesOfPiece.size() );
                vector<float32> lengths( static_cast<size_t>( pieceCount ) * pieceCount, 0.0f );
                for ( uint32 piece = 0; piece < pieceCount; ++piece )
                {
                    const vector<Corner>& corners = cells[inoutPieces._sitesOfPiece[piece]];
                    for ( size_t index = 0; index < corners.size(); ++index )
                    {
                        const Corner& corner = corners[index];
                        if ( corner._tag < 0 || inoutPieces._piecesOfSite[static_cast<uint32>( corner._tag )] == constant::invalid_index::kUint32 )
                            continue;
                        const uint32 other = inoutPieces._piecesOfSite[static_cast<uint32>( corner._tag )];
                        lengths[static_cast<size_t>( piece ) * pieceCount + other] += float2::getDistance( corner._point, corners[( index + 1 ) % corners.size()]._point );
                    }
                }
                for ( uint32 pieceA = 0; pieceA < pieceCount; ++pieceA )
                {
                    for ( uint32 pieceB = pieceA + 1; pieceB < pieceCount; ++pieceB )
                    {
                        const float32 length = MathUtil::min( lengths[static_cast<size_t>( pieceA ) * pieceCount + pieceB], lengths[static_cast<size_t>( pieceB ) * pieceCount + pieceA] );
                        if ( length > 0.0f )
                            inoutPieces._graph._links.push_back( FractureLink{ pieceA, pieceB, length } );
                    }
                }
                FractureGraph::normalizeLinks( inoutPieces._graph._links );
            }

            /** @brief 잎 조각 하나(번호 @p leaf)의 앞뒤 면 삼각형 · 경계 · 껍질 점을 에셋에 더합니다. */
            static void appendPiece( const vector<Corner>& corners, uint32 leaf, const float2& boundsMin, const float2& extent, FractureAsset& inoutAsset )
            {
                vector<float2> points;
                collectPoints( corners, points );
                vector<uint32> loops( points.size() );
                for ( uint32 index = 0; index < static_cast<uint32>( loops.size() ); ++index )
                {
                    loops[index] = index;
                }
                vector<uint32> indices;
                (void)PolygonTriangulationUtil::triangulate( points, vector<vector<uint32>>{ loops }, indices ); // 실패하면 빈 목록이라 조각이 그려지지 않고, 아래 검증이 알린다

                FracturePiece piece;
                piece._firstVertex = static_cast<uint32>( inoutAsset._vertices.size() );
                for ( size_t index = 0; index + 2 < indices.size(); index += 3 )
                {
                    // 앞면(+Z)은 반시계 그대로, 뒷면(-Z)은 뒤집어 만든다. 어느 쪽에서 보아도 보인다.
                    const float2& a = points[indices[index]];
                    const float2& b = points[indices[index + 1]];
                    const float2& c = points[indices[index + 2]];
                    for ( const float2* pPoint : { &a, &b, &c } )
                    {
                        inoutAsset._vertices.push_back( makeVertex( *pPoint, 1.0f, boundsMin, extent ) );
                    }
                    for ( const float2* pPoint : { &a, &c, &b } )
                    {
                        inoutAsset._vertices.push_back( makeVertex( *pPoint, -1.0f, boundsMin, extent ) );
                    }
                    inoutAsset._triangleSlots.push_back( static_cast<uint8>( FractureSurfaceSlot::Outer ) );
                    inoutAsset._triangleSlots.push_back( static_cast<uint8>( FractureSurfaceSlot::Outer ) );
                }
                piece._vertexCount        = static_cast<uint32>( inoutAsset._vertices.size() ) - piece._firstVertex;
                piece._firstHullPoint     = static_cast<uint32>( inoutAsset._hullPoints.size() );
                const float3& pieceCenter = inoutAsset._graph._nodes[leaf]._centroid;
                for ( const float2& point : points )
                {
                    inoutAsset._hullPoints.push_back( float3::fromPlanar( point ) - pieceCenter );
                }
                const AABB2D pieceBounds = computeBounds( points );
                piece._hullPointCount    = static_cast<uint32>( points.size() );
                piece._boundsMin         = float3::fromPlanar( pieceBounds._min );
                piece._boundsMax         = float3::fromPlanar( pieceBounds._max );
                inoutAsset._pieces.push_back( piece );
            }

            /** @brief 다각형의 넓이(부호 없음)와 무게 중심을 반환합니다. */
            static float32 computeArea( vector_reference<const float2> polygons, float2& outCentroid )
            {
                float32      twiceArea = 0.0f;
                float2       moment{};
                const size_t count = polygons.size();
                for ( size_t index = 0; index < count; ++index )
                {
                    const float2& from  = polygons[index];
                    const float2& to    = polygons[( index + 1 ) % count];
                    const float32 cross = from._x * to._y - to._x * from._y;
                    twiceArea += cross;
                    moment += ( from + to ) * cross;
                }
                outCentroid = MathUtil::abs( twiceArea ) > PolygonFractureUtilInternal::kMinTwiceArea ? moment / ( PolygonFractureUtilInternal::kCentroidMomentDivisor * twiceArea ) : ( count > 0 ? polygons[0] : float2{} );
                return MathUtil::abs( twiceArea ) * 0.5f;
            }
        };
    } // namespace

    expected<void> PolygonFractureUtil::fracture( vector_reference<const float2> borders, const FractureSettings& settings, FractureAsset& outAsset )
    {
        using Internal = PolygonFractureUtilInternal;
        using Corner   = Internal::Corner;
        outAsset.clear();
        if ( settings.isWithinLimits() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "too many pieces, slices or cluster levels (FractureSettings::kMaxPieceCount, kMaxLevelCount)" } );
        vector<float2> shapes( borders.begin(), borders.end() );
        float2         centroid{};
        const bool     bNonFinitePoint = ContainerUtil::containsIf( shapes, []( const float2& point )
        { return MathUtil::isFinite( point._x ) == false || MathUtil::isFinite( point._y ) == false; } );
        const bool     bBadOutline     = shapes.size() < 3 || bNonFinitePoint;
        if ( bBadOutline || ( PolygonFractureUtilInternal::computeArea( shapes, centroid ) > 0.0f ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the outline needs at least three points and an area" } );
        vector<uint32> orders( shapes.size() );
        for ( uint32 index = 0; index < static_cast<uint32>( orders.size() ); ++index )
        {
            orders[index] = index;
        }
        if ( PolygonTriangulationUtil::computeSignedArea( shapes, orders ) < 0.0f )
            VectorUtil::reverse( shapes );

        vector<float2> sites;
        Internal::placeSites( shapes, settings, sites );
        if ( sites.empty() )
            sites.push_back( centroid );
        const uint32 siteCount = static_cast<uint32>( sites.size() );

        vector<Corner> sources;
        for ( const float2& point : shapes )
        {
            sources.push_back( Corner{ point, Internal::kOuterTag } );
        }
        vector<vector<Corner>>        cells( siteCount );
        vector<Corner>                scratchList;
        vector<pair<float32, uint32>> nearList;
        for ( uint32 site = 0; site < siteCount; ++site )
        {
            cells[site] = Internal::cutCell( site, sites, sources, scratchList, nearList );
        }

        FracturePieceSet pieces;
        Internal::numberPieces( cells, pieces );
        if ( pieces._sitesOfPiece.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "no piece has area" } );
        Internal::linkPieces( cells, pieces );
        vector<uint32> leafOrders;
        FractureGraph::populateHierarchy( pieces._graph, settings._levelCounts, leafOrders );

        const AABB2D bounds = Internal::computeBounds( shapes );
        outAsset._graph     = std::move( pieces._graph );
        outAsset._seed      = settings._seed;
        outAsset._boundsMin = float3::fromPlanar( bounds._min );
        outAsset._boundsMax = float3::fromPlanar( bounds._max );
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( pieces._sitesOfPiece.size() ); ++leaf )
        {
            Internal::appendPiece( cells[pieces._sitesOfPiece[leafOrders[leaf]]], leaf, bounds._min, bounds._max - bounds._min, outAsset );
        }
        const expected<void> valid = ValidationContext::validateToExpected( outAsset, {} );
        if ( valid.has_value() == false )
        {
            outAsset.clear();
            return unexpected( Error{ ErrorType::InvalidArgument, "polygon fracture produced an invalid asset", valid.error() } );
        }
        return {};
    }
} // namespace sw
