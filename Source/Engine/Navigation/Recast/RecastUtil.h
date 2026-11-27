/**
 * @file RecastUtil.h
 * @brief Recast · Detour 와 엔진 형식 사이의 규칙입니다 — 영역 번호 · 폴리곤 표시 비트, 폴리 참조, 점을 내비메시에 붙이기.
 * @details 베이크(`RecastNavMesh`) · 층에서 짓기(`RecastTileCache`) · 군중(`DetourNavCrowd`)이 같은 규칙을 쓴다.
 *          엔진 영역 i 는 Recast 영역 i + 1(0 은 걷지 못함)이고, 폴리곤 표시 비트는 1 << i 다. 질의 필터의 영역 비트가 그대로 표시 비트다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Navigation/NavigationQuery.h"

#include <recastnavigation/DetourNavMeshQuery.h>

// Detour 는 64 비트 폴리 참조로 짓는다(`ThirdParty/recastnavigation/vcpkg-port` 의 `RECASTNAVIGATION_DT_POLYREF64`). 32 비트는 타일 · 폴리 22 비트라
// 큰 월드(16K 타일 넘게)가 서지 않았다(감사 S-6). 옛 설치가 남아 좁은 참조로 지어지면 여기서 컴파일이 멈춘다.
static_assert( sizeof( dtPolyRef ) == sizeof( sw::NavPolyRef ), "Detour must be built with DT_POLYREF64 (vcpkg overlay port ThirdParty/recastnavigation/vcpkg-port)" );

namespace sw
{
    /** @brief Recast 백엔드 경계의 규칙입니다(전부 static). Recast 의 걷지 못함 `RC_NULL_AREA` 는 0 이다. */
    struct RecastUtil
    {
        static constexpr uint8 kNullArea = 0;

        /** @brief 엔진 영역 번호(또는 걷지 못함)의 Recast 영역입니다. */
        static uint8 toRecastArea( uint8 area )
        {
            if ( area == NavigationConstant::kNotWalkableArea || area >= NavigationConstant::kMaxAreaCount )
                return kNullArea;
            return static_cast<uint8>( area + 1 );
        }

        /** @brief Recast 영역의 폴리곤 표시 비트입니다(질의 필터의 영역 비트와 같다). 엔진 영역이 아니면 0 입니다. */
        static uint16 toPolyFlags( uint8 recastArea )
        {
            const bool bEngineArea = 1 <= recastArea && recastArea <= NavigationConstant::kMaxAreaCount;
            return bEngineArea ? static_cast<uint16>( 1u << ( recastArea - 1 ) ) : static_cast<uint16>( 0 );
        }

        /** @brief Detour 참조를 엔진 형식으로 바꿉니다. 폭이 같다(위 `static_assert`). */
        static NavPolyRef toNavPolyRef( dtPolyRef polyRef ) { return static_cast<NavPolyRef>( polyRef ); }
        /** @brief 엔진 형식을 Detour 참조로 바꿉니다. */
        static dtPolyRef toDetourPolyRef( NavPolyRef polyRef ) { return static_cast<dtPolyRef>( polyRef ); }

        /**
         * @brief 질의 상자 안의 가장 가까운 폴리곤을 찾습니다. 못 찾거나 붙은 점이 상자 밖이면 ref 0 으로 답합니다.
         * @details Detour 는 경계 상자만 질의 상자에 걸친 폴리곤도 고르고 그 폴리곤 위 가장 가까운 점을 돌려준다 — 점이 상자 밖일 수 있다(돌린 장애물 구멍 옆 삼각형).
         *          계약(상자 안의 점)을 한 곳에서 지킨다. 높이는 경사면 투영이 상자 밖으로 나갈 수 있어 가로(XZ)만 본다.
         * @param pPosition 질의 점(x, y, z). @param pHalfExtent 질의 상자의 반 크기(x, y, z). @param pOutNearest 붙은 점(x, y, z)이며 ref 가 0 이면 값이 정해지지 않는다.
         */
        static dtPolyRef findPolyInBox( const dtNavMeshQuery* pQuery, const float32* pPosition, const float32* pHalfExtent, const dtQueryFilter* pFilter, float32* pOutNearest )
        {
            dtPolyRef polyRef = 0;
            // 결과는 ref 로 본다 — 못 찾으면 0 이다
            (void)pQuery->findNearestPoly( pPosition, pHalfExtent, pFilter, &polyRef, pOutNearest );
            if ( polyRef == 0 )
                return 0;
            if ( MathUtil::abs( pOutNearest[0] - pPosition[0] ) > pHalfExtent[0] || MathUtil::abs( pOutNearest[2] - pPosition[2] ) > pHalfExtent[2] )
                return 0;
            return polyRef;
        }
    };
} // namespace sw
