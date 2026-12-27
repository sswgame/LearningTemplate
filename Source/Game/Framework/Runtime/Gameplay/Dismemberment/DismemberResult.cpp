#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dismemberment/DismemberResult.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    namespace
    {
        constexpr float32 kSeamDistance = MathUtil::kEpsilon; ///< 같은 위치로 보는 거리(m)

        /**
         * @brief 자른 위치와 같은 위치의 정점을 표시합니다(UV 이음매로 갈라진 같은 위치 정점도 표시합니다).
         * @param seamPositionsByX x 오름차순으로 정렬한 자른 위치입니다 — 정점마다 x 가 가까운 구간만 훑는다(정점 수 × 이음매 수의 이중 반복을 피한다).
         */
        void flagSeamVertices( const AppearanceGeometry& piece, const vector<float3>& seamPositionsByX, vector<uint8>& outFlags )
        {
            outFlags.assign( piece.getVertexCount(), SW_FALSE );
            for ( uint32 vertex = 0; vertex < piece.getVertexCount(); ++vertex )
            {
                const float3& position = piece._positionList[vertex];
                const auto    first    = VectorUtil::lowerBoundBy<&float3::_x>( seamPositionsByX, position._x - kSeamDistance );
                for ( auto seam = first; seam != seamPositionsByX.end() && seam->_x <= position._x + kSeamDistance; ++seam )
                {
                    if ( float3::getDistanceSquared( position, *seam ) <= kSeamDistance * kSeamDistance )
                    {
                        outFlags[vertex] = SW_TRUE;
                        break;
                    }
                }
            }
        }
    } // namespace

    bool DismemberResult::severRegions( const AppearanceGeometry& body, vector_reference<const uint16> vertexRegions, vector_reference<const uint16> severedRegions,
                                        DismemberResult& outResult )
    {
        outResult                  = DismemberResult{};
        const uint32 triangleCount = body.getTriangleCount();
        outResult._triangleSeveredList.assign( triangleCount, SW_FALSE );
        uint32 severedCount = 0;
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            uint32 cornersInRegion = 0;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                const uint32 vertex = body._indexList[triangle * 3 + corner];
                if ( vertex >= vertexRegions.size() )
                    continue;
                for ( const uint16 region : severedRegions )
                {
                    if ( vertexRegions[vertex] == region )
                    {
                        ++cornersInRegion;
                        break;
                    }
                }
            }
            if ( cornersInRegion >= 2 )
            {
                outResult._triangleSeveredList[triangle] = SW_TRUE;
                ++severedCount;
            }
        }
        AppearanceGeometry::splitByTriangleMask( body, outResult._triangleSeveredList, outResult._remaining, outResult._severed );
        if ( severedCount == 0 )
            return false;
        // 자른 위치(남은 쪽과 떨어진 쪽 삼각형이 함께 쓰는 정점)의 구멍만 막는다. 원래 있던 구멍은 그대로 둔다.
        vector<uint8> usedByKeptList( body.getVertexCount(), SW_FALSE );
        vector<uint8> usedBySeveredList( body.getVertexCount(), SW_FALSE );
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            vector<uint8>& usedList = outResult._triangleSeveredList[triangle] == SW_TRUE ? usedBySeveredList : usedByKeptList;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                usedList[body._indexList[triangle * 3 + corner]] = SW_TRUE;
            }
        }
        vector<float3> seamPositions;
        for ( uint32 vertex = 0; vertex < body.getVertexCount(); ++vertex )
        {
            if ( usedByKeptList[vertex] == SW_TRUE && usedBySeveredList[vertex] == SW_TRUE )
                seamPositions.push_back( body._positionList[vertex] );
        }
        VectorUtil::sort( seamPositions, []( const float3& lhs, const float3& rhs )
        { return lhs._x < rhs._x; } );
        vector<uint8> seamFlags;
        flagSeamVertices( outResult._remaining, seamPositions, seamFlags );
        (void)AppearanceGeometry::createCaps( outResult._remaining, outResult._remainingCap, &seamFlags ); // 막은 고리 수일 뿐이다. 0 이면 막을 구멍이 없다.
        flagSeamVertices( outResult._severed, seamPositions, seamFlags );
        (void)AppearanceGeometry::createCaps( outResult._severed, outResult._severedCap, &seamFlags ); // 막은 고리 수일 뿐이다. 0 이면 막을 구멍이 없다.
        return true;
    }
} // namespace sw
