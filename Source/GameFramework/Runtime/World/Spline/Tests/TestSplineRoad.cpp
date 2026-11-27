#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/TestFramework/TestFramework.h"

#include "Engine/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"

#include "GameFramework/Runtime/World/Spline/SplinePath.h"
#include "GameFramework/Runtime/World/Spline/SplineRoadComponent.h"

// 스플라인 길: 메시 정점 수 · 호 길이 UV · 구간 슬롯 · 뱅크, 지형 깎기(길 위 높이 = 곡선 높이, 바깥은 원래 땅).

using namespace sw;

namespace
{
    /** @brief 길 테스트 도우미입니다. */
    struct SplineRoadTestUtil
    {
        /** @brief 반지름 40 쯤의 닫힌 고리입니다(높이 @p height). */
        static SplinePath makeRing( float32 height )
        {
            SplinePath path;
            const bool bOk = path.initialize( {
                                                  float3{ 40.0f, height,   0.0f},
                                                  float3{  0.0f, height,  40.0f},
                                                  float3{-40.0f, height,   0.0f},
                                                  float3{  0.0f, height, -40.0f}
            },
                                              SplineKind::CatmullRom, true, 16 );
            SW_EXPECT_TRUE( bOk );
            return path;
        }

        static float3 getPosition( const MeshVertex& vertex ) { return float3{ vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2] }; }
    };
    using Util = SplineRoadTestUtil;
} // namespace

/**
 * @brief [SplineRoadTest] 정점 수는 고리 수 × 단면 정점 수이고, 닫힌 곡선의 마지막 고리는 첫 고리 자리에 v = 길이 ÷ 타일로 놓여 UV 가 이어진다. 단면 u 는 고리마다 같다
 */
SW_TEST_CASE( SplineRoadTest, MeshVertexCountAndContinuousUV )
{
    const SplinePath path = Util::makeRing( 0.0f );
    SplineRoadShape  shape;
    shape._sampleSpacing = 2.0f;
    shape._uvTileLength  = 4.0f;
    MeshAssetData data;
    SW_REQUIRE_TRUE( SplineRoadComponent::buildMesh( path, shape, data ) );

    const uint32 spanCount = static_cast<uint32>( MathUtil::ceil( path.getLength() / shape._sampleSpacing ) );
    const uint32 ringCount = spanCount + 1;
    SW_REQUIRE_EQUAL( static_cast<size_t>( ringCount ) * SplineRoadComponent::kProfileVertexCount, data._listVertex.size() );
    SW_EXPECT_EQUAL( static_cast<size_t>( spanCount ) * ( SplineRoadComponent::kProfileVertexCount / 2 ) * 6, data._listIndex.size() ); // 고리 사이마다 선분 아홉 × 삼각형 둘

    const size_t lastRing = static_cast<size_t>( spanCount ) * SplineRoadComponent::kProfileVertexCount;
    for ( uint32 column = 0; column < SplineRoadComponent::kProfileVertexCount; ++column )
    {
        const MeshVertex& first = data._listVertex[column];
        const MeshVertex& last  = data._listVertex[lastRing + column];
        SW_EXPECT_NEAR( 0.0f, float3::getDistance( Util::getPosition( first ), Util::getPosition( last ) ), 1.0e-3f ); // 같은 자리
        SW_EXPECT_NEAR( first._arrUV[0], last._arrUV[0], 1.0e-5f );
        SW_EXPECT_NEAR( path.getLength() / shape._uvTileLength, last._arrUV[1], 1.0e-3f ); // v 는 되감기지 않는다
    }
    // 이웃 고리의 v 차이는 간격 ÷ 타일로 고르다.
    const float32 step = path.getLength() / static_cast<float32>( spanCount );
    SW_EXPECT_NEAR( step / shape._uvTileLength, data._listVertex[SplineRoadComponent::kProfileVertexCount]._arrUV[1] - data._listVertex[0]._arrUV[1], 1.0e-4f );

    // 포장 가운데(선분 4 의 두 끝 사이)는 곡선 위이고 위를 본다.
    const float3 left  = Util::getPosition( data._listVertex[8] );
    const float3 right = Util::getPosition( data._listVertex[9] );
    SW_EXPECT_NEAR( 0.0f, float3::getDistance( ( left + right ) * 0.5f, path.sampleAtDistance( 0.0f )._position ), 1.0e-3f );
    SW_EXPECT_NEAR( shape._profile._width, float3::getDistance( left, right ), 1.0e-3f );
    SW_EXPECT_NEAR( 1.0f, data._listVertex[8]._arrNormal[1], 1.0e-4f );
}

/**
 * @brief [SplineRoadTest] 구간은 머티리얼 슬롯마다 하나이고 덮지 않은 곳은 slot0 이다. 뱅크는 오른쪽 가장자리를 올리고, 순서가 어긋난 뱅크 조절점 · 빈 곡선은 거절한다
 */
SW_TEST_CASE( SplineRoadTest, SectionsAndBanking )
{
    const SplinePath  path = Util::makeRing( 0.0f );
    SplineRoadShape   shape;
    SplineRoadSection sand;
    sand._id           = "sand";
    sand._from         = 0.9f;
    sand._to           = 0.1f; // 끝을 넘어 감긴다
    sand._materialSlot = 2;
    shape._listSection.push_back( sand );
    SW_EXPECT_EQUAL( 2u, shape.findMaterialSlot( 0.95f ) );
    SW_EXPECT_EQUAL( 2u, shape.findMaterialSlot( 0.05f ) );
    SW_EXPECT_EQUAL( 0u, shape.findMaterialSlot( 0.5f ) );
    SW_EXPECT_TRUE( shape.findSection( "sand" ) == &shape._listSection[0] );
    SW_EXPECT_TRUE( shape.findSection( "ice" ) == nullptr );

    SplineRoadBankPoint flat;
    flat._at = 0.25f;
    SplineRoadBankPoint tilted;
    tilted._at           = 0.75f;
    tilted._angle        = Radians::fromDegrees( 10.0f );
    shape._listBankPoint = { flat, tilted };
    SW_EXPECT_NEAR( Radians::fromDegrees( 5.0f ).radians(), shape.computeBankAngle( 0.5f, true ), 1.0e-5f );
    SW_EXPECT_NEAR( Radians::fromDegrees( 5.0f ).radians(), shape.computeBankAngle( 0.0f, true ), 1.0e-5f ); // 0.75 → 1.25 사이의 가운데
    SW_EXPECT_NEAR( 0.0f, shape.computeBankAngle( 0.0f, false ), 1.0e-5f );                                  // 열린 곡선은 끝 값

    MeshAssetData data;
    SW_REQUIRE_TRUE( SplineRoadComponent::buildMesh( path, shape, data ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), data._listSection.size() );
    SW_EXPECT_TRUE( data._listSection[0]._name == hashed_string( "slot0" ) );
    SW_EXPECT_TRUE( data._listSection[1]._name == hashed_string( "slot2" ) );
    SW_EXPECT_EQUAL( data._listIndex.size(), static_cast<size_t>( data._listSection[0]._indexCount + data._listSection[1]._indexCount ) );

    // 0.75 에서 10° 기울면 오른쪽 포장 끝이 왼쪽보다 폭 × sin 10° 만큼 높다.
    const float32 length = path.getLength();
    const uint32  ring   = static_cast<uint32>( MathUtil::ceil( length / shape._sampleSpacing ) * 0.75f + 0.5f );
    const float3  left   = Util::getPosition( data._listVertex[static_cast<size_t>( ring ) * SplineRoadComponent::kProfileVertexCount + 8] );
    const float3  right  = Util::getPosition( data._listVertex[static_cast<size_t>( ring ) * SplineRoadComponent::kProfileVertexCount + 9] );
    SW_EXPECT_NEAR( shape._profile._width * MathUtil::sin( Radians::fromDegrees( 10.0f ).radians() ), right._y - left._y, 0.05f );

    shape._listBankPoint = { tilted, flat };
    SW_EXPECT_FALSE( SplineRoadComponent::buildMesh( path, shape, data ) );
    SW_EXPECT_TRUE( data._listVertex.empty() );
    SW_EXPECT_FALSE( SplineRoadComponent::buildMesh( SplinePath{}, SplineRoadShape{}, data ) );
}

/**
 * @brief [SplineRoadTest] 지형 깎기: 길 위 샘플 높이는 곡선 높이이고, 감쇠 폭 밖은 원래 높이이며, 원래 높이는 바꾸지 않는다(다시 깎아도 같다)
 */
SW_TEST_CASE( SplineRoadTest, FlattenTerrainToRoadHeight )
{
    constexpr uint32 kResolution = 65;
    HeightfieldAsset asset;
    asset._resolution = kResolution;
    asset._listHeight.assign( static_cast<size_t>( kResolution ) * kResolution, 65535 ); // 원래 땅은 높이 10
    TerrainHeightfield heightfield;
    SW_REQUIRE_TRUE( heightfield.initialize( asset, float3{ -64.0f, 0.0f, -64.0f }, float2{ 128.0f, 128.0f }, 0.0f, 10.0f ) );
    const vector<float32> listBase = heightfield.getHeightSamples();

    const SplinePath   path = Util::makeRing( 3.0f );
    SplineRoadShape    shape;
    TerrainHeightLayer layer;
    SW_REQUIRE_TRUE( SplineRoadComponent::buildTerrainLayer( path, shape, 4.0f, heightfield, layer ) );
    SW_EXPECT_FALSE( layer._rect.isEmpty() );
    SW_EXPECT_TRUE( layer._blend == TerrainHeightBlend::Replace );
    vector<float32> listHeight = listBase;
    layer.applyTo( listHeight, kResolution, layer._rect );

    // 곡선 위 점 가까이의 샘플은 곡선 높이(3), 가운데(원점)와 모서리는 원래 높이(10)다.
    const float2& cell     = heightfield.getCellSize();
    const auto    heightAt = [&]( float32 worldX, float32 worldZ )
    {
        const uint32 sampleX = static_cast<uint32>( ( worldX + 64.0f ) / cell._x + 0.5f );
        const uint32 sampleZ = static_cast<uint32>( ( worldZ + 64.0f ) / cell._y + 0.5f );
        return listHeight[static_cast<size_t>( sampleZ ) * kResolution + sampleX];
    };
    SW_EXPECT_NEAR( 3.0f, heightAt( 40.0f, 0.0f ), 1.0e-3f );
    SW_EXPECT_NEAR( 3.0f, heightAt( -40.0f, 0.0f ), 1.0e-3f );
    SW_EXPECT_NEAR( 10.0f, heightAt( 0.0f, 0.0f ), 1.0e-3f );
    SW_EXPECT_NEAR( 10.0f, heightAt( -64.0f, -64.0f ), 1.0e-3f );
    SW_EXPECT_NEAR( 10.0f, listBase[0], 1.0e-3f );

    // 같은 정의에서 다시 지으면 같은 레이어다(저장된 스플라인 · 단면에서 다시 덮는 길).
    TerrainHeightLayer again;
    SW_REQUIRE_TRUE( SplineRoadComponent::buildTerrainLayer( path, shape, 4.0f, heightfield, again ) );
    SW_EXPECT_TRUE( again._listHeight == layer._listHeight && again._listWeight == layer._listWeight );

    SW_EXPECT_FALSE( SplineRoadComponent::buildTerrainLayer( SplinePath{}, shape, 4.0f, heightfield, again ) );
}
