// MeshImpostorTest — 팔면체 임포스터의 방향 사상 · 세 프레임 고르기 · CPU 굽기 · `.mesh` 의 `IMPO` 덩어리 왕복(nogpu). 셰이더(impostor.hlsl)가 같은 식을 쓴다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/BakeStepList.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#include "shared/impostor_math.hlsli"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMeshImpostor )

using namespace sw;

namespace
{
    struct TestMeshImpostorInternal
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
        static BakeStepKey<MeshImpostor> makeBakeKey() { return BakeStepList<MeshImpostor>::mixVersions( 0, "test" ).makeKey<MeshImpostor>(); }

        static MeshImpostor makeImpostor( uint32 framesPerAxis )
        {
            MeshImpostor impostor{};
            impostor._framesPerAxis   = framesPerAxis;
            impostor._frameResolution = 32;
            impostor._radius          = 1.0f;
            return impostor;
        }
    };
} // namespace

/** @brief [MeshImpostorTest] 위쪽 반구의 방향은 팔면체 사상으로 폈다 되돌려도 같은 방향이다(수평 · 꼭대기 포함) */
SW_TEST_CASE( MeshImpostorTest, HemisphereOctahedralRoundTrips )
{
    const float3 tilted         = float3{ 0.3f, 0.8f, -0.5f }.normalized();
    const float3 lowAngle       = float3{ -0.7f, 0.1f, 0.7f }.normalized();
    const float3 arrDirection[] = {
        float3{0.0f, 1.0f,  0.0f},
        float3{1.0f, 0.0f,  0.0f},
        float3{0.0f, 0.0f, -1.0f},
        tilted, lowAngle
    };
    for ( const float3& direction : arrDirection )
    {
        const float2 uv = MeshImpostor::encodeHemisphereOctahedral( direction );
        SW_EXPECT_TRUE( 0.0f <= uv._x && uv._x <= 1.0f && 0.0f <= uv._y && uv._y <= 1.0f );
        const float3 back = MeshImpostor::decodeHemisphereOctahedral( uv );
        SW_EXPECT_NEAR( direction._x, back._x, 1.0e-5f );
        SW_EXPECT_NEAR( direction._y, back._y, 1.0e-5f );
        SW_EXPECT_NEAR( direction._z, back._z, 1.0e-5f );
    }
}

/**
 * @brief [MeshImpostorTest] 시선이 프레임 방향과 같으면 그 프레임의 무게가 1 이고, 그 밖의 시선은 무게 합 1 · 각 무게 [0, 1] 인 이웃 셋이며 무게로 섞은 격자 자리가 시선으로 되돌아온다
 * @details 셰이더가 같은 식으로 섞는다 — 무게 합이 1 이 아니면 먼 숲이 시선에 따라 밝아지거나 어두워진다.
 */
SW_TEST_CASE( MeshImpostorTest, SelectFramesBlendsNearestThree )
{
    const MeshImpostor impostor = TestMeshImpostorInternal::makeImpostor( 8 );
    for ( uint32 frameY = 0; frameY < impostor._framesPerAxis; ++frameY )
    {
        for ( uint32 frameX = 0; frameX < impostor._framesPerAxis; ++frameX )
        {
            const MeshImpostor::FrameBlend blend = impostor.selectFrames( impostor.computeFrameDirection( frameX, frameY ) );
            float32                        own   = 0.0f;
            for ( uint32 slot = 0; slot < 3; ++slot )
            {
                own += ( blend._arrFrameX[slot] == frameX && blend._arrFrameY[slot] == frameY ) ? blend._arrWeight[slot] : 0.0f;
            }
            SW_EXPECT_NEAR( 1.0f, own, 1.0e-4f );
        }
    }
    const float3                   view  = float3{ 0.21f, 0.55f, -0.37f }.normalized();
    const MeshImpostor::FrameBlend blend = impostor.selectFrames( view );
    float32                        sum   = 0.0f;
    float2                         grid{};
    for ( uint32 slot = 0; slot < 3; ++slot )
    {
        SW_EXPECT_TRUE( 0.0f <= blend._arrWeight[slot] && blend._arrWeight[slot] <= 1.0f );
        SW_EXPECT_TRUE( blend._arrFrameX[slot] < impostor._framesPerAxis && blend._arrFrameY[slot] < impostor._framesPerAxis );
        sum += blend._arrWeight[slot];
        grid = grid + float2{ static_cast<float32>( blend._arrFrameX[slot] ), static_cast<float32>( blend._arrFrameY[slot] ) } * blend._arrWeight[slot];
    }
    SW_EXPECT_NEAR( 1.0f, sum, 1.0e-5f );
    // 세 프레임의 격자 자리를 무게로 섞으면 시선의 팔면체 좌표다 — 픽셀 단계가 이 식으로 시선을 되찾아 눈 쪽 구 끝의 판에서 프레임 그림 면까지 물러난다(impostor.hlsl).
    const float3 blended = MeshImpostor::decodeHemisphereOctahedral( grid * ( 1.0f / static_cast<float32>( impostor._framesPerAxis - 1u ) ) );
    SW_EXPECT_NEAR( view._x, blended._x, 1.0e-4f );
    SW_EXPECT_NEAR( view._y, blended._y, 1.0e-4f );
    SW_EXPECT_NEAR( view._z, blended._z, 1.0e-4f );
}

/**
 * @brief [MeshImpostorTest] +Z 를 보는 사각형을 구우면 +Z 프레임(uv (1, 1) — 프레임 (N-1, N-1))의 가운데가 표면색 · +Z 노멀 · 구 중간 깊이로 덮이고 모서리는 비어 있다
 * @details 프레임 축(`makeFrameBasis`)과 픽셀 규약(위 행이 +위)이 셰이더의 UV 식과 같아야 그림이 제자리에 붙는다.
 */
SW_TEST_CASE( MeshImpostorTest, BakeWritesAlbedoNormalDepthIntoFrame )
{
    const MeshAssetData         quad = TestMeshImpostorInternal::makeQuad();
    vector<MeshImpostorSurface> listSurface( 1 );
    listSurface[0]._baseColor = float4{ 1.0f, 0.0f, 0.0f, 1.0f };
    MeshImpostor      impostor{};
    MeshImpostorAtlas atlas{};
    SW_REQUIRE_TRUE( MeshImpostor::bake( TestMeshImpostorInternal::makeBakeKey(), quad, listSurface, 4, 16, impostor, atlas ) );
    SW_EXPECT_EQUAL( 64u, atlas._size );
    SW_EXPECT_NEAR( MathUtil::sqrt( 0.5f ), impostor._radius, 1.0e-5f );

    const MeshImpostor::FrameBlend front = impostor.selectFrames( float3{ 0.0f, 0.0f, 1.0f } );
    SW_REQUIRE_TRUE( front._arrWeight[0] > 0.9999f );
    const uint32 frameX  = front._arrFrameX[0];
    const uint32 frameY  = front._arrFrameY[0];
    const size_t center  = ( ( static_cast<size_t>( frameY ) * 16u + 8u ) * atlas._size + static_cast<size_t>( frameX ) * 16u + 8u ) * 4u;
    const size_t corner  = ( ( static_cast<size_t>( frameY ) * 16u ) * atlas._size + static_cast<size_t>( frameX ) * 16u ) * 4u;
    const uint8* pAlbedo = atlas._listAlbedo.data();
    const uint8* pNormal = atlas._listNormalDepth.data();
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
 * @brief [MeshImpostorTest] 구운 깊이는 셰이더가 푸는 식(`ImpostorMath::decodeDepth`)으로 프레임 그림 면에서 카메라 쪽으로 잰 표면 높이를 돌려준다 — 앞 판은 +, 뒤 판은 -
 * @details 임포스터 판이 이 높이로 픽셀 깊이와 조명 자리를 옮긴다(impostor.hlsl 의 픽셀 깊이 오프셋). 부호나 배율이 어긋나면 그림자 맵에 적힌 수관과 조명이 읽는 수관이 달라 자기 그림자가 틀린다.
 */
SW_TEST_CASE( MeshImpostorTest, BakedDepthDecodesToSurfaceHeight )
{
    // 작은 판이 앞(z = +0.3), 큰 판이 뒤(z = -0.3) — 경계 상자 중심은 원점이라 +Z 프레임의 그림 면이 z = 0 이다.
    constexpr float32 kPlaneOffset = 0.3f;
    MeshAssetData     data{};
    TestMeshImpostorInternal::appendQuad( data, 0.25f, kPlaneOffset );
    TestMeshImpostorInternal::appendQuad( data, 0.5f, -kPlaneOffset );
    vector<MeshImpostorSurface> listSurface( 1 );
    MeshImpostor                impostor{};
    MeshImpostorAtlas           atlas{};
    SW_REQUIRE_TRUE( MeshImpostor::bake( TestMeshImpostorInternal::makeBakeKey(), data, listSurface, 4, 16, impostor, atlas ) );

    const MeshImpostor::FrameBlend front = impostor.selectFrames( float3{ 0.0f, 0.0f, 1.0f } );
    SW_REQUIRE_TRUE( front._arrWeight[0] > 0.9999f );
    const auto readHeight = [&atlas, &impostor, &front]( uint32 texelX, uint32 texelY )
    {
        const size_t texel = ( ( static_cast<size_t>( front._arrFrameY[0] ) * 16u + texelY ) * atlas._size + static_cast<size_t>( front._arrFrameX[0] ) * 16u + texelX ) * 4u;
        return shadermath::ImpostorMath::decodeDepth( static_cast<float32>( atlas._listNormalDepth[texel + 3] ) / 255.0f ) * impostor._radius;
    };
    // 가운데 텍셀(8, 8)은 앞 판, 텍셀(3, 8)은 앞 판 밖이라 뒤 판이다(x = -0.5625 × 반지름 0.768 = -0.43). 8 비트 칸의 한 단계는 반지름 / 127.5 = 0.006 이다.
    SW_EXPECT_NEAR( kPlaneOffset, readHeight( 8, 8 ), 0.01f );
    SW_EXPECT_NEAR( -kPlaneOffset, readHeight( 3, 8 ), 0.01f );
}

/**
 * @brief [MeshImpostorTest] 프레임에서 뒷면(반시계 감김)인 삼각형은 정점 노멀이 프레임 쪽을 봐도 뒤집어 굽는다
 * @details 양면 머티리얼이 SV_IsFrontFace 로 뒤집는 규칙과 같아야 메시 LOD 와 임포스터의 밝기가 맞는다(바깥을 보게 다듬은 잎 노멀).
 */
SW_TEST_CASE( MeshImpostorTest, BakeFlipsBackFaceNormalByWinding )
{
    MeshAssetData quad = TestMeshImpostorInternal::makeQuad();
    quad._listIndex    = vector<uint32>{ 0, 2, 1, 0, 3, 2 };
    vector<MeshImpostorSurface> listSurface( 1 );
    MeshImpostor                impostor{};
    MeshImpostorAtlas           atlas{};
    SW_REQUIRE_TRUE( MeshImpostor::bake( TestMeshImpostorInternal::makeBakeKey(), quad, listSurface, 4, 16, impostor, atlas ) );
    const MeshImpostor::FrameBlend front  = impostor.selectFrames( float3{ 0.0f, 0.0f, 1.0f } );
    const size_t                   center = ( ( static_cast<size_t>( front._arrFrameY[0] ) * 16u + 8u ) * atlas._size + static_cast<size_t>( front._arrFrameX[0] ) * 16u + 8u ) * 4u;
    SW_EXPECT_EQUAL( 255u, static_cast<uint32>( atlas._listAlbedo[center + 3] ) );
    SW_EXPECT_NEAR( 0.0f, static_cast<float32>( atlas._listNormalDepth[center + 2] ) / 255.0f, 0.01f );
}

/** @brief [MeshImpostorTest] 짝수가 아닌 프레임 수 · 2 의 거듭제곱이 아닌 해상도 · 표면 수가 구간과 다른 굽기는 거절한다 */
SW_TEST_CASE( MeshImpostorTest, BakeRefusesOutOfRangeSettings )
{
    SW_EXPECT_LOG( "MeshImpostor.BakeSettings" );
    SW_EXPECT_LOG( "MeshImpostor.BakeInput" );
    const MeshAssetData         quad = TestMeshImpostorInternal::makeQuad();
    vector<MeshImpostorSurface> listSurface( 1 );
    MeshImpostor                impostor{};
    MeshImpostorAtlas           atlas{};
    SW_EXPECT_FALSE( MeshImpostor::bake( TestMeshImpostorInternal::makeBakeKey(), quad, listSurface, 5, 16, impostor, atlas ) );
    SW_EXPECT_FALSE( MeshImpostor::bake( TestMeshImpostorInternal::makeBakeKey(), quad, listSurface, 4, 24, impostor, atlas ) );
    SW_EXPECT_FALSE( MeshImpostor::bake( TestMeshImpostorInternal::makeBakeKey(), quad, vector<MeshImpostorSurface>( 2 ), 4, 16, impostor, atlas ) );
    SW_EXPECT_FALSE( impostor.isValid() );
}

/** @brief [MeshImpostorTest] 임포스터 서술은 `.mesh` 의 `IMPO` 덩어리로 비트 그대로 돌아오고, 없는 메시는 덩어리를 쓰지 않는다 */
SW_TEST_CASE( MeshImpostorTest, ChunkRoundTrips )
{
    MeshAssetData plain = TestMeshImpostorInternal::makeQuad();
    vector<uint8> plainBytes;
    MeshAssetFormat::makeBytes( plain, plainBytes );

    MeshAssetData withImpostor     = plain;
    withImpostor._impostor         = TestMeshImpostorInternal::makeImpostor( 8 );
    withImpostor._impostor._center = float3{ 0.0f, 0.25f, 0.0f };
    vector<uint8> bytes;
    MeshAssetFormat::makeBytes( withImpostor, bytes );
    SW_EXPECT_EQUAL( plainBytes.size() + 8u + 24u, bytes.size() ); // 덩어리 머리 8 + 내용 24

    MeshAssetData read{};
    SW_REQUIRE_TRUE( MeshAssetFormat::readFromBytes( bytes.data(), bytes.size(), read ) );
    SW_EXPECT_EQUAL( 8u, read._impostor._framesPerAxis );
    SW_EXPECT_EQUAL( 32u, read._impostor._frameResolution );
    SW_EXPECT_EQUAL( 0.25f, read._impostor._center._y );
    SW_EXPECT_EQUAL( 1.0f, read._impostor._radius );

    MeshAssetData readPlain{};
    SW_REQUIRE_TRUE( MeshAssetFormat::readFromBytes( plainBytes.data(), plainBytes.size(), readPlain ) );
    SW_EXPECT_EQUAL( 0u, readPlain._impostor._framesPerAxis );
}

/** @brief [MeshImpostorTest] 프로젝트 규칙표(`Config/Dev/AssetIdentity.json`)가 아틀라스 두 장을 모델 원본의 산출물로 푼다 — 접미사가 표에 없으면 텍스처 원본만 후보라 원본 없는 산출물이 된다 */
SW_TEST_CASE( MeshImpostorTest, AtlasesBelongToTheirModelSource )
{
    const vector<string> listSourceID{ "raw/common/models/tree.gltf" };
    const vector<string> listOutputID{ MeshImpostor::makeAlbedoPath( "common/models/tree.mesh" ), MeshImpostor::makeNormalDepthPath( "common/models/tree.mesh" ) };
    vector<size_t>       listSourceIndex;
    AssetIdentityRules::getProjectRules().matchImportedOutputs( listSourceID, listOutputID, listSourceIndex );
    SW_REQUIRE_EQUAL( listOutputID.size(), listSourceIndex.size() );
    SW_EXPECT_EQUAL( size_t{ 0 }, listSourceIndex[0] );
    SW_EXPECT_EQUAL( size_t{ 0 }, listSourceIndex[1] );
}

/** @brief [MeshImpostorTest] 팩 쿠킹이 `.mesh` 에서 아틀라스 두 장을 곁 파일로 찾는다 — 식생은 이름 규칙으로 걸어 참조 칸이 없으므로 규칙이 없으면 팩에서 빠진다 */
SW_TEST_CASE( MeshImpostorTest, AtlasesAreMeshCompanions )
{
    vector<string> listCompanion;
    AssetCompanionRule::appendCompanionPaths( "common/models/tree.mesh", listCompanion );
    SW_EXPECT_TRUE( VectorUtil::contains( listCompanion, MeshImpostor::makeAlbedoPath( "common/models/tree.mesh" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listCompanion, MeshImpostor::makeNormalDepthPath( "common/models/tree.mesh" ) ) );
    vector<string> listTextureCompanion;
    AssetCompanionRule::appendCompanionPaths( "common/textures/tree.png", listTextureCompanion );
    SW_EXPECT_FALSE( VectorUtil::contains( listTextureCompanion, MeshImpostor::makeAlbedoPath( "common/textures/tree.png" ) ) );
}

/** @brief [MeshImpostorTest] 화면 크기가 문턱보다 작으면 임포스터, 돌아오려면 여유를 넘어야 하고, 화면 밖(0)은 지금 상태를 두며, 문턱 0 은 끈 것이다 */
SW_TEST_CASE( MeshImpostorTest, ScreenSizeSwitchHasHysteresis )
{
    SW_EXPECT_FALSE( MeshImpostor::selectByScreenSize( false, 0.05f, 0.03f, 0.2f ) );
    SW_EXPECT_TRUE( MeshImpostor::selectByScreenSize( false, 0.02f, 0.03f, 0.2f ) );
    SW_EXPECT_TRUE( MeshImpostor::selectByScreenSize( true, 0.033f, 0.03f, 0.2f ) );
    SW_EXPECT_FALSE( MeshImpostor::selectByScreenSize( true, 0.04f, 0.03f, 0.2f ) );
    SW_EXPECT_TRUE( MeshImpostor::selectByScreenSize( true, 0.0f, 0.03f, 0.2f ) );
    SW_EXPECT_FALSE( MeshImpostor::selectByScreenSize( false, 0.0f, 0.03f, 0.2f ) );
    SW_EXPECT_FALSE( MeshImpostor::selectByScreenSize( true, 0.01f, 0.0f, 0.2f ) );
}

/** @brief [MeshImpostorTest] 카드는 경계 구 중심 둘레에 반지름만큼 뻗은 사각형 하나다 — 컬링 상자가 구를 덮는다 */
SW_TEST_CASE( MeshImpostorTest, CardCoversTheBoundingSphere )
{
    MeshImpostor impostor{};
    impostor._framesPerAxis   = 8;
    impostor._frameResolution = 64;
    impostor._center          = float3{ 0.0f, 2.0f, 0.0f };
    impostor._radius          = 1.5f;
    const shared_ptr<Mesh> card = impostor.createCard();
    SW_REQUIRE_TRUE( card != nullptr );
    SW_EXPECT_EQUAL( 6u, card->getIndexCount() );
    SW_EXPECT_EQUAL( 2.0f, card->getLocalBoundsCenter()._y );
    SW_EXPECT_EQUAL( 0.5f, card->getLocalBoundsMin()._y );
    SW_EXPECT_EQUAL( 3.5f, card->getLocalBoundsMax()._y );
}

SW_TEST_FILE_END()
