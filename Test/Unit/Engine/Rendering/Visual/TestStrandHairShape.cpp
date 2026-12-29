#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/StrandHairShape.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStrandHairShape )
using namespace sw;

// 그룸의 CPU 규칙(가닥 뿌리 · 마디 길이 · 값 범위)을 GPU 없이 본다. 움직임과 그림은 시나리오 testbed.strand_hair 가 본다.

SW_TEST_CASE( StrandHairShapeTest, BuildsRootsOnCapWithEqualSegments )
{
    StrandHairShape shape{};
    shape._strandCount = 64;
    shape._pointCount  = 5;
    shape._length      = 0.4f;
    shape._rootRadius  = 0.2f;
    shape._capAngle    = 1.0f;

    vector<float4> listPoint;
    shape.computeRestPoints( listPoint );
    const size_t expectedCount = static_cast<size_t>( shape._strandCount ) * shape._pointCount;
    SW_EXPECT_EQUAL( listPoint.size(), expectedCount );
    if ( listPoint.size() != expectedCount )
        return;

    const float32 lowestRootHeight = shape._rootRadius * MathUtil::cos( shape._capAngle );
    const float32 segmentLength    = shape._length / static_cast<float32>( shape._pointCount - 1 );
    for ( uint32 strandIndex = 0; strandIndex < shape._strandCount; ++strandIndex )
    {
        const float4* pStrand = listPoint.data() + static_cast<size_t>( strandIndex ) * shape._pointCount;
        const float3  root{ pStrand[0]._x, pStrand[0]._y, pStrand[0]._z };
        SW_EXPECT_NEAR( root.getLength(), shape._rootRadius, 1e-4f );
        SW_EXPECT_TRUE( lowestRootHeight - 1e-4f <= root._y );
        SW_EXPECT_NEAR( pStrand[0]._w, 0.0f, 1e-6f );
        SW_EXPECT_NEAR( pStrand[shape._pointCount - 1]._w, 1.0f, 1e-6f );
        for ( uint32 pointIndex = 1; pointIndex < shape._pointCount; ++pointIndex )
        {
            const float3 current{ pStrand[pointIndex]._x, pStrand[pointIndex]._y, pStrand[pointIndex]._z };
            const float3 previous{ pStrand[pointIndex - 1]._x, pStrand[pointIndex - 1]._y, pStrand[pointIndex - 1]._z };
            SW_EXPECT_NEAR( ( current - previous ).getLength(), segmentLength, 1e-4f );
        }
    }
}

SW_TEST_CASE( StrandHairShapeTest, SanitizeClampsCountsAndLengths )
{
    StrandHairShape shape{};
    shape._strandCount = 0;
    shape._pointCount  = 1000;
    shape._length      = -1.0f;
    shape._droop       = -2.0f;

    shape.sanitize();
    SW_EXPECT_EQUAL( shape._strandCount, 1u );
    SW_EXPECT_EQUAL( shape._pointCount, StrandHairShape::kMaxPointCount );
    SW_EXPECT_TRUE( 0.0f < shape._length );
    SW_EXPECT_NEAR( shape._droop, 0.0f, 1e-6f );

    shape._strandCount = StrandHairShape::kMaxStrandCount * 2;
    shape._pointCount  = 0;
    shape.sanitize();
    SW_EXPECT_EQUAL( shape._strandCount, StrandHairShape::kMaxStrandCount );
    SW_EXPECT_EQUAL( shape._pointCount, StrandHairShape::kMinPointCount );
}

SW_TEST_FILE_END()
