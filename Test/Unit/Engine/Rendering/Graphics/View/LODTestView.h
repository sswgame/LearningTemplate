/**
 * @file LODTestView.h
 * @brief LOD 테스트가 함께 쓰는 뷰입니다(Tests 폴더라 배포에 없다).
 * @details (0, 0, -10) 에서 원점(+Z)을 보는 시야각 90° · 정사각 화면이다. 투영 y 배율 cot( 45° ) = 1 이라 클립 w 가 곧 +Z 거리이고 화면 크기 = 반지름 / 거리다.
 */
#pragma once
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Rendering/Graphics/View/LODView.h"

namespace sw::test
{
    struct LODTestView
    {
        static LODView make( float32 farDistance = 1000.0f )
        {
            const float3   eye  = float3{ 0.0f, 0.0f, -10.0f };
            const float4x4 view = float4x4::makeLookAt( eye, float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f } );
            const float4x4 proj = float4x4::makePerspectiveFieldOfView( MathUtil::kPi * 0.5f, 1.0f, 0.1f, farDistance );
            return LODView::make( view * proj, eye );
        }
    };
} // namespace sw::test
