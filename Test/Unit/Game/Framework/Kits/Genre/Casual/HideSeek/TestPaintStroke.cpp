#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/PaintColorComponent.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"

SW_TEST_FILE_BEGIN( TestPaintStroke )

sw::PaintStroke makeStroke( float u, float v, float radius, const sw::float3& color )
{
    sw::PaintStroke stroke{};
    stroke._uv     = sw::float2{ u, v };
    stroke._radius = radius;
    stroke._color  = color;
    return stroke;
}

/** @brief [PaintStrokeTest] 자국은 둘레를 돌아 이어지고 나중 자국이 위에 덮는다 */
SW_TEST_CASE( PaintStrokeTest, StrokeWrapsAroundAndLaterWins )
{
    sw::vector<sw::PaintStroke> listStroke;
    listStroke.push_back( makeStroke( 0.0f, 0.5f, 0.1f, sw::float3{ 1.0f, 0.0f, 0.0f } ) );
    sw::vector<uint8> pixels;
    sw::PaintStroke::rasterize( sw::float3{ 0.0f, 0.0f, 1.0f }, listStroke, pixels );
    constexpr uint32 kSize = sw::PaintStroke::kCanvasSize;
    SW_REQUIRE_EQUAL( static_cast<size_t>( kSize ) * kSize * 4, pixels.size() );
    const size_t left    = static_cast<size_t>( kSize / 2 ) * kSize * 4;
    const size_t right   = left + static_cast<size_t>( kSize - 1 ) * 4;
    const size_t farSide = left + static_cast<size_t>( kSize / 2 ) * 4;
    SW_EXPECT_EQUAL( 255, static_cast<int>( pixels[left] ) );
    SW_EXPECT_EQUAL( 255, static_cast<int>( pixels[right] ) );
    SW_EXPECT_EQUAL( 0, static_cast<int>( pixels[farSide] ) );

    listStroke.push_back( makeStroke( 0.0f, 0.5f, 0.1f, sw::float3{ 0.0f, 1.0f, 0.0f } ) );
    sw::PaintStroke::rasterize( sw::float3{ 0.0f, 0.0f, 1.0f }, listStroke, pixels );
    SW_EXPECT_EQUAL( 0, static_cast<int>( pixels[left] ) );
    SW_EXPECT_EQUAL( 255, static_cast<int>( pixels[left + 1] ) );
}

/** @brief [PaintStrokeTest] 평균색은 칠한 넓이만큼 바탕색에서 옮겨 간다 */
SW_TEST_CASE( PaintStrokeTest, MeanColorFollowsPaintedArea )
{
    const sw::float3            base{ 0.0f, 0.0f, 0.0f };
    sw::vector<sw::PaintStroke> listStroke;
    SW_EXPECT_TRUE( sw::PaintStroke::computeMeanColor( base, listStroke )._x == 0.0f );
    listStroke.push_back( makeStroke( 0.5f, 0.5f, 0.25f, sw::float3{ 1.0f, 1.0f, 1.0f } ) );
    const float mean = sw::PaintStroke::computeMeanColor( base, listStroke )._x;
    // 반지름 0.25 원의 넓이는 약 0.196 이다.
    SW_EXPECT_TRUE( 0.18f < mean && mean < 0.21f );
}

/** @brief [PaintStrokeTest] 캔버스와 평균색은 한 스레드로 돌든 워커로 나누든 같은 비트다 */
SW_TEST_CASE( PaintStrokeTest, WorkersGiveTheSameBits )
{
    const sw::float3            base{ 0.31f, 0.17f, 0.73f };
    sw::vector<sw::PaintStroke> listStroke;
    for ( int32 index = 0; index < 12; ++index )
    {
        const float ratio = static_cast<float>( index ) / 12.0f;
        listStroke.push_back( makeStroke( ratio, 1.0f - ratio, 0.13f, sw::float3{ ratio, 0.37f, 0.91f - ratio } ) );
    }
    sw::vector<uint8> serialPixels;
    sw::PaintStroke::rasterize( base, listStroke, serialPixels );
    const sw::float3 serialMean = sw::PaintStroke::computeMeanColor( base, listStroke );

    const sw::ScopedParallelForWrapper wrapper{ &sw::ParallelForTestUtil::runOnWorkers };
    sw::vector<uint8>                  workerPixels;
    sw::PaintStroke::rasterize( base, listStroke, workerPixels );
    SW_EXPECT_TRUE( serialPixels == workerPixels );
    const sw::float3 workerMean = sw::PaintStroke::computeMeanColor( base, listStroke );
    SW_EXPECT_TRUE( serialMean._x == workerMean._x && serialMean._y == workerMean._y && serialMean._z == workerMean._z ); // `float3 ==` 는 허용치 비교다
}

/** @brief [PaintStrokeTest] 바깥에서 온 자국은 범위 안으로 자르고 유한하지 않으면 버린다 */
SW_TEST_CASE( PaintStrokeTest, NormalizeClampsAndRejects )
{
    sw::PaintStroke stroke = makeStroke( 2.0f, -1.0f, 9.0f, sw::float3{ 3.0f, -1.0f, 0.5f } );
    SW_EXPECT_TRUE( sw::PaintStroke::tryNormalize( stroke ) );
    SW_EXPECT_TRUE( stroke._uv._x == 1.0f && stroke._uv._y == 0.0f );
    SW_EXPECT_TRUE( stroke._radius == sw::PaintStroke::kMaxRadius );
    SW_EXPECT_TRUE( stroke._color._x == 1.0f && stroke._color._y == 0.0f );
    stroke._radius = std::numeric_limits<float>::quiet_NaN();
    SW_EXPECT_FALSE( sw::PaintStroke::tryNormalize( stroke ) );
}

/** @brief [PaintStrokeTest] 보는 쪽이 90 도 돌면 붓은 둘레의 4 분의 1 만큼 옮겨 간다 */
SW_TEST_CASE( PaintStrokeTest, AimMovesAroundTheBody )
{
    const sw::float2 front = sw::PaintStroke::computeAimUV( 0.0f, 0.0f );
    const sw::float2 side  = sw::PaintStroke::computeAimUV( 1.5707963f, 0.0f );
    float            turn  = front._x - side._x;
    turn                   = turn < 0.0f ? turn + 1.0f : turn;
    SW_EXPECT_TRUE( 0.24f < turn && turn < 0.26f );
    SW_EXPECT_TRUE( 0.49f < front._y && front._y < 0.51f );
}

SW_TEST_FILE_END()
