#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/TestFramework/TestFramework.h"

#include "Engine/Content/Tests/ScopedScratchDomain.h"
#include "Engine/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/Physics/Collision/PhysicsMeshShapeCache.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"

#include "GameFramework/Developer/World/Spline/SplineRoadBuilder.h"
#include "GameFramework/Runtime/World/Spline/SplineComponent.h"
#include "GameFramework/Runtime/World/Spline/SplinePath.h"
#include "GameFramework/Runtime/World/Spline/SplineRoadComponent.h"

// 스플라인 길: 메시 정점 수 · 호 길이 UV · 구간 슬롯 · 뱅크, 지형 깎기(길 위 높이 = 곡선 높이, 바깥은 원래 땅), 쿠킹 변환(구운 메시 + 삼각 메시 충돌).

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

        /** @brief 길 엔티티 하나입니다 — 닫힌 스플라인(반지름 @p radius) · 메시 컴포넌트 · 길 컴포넌트(폭 @p width). */
        static string makeRoadEntity( const utf8* pID, const utf8* pName, float32 radius, float32 width )
        {
            StringBuilder<constant::buffer::kMax2048> builder;
            builder.appendFormat( "<entity id=\"%#\" name=\"%#\"><GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent>"
                                  "<SplineComponent _localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _samplesPerSegment=\"8\" "
                                  "_type=\"CatmullRom\" _bClosed=\"true\"><_listControlPoint><item>%#,0,0</item><item>0,0,%#</item><item>-%#,0,0</item><item>0,0,-%#</item></_listControlPoint></SplineComponent>"
                                  "<MeshComponent _localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" />"
                                  "<SplineRoadComponent _bActive=\"true\"><_shape _sampleSpacing=\"4\" _uvTileLength=\"4\"><_profile _width=\"%#\" /></_shape></SplineRoadComponent>"
                                  "</_listComponent></GameObject></entity>",
                                  pID, pName, pName, radius, radius, radius, radius, width );
            return string( builder.view() );
        }

        /** @brief 이름이 @p name 인 구간입니다. 없으면 nullptr 입니다. */
        static const MeshSection* findSection( const MeshAssetData& data, const hashed_string& name )
        {
            for ( const MeshSection& section : data._listSection )
            {
                if ( section._name == name )
                    return &section;
            }
            return nullptr;
        }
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
    SW_REQUIRE_TRUE( SplineRoadBuilder::buildMesh( path, shape, data ) );

    const uint32 spanCount = static_cast<uint32>( MathUtil::ceil( path.getLength() / shape._sampleSpacing ) );
    const uint32 ringCount = spanCount + 1;
    SW_REQUIRE_EQUAL( static_cast<size_t>( ringCount ) * SplineRoadBuilder::kProfileVertexCount, data._listVertex.size() );
    SW_EXPECT_EQUAL( static_cast<size_t>( spanCount ) * ( SplineRoadBuilder::kProfileVertexCount / 2 ) * 6, data._listIndex.size() ); // 고리 사이마다 선분 아홉 × 삼각형 둘

    const size_t lastRing = static_cast<size_t>( spanCount ) * SplineRoadBuilder::kProfileVertexCount;
    for ( uint32 column = 0; column < SplineRoadBuilder::kProfileVertexCount; ++column )
    {
        const MeshVertex& first = data._listVertex[column];
        const MeshVertex& last  = data._listVertex[lastRing + column];
        SW_EXPECT_NEAR( 0.0f, float3::getDistance( Util::getPosition( first ), Util::getPosition( last ) ), 1.0e-3f ); // 같은 자리
        SW_EXPECT_NEAR( first._arrUV[0], last._arrUV[0], 1.0e-5f );
        SW_EXPECT_NEAR( path.getLength() / shape._uvTileLength, last._arrUV[1], 1.0e-3f ); // v 는 되감기지 않는다
    }
    // 이웃 고리의 v 차이는 간격 ÷ 타일로 고르다.
    const float32 step = path.getLength() / static_cast<float32>( spanCount );
    SW_EXPECT_NEAR( step / shape._uvTileLength, data._listVertex[SplineRoadBuilder::kProfileVertexCount]._arrUV[1] - data._listVertex[0]._arrUV[1], 1.0e-4f );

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
    SW_EXPECT_EQUAL( 2u, SplineRoadBuilder::findMaterialSlot( shape, 0.95f ) );
    SW_EXPECT_EQUAL( 2u, SplineRoadBuilder::findMaterialSlot( shape, 0.05f ) );
    SW_EXPECT_EQUAL( 0u, SplineRoadBuilder::findMaterialSlot( shape, 0.5f ) );
    SW_EXPECT_TRUE( shape.findSection( "sand" ) == &shape._listSection[0] );
    SW_EXPECT_TRUE( shape.findSection( "ice" ) == nullptr );

    SplineRoadBankPoint flat;
    flat._at = 0.25f;
    SplineRoadBankPoint tilted;
    tilted._at           = 0.75f;
    tilted._angle        = Radians::fromDegrees( 10.0f );
    shape._listBankPoint = { flat, tilted };
    SW_EXPECT_NEAR( Radians::fromDegrees( 5.0f ).radians(), SplineRoadBuilder::computeBankAngle( shape, 0.5f, true ), 1.0e-5f );
    SW_EXPECT_NEAR( Radians::fromDegrees( 5.0f ).radians(), SplineRoadBuilder::computeBankAngle( shape, 0.0f, true ), 1.0e-5f ); // 0.75 → 1.25 사이의 가운데
    SW_EXPECT_NEAR( 0.0f, SplineRoadBuilder::computeBankAngle( shape, 0.0f, false ), 1.0e-5f );                                  // 열린 곡선은 끝 값

    MeshAssetData data;
    SW_REQUIRE_TRUE( SplineRoadBuilder::buildMesh( path, shape, data ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), data._listSection.size() );
    SW_EXPECT_TRUE( data._listSection[0]._name == hashed_string( "slot0" ) );
    SW_EXPECT_TRUE( data._listSection[1]._name == hashed_string( "slot2" ) );
    SW_EXPECT_EQUAL( data._listIndex.size(), static_cast<size_t>( data._listSection[0]._indexCount + data._listSection[1]._indexCount ) );

    // 0.75 에서 10° 기울면 오른쪽 포장 끝이 왼쪽보다 폭 × sin 10° 만큼 높다.
    const float32 length = path.getLength();
    const uint32  ring   = static_cast<uint32>( MathUtil::ceil( length / shape._sampleSpacing ) * 0.75f + 0.5f );
    const float3  left   = Util::getPosition( data._listVertex[static_cast<size_t>( ring ) * SplineRoadBuilder::kProfileVertexCount + 8] );
    const float3  right  = Util::getPosition( data._listVertex[static_cast<size_t>( ring ) * SplineRoadBuilder::kProfileVertexCount + 9] );
    SW_EXPECT_NEAR( shape._profile._width * MathUtil::sin( Radians::fromDegrees( 10.0f ).radians() ), right._y - left._y, 0.05f );

    shape._listBankPoint = { tilted, flat };
    SW_EXPECT_FALSE( SplineRoadBuilder::buildMesh( path, shape, data ) );
    SW_EXPECT_TRUE( data._listVertex.empty() );
    SW_EXPECT_FALSE( SplineRoadBuilder::buildMesh( SplinePath{}, SplineRoadShape{}, data ) );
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
    SW_REQUIRE_TRUE( SplineRoadBuilder::buildTerrainLayer( path, shape, 4.0f, heightfield, layer ) );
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
    SW_REQUIRE_TRUE( SplineRoadBuilder::buildTerrainLayer( path, shape, 4.0f, heightfield, again ) );
    SW_EXPECT_TRUE( again._listHeight == layer._listHeight && again._listWeight == layer._listWeight );

    SW_EXPECT_FALSE( SplineRoadBuilder::buildTerrainLayer( SplinePath{}, shape, 4.0f, heightfield, again ) );
}

/**
 * @brief [SplineRoadCookTest] 쿠킹 변환은 씬의 길마다 구운 메시의 구간과 정적 삼각 메시 충돌을 적고, 곁 출력은 길 전부를 파일 하나로 굽는다. 구운 길 구간은 미리보기 메시와 같다
 * @details 두 작업(문서 고치기 · 곁 출력)은 구간 이름으로만 만난다 — 어긋나면 쿠킹본의 길이 그려지지 않고 충돌도 없다. 변이: 한쪽의 구간 이름 규칙을 바꾸면 구간 찾기 · 충돌 기하 단언이 진다.
 */
SW_TEST_CASE( SplineRoadCookTest, TransformBakesRoadMeshAndCollision )
{
    const test::ScopedScratchDomain           domain;
    StringBuilder<constant::buffer::kMax4096> scene;
    scene.append( "<Scene formatVersion=\"0\" name=\"RoadCook\"><entities>" );
    scene.append( Util::makeRoadEntity( "3", "RoadA", 40.0f, 8.0f ) );
    scene.append( Util::makeRoadEntity( "4", "RoadB", 20.0f, 4.0f ) );
    scene.append( "<entity id=\"5\" name=\"Other\"><GameObject _schemaVersion=\"0\" _name=\"Other\" _bActive=\"true\"><_listComponent><MeshComponent _localPosition=\"0,0,0\" _localRotation=\"0,0,0\" "
                  "_localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" /></_listComponent></GameObject></entity>" );
    scene.append( "</entities></Scene>" );
    const AbsolutePath scenePath = domain.makeDiskPath( "road.scene.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeTextFile( scenePath, scene.view() ) );

    const SceneCookTransform* const pTransform = SceneCookTransform::findTransform( SplineRoadBuilder::kCookTransformName );
    SW_REQUIRE_NOT_NULL( pTransform );
    StringBuilder<constant::buffer::kMax256> cookedScene;
    cookedScene.appendFormat( "%#/road.scene.bin", test::ScopedScratchDomain::kDomain );
    StringBuilder<constant::buffer::kMax256> expectedID;
    expectedID.appendFormat( "%#/road.road.mesh", test::ScopedScratchDomain::kDomain );
    const string outputID = pTransform->makeOutputID( cookedScene.view() );
    SW_REQUIRE_EQUAL( string( expectedID.view() ), outputID );

    // 곁 출력: 길 둘의 메시가 파일 하나에 든다(길마다 전체 구간 + 슬롯 구간).
    SW_REQUIRE_TRUE( pTransform->_pWrite( SceneEngineSubsystems::makeFromBoundEngine(), scenePath, domain.makeDiskPath( "road.road.mesh" ) ) == SceneCookOutputResult::Written );
    MeshAssetData baked{};
    SW_REQUIRE_TRUE( MeshAssetFormat::loadFromAsset( AssetID{ outputID }, baked ) );
    const hashed_string sectionA = SplineRoadBuilder::makeBakedSectionName( 3 );
    const hashed_string sectionB = SplineRoadBuilder::makeBakedSectionName( 4 );
    SW_REQUIRE_EQUAL( size_t{ 4 }, baked._listSection.size() );
    SW_EXPECT_TRUE( Util::findSection( baked, hashed_string( "road3_slot0" ) ) != nullptr );
    SW_EXPECT_TRUE( Util::findSection( baked, hashed_string( "road4_slot0" ) ) != nullptr );

    // 문서 고치기: 길에는 구운 메시 · 구간, 같은 오브젝트에 정적 삼각 메시 충돌. 길이 아닌 엔티티는 그대로다.
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadXMLFromDiskFile( scenePath ) );
    SW_REQUIRE_TRUE( pTransform->_pTransform( doc, outputID ) );
    Scene built{ "RoadCook" };
    SW_REQUIRE_TRUE( built.instantiate( doc ) );
    GameObjectManager&      objects = *built.getObjectManager();
    const GameObject* const pOther  = objects.findGameObjectByName( hashed_string( "Other" ) );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_EXPECT_TRUE( pOther->getComponent<RigidBodyComponent>() == nullptr );

    for ( const hashed_string& section : { sectionA, sectionB } )
    {
        const GameObject* const pRoadObject = objects.findGameObjectByName( hashed_string( section == sectionA ? "RoadA" : "RoadB" ) );
        SW_REQUIRE_NOT_NULL( pRoadObject );
        const SplineRoadComponent* const pRoad = pRoadObject->getComponent<SplineRoadComponent>();
        SW_REQUIRE_NOT_NULL( pRoad );
        SW_EXPECT_EQUAL( outputID, pRoad->getBakedMesh().path() );
        SW_EXPECT_TRUE( pRoad->getBakedSection() == section );

        const RigidBodyComponent* const pBody = pRoadObject->getComponent<RigidBodyComponent>();
        SW_REQUIRE_NOT_NULL( pBody );
        SW_EXPECT_TRUE( pBody->getBodyType() == PhysicsBodyType::Static );
        SW_REQUIRE_EQUAL( size_t{ 1 }, pBody->getShapes().size() );
        const PhysicsShapeDesc3D& shape = pBody->getShapes()[0];
        SW_EXPECT_TRUE( shape._type == PhysicsShapeType3D::TriangleMesh );
        SW_EXPECT_EQUAL( outputID, shape._meshPath.path() );
        SW_EXPECT_TRUE( shape._meshSection == section );

        // 구운 길 구간 = 같은 스플라인 · 단면으로 지은 미리보기 메시.
        MeshAssetData preview{};
        SW_REQUIRE_TRUE( SplineRoadBuilder::buildMesh( pRoadObject->getComponent<SplineComponent>()->getLocalPath(), pRoad->getShape(), preview ) );
        const MeshSection* const pWhole = Util::findSection( baked, section );
        SW_REQUIRE_NOT_NULL( pWhole );
        SW_REQUIRE_EQUAL( preview._listIndex.size(), static_cast<size_t>( pWhole->_indexCount ) );
        const uint32 vertexBase = baked._listIndex[pWhole->_firstIndex] - preview._listIndex[0];
        for ( size_t index = 0; index < preview._listIndex.size(); index += 97 )
        {
            const MeshVertex& bakedVertex = baked._listVertex[baked._listIndex[pWhole->_firstIndex + index]];
            SW_EXPECT_NEAR( 0.0f, float3::getDistance( Util::getPosition( bakedVertex ), Util::getPosition( preview._listVertex[preview._listIndex[index]] ) ), 1.0e-3f );
            SW_EXPECT_EQUAL( vertexBase + preview._listIndex[index], baked._listIndex[pWhole->_firstIndex + index] );
        }

        // 충돌 기하는 이 길 구간의 삼각형만이다(다른 길의 삼각형이 섞이지 않는다).
        const PhysicsShapeGeometry geometry = PhysicsMeshShapeCache::acquireGeometry( shape );
        SW_REQUIRE_TRUE( geometry._listIndex.empty() == false );
        SW_EXPECT_TRUE( geometry._listIndex.size() <= static_cast<size_t>( pWhole->_indexCount ) );
    }
}
