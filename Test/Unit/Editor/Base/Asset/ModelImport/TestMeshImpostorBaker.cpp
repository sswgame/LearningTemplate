// MeshImpostorBakerTest — 임포스터의 CPU 굽기: 아틀라스 칸의 알베도 · 노멀 · 깊이, 뒷면 노멀, 틀린 설정 거절(nogpu). 셰이더(impostor.hlsl)와 같은 식(`impostor_math.hlsli`)으로 되읽는다.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Asset/ModelImport/MeshImpostorBaker.h"

#include "Engine/Data/Asset/BakeStepList.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshImpostor.h"

#include "shared/surface/impostor_math.hlsli"
#include "shared/surface/impostor_packing.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMeshImpostorBaker )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct MeshImpostorBakerTestInternal
    {
        /** @brief +Z 를 보는 사각형(반 변 @p halfExtent, XY 평면에 나란하고 z = @p depth)을 @p inoutData 에 덧붙입니다. */
        static void appendQuad( MeshAssetData& inoutData, float32 halfExtent, float32 depth )
        {
            const uint32  firstVertex       = static_cast<uint32>( inoutData._listVertex.size() );
            const float32 arrPosition[4][2] = {
                {-halfExtent, -halfExtent},
                { halfExtent, -halfExtent},
                { halfExtent,  halfExtent},
                {-halfExtent,  halfExtent}
            };
            for ( uint32 index = 0; index < 4; ++index )
            {
                MeshVertex vertex{};
                vertex._arrPosition[0] = arrPosition[index][0];
                vertex._arrPosition[1] = arrPosition[index][1];
                vertex._arrPosition[2] = depth;
                vertex._arrNormal[2]   = 1.0f;
                vertex._arrUV[0]       = arrPosition[index][0] + 0.5f;
                vertex._arrUV[1]       = 0.5f - arrPosition[index][1];
                for ( float32& channel : vertex._arrColor )
                {
                    channel = 1.0f;
                }
                inoutData._listVertex.push_back( vertex );
            }
            constexpr uint32 kArrCorner[6] = { 0, 1, 2, 0, 2, 3 };
            for ( const uint32 corner : kArrCorner )
            {
                inoutData._listIndex.push_back( firstVertex + corner );
            }
        }

        /** @brief +Z 를 보는 한 변 1 의 사각형(원점 중심, XY 평면)입니다. */
        static MeshAssetData makeQuad()
        {
            MeshAssetData data{};
            appendQuad( data, 0.5f, 0.0f );
            return data;
        }

        /** @brief 굽기를 부를 키입니다. 임포터와 같은 길(판 섞기 결과)로 얻는다. 테스트는 원본 해시가 없어 단계 하나짜리 목록에 0 을 섞는다. */
        static BakeStepKey<MeshImpostorBaker> makeBakeKey() { return BakeStepList<MeshImpostorBaker>::mixVersions( 0, "test" ).makeKey<MeshImpostorBaker>(); }
    };
} // namespace

/**
 * @brief [MeshImpostorBakerTest] +Z 를 보는 사각형을 구우면 +Z 프레임(uv (1, 1) — 프레임 (N-1, N-1))의 가운데가 표면색 · +Z 노멀 · 구 중간 깊이로 덮이고 모서리는 비어 있다
 * @details 프레임 축(`ImpostorMath::makeFrameBasis`)과 픽셀 규약(위 행이 +위)이 셰이더의 UV 식과 같아야 그림이 제자리에 붙는다.
 */
SW_TEST_CASE( MeshImpostorBakerTest, BakeWritesAlbedoNormalDepthIntoFrame )
{
    const MeshAssetData         quad = MeshImpostorBakerTestInternal::makeQuad();
    vector<MeshImpostorBaker::Surface> listSurface( 1 );
    listSurface[0]._baseColor = float4{ 1.0f, 0.0f, 0.0f, 1.0f };
    MeshImpostor      impostor{};
    MeshImpostorBaker baker{};
    SW_REQUIRE_TRUE( baker.bake( MeshImpostorBakerTestInternal::makeBakeKey(), quad, listSurface, 4, 16, impostor ) );
    SW_EXPECT_EQUAL( 64u, baker._size );
    SW_EXPECT_NEAR( MathUtil::sqrt( 0.5f ), impostor._radius, 1.0e-5f );

    const shadermath::ImpostorBlend front = shadermath::ImpostorMath::selectFrames( 0.0f, 0.0f, 1.0f, static_cast<float32>( impostor._framesPerAxis ) );
    SW_REQUIRE_TRUE( front._w0 > 0.9999f );
    const uint32 frameX  = front._x0;
    const uint32 frameY  = front._y0;
    const size_t center  = ( ( static_cast<size_t>( frameY ) * 16u + 8u ) * baker._size + static_cast<size_t>( frameX ) * 16u + 8u ) * 4u;
    const size_t corner  = ( ( static_cast<size_t>( frameY ) * 16u ) * baker._size + static_cast<size_t>( frameX ) * 16u ) * 4u;
    const uint8* pAlbedo = baker._listAlbedo.data();
    const uint8* pNormal = baker._listNormalDepth.data();
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( pAlbedo[center + 0] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( pAlbedo[center + 1] ) );
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( pAlbedo[center + 3] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( pAlbedo[corner + 3] ) ); // 사각형 반 변 0.5 / 반지름 0.707 — 모서리는 비어 있다
    SW_EXPECT_NEAR( 0.5f, static_cast<float32>( pNormal[center + 0] ) / 255.0f, 0.01f );
    SW_EXPECT_NEAR( 0.5f, static_cast<float32>( pNormal[center + 1] ) / 255.0f, 0.01f );
    SW_EXPECT_NEAR( 1.0f, static_cast<float32>( pNormal[center + 2] ) / 255.0f, 0.01f );
    SW_EXPECT_NEAR( 0.5f, static_cast<float32>( pNormal[center + 3] ) / 255.0f, 0.01f ); // 사각형은 구 중심 평면에 있다
}

/**
 * @brief [MeshImpostorBakerTest] 구운 깊이는 셰이더가 푸는 식(`ImpostorPacking::decodeDepth`)으로 프레임 그림 면에서 카메라 쪽으로 잰 표면 높이를 돌려준다 — 앞 판은 +, 뒤 판은 -
 * @details 임포스터 판이 이 높이로 픽셀 깊이와 조명 자리를 옮긴다(impostor.hlsl 의 픽셀 깊이 오프셋). 부호나 배율이 어긋나면 그림자 맵에 적힌 수관과 조명이 읽는 수관이 달라 자기 그림자가 틀린다.
 */
SW_TEST_CASE( MeshImpostorBakerTest, BakedDepthDecodesToSurfaceHeight )
{
    // 작은 판이 앞(z = +0.3), 큰 판이 뒤(z = -0.3) — 경계 상자 중심은 원점이라 +Z 프레임의 그림 면이 z = 0 이다.
    constexpr float32 kPlaneOffset = 0.3f;
    MeshAssetData     data{};
    MeshImpostorBakerTestInternal::appendQuad( data, 0.25f, kPlaneOffset );
    MeshImpostorBakerTestInternal::appendQuad( data, 0.5f, -kPlaneOffset );
    vector<MeshImpostorBaker::Surface> listSurface( 1 );
    MeshImpostor                impostor{};
    MeshImpostorBaker baker{};
    SW_REQUIRE_TRUE( baker.bake( MeshImpostorBakerTestInternal::makeBakeKey(), data, listSurface, 4, 16, impostor ) );

    const shadermath::ImpostorBlend front = shadermath::ImpostorMath::selectFrames( 0.0f, 0.0f, 1.0f, static_cast<float32>( impostor._framesPerAxis ) );
    SW_REQUIRE_TRUE( front._w0 > 0.9999f );
    const auto readHeight = [&baker, &impostor, &front]( uint32 texelX, uint32 texelY )
    {
        const size_t texel = ( ( static_cast<size_t>( front._y0 ) * 16u + texelY ) * baker._size + static_cast<size_t>( front._x0 ) * 16u + texelX ) * 4u;
        return shadermath::ImpostorPacking::decodeDepth( static_cast<float32>( baker._listNormalDepth[texel + 3] ) / 255.0f ) * impostor._radius;
    };
    // 가운데 텍셀(8, 8)은 앞 판, 텍셀(3, 8)은 앞 판 밖이라 뒤 판이다(x = -0.5625 × 반지름 0.768 = -0.43). 8 비트 칸의 한 단계는 반지름 / 127.5 = 0.006 이다.
    SW_EXPECT_NEAR( kPlaneOffset, readHeight( 8, 8 ), 0.01f );
    SW_EXPECT_NEAR( -kPlaneOffset, readHeight( 3, 8 ), 0.01f );
}

/**
 * @brief [MeshImpostorBakerTest] 프레임에서 뒷면(반시계 감김)인 삼각형은 정점 노멀이 프레임 쪽을 봐도 뒤집어 굽는다
 * @details 양면 머티리얼이 SV_IsFrontFace 로 뒤집는 규칙과 같아야 메시 LOD 와 임포스터의 밝기가 맞는다(바깥을 보게 다듬은 잎 노멀).
 */
SW_TEST_CASE( MeshImpostorBakerTest, BakeFlipsBackFaceNormalByWinding )
{
    MeshAssetData quad = MeshImpostorBakerTestInternal::makeQuad();
    quad._listIndex    = vector<uint32>{ 0, 2, 1, 0, 3, 2 };
    vector<MeshImpostorBaker::Surface> listSurface( 1 );
    MeshImpostor                impostor{};
    MeshImpostorBaker baker{};
    SW_REQUIRE_TRUE( baker.bake( MeshImpostorBakerTestInternal::makeBakeKey(), quad, listSurface, 4, 16, impostor ) );
    const shadermath::ImpostorBlend front  = shadermath::ImpostorMath::selectFrames( 0.0f, 0.0f, 1.0f, static_cast<float32>( impostor._framesPerAxis ) );
    const size_t                   center = ( ( static_cast<size_t>( front._y0 ) * 16u + 8u ) * baker._size + static_cast<size_t>( front._x0 ) * 16u + 8u ) * 4u;
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( baker._listAlbedo[center + 3] ) );
    SW_EXPECT_NEAR( 0.0f, static_cast<float32>( baker._listNormalDepth[center + 2] ) / 255.0f, 0.01f );
}

/** @brief [MeshImpostorBakerTest] 짝수가 아닌 프레임 수 · 2 의 거듭제곱이 아닌 해상도 · 표면 수가 구간과 다른 굽기는 거절한다 */
SW_TEST_CASE( MeshImpostorBakerTest, BakeRefusesOutOfRangeSettings )
{
    SW_EXPECT_LOG( "MeshImpostorBaker.Settings" );
    SW_EXPECT_LOG( "MeshImpostorBaker.Input" );
    const MeshAssetData         quad = MeshImpostorBakerTestInternal::makeQuad();
    vector<MeshImpostorBaker::Surface> listSurface( 1 );
    MeshImpostor                impostor{};
    MeshImpostorBaker baker{};
    SW_EXPECT_FALSE( baker.bake( MeshImpostorBakerTestInternal::makeBakeKey(), quad, listSurface, 5, 16, impostor ) );
    SW_EXPECT_FALSE( baker.bake( MeshImpostorBakerTestInternal::makeBakeKey(), quad, listSurface, 4, 24, impostor ) );
    SW_EXPECT_FALSE( baker.bake( MeshImpostorBakerTestInternal::makeBakeKey(), quad, vector<MeshImpostorBaker::Surface>( 2 ), 4, 16, impostor ) );
    SW_EXPECT_FALSE( impostor.isValid() );
}

SW_TEST_FILE_END()
