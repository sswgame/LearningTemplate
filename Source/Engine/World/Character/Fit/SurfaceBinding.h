/**
 * @file SurfaceBinding.h
 * @brief 점을 원본 표면에 묶습니다(가장 가까운 삼각형의 무게중심 좌표 + 법선 방향 거리). 표면 소켓이 체형을 따르고, 장비가 몸의 모프 · 스킨을 받는 재료입니다.
 * @details 묶기(`bindPoints`)만 런타임이 쓴다. 묶음으로 몸의 모프 델타와 스킨 가중치를 장비로 옮기는 일은 에디터의 굽기 단계(`editor::BodySurfaceTransfer`)다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    struct AppearanceGeometry;

    class SurfaceBVH;

    /** @brief 한 점이 원본 표면에 연결된 위치입니다. */
    struct SW_API SurfaceBinding
    {
        uint32  _triangle{ 0 };        ///< 원본 삼각형 번호다.
        float32 _baryU{ 0.0f };        ///< 무게중심 좌표다(두 번째 정점 가중치).
        float32 _baryV{ 0.0f };        ///< 무게중심 좌표다(세 번째 정점 가중치).
        float32 _normalOffset{ 0.0f }; ///< 보간 법선 방향 거리다.
        uint8   _bBound{ SW_FALSE };   ///< 거리 안에서 표면을 찾았는지 나타낸다.

        /**
         * @brief 점마다 원본(@p source)의 가장 가까운 삼각형을 찾아 연결합니다(@p maxDistance 밖은 연결하지 않습니다). @p sourceBVH 는 원본 하나로 만든 것입니다.
         */
        static void bindPoints( const AppearanceGeometry& source, const SurfaceBVH& sourceBVH, vector_reference<const float3> listPoint, float32 maxDistance,
                                vector<SurfaceBinding>& outListBinding );
    };
} // namespace sw
