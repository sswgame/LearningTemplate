#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dismemberment/DismemberResult.h"

#include "Engine/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    namespace
    {
        constexpr float32 kSeamDistance = 1.0e-6f; ///< 같은 위치로 보는 거리(m)

        /**
         * @brief 자른 위치와 같은 위치의 정점을 표시합니다(UV 이음매로 갈라진 같은 위치 정점도 표시합니다).
         * @param listSeamPositionByX x 오름차순으로 정렬한 자른 위치입니다 — 정점마다 x 가 가까운 구간만 훑는다(정점 수 × 이음매 수의 이중 반복을 피한다).
         */
        void flagSeamVertices( const AppearanceGeometry& piece, const vector<float3>& listSeamPositionByX, vector<uint8>& outListFlag )
        {
            outListFlag.assign( piece.getVertexCount(), SW_FALSE );
            for ( uint32 vertex = 0; vertex < piece.getVertexCount(); ++vertex )
            {
                const float3& position = piece._listPosition[vertex];
                const auto    first    = std::lower_bound( listSeamPositionByX.begin(), listSeamPositionByX.end(), position._x - kSeamDistance, []( const float3& seam, float32 x )
                      { return seam._x < x; } );
                for ( auto seam = first; seam != listSeamPositionByX.end() && seam->_x <= position._x + kSeamDistance; ++seam )
                {
                    if ( float3::getDistanceSquared( position, *seam ) <= kSeamDistance * kSeamDistance )
                    {
                        outListFlag[vertex] = SW_TRUE;
                        break;
                    }
                }
            }
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool DismemberResult::severRegions( const AppearanceGeometry& body, vector_reference<const uint16> listVertexRegion, vector_reference<const uint16> listSeveredRegion,
                                        DismemberResult& outResult )
    {
        outResult                  = DismemberResult{};
        const uint32 triangleCount = body.getTriangleCount();
        outResult._listTriangleSevered.assign( triangleCount, SW_FALSE );
        uint32 severedCount = 0;
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            uint32 cornersInRegion = 0;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                const uint32 vertex = body._listIndex[triangle * 3 + corner];
                if ( vertex >= listVertexRegion.size() )
                    continue;
                for ( const uint16 region : listSeveredRegion )
                {
                    if ( listVertexRegion[vertex] == region )
                    {
                        ++cornersInRegion;
                        break;
                    }
                }
            }
            if ( cornersInRegion >= 2 )
            {
                outResult._listTriangleSevered[triangle] = SW_TRUE;
                ++severedCount;
            }
        }
        AppearanceGeometry::splitByTriangleMask( body, outResult._listTriangleSevered, outResult._remaining, outResult._severed );
        if ( severedCount == 0 )
            return false;
        // 자른 위치(남은 쪽과 떨어진 쪽 삼각형이 함께 쓰는 정점)의 구멍만 막는다. 원래 있던 구멍은 그대로 둔다.
        vector<uint8> listUsedByKept( body.getVertexCount(), SW_FALSE );
        vector<uint8> listUsedBySevered( body.getVertexCount(), SW_FALSE );
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            vector<uint8>& listUsed = outResult._listTriangleSevered[triangle] == SW_TRUE ? listUsedBySevered : listUsedByKept;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                listUsed[body._listIndex[triangle * 3 + corner]] = SW_TRUE;
            }
        }
        vector<float3> listSeamPosition;
        for ( uint32 vertex = 0; vertex < body.getVertexCount(); ++vertex )
        {
            if ( listUsedByKept[vertex] == SW_TRUE && listUsedBySevered[vertex] == SW_TRUE )
                listSeamPosition.push_back( body._listPosition[vertex] );
        }
        std::sort( listSeamPosition.begin(), listSeamPosition.end(), []( const float3& lhs, const float3& rhs )
        { return lhs._x < rhs._x; } );
        vector<uint8> listSeamFlag;
        flagSeamVertices( outResult._remaining, listSeamPosition, listSeamFlag );
        (void)AppearanceGeometry::createCaps( outResult._remaining, outResult._remainingCap, &listSeamFlag ); // 막은 고리 수일 뿐이다. 0 이면 막을 구멍이 없다.
        flagSeamVertices( outResult._severed, listSeamPosition, listSeamFlag );
        (void)AppearanceGeometry::createCaps( outResult._severed, outResult._severedCap, &listSeamFlag ); // 막은 고리 수일 뿐이다. 0 이면 막을 구멍이 없다.
        return true;
    }
} // namespace sw
