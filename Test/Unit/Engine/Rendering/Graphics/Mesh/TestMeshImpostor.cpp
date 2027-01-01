// MeshImpostorTest — 팔면체 임포스터의 방향 사상 · 세 프레임 고르기(셰이더 `impostor.hlsl` 과 같은 파일 `impostor_math.hlsli`), `.mesh` 의 `IMPO` 덩어리 왕복 · 아틀라스 이름 · 카드(nogpu). 굽기는 TestMeshImpostorBaker 가 본다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshImpostor.h"

#include "shared/surface/impostor_math.hlsli"
#include "shared/surface/impostor_packing.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"

SW_TEST_FILE_BEGIN( TestMeshImpostor )

using namespace sw;

namespace
{
    struct MeshImpostorTestInternal
    {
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
        const shadermath::ImpostorUV uv = shadermath::ImpostorPacking::encodeHemisphereOctahedral( direction._x, direction._y, direction._z );
        SW_EXPECT_TRUE( 0.0f <= uv._u && uv._u <= 1.0f && 0.0f <= uv._v && uv._v <= 1.0f );
        const shadermath::ImpostorDirection back = shadermath::ImpostorPacking::decodeHemisphereOctahedral( uv._u, uv._v );
        SW_EXPECT_NEAR( direction._x, back._x, 1.0e-5f );
        SW_EXPECT_NEAR( direction._y, back._y, 1.0e-5f );
        SW_EXPECT_NEAR( direction._z, back._z, 1.0e-5f );
    }
}

/**
 * @brief [MeshImpostorTest] 시선이 프레임 방향과 같으면 그 프레임의 무게가 1 이고, 그 밖의 시선은 무게 합 1 · 각 무게 [0, 1] 인 이웃 셋이다
 * @details 셰이더가 같은 식으로 섞는다 — 무게 합이 1 이 아니면 먼 숲이 시선에 따라 밝아지거나 어두워진다.
 */
SW_TEST_CASE( MeshImpostorTest, SelectFramesBlendsNearestThree )
{
    constexpr uint32 kFramesPerAxis = 8;
    for ( uint32 frameY = 0; frameY < kFramesPerAxis; ++frameY )
    {
        for ( uint32 frameX = 0; frameX < kFramesPerAxis; ++frameX )
        {
            const float32                       last      = static_cast<float32>( kFramesPerAxis - 1u );
            const shadermath::ImpostorDirection direction = shadermath::ImpostorPacking::decodeHemisphereOctahedral( static_cast<float32>( frameX ) / last, static_cast<float32>( frameY ) / last );
            const shadermath::ImpostorBlend     blend     = shadermath::ImpostorMath::selectFrames( direction._x, direction._y, direction._z, static_cast<float32>( kFramesPerAxis ) );
            const float32                       own       = ( ( blend._x0 == frameX && blend._y0 == frameY ) ? blend._w0 : 0.0f ) + ( ( blend._x1 == frameX && blend._y1 == frameY ) ? blend._w1 : 0.0f ) +
                                  ( ( blend._x2 == frameX && blend._y2 == frameY ) ? blend._w2 : 0.0f );
            SW_EXPECT_NEAR( 1.0f, own, 1.0e-4f );
        }
    }
    const float3                    view  = float3{ 0.21f, 0.55f, -0.37f }.normalized();
    const shadermath::ImpostorBlend blend = shadermath::ImpostorMath::selectFrames( view._x, view._y, view._z, static_cast<float32>( kFramesPerAxis ) );
    for ( const float32 weight : { blend._w0, blend._w1, blend._w2 } )
    {
        SW_EXPECT_TRUE( 0.0f <= weight && weight <= 1.0f );
    }
    for ( const uint32 frame : { blend._x0, blend._x1, blend._x2, blend._y0, blend._y1, blend._y2 } )
    {
        SW_EXPECT_TRUE( frame < kFramesPerAxis );
    }
    const float32 sum = blend._w0 + blend._w1 + blend._w2;
    SW_EXPECT_NEAR( 1.0f, sum, 1.0e-5f );
}

/** @brief [MeshImpostorTest] 임포스터 서술은 `.mesh` 의 `IMPO` 덩어리로 비트 그대로 돌아오고, 없는 메시는 덩어리를 쓰지 않는다 */
SW_TEST_CASE( MeshImpostorTest, ChunkRoundTrips )
{
    MeshAssetData plain{};
    plain._listVertex.resize( 3 );
    plain._listIndex = vector<uint32>{ 0, 1, 2 };
    vector<uint8> plainBytes;
    MeshAssetFormatTestAccess::makeBytes( plain, plainBytes );

    MeshAssetData withImpostor     = plain;
    withImpostor._impostor         = MeshImpostorTestInternal::makeImpostor( 8 );
    withImpostor._impostor._center = float3{ 0.0f, 0.25f, 0.0f };
    vector<uint8> bytes;
    MeshAssetFormatTestAccess::makeBytes( withImpostor, bytes );
    SW_EXPECT_EQUAL( plainBytes.size() + 8u + 24u, bytes.size() ); // 덩어리 머리 8 + 내용 24

    MeshAssetData read{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( bytes.data(), bytes.size(), read ) );
    SW_EXPECT_EQUAL( 8u, read._impostor._framesPerAxis );
    SW_EXPECT_EQUAL( 32u, read._impostor._frameResolution );
    SW_EXPECT_EQUAL( 0.25f, read._impostor._center._y );
    SW_EXPECT_EQUAL( 1.0f, read._impostor._radius );

    MeshAssetData readPlain{};
    SW_REQUIRE_TRUE( MeshAssetFormatTestAccess::readFromBytes( plainBytes.data(), plainBytes.size(), readPlain ) );
    SW_EXPECT_EQUAL( 0u, readPlain._impostor._framesPerAxis );
}

/** @brief [MeshImpostorTest] 프로젝트 규칙표(`Config/Dev/AssetIdentity.json`)가 아틀라스 두 장을 모델 원본의 산출물로 푼다 — 접미사가 표에 없으면 텍스처 원본만 후보라 원본 없는 산출물이 된다 */
SW_TEST_CASE( MeshImpostorTest, AtlasesBelongToTheirModelSource )
{
    const AssetIdentityRules& rules = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getIdentityRules();
    for ( const string& outputID : { MeshImpostor::makeAlbedoPath( "common/models/tree.mesh" ), MeshImpostor::makeNormalDepthPath( "common/models/tree.mesh" ) } )
    {
        vector<AssetIdentityRules::ImportedSource> listSource;
        rules.collectImportedSources( outputID, listSource );
        SW_EXPECT_TRUE_MSG( VectorUtil::findBy<&AssetIdentityRules::ImportedSource::_sourceID>( listSource, "raw/common/models/tree.gltf" ) != nullptr, outputID );
    }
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
