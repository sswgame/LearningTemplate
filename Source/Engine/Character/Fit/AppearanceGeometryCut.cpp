#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/PositionWelder.h"

#include "Engine/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    namespace
    {
        struct GeometryCutInternal
        {
            static constexpr uint32 kNoVertex = constant::invalid_index::kUint32;

            static uint64 makeEdgeKey( uint32 from, uint32 to ) { return ( static_cast<uint64>( from ) << 32 ) | static_cast<uint64>( to ); }

            /**
             * @brief 정점마다, 허용 오차 안의 같은 위치를 가진 첫 정점 번호를 씁니다(용접). UV 이음매로 갈라진 정점이 한 정점으로 보입니다.
             * @details 대표는 정점 번호 순서로 처음 본 정점이라 같은 입력이면 같은 결과다.
             */
            static void makeWeldedVertexMap( const AppearanceGeometry& geometry, vector<uint32>& outListWelded )
            {
                vector<uint32> listPointIndex;
                PositionWelder welder;
                welder.weldAll( span<const float3>{ geometry._listPosition.data(), geometry._listPosition.size() }, listPointIndex );
                // 대표 점 번호는 처음 본 순서로 매겨지므로, 새 번호가 나올 때의 정점이 그 점의 첫 정점이다.
                vector<uint32> listFirstVertex;
                listFirstVertex.reserve( welder.getPointCount() );
                outListWelded.resize( listPointIndex.size() );
                for ( uint32 vertex = 0; vertex < listPointIndex.size(); ++vertex )
                {
                    const uint32 pointIndex = listPointIndex[vertex];
                    if ( pointIndex == listFirstVertex.size() )
                        listFirstVertex.push_back( vertex );
                    outListWelded[vertex] = listFirstVertex[pointIndex];
                }
            }

            /**
             * @brief 용접 정점(@p outListWelded) 기준으로 방향 있는 모서리(시작 → 끝)마다 나온 수를 셉니다.
             * @return 길이 0 모서리(한 위치로 접힌 삼각형)가 있으면 true 입니다. 그래도 모든 모서리를 센다.
             */
            [[nodiscard]] static bool countWeldedEdges( const AppearanceGeometry& geometry, vector<uint32>& outListWelded, unordered_map<uint64, uint32>& outMapEdgeCount )
            {
                makeWeldedVertexMap( geometry, outListWelded );
                outMapEdgeCount.clear();
                bool bDegenerate = false;
                for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
                {
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint32 from = outListWelded[geometry.getCornerVertexIndex( triangle, corner )];
                        const uint32 to   = outListWelded[geometry.getCornerVertexIndex( triangle, ( corner + 1 ) % 3 )];
                        bDegenerate       = bDegenerate || from == to;
                        ++outMapEdgeCount[makeEdgeKey( from, to )];
                    }
                }
                return bDegenerate;
            }

            static uint16 getOrCreateGroup( AppearanceGeometry& inoutTarget, const hashed_string& name )
            {
                const optional<uint16> found = inoutTarget.findGroup( name );
                if ( found.has_value() )
                    return *found;
                inoutTarget._listGroupName.push_back( name );
                return static_cast<uint16>( inoutTarget._listGroupName.size() - 1 );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void AppearanceGeometry::extractTriangles( const AppearanceGeometry& source, vector_reference<const uint8> listTriangleSelected, AppearanceGeometry& outGeometry,
                                               vector<uint32>* pOutListVertexRemap )
    {
        outGeometry.clear();
        outGeometry._listGroupName   = source._listGroupName;
        const uint32   vertexCount   = source.getVertexCount();
        const uint32   triangleCount = MathUtil::min( source.getTriangleCount(), static_cast<uint32>( listTriangleSelected.size() ) );
        vector<uint32> listRemap( vertexCount, GeometryCutInternal::kNoVertex );
        // 남는 정점은 원래 순서를 유지한다. 다시 분리한 부품이 원본과 같은 정점 번호를 갖게 하려는 것이다.
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            if ( listTriangleSelected[triangle] == 0 )
                continue;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                listRemap[source.getCornerVertexIndex( triangle, corner )] = 0;
            }
        }
        vector<uint32> listKeptVertex;
        for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
        {
            if ( listRemap[vertex] == GeometryCutInternal::kNoVertex )
                continue;
            listRemap[vertex] = static_cast<uint32>( listKeptVertex.size() );
            listKeptVertex.push_back( vertex );
        }
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            if ( listTriangleSelected[triangle] == 0 )
                continue;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                outGeometry._listIndex.push_back( listRemap[source.getCornerVertexIndex( triangle, corner )] );
            }
            if ( source._listTrianglePart.size() == source.getTriangleCount() )
                outGeometry._listTrianglePart.push_back( source._listTrianglePart[triangle] );
        }
        const bool bHasNormal = source._listNormal.size() == vertexCount;
        const bool bHasUV     = source._listUV.size() == vertexCount;
        const bool bHasSkin   = source._listSkin.size() == vertexCount;
        const bool bHasGroup  = source._listVertexGroup.size() == vertexCount;
        for ( const uint32 vertex : listKeptVertex )
        {
            outGeometry._listPosition.push_back( source._listPosition[vertex] );
            if ( bHasNormal )
                outGeometry._listNormal.push_back( source._listNormal[vertex] );
            if ( bHasUV )
                outGeometry._listUV.push_back( source._listUV[vertex] );
            if ( bHasSkin )
                outGeometry._listSkin.push_back( source._listSkin[vertex] );
            if ( bHasGroup )
                outGeometry._listVertexGroup.push_back( source._listVertexGroup[vertex] );
        }
        for ( const GeometryMorphTarget& morph : source._listMorph )
        {
            GeometryMorphTarget extracted;
            extracted._name            = morph._name;
            const bool bHasNormalDelta = morph._listNormalDelta.size() == vertexCount;
            for ( const uint32 vertex : listKeptVertex )
            {
                extracted._listPositionDelta.push_back( morph._listPositionDelta[vertex] );
                if ( bHasNormalDelta )
                    extracted._listNormalDelta.push_back( morph._listNormalDelta[vertex] );
            }
            outGeometry._listMorph.push_back( std::move( extracted ) );
        }
        if ( pOutListVertexRemap != nullptr )
            *pOutListVertexRemap = std::move( listRemap );
    }

    void AppearanceGeometry::splitByTriangleMask( const AppearanceGeometry& source, vector_reference<const uint8> listTriangleSevered, AppearanceGeometry& outKept,
                                                  AppearanceGeometry& outSevered )
    {
        // 마스크가 짧으면 남은 삼각형은 남긴다.
        const uint32  triangleCount = source.getTriangleCount();
        vector<uint8> listKept( triangleCount, SW_TRUE );
        vector<uint8> listSevered( triangleCount, SW_FALSE );
        for ( uint32 triangle = 0; triangle < triangleCount && triangle < listTriangleSevered.size(); ++triangle )
        {
            const bool bSevered   = listTriangleSevered[triangle] != 0;
            listKept[triangle]    = bSevered ? SW_FALSE : SW_TRUE;
            listSevered[triangle] = bSevered ? SW_TRUE : SW_FALSE;
        }
        extractTriangles( source, listKept, outKept );
        extractTriangles( source, listSevered, outSevered );
    }

    void AppearanceGeometry::appendGeometry( AppearanceGeometry& inoutTarget, const AppearanceGeometry& source, uint16 trianglePart )
    {
        const uint32 baseVertex        = inoutTarget.getVertexCount();
        const uint32 sourceVertexCount = source.getVertexCount();
        const uint32 targetTriangles   = inoutTarget.getTriangleCount();
        // 선택 필드는 한쪽에만 있어도 맞춰 채운다(없는 쪽은 기본값).
        const bool bAnyNormal = inoutTarget._listNormal.empty() == false || source._listNormal.empty() == false;
        const bool bAnyUV     = inoutTarget._listUV.empty() == false || source._listUV.empty() == false;
        const bool bAnySkin   = inoutTarget._listSkin.empty() == false || source._listSkin.empty() == false;
        const bool bAnyGroup  = inoutTarget._listVertexGroup.empty() == false || source._listVertexGroup.empty() == false;
        if ( bAnyNormal )
            inoutTarget._listNormal.resize( baseVertex, float3::UnitY );
        if ( bAnyUV )
            inoutTarget._listUV.resize( baseVertex, float2::Zero );
        if ( bAnySkin )
            inoutTarget._listSkin.resize( baseVertex, SkinInfluence{} );
        if ( bAnyGroup )
            inoutTarget._listVertexGroup.resize( baseVertex, CharacterGeometryConstant::kNoGroup );
        const bool bAnyPart = inoutTarget._listTrianglePart.empty() == false || source._listTrianglePart.empty() == false ||
                              trianglePart != CharacterGeometryConstant::kNoPart;
        if ( bAnyPart )
            inoutTarget._listTrianglePart.resize( targetTriangles, CharacterGeometryConstant::kNoPart );

        for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
        {
            inoutTarget._listPosition.push_back( source._listPosition[vertex] );
            if ( bAnyNormal )
                inoutTarget._listNormal.push_back( source._listNormal.size() == sourceVertexCount ? source._listNormal[vertex] : float3::UnitY );
            if ( bAnyUV )
                inoutTarget._listUV.push_back( source._listUV.size() == sourceVertexCount ? source._listUV[vertex] : float2::Zero );
            if ( bAnySkin )
                inoutTarget._listSkin.push_back( source._listSkin.size() == sourceVertexCount ? source._listSkin[vertex] : SkinInfluence{} );
            if ( bAnyGroup )
            {
                uint16 group = CharacterGeometryConstant::kNoGroup;
                if ( source._listVertexGroup.size() == sourceVertexCount && source._listVertexGroup[vertex] < source._listGroupName.size() )
                    group = GeometryCutInternal::getOrCreateGroup( inoutTarget, source._listGroupName[source._listVertexGroup[vertex]] );
                inoutTarget._listVertexGroup.push_back( group );
            }
        }
        for ( const uint32 index : source._listIndex )
        {
            inoutTarget._listIndex.push_back( baseVertex + index );
        }
        if ( bAnyPart )
        {
            for ( uint32 triangle = 0; triangle < source.getTriangleCount(); ++triangle )
            {
                const bool bSourceHasPart = source._listTrianglePart.size() == source.getTriangleCount();
                inoutTarget._listTrianglePart.push_back( trianglePart != CharacterGeometryConstant::kNoPart ? trianglePart
                                                                                                            : ( bSourceHasPart ? source._listTrianglePart[triangle]
                                                                                                                               : CharacterGeometryConstant::kNoPart ) );
            }
        }
        // 모프는 이름으로 맞춘다. 한쪽에만 있는 모프는 다른 쪽 구간이 0 이다.
        for ( GeometryMorphTarget& targetMorph : inoutTarget._listMorph )
        {
            targetMorph._listPositionDelta.resize( baseVertex, float3::Zero );
            const GeometryMorphTarget* pSourceMorph = source.findMorph( targetMorph._name );
            for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
            {
                targetMorph._listPositionDelta.push_back( pSourceMorph != nullptr ? pSourceMorph->_listPositionDelta[vertex] : float3::Zero );
            }
            // 법선 델타도 한쪽에만 있으면 없는 쪽 구간이 0 이다. 앞쪽에 없다고 건너뛰면 붙이는 순서에 따라 뒤 부품의 델타가 사라진다.
            const bool bSourceNormal = pSourceMorph != nullptr && pSourceMorph->_listNormalDelta.size() == sourceVertexCount;
            if ( targetMorph._listNormalDelta.empty() == false || bSourceNormal )
            {
                targetMorph._listNormalDelta.resize( baseVertex, float3::Zero );
                for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
                {
                    targetMorph._listNormalDelta.push_back( bSourceNormal ? pSourceMorph->_listNormalDelta[vertex] : float3::Zero );
                }
            }
        }
        for ( const GeometryMorphTarget& sourceMorph : source._listMorph )
        {
            if ( inoutTarget.findMorph( sourceMorph._name ) != nullptr )
                continue;
            GeometryMorphTarget added;
            added._name = sourceMorph._name;
            added._listPositionDelta.assign( baseVertex, float3::Zero );
            added._listPositionDelta.insert( added._listPositionDelta.end(), sourceMorph._listPositionDelta.begin(), sourceMorph._listPositionDelta.end() );
            if ( sourceMorph._listNormalDelta.size() == sourceVertexCount )
            {
                added._listNormalDelta.assign( baseVertex, float3::Zero );
                added._listNormalDelta.insert( added._listNormalDelta.end(), sourceMorph._listNormalDelta.begin(), sourceMorph._listNormalDelta.end() );
            }
            inoutTarget._listMorph.push_back( std::move( added ) );
        }
    }

    void AppearanceGeometry::findBoundaryLoops( const AppearanceGeometry& geometry, vector<vector<uint32>>& outListLoop )
    {
        outListLoop.clear();
        // 같은 위치의 정점을 하나로 본다. UV 이음매로 갈라진 정점이 가짜 경계를 만들지 않게 하려는 것이다.
        vector<uint32>                listWelded;
        unordered_map<uint64, uint32> mapEdgeCount;
        (void)GeometryCutInternal::countWeldedEdges( geometry, listWelded, mapEdgeCount ); // 길이 0 모서리는 반대 모서리도 자신이라 경계가 아니다
        // 경계 모서리는 반대 방향 모서리가 없는 것이다. 시작 정점에서 끝 정점으로 잇는다.
        unordered_map<uint32, uint32> mapNext;
        vector<uint32>                listStart;
        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
        {
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                const uint32 from = listWelded[geometry.getCornerVertexIndex( triangle, corner )];
                const uint32 to   = listWelded[geometry.getCornerVertexIndex( triangle, ( corner + 1 ) % 3 )];
                if ( mapEdgeCount.find( GeometryCutInternal::makeEdgeKey( to, from ) ) != mapEdgeCount.end() )
                    continue;
                if ( mapNext.find( from ) != mapNext.end() )
                    continue; // 나비 모양(한 정점에 경계 둘)이면 첫 것만 잇는다.
                mapNext.emplace( from, to );
                listStart.push_back( from );
            }
        }
        unordered_map<uint32, uint8> mapVisited;
        for ( const uint32 start : listStart )
        {
            if ( mapVisited.find( start ) != mapVisited.end() )
                continue;
            vector<uint32> listLoopVertex;
            uint32         current = start;
            for ( size_t step = 0; step <= mapNext.size(); ++step )
            {
                if ( mapVisited.find( current ) != mapVisited.end() )
                    break;
                mapVisited.emplace( current, static_cast<uint8>( SW_TRUE ) );
                listLoopVertex.push_back( current );
                const auto next = mapNext.find( current );
                if ( next == mapNext.end() )
                    break;
                current = next->second;
            }
            if ( listLoopVertex.size() >= 3 && current == start )
                outListLoop.push_back( std::move( listLoopVertex ) );
        }
    }

    uint32 AppearanceGeometry::createCaps( const AppearanceGeometry& geometry, AppearanceGeometry& outCap, const vector<uint8>* pVertexOnSeam )
    {
        outCap.clear();
        vector<vector<uint32>> listLoop;
        findBoundaryLoops( geometry, listLoop );
        const bool bHasSkin    = geometry.isSkinned();
        uint32     cappedCount = 0;
        for ( const vector<uint32>& loop : listLoop )
        {
            const bool bOffSeam = pVertexOnSeam != nullptr && VectorUtil::containsIf( loop, [pVertexOnSeam]( uint32 vertex )
            { return vertex < pVertexOnSeam->size() && ( *pVertexOnSeam )[vertex] != 0; } ) == false;
            if ( bOffSeam )
                continue;
            ++cappedCount;
            float3 center = float3::Zero;
            for ( const uint32 vertex : loop )
            {
                center += geometry._listPosition[vertex];
            }
            center *= 1.0f / static_cast<float32>( loop.size() );
            // 뉴웰 법선이다. 경계 감음(원래 면 기준)의 반대가 캡의 바깥쪽이다.
            float3 newell = float3::Zero;
            for ( size_t corner = 0; corner < loop.size(); ++corner )
            {
                const float3& current = geometry._listPosition[loop[corner]];
                const float3& next    = geometry._listPosition[loop[( corner + 1 ) % loop.size()]];
                newell += ( current - center ).cross( next - center );
            }
            const float3 capNormal = CharacterGeometryUtil::makeUnitOr( -newell, float3::UnitY );
            const float3 tangent   = CharacterGeometryUtil::makeUnitOr( geometry._listPosition[loop.front()] - center, float3::UnitX );
            const float3 bitangent = capNormal.cross( tangent );
            float32      radius    = 0.0f;
            for ( const uint32 vertex : loop )
            {
                radius = MathUtil::max( radius, float3::getDistance( geometry._listPosition[vertex], center ) );
            }
            const float32 uvScale    = radius > 0.0f ? 0.5f / radius : 0.0f;
            const uint32  baseVertex = outCap.getVertexCount();
            outCap._listPosition.push_back( center );
            outCap._listNormal.push_back( capNormal );
            outCap._listUV.push_back( float2( 0.5f, 0.5f ) );
            if ( bHasSkin )
                outCap._listSkin.push_back( geometry._listSkin[loop.front()] );
            for ( const uint32 vertex : loop )
            {
                const float3 offset = geometry._listPosition[vertex] - center;
                outCap._listPosition.push_back( geometry._listPosition[vertex] );
                outCap._listNormal.push_back( capNormal );
                outCap._listUV.push_back( float2( 0.5f + offset.dot( tangent ) * uvScale, 0.5f + offset.dot( bitangent ) * uvScale ) );
                if ( bHasSkin )
                    outCap._listSkin.push_back( geometry._listSkin[vertex] );
            }
            const uint32 loopCount = static_cast<uint32>( loop.size() );
            for ( uint32 corner = 0; corner < loopCount; ++corner )
            {
                // 경계 모서리 (a → b) 를 캡은 (b → a) 로 지나야 원래 면과 맞물려 닫힌다.
                const uint32 vertexA = baseVertex + 1 + corner;
                const uint32 vertexB = baseVertex + 1 + ( corner + 1 ) % loopCount;
                outCap._listIndex.push_back( vertexB );
                outCap._listIndex.push_back( vertexA );
                outCap._listIndex.push_back( baseVertex );
            }
        }
        return cappedCount;
    }

    bool AppearanceGeometry::isClosed( const AppearanceGeometry& geometry )
    {
        if ( geometry.getTriangleCount() == 0 )
            return false;
        // 방향 있는 모서리가 각각 한 번, 그 반대가 한 번 있으면 감음까지 맞는 닫힌 면이다.
        vector<uint32>                listWelded;
        unordered_map<uint64, uint32> mapEdgeCount;
        if ( GeometryCutInternal::countWeldedEdges( geometry, listWelded, mapEdgeCount ) )
            return false;
        for ( const auto& [edgeKey, count] : mapEdgeCount )
        {
            const uint32 from              = static_cast<uint32>( edgeKey >> 32 );
            const uint32 to                = static_cast<uint32>( edgeKey & 0xFFFFFFFFu );
            const auto   opposite          = mapEdgeCount.find( GeometryCutInternal::makeEdgeKey( to, from ) );
            const bool   bOpenBoundaryEdge = count != 1 || opposite == mapEdgeCount.end() || opposite->second != 1;
            if ( bOpenBoundaryEdge )
                return false;
        }
        return true;
    }
} // namespace sw
