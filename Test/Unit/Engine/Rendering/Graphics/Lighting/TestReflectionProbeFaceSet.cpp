#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeFaceSet.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Lighting/ReflectionProbeAssetTestAccess.h"

SW_TEST_FILE_BEGIN( TestReflectionProbeFaceSet )

// 반사 프로브의 면 여섯(카메라)과 되읽은 바이트를 프로브 데이터로 접기 — 에디터 베이크와 실시간 갱신이 함께 쓰는 길이다. 디바이스 없이 돈다.

using namespace sw;

namespace
{
    constexpr float32 kTolerance = MathUtil::kCoarseEpsilon;

    /** @brief 면 @p faceIndex 의 색입니다. 면마다 달라 어느 면을 읽었는지 드러난다. */
    float3 makeFaceColor( uint32 faceIndex )
    {
        return float3{ static_cast<float32>( faceIndex + 1u ), static_cast<float32>( faceIndex ) * 0.5f, 0.25f };
    }

    /** @brief 면마다 한 색인 RGBA16F 바이트를 채웁니다. 행마다 @p paddingBytes 를 덧붙인다. */
    void fillFaces( ReflectionProbeFaceSet& inoutFaceSet, uint32 paddingBytes )
    {
        for ( uint32 faceIndex = 0; faceIndex < ReflectionProbeAsset::kFaceCount; ++faceIndex )
        {
            ReflectionProbeFaceSet::Capture& face       = inoutFaceSet._arrFace[faceIndex];
            const float3                color      = makeFaceColor( faceIndex );
            const half                  arrHalf[4] = { half::fromFloat( color._x ), half::fromFloat( color._y ), half::fromFloat( color._z ), half::fromFloat( 1.0f ) };
            face._rowBytes                         = face._size * static_cast<uint32>( sizeof( arrHalf ) ) + paddingBytes;
            face._bytes.assign( static_cast<size_t>( face._rowBytes ) * face._size, uint8{ 0xFF } );
            for ( uint32 row = 0; row < face._size; ++row )
            {
                for ( uint32 column = 0; column < face._size; ++column )
                {
                    Memory::copy( face._bytes.data() + static_cast<size_t>( row ) * face._rowBytes + column * sizeof( arrHalf ), arrHalf, sizeof( arrHalf ) );
                }
            }
        }
    }
} // namespace

/** @brief [ReflectionProbeFaceSetTest] 면마다 카메라가 제 방향을 화면 가운데에 놓고, 45° 옆이 화면 끝이다 — 여섯 면이 틈 없이 이어진다(위 · 아래를 보는 면도 행렬이 유한하다) */
SW_TEST_CASE( ReflectionProbeFaceSetTest, FaceCamerasLookAlongTheirAxis )
{
    const float3                 position{ 3.0f, -2.0f, 7.0f };
    const ReflectionProbeFaceSet faceSet = ReflectionProbeFaceSet::make( position, 16u, 8u, 4u, 3u );
    float3                       forwardSum{};
    for ( const ReflectionProbeFaceSet::Capture& face : faceSet._arrFace )
    {
        SW_EXPECT_EQUAL( face._size, 16u );
        SW_EXPECT_NEAR( face._forward.getLength(), 1.0f, kTolerance );
        forwardSum += face._forward;
        const float3 ahead  = position + face._forward * 10.0f;
        const float4 center = float4::transform( float4{ ahead._x, ahead._y, ahead._z, 1.0f }, face._viewProj );
        SW_EXPECT_NEAR( center._w, 10.0f, kTolerance );
        SW_EXPECT_NEAR( center._x, 0.0f, kTolerance );
        SW_EXPECT_NEAR( center._y, 0.0f, kTolerance );
        // 면의 오른쪽 축은 행렬이 정한다 — 방향에 수직인 두 축 가운데 어느 쪽이든 45° 는 화면 끝(|x| 또는 |y| = w)이다.
        const float3 side = MathUtil::abs( face._forward._y ) > 0.5f ? float3{ 1.0f, 0.0f, 0.0f } : float3{ 0.0f, 1.0f, 0.0f };
        const float3 edge = ahead + side * 10.0f;
        const float4 clip = float4::transform( float4{ edge._x, edge._y, edge._z, 1.0f }, face._viewProj );
        SW_EXPECT_NEAR( MathUtil::max( MathUtil::abs( clip._x ), MathUtil::abs( clip._y ) ), clip._w, kTolerance * 10.0f );
    }
    SW_EXPECT_NEAR( forwardSum.getLength(), 0.0f, kTolerance ); // 마주 보는 셋씩이다
}

/** @brief [ReflectionProbeFaceSetTest] 접은 데이터를 면의 방향으로 읽으면 그 면의 색이다 — 행 간격이 한 행보다 큰 되읽기(DX12 256 B 정렬)도 같다 */
SW_TEST_CASE( ReflectionProbeFaceSetTest, FoldedDataReturnsEachFaceColor )
{
    const float3 position{ 1.0f, 2.0f, 3.0f };
    for ( const uint32 paddingBytes : { 0u, 24u } )
    {
        ReflectionProbeFaceSet faceSet = ReflectionProbeFaceSet::make( position, 16u, 16u, 4u, 3u );
        fillFaces( faceSet, paddingBytes );
        ReflectionProbeAsset data;
        SW_REQUIRE_TRUE( faceSet.makeProbeData( data ).has_value() );
        SW_EXPECT_EQUAL( data._resolution, 16u );
        SW_EXPECT_NEAR( ( data._capturePosition - position ).getLength(), 0.0f, kTolerance );
        for ( uint32 faceIndex = 0; faceIndex < ReflectionProbeAsset::kFaceCount; ++faceIndex )
        {
            // 텍셀 가운데가 아닌 축 방향은 이웃 텍셀과 섞이지만 이웃도 같은 면이다. 옥타헤드럴 귀퉁이(-Y)만 자르기로 한 텍셀을 읽는다.
            const float3 color = ReflectionProbeAssetTestAccess::sampleLevel( data, 0u, faceSet._arrFace[faceIndex]._forward );
            SW_EXPECT_NEAR( ( color - makeFaceColor( faceIndex ) ).getLength(), 0.0f, 0.01f );
        }
    }
}

/** @brief [ReflectionProbeFaceSetTest] 바이트가 배치보다 짧은 면(되읽지 않은 면)은 접지 않는다 — 범위 밖을 읽지 않는다 */
SW_TEST_CASE( ReflectionProbeFaceSetTest, ShortFaceIsRejected )
{
    ReflectionProbeFaceSet faceSet = ReflectionProbeFaceSet::make( float3{}, 16u, 8u, 4u, 3u );
    ReflectionProbeAsset   data;
    SW_EXPECT_FALSE( faceSet.makeProbeData( data ).has_value() ); // 픽셀이 하나도 없다
    fillFaces( faceSet, 0u );
    faceSet._arrFace[3]._bytes.pop_back();
    SW_EXPECT_FALSE( faceSet.makeProbeData( data ).has_value() );
}

SW_TEST_FILE_END()
