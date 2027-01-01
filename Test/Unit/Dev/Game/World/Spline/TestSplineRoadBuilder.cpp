#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/World/Interface/TerrainHeightLayerStack.h"
#include "Dev/Game/World/Spline/SplineRoadBuilder.h"

#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"
#include "Engine/Data/Curve/SplinePath.h"
#include "Game/Framework/Runtime/World/Spline/SplineRoadComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/World/Interface/TerrainHeightLayerStackTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainComponentTestAccess.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainTestServices.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSplineRoadBuilder )

// 스플라인 길: 메시 정점 수 · 호 길이 UV · 구간 슬롯 · 뱅크, 지형 깎기(길 위 높이 = 곡선 높이, 바깥은 원래 땅), 쿠킹 변환(구운 메시 + 삼각 메시 충돌 — 씬 · 중첩 씬 · 프리팹 부품).

using namespace sw;

namespace
{
    /** @struct SplineRoadBuilderTestAccess @brief `SplineRoadBuilder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SplineRoadBuilderTestAccess
    {
        static constexpr const utf8* kComputeBankAngle = "computeBankAngle";
        static constexpr const utf8* kFindMaterialSlot = "findMaterialSlot";

        static float32 computeBankAngle( const SplineRoadShape& shape, float32 fraction, bool bClosed ) { return test::ReflectedMethod<float32( const SplineRoadShape&, float32, bool )>::callStatic<SplineRoadBuilder>( kComputeBankAngle, shape, fraction, bClosed ); }
        static uint32  findMaterialSlot( const SplineRoadShape& shape, float32 fraction ) { return test::ReflectedMethod<uint32( const SplineRoadShape&, float32 )>::callStatic<SplineRoadBuilder>( kFindMaterialSlot, shape, fraction ); }
    };

    /** @struct SplineRoadComponentTestAccess @brief `SplineRoadComponent` 의 비공개 값을 테스트에 엽니다. */
    struct SplineRoadComponentTestAccess
    {
        static constexpr const utf8* kPreviewStateField = "_previewState";
        static constexpr const utf8* kFlattenTerrainField = "_bFlattenTerrain";

        static const SplineRoadComponent::PreviewState& getPreviewState( const SplineRoadComponent& self ) { return test::ReflectedFieldRead::readReference<SplineRoadComponent::PreviewState>( self, kPreviewStateField ); }
        static bool isTerrainFlattened( const SplineRoadComponent& self ) { return test::ReflectedFieldRead::read<bool>( self, kFlattenTerrainField ); }
    };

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
                                              SplineType::CatmullRom, true, 16 );
            SW_EXPECT_TRUE( bOk );
            return path;
        }

        /** @brief 길 오브젝트 상태 하나입니다 — 닫힌 스플라인(반지름 @p radius) · 메시 컴포넌트 · 길 컴포넌트(폭 @p width). */
        static string makeRoadObject( const utf8* pName, float32 radius, float32 width )
        {
            StringBuilder<constant::buffer::kMax2048> builder;
            builder.appendFormat( "<GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent>"
                                  "<SplineComponent _localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _samplesPerSegment=\"8\" "
                                  "_type=\"CatmullRom\" _bClosed=\"true\"><_listControlPoint><item>%#,0,0</item><item>0,0,%#</item><item>-%#,0,0</item><item>0,0,-%#</item></_listControlPoint></SplineComponent>"
                                  "<MeshComponent _localPosition=\"0,0,0\" _localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" />"
                                  "<SplineRoadComponent _bActive=\"true\"><_shape _sampleSpacing=\"4\" _uvTileLength=\"4\"><_profile _width=\"%#\" /></_shape></SplineRoadComponent>"
                                  "</_listComponent></GameObject>",
                                  pName, radius, radius, radius, radius, width );
            return builder.toString();
        }

        /** @brief `makeRoadObject` 의 길이 지형을 깎게 켠 것입니다(감쇠 폭 2 m). */
        static string makeFlattenRoadObject( const utf8* pName, float32 radius, float32 width )
        {
            string            road     = makeRoadObject( pName, radius, width );
            const string_view roadHead = "<SplineRoadComponent _bActive=\"true\"";
            const size_t      headAt   = road.find( roadHead.data(), 0, roadHead.size() );
            SW_EXPECT_TRUE( headAt != string::npos );
            if ( headAt != string::npos )
                road.insert( headAt + roadHead.size(), " _bFlattenTerrain=\"true\" _terrainFalloff=\"2\"" );
            return road;
        }

        /** @brief 길 엔티티 하나입니다(`makeRoadObject` 를 씬 엔티티로 감싼다). @p pExtra 는 엔티티 원소에 더할 속성입니다. */
        static string makeRoadGameObject( const utf8* pID, const utf8* pName, float32 radius, float32 width, const utf8* pExtra = "" )
        {
            StringBuilder<constant::buffer::kMax2048> builder;
            builder.appendFormat( "<node id=\"%#\" name=\"%#\" %#>%#</node>", pID, pName, pExtra, makeRoadObject( pName, radius, width ) );
            return builder.toString();
        }

        /** @brief 구운 길 구간 @p section 이 같은 스플라인 · 단면으로 지은 미리보기 메시와 같은지 봅니다(정점 자리 · 인덱스 차례). */
        static void expectBakedMatchesPreview( const MeshAssetData& baked, const hashed_string& section, const GameObject& roadObject )
        {
            const SplineRoadComponent* const pRoad   = roadObject.getComponent<SplineRoadComponent>();
            const SplineComponent* const     pSpline = roadObject.getComponent<SplineComponent>();
            SW_REQUIRE_TRUE( pRoad != nullptr && pSpline != nullptr );
            MeshAssetData preview{};
            SW_REQUIRE_TRUE( SplineRoadBuilder::buildMesh( pSpline->getLocalPath(), pRoad->getShape(), preview ) );
            const MeshSection* const pWhole = findSection( baked, section );
            SW_REQUIRE_NOT_NULL( pWhole );
            SW_REQUIRE_EQUAL( preview._listIndex.size(), static_cast<size_t>( pWhole->_indexCount ) );
            const uint32 vertexBase = baked._listIndex[pWhole->_firstIndex] - preview._listIndex[0];
            for ( size_t index = 0; index < preview._listIndex.size(); index += 97 )
            {
                const MeshVertex& bakedVertex = baked._listVertex[baked._listIndex[pWhole->_firstIndex + index]];
                SW_EXPECT_NEAR( 0.0f, float3::getDistance( bakedVertex.getPosition(), preview._listVertex[preview._listIndex[index]].getPosition() ), 1.0e-3f );
                SW_EXPECT_EQUAL( vertexBase + preview._listIndex[index], baked._listIndex[pWhole->_firstIndex + index] );
            }
        }

        /** @brief 쿠킹된 길(구운 메시 @p outputID 의 구간 @p section, 충돌 변환이 붙인 정적 삼각 메시 충돌)인지 봅니다. */
        static void expectRoadBaked( const GameObject& roadObject, const string& outputID, const hashed_string& section )
        {
            const SplineRoadComponent* const pRoad = roadObject.getComponent<SplineRoadComponent>();
            SW_REQUIRE_NOT_NULL( pRoad );
            SW_EXPECT_EQUAL( outputID, pRoad->getBakedMesh().path() );
            SW_EXPECT_TRUE( pRoad->getBakedSection() == section );
            const RigidBodyComponent* const pBody = roadObject.getComponent<RigidBodyComponent>();
            SW_REQUIRE_NOT_NULL( pBody );
            SW_EXPECT_TRUE( pBody->getBodyType() == PhysicsBodyType::Static );
            SW_REQUIRE_EQUAL( size_t{ 1 }, pBody->getShapes().size() );
            const PhysicsShapeDesc3D& shape = pBody->getShapes()[0];
            SW_EXPECT_TRUE( shape._type == PhysicsShapeType3D::TriangleMesh );
            // 두 변환의 곁 출력은 꼬리만 다르다(`.road.mesh` · `.road.meshcollision`).
            SW_EXPECT_EQUAL( MeshCollisionAsset::makePathForMesh( outputID ), shape._meshCollision.path() );
            SW_EXPECT_TRUE( shape._meshSection == section );
        }

        /** @brief 쿠킹 폴더 기준 id(`<스크래치 도메인>/<파일>`)입니다. */
        static string makeScratchID( const utf8* pFile )
        {
            StringBuilder<constant::buffer::kMax256> builder;
            builder.appendFormat( "%#/%#", test::ScopedScratchDomain::kDomain, pFile );
            return builder.toString();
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
        SW_EXPECT_NEAR( 0.0f, float3::getDistance( first.getPosition(), last.getPosition() ), 1.0e-3f ); // 같은 자리
        SW_EXPECT_NEAR( first._arrUV[0], last._arrUV[0], 1.0e-5f );
        SW_EXPECT_NEAR( path.getLength() / shape._uvTileLength, last._arrUV[1], 1.0e-3f ); // v 는 되감기지 않는다
    }
    // 이웃 고리의 v 차이는 간격 ÷ 타일로 고르다.
    const float32 step = path.getLength() / static_cast<float32>( spanCount );
    SW_EXPECT_NEAR( step / shape._uvTileLength, data._listVertex[SplineRoadBuilder::kProfileVertexCount]._arrUV[1] - data._listVertex[0]._arrUV[1], 1.0e-4f );

    // 포장 가운데(선분 4 의 두 끝 사이)는 곡선 위이고 위를 본다.
    const float3 left  = data._listVertex[8].getPosition();
    const float3 right = data._listVertex[9].getPosition();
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
    SW_EXPECT_EQUAL( 2u, SplineRoadBuilderTestAccess::findMaterialSlot( shape, 0.95f ) );
    SW_EXPECT_EQUAL( 2u, SplineRoadBuilderTestAccess::findMaterialSlot( shape, 0.05f ) );
    SW_EXPECT_EQUAL( 0u, SplineRoadBuilderTestAccess::findMaterialSlot( shape, 0.5f ) );
    SW_EXPECT_TRUE( shape.findSection( "sand" ) == &shape._listSection[0] );
    SW_EXPECT_TRUE( shape.findSection( "ice" ) == nullptr );

    SplineRoadBankPoint flat;
    flat._at = 0.25f;
    SplineRoadBankPoint tilted;
    tilted._at           = 0.75f;
    tilted._angle        = Radians::fromDegrees( 10.0f );
    shape._listBankPoint = { flat, tilted };
    SW_EXPECT_NEAR( Radians::fromDegrees( 5.0f ).radians(), SplineRoadBuilderTestAccess::computeBankAngle( shape, 0.5f, true ), 1.0e-5f );
    SW_EXPECT_NEAR( Radians::fromDegrees( 5.0f ).radians(), SplineRoadBuilderTestAccess::computeBankAngle( shape, 0.0f, true ), 1.0e-5f ); // 0.75 → 1.25 사이의 가운데
    SW_EXPECT_NEAR( 0.0f, SplineRoadBuilderTestAccess::computeBankAngle( shape, 0.0f, false ), 1.0e-5f );                                  // 열린 곡선은 끝 값

    MeshAssetData data;
    SW_REQUIRE_TRUE( SplineRoadBuilder::buildMesh( path, shape, data ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), data._listSection.size() );
    SW_EXPECT_TRUE( data._listSection[0]._name == hashed_string( "slot0" ) );
    SW_EXPECT_TRUE( data._listSection[1]._name == hashed_string( "slot2" ) );
    SW_EXPECT_EQUAL( data._listIndex.size(), static_cast<size_t>( data._listSection[0]._indexCount + data._listSection[1]._indexCount ) );

    // 0.75 에서 10° 기울면 오른쪽 포장 끝이 왼쪽보다 폭 × sin 10° 만큼 높다.
    const float32 length = path.getLength();
    const uint32  ring   = MathUtil::roundToInt<uint32>( MathUtil::ceil( length / shape._sampleSpacing ) * 0.75f );
    const float3  left   = data._listVertex[static_cast<size_t>( ring ) * SplineRoadBuilder::kProfileVertexCount + 8].getPosition();
    const float3  right  = data._listVertex[static_cast<size_t>( ring ) * SplineRoadBuilder::kProfileVertexCount + 9].getPosition();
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
        const uint32 sampleX = MathUtil::roundToInt<uint32>( ( worldX + 64.0f ) / cell._x );
        const uint32 sampleZ = MathUtil::roundToInt<uint32>( ( worldZ + 64.0f ) / cell._y );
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
 * @brief [SplineRoadTest] 한 지형을 깎는 길 둘은 한 번씩만 깎는다. 서로의 지형 쓰기를 보고 다시 깎지 않고, 지형의 크기가 바뀌면 다시 깎는다
 * @details 변이: 미리보기가 높이장 세대로 낡음을 판정하면 길 하나가 깎을 때마다 다른 길의 레이어가 낡아 세대가 프레임마다 오른다(틱 뒤의 높이장 합치기 · 청크 다시 짓기가 끝나지 않는다).
 */
SW_TEST_CASE( SplineRoadTest, RoadsOnOneTerrainFlattenOnce )
{
    constexpr uint32                kResolution = 65;
    constexpr uint32                kFrameCount = 4;
    const GameSeconds               frame{ 1.0f / 60.0f };
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, kResolution );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    for ( const utf8* pName : { "Outer", "Inner" } )
    {
        GameObject* const pRoadObject = manager.createGameObject( hashed_string( pName ) );
        SW_REQUIRE_NOT_NULL( pRoadObject );
        const float32 radius = hashed_string( pName ) == hashed_string( "Outer" ) ? 40.0f : 20.0f;
        const string  state  = Util::makeFlattenRoadObject( pName, radius, 6.0f );
        SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRoadObject, state, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    }
    GameObject* const pGround = manager.createGameObject( hashed_string( "Ground" ) );
    SW_REQUIRE_NOT_NULL( pGround );
    TerrainComponent* const pTerrain = pGround->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setWorldPosition( float3{ -64.0f, 0.0f, -64.0f } );
    pTerrain->setSize( float2{ 128.0f, 128.0f } );
    pTerrain->setHeightfieldPath( heightfieldID );
    pTerrain->setMaterialPath( "guid:f8349c02da55a1d5c28265c9247af3a9" );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );

    // 길이 지형보다 먼저 읽혀 레이어는 틱이 넣는다.
    manager.beginPlay();
    for ( uint32 index = 0; index < kFrameCount; ++index )
    {
        manager.update( frame );
    }
    const TerrainHeightLayerStack* const pStack = TerrainHeightLayerStackTestAccess::find( *pTerrain );
    SW_REQUIRE_NOT_NULL( pStack );
    SW_REQUIRE_EQUAL( size_t{ 2 }, TerrainHeightLayerStackTestAccess::getLayers( *pStack ).size() );
    const uint32 generation = pTerrain->getHeightfieldGeneration();
    for ( uint32 index = 0; index < kFrameCount; ++index )
    {
        manager.update( frame );
    }
    SW_EXPECT_EQUAL( generation, pTerrain->getHeightfieldGeneration() );

    // 크기를 줄이면 같은 해상도라도 셀 크기가 달라 옛 레이어가 어긋난다. 틱이 새 배치로 다시 깎는다.
    pTerrain->setSize( float2{ 120.0f, 120.0f } );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    for ( uint32 index = 0; index < kFrameCount; ++index )
    {
        manager.update( frame );
    }
    const vector<TerrainHeightLayer>& listLayer = TerrainHeightLayerStackTestAccess::getLayers( *TerrainHeightLayerStackTestAccess::find( *pTerrain ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLayer.size() );
    for ( const TerrainHeightLayer& layer : listLayer )
    {
        SW_EXPECT_TRUE( layer._cellSize == pTerrain->getHeightfield().getCellSize() );
    }
}

/**
 * @brief [SplineRoadTest] 미리보기가 짓지 못한 까닭은 까닭마다 알린다 — 스플라인이 없다고 알린 뒤 곡선을 쓸 수 없게 되면 그 오류도 남는다
 * @details 변이: 두 까닭이 알림 깃발 하나를 함께 쓰면 앞 오류를 남긴 뒤 둘째 오류(`SplineRoadComponent.ShapeUnusable`)가 나오지 않아 선언한 로그가 빠진다.
 */
SW_TEST_CASE( SplineRoadTest, PreviewReportsEachProblemOnce )
{
    ISplineRoadPreview* const pPreview = ISplineRoadPreview::find();
    SW_REQUIRE_NOT_NULL( pPreview );
    GameObjectManager  manager;
    GameObject* const  pObject = manager.createGameObject( hashed_string( "Road" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SplineRoadComponent* const pRoad = pObject->addComponent<SplineRoadComponent>();
    SW_REQUIRE_NOT_NULL( pRoad );

    SW_EXPECT_LOG( "SplineRoadComponent.SplineMissing" );
    pPreview->rebuild( *pRoad );
    SW_EXPECT_TRUE( SplineRoadComponentTestAccess::getPreviewState( *pRoad )._reportedProblem == SplineRoadComponent::PreviewState::Problem::SplineMissing );

    SW_EXPECT_LOG( "SplineRoadComponent.ShapeUnusable" );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SplineComponent>() ); // 조절점이 없는 스플라인 — 쓸 수 있는 곡선이 없다
    pPreview->rebuild( *pRoad );
    SW_EXPECT_TRUE( SplineRoadComponentTestAccess::getPreviewState( *pRoad )._reportedProblem == SplineRoadComponent::PreviewState::Problem::ShapeUnusable );
}

/**
 * @brief [SplineRoadCookTest] 쿠킹 변환은 씬의 길마다 구운 메시의 구간과 정적 삼각 메시 충돌을 적고, 곁 출력은 길 전부를 파일 하나로 굽는다. 구운 길 구간은 미리보기 메시와 같다
 * @details 두 작업(오브젝트 고치기 · 곁 출력)은 구간 이름으로만 만난다 — 어긋나면 쿠킹본의 길이 그려지지 않고 충돌도 없다. 변이: 한쪽의 구간 이름 규칙을 바꾸면 구간 찾기 · 충돌 기하 단언이 진다.
 *          고친 오브젝트를 상태 글로 쓰고 다시 읽어 쿠킹이 바이너리 상태에 싣는 값이 남는지도 본다.
 */
SW_TEST_CASE( SplineRoadCookTest, TransformBakesRoadMeshAndCollision )
{
    const test::ScopedScratchDomain domain;
    const string                    otherGameObject = "<node id=\"5\" name=\"Other\"><GameObject _schemaVersion=\"0\" _name=\"Other\" _bActive=\"true\"><_listComponent><MeshComponent _localPosition=\"0,0,0\" "
                                                       "_localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _bVisible=\"true\" /></_listComponent></GameObject></node>";
    const AbsolutePath              scenePath        = domain.makeDiskPath( "road.scene.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( scenePath, test::SceneXMLTestUtil::makeGameObjectsXML( "RoadCook", { Util::makeRoadGameObject( "3", "RoadA", 40.0f, 8.0f ), Util::makeRoadGameObject( "4", "RoadB", 20.0f, 4.0f ), otherGameObject } ) ).has_value() );

    const SceneCookProcessor* const pTransform = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kCookTransform ) );
    SW_REQUIRE_NOT_NULL( pTransform );
    const string cookedScene = Util::makeScratchID( "road.scene.bin" );
    const string outputID    = pTransform->makeOutputID( cookedScene );
    SW_REQUIRE_EQUAL( Util::makeScratchID( "road.scene.road.mesh" ), outputID );

    // 쿠커와 같은 길: 문서를 짓고 상태를 굽는 엔티티 오브젝트를 모은다.
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( scenePath ) );
    Scene built{ "RoadCook" };
    SW_REQUIRE_TRUE( built.instantiate( doc ) );
    vector<SceneCookObject> listObject;
    SceneCookProcessor::collectGameObjects( built, doc, listObject );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listObject.size() );

    // 곁 출력: 길 둘의 메시가 파일 하나에 든다(길마다 전체 구간 + 슬롯 구간).
    SW_REQUIRE_TRUE( pTransform->_pWrite( listObject, domain.makeDiskPath( "road.scene.road.mesh" ) ) == CookOutputResult::Written );
    MeshAssetData baked{};
    SW_REQUIRE_TRUE( MeshAssetFormat::loadFromAsset( AssetID{ outputID }, baked ) );
    const hashed_string sectionA = SplineRoadBuilder::makeBakedSectionName( 3 );
    const hashed_string sectionB = SplineRoadBuilder::makeBakedSectionName( 4 );
    SW_REQUIRE_EQUAL( size_t{ 4 }, baked._listSection.size() );
    SW_EXPECT_TRUE( Util::findSection( baked, hashed_string( "road3_slot0" ) ) != nullptr );
    SW_EXPECT_TRUE( Util::findSection( baked, hashed_string( "road4_slot0" ) ) != nullptr );

    // 충돌 곁 출력: 같은 길 둘을 미리 합친 충돌 에셋 하나에 쓴다.
    const SceneCookProcessor* const pCollision = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kCollisionCookTransform ) );
    SW_REQUIRE_NOT_NULL( pCollision );
    SW_REQUIRE_EQUAL( Util::makeScratchID( "road.scene.road.meshcollision" ), pCollision->makeOutputID( cookedScene ) );
    SW_REQUIRE_TRUE( pCollision->_pWrite( listObject, domain.makeDiskPath( "road.scene.road.meshcollision" ) ) == CookOutputResult::Written );

    // 오브젝트 고치기: 길에는 구운 메시 · 구간, 스플라인에 붙은 정적 삼각 메시 충돌. 길이 아닌 엔티티는 그대로다.
    SW_REQUIRE_TRUE( SceneCookProcessor::applyToObjects( listObject, cookedScene ) );
    GameObjectManager&      objects = *built.getObjectManager();
    const GameObject* const pOther  = objects.findGameObjectByName( hashed_string( "Other" ) );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_EXPECT_TRUE( pOther->getComponent<RigidBodyComponent>() == nullptr );

    for ( const hashed_string& section : { sectionA, sectionB } )
    {
        GameObject* const pRoadObject = objects.findGameObjectByName( hashed_string( section == sectionA ? "RoadA" : "RoadB" ) );
        SW_REQUIRE_NOT_NULL( pRoadObject );
        Util::expectRoadBaked( *pRoadObject, outputID, section );
        Util::expectBakedMatchesPreview( baked, section, *pRoadObject );

        // 쿠킹이 싣는 상태(글로 쓰고 다시 읽은 오브젝트)에도 구운 칸 · 충돌이 남는다.
        const ObjectSaveParams params = ObjectSaveParams::makePrefabAuthoring();
        const expected<string> state = ObjectStateSerializer::save( pRoadObject, SerializeFormat::XML, params );
        SW_REQUIRE_TRUE( state.has_value() );
        GameObjectManager reread;
        GameObject* const pReread = reread.createGameObject( hashed_string( GameObject::kDefaultName ) );
        SW_REQUIRE_TRUE( ObjectStateSerializer::load( pReread, *state, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
        Util::expectRoadBaked( *pReread, outputID, section );

        // 충돌 기하는 이 길 구간의 삼각형만이다(다른 길의 삼각형이 섞이지 않는다).
        const PhysicsShapeDesc3D::Geometry geometry = pRoadObject->getComponent<RigidBodyComponent>()->getShapes()[0].loadGeometry();
        SW_REQUIRE_TRUE( geometry._pAsset != nullptr );
        SW_EXPECT_TRUE( geometry._listPoint.size() < baked._listVertex.size() ); // 미리 합친 점이다
        SW_REQUIRE_TRUE( geometry._listIndex.empty() == false );
        SW_EXPECT_TRUE( geometry._listIndex.size() <= static_cast<size_t>( Util::findSection( baked, section )->_indexCount ) );
    }
}

/**
 * @brief [SplineRoadCookTest] 지형 깎기 쿠킹은 깎는 길의 레이어를 원본 높이에 덮은 높이장을 쓰고, 지형의 높이장 참조를 그 파일로 바꾼다. 다시 읽은 지형의 원본이 깎인 높이다
 * @details 쿠킹본의 길은 구운 메시를 읽어 다시 깎지 않으므로 지형은 깎은 높이를 그대로 읽어야 한다. 변이: 곁 출력이 원본 높이를 그대로 쓰면 길 위 원본 높이 단언이 진다.
 */
SW_TEST_CASE( SplineRoadCookTest, TerrainLayersBakeIntoTheCookedHeightfield )
{
    constexpr uint32                kResolution = 65;
    constexpr float32               kHeightMin  = -10.0f;
    const test::ScopedScratchDomain domain;
    HeightfieldAsset                flat;
    flat._resolution = kResolution;
    flat._listHeight.assign( static_cast<size_t>( kResolution ) * kResolution, uint16{ 0 } ); // 0 은 높이 범위의 아래 끝이다
    vector<uint8> bytes;
    flat.saveToMemory( bytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "flat.heightfield" ), bytes ).has_value() );

    StringBuilder<constant::buffer::kMax1024> terrain;
    terrain.appendFormat( "<node id=\"1\" name=\"Ground\"><GameObject _schemaVersion=\"0\" _name=\"Ground\" _bActive=\"true\"><_listComponent><TerrainComponent _materialPath=\"guid:f8349c02da55a1d5c28265c9247af3a9\" _localPosition=\"-64,0,-64\" "
                          "_localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _heightfieldPath=\"%#\" _size=\"128,128\" _heightMin=\"%#\" _heightMax=\"10\" "
                          "_chunkCells=\"32\" /></_listComponent></GameObject></node>",
                          test::ScopedScratchDomain::makeID( "flat.heightfield" ).str(), kHeightMin );
    string            road     = Util::makeRoadGameObject( "2", "Road", 40.0f, 6.0f );
    const string_view roadHead = "<SplineRoadComponent _bActive=\"true\"";
    const size_t      headAt   = road.find( roadHead.data(), 0, roadHead.size() );
    SW_REQUIRE_TRUE( headAt != string::npos );
    road.insert( headAt + roadHead.size(), " _bFlattenTerrain=\"true\" _terrainFalloff=\"2\"" );
    const AbsolutePath scenePath = domain.makeDiskPath( "flatten.scene.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( scenePath, test::SceneXMLTestUtil::makeGameObjectsXML( "Flatten", { terrain.view(), road } ) ).has_value() );

    const SceneCookProcessor* const pTransform = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kTerrainCookTransform ) );
    SW_REQUIRE_NOT_NULL( pTransform );
    const string cookedScene = Util::makeScratchID( "flatten.scene.bin" );
    const string outputID    = pTransform->makeOutputID( cookedScene );
    SW_REQUIRE_EQUAL( Util::makeScratchID( "flatten.scene.cooked.heightfield" ), outputID );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( scenePath ) );
    Scene built{ "Flatten" };
    SW_REQUIRE_TRUE( built.instantiate( doc ) );
    vector<SceneCookObject> listObject;
    SceneCookProcessor::collectGameObjects( built, doc, listObject );
    SW_REQUIRE_TRUE( pTransform->_pWrite( listObject, domain.makeDiskPath( "flatten.scene.cooked.heightfield" ) ) == CookOutputResult::Written );

    SW_REQUIRE_TRUE( SceneCookProcessor::applyToObjects( listObject, cookedScene ) );
    GameObject* const pGround = built.getObjectManager()->findGameObjectByName( hashed_string( "Ground" ) );
    SW_REQUIRE_NOT_NULL( pGround );
    TerrainComponent* const pTerrain = pGround->getComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    SW_EXPECT_EQUAL( outputID, pTerrain->getHeightfieldPath() );

    // 다시 읽은 지형의 원본(에셋)이 깎인 높이다. 길 가운데(40, 0)는 길 높이 0, 먼 모서리는 원래 땅이다. 저장은 높이 범위를 16 비트로 양자화한다.
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    const vector<float32>& listBase = pTerrain->getBaseHeights();
    SW_REQUIRE_EQUAL( static_cast<size_t>( kResolution ) * kResolution, listBase.size() );
    SW_EXPECT_NEAR( 0.0f, listBase[static_cast<size_t>( 32 ) * kResolution + 52], 1.0e-2f );
    SW_EXPECT_NEAR( kHeightMin, listBase[0], 1.0e-2f );
}

/**
 * @brief [SplineRoadCookTest] 카트 서킷(콘텐츠)의 쿠킹 곁 출력이 미리보기와 같다. 구운 길 메시 구간은 미리보기 메시, 깎은 높이장은 미리보기가 레이어로 덮은 높이다
 * @details 실제 데이터로 쿠킹 변환 둘을 돈다. 길이 지형보다 먼저 읽혀(엔티티 차례) 미리보기가 로드 때 레이어를 넣지 못하므로 여기서 한 번 다시 짓는다(에디터는 틱이 넣는다).
 *          변이: 곁 출력이 레이어 순서나 감쇠를 다르게 덮으면 높이 단언이 진다.
 */
SW_TEST_CASE( SplineRoadCookTest, CircuitCookMatchesThePreview )
{
    const test::ScopedScratchDomain domain;
    SceneDocument                   doc{};
    SW_REQUIRE_TRUE( doc.load( AssetID{ "game/maps/kart_racing/circuit.scene.xml" }, SerializeFormat::XML ) );
    Scene built{ "CircuitCook" };
    SW_REQUIRE_TRUE( built.instantiate( doc ) );
    GameObject* const pDirector = built.getObjectManager()->findGameObjectByName( hashed_string( "Director" ) );
    GameObject* const pGround   = built.getObjectManager()->findGameObjectByName( hashed_string( "Ground" ) );
    SW_REQUIRE_TRUE( pDirector != nullptr && pGround != nullptr );
    SplineRoadComponent* const pRoad    = pDirector->getComponent<SplineRoadComponent>();
    TerrainComponent* const    pTerrain = pGround->getComponent<TerrainComponent>();
    SW_REQUIRE_TRUE( pRoad != nullptr && pTerrain != nullptr && SplineRoadComponentTestAccess::isTerrainFlattened( *pRoad ) );
    ISplineRoadPreview* const pPreview = ISplineRoadPreview::find();
    SW_REQUIRE_NOT_NULL( pPreview );
    pPreview->rebuild( *pRoad );
    const TerrainHeightLayerStack* const pStack = TerrainHeightLayerStackTestAccess::find( *pTerrain );
    SW_REQUIRE_NOT_NULL( pStack );
    SW_REQUIRE_EQUAL( size_t{ 1 }, TerrainHeightLayerStackTestAccess::getLayers( *pStack ).size() );

    vector<SceneCookObject> listObject;
    SceneCookProcessor::collectGameObjects( built, doc, listObject );
    const SceneCookProcessor* const pRoadCook    = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kCookTransform ) );
    const SceneCookProcessor* const pTerrainCook = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kTerrainCookTransform ) );
    SW_REQUIRE_TRUE( pRoadCook != nullptr && pTerrainCook != nullptr );
    SW_REQUIRE_TRUE( pRoadCook->_pWrite( listObject, domain.makeDiskPath( "circuit.scene.road.mesh" ) ) == CookOutputResult::Written );
    SW_REQUIRE_TRUE( pTerrainCook->_pWrite( listObject, domain.makeDiskPath( "circuit.scene.cooked.heightfield" ) ) == CookOutputResult::Written );

    // 길 메시: 디렉터(파일 id 3)의 구간이 미리보기와 같은 정점 · 차례다.
    MeshAssetData baked{};
    SW_REQUIRE_TRUE( MeshAssetFormat::loadFromAsset( AssetID{ Util::makeScratchID( "circuit.scene.road.mesh" ) }, baked ) );
    Util::expectBakedMatchesPreview( baked, SplineRoadBuilder::makeBakedSectionName( 3 ), *pDirector );

    // 높이장: 미리보기가 덮은 높이와 같다(저장은 높이 범위를 16 비트로 양자화한다).
    HeightfieldAsset cooked;
    SW_REQUIRE_TRUE( cooked.loadFromAsset( AssetID{ Util::makeScratchID( "circuit.scene.cooked.heightfield" ) } ) );
    TerrainHeightfield readBack;
    SW_REQUIRE_TRUE( readBack.initialize( cooked, pTerrain->getWorldPosition(), float2{ 256.0f, 256.0f }, pTerrain->getHeightMin(), pTerrain->getHeightMax() ) );
    const vector<float32>& listPreview = pTerrain->getHeightfield().getHeightSamples();
    const vector<float32>& listCooked  = readBack.getHeightSamples();
    const vector<float32>& listBase    = pTerrain->getBaseHeights();
    SW_REQUIRE_EQUAL( listPreview.size(), listCooked.size() );
    const float32 tolerance   = ( pTerrain->getHeightMax() - pTerrain->getHeightMin() ) / 65535.0f * 2.0f;
    uint32        carvedCount = 0;
    uint32        wrongCount  = 0;
    for ( size_t index = 0; index < listPreview.size(); ++index )
    {
        wrongCount += MathUtil::abs( listPreview[index] - listCooked[index] ) > tolerance ? 1u : 0u;
        carvedCount += MathUtil::abs( listPreview[index] - listBase[index] ) > tolerance ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );
    SW_EXPECT_TRUE( carvedCount > 0 ); // 길이 땅을 실제로 깎았다
}

/**
 * @brief [SplineRoadCookTest] 중첩 씬 멤버의 길도 쿠킹 변환에 잡힌다. 멤버는 문서에 엔티티(넓힌 파일 id)로 펼쳐져 있어 그 파일 id 가 구간 이름이 된다
 * @details 앵커 둘이 같은 내부 씬을 넣으면 멤버 길 둘이 서로 다른 구간을 받는다 — 같은 구간이면 한 길이 다른 길의 메시를 그린다.
 */
SW_TEST_CASE( SplineRoadCookTest, NestedSceneMembersAreTransformed )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "inner.scene.xml" ), test::SceneXMLTestUtil::makeGameObjectsXML( "Inner", { Util::makeRoadGameObject( "1", "Road", 30.0f, 6.0f ) } ) ).has_value() );
    StringBuilder<constant::buffer::kMax512> anchorAttribute;
    anchorAttribute.appendFormat( "scene=\"%#\"", test::ScopedScratchDomain::makeID( "inner.scene.xml" ).str() );
    StringBuilder<constant::buffer::kMax1024> leftAnchor;
    leftAnchor.appendFormat( "<node id=\"1\" name=\"Left\" %#><GameObject _schemaVersion=\"0\" _name=\"Left\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /></_listComponent></GameObject></node>",
                             anchorAttribute.view() );
    StringBuilder<constant::buffer::kMax1024> rightAnchor;
    rightAnchor.appendFormat( "<node id=\"2\" name=\"Right\" %#><GameObject _schemaVersion=\"0\" _name=\"Right\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /></_listComponent></GameObject></node>",
                              anchorAttribute.view() );
    const AbsolutePath scenePath = domain.makeDiskPath( "outer.scene.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( scenePath, test::SceneXMLTestUtil::makeGameObjectsXML( "Outer", { leftAnchor.view(), rightAnchor.view() } ) ).has_value() );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( scenePath ) );
    Scene built{ "Outer" };
    SW_REQUIRE_TRUE( built.instantiate( doc ) );
    vector<SceneCookObject> listObject;
    SceneCookProcessor::collectGameObjects( built, doc, listObject );
    const string cookedScene = Util::makeScratchID( "outer.scene.bin" );
    SW_REQUIRE_TRUE( SceneCookProcessor::applyToObjects( listObject, cookedScene ) );

    const SceneCookProcessor* const pTransform = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kCookTransform ) );
    SW_REQUIRE_NOT_NULL( pTransform );
    GameObjectManager& objects = *built.getObjectManager();
    vector<uint64>     listKey;
    for ( const utf8* pName : { "Left/Road", "Right/Road" } )
    {
        const GameObject* const pRoadObject = objects.findGameObjectByName( hashed_string( pName ) );
        SW_REQUIRE_NOT_NULL( pRoadObject );
        uint64 key = 0;
        for ( const SceneCookObject& object : listObject )
        {
            key = object._pObject == pRoadObject ? object._key : key;
        }
        SW_REQUIRE_TRUE( key != 0 );
        listKey.push_back( key );
        Util::expectRoadBaked( *pRoadObject, pTransform->makeOutputID( cookedScene ), SplineRoadBuilder::makeBakedSectionName( key ) );
    }
    SW_EXPECT_NOT_EQUAL( listKey[0], listKey[1] );
}

/**
 * @brief [SplineRoadCookTest] 실행 때 쿠킹된 프리팹에서 스폰되는 중첩 부품의 길은 프리팹 쿠킹이 굽는다. 펼친 노드의 상태에 구운 칸 · 충돌이 실리고, 곁 출력의 구간은 미리보기 메시와 같다
 * @details 쿠커와 같은 길(`flattenNestedInstances` → `applyToPrefab` · `writePrefabOutput`)이다. 길이 없는 루트 상태는 다시 쓰지 않는다.
 */
SW_TEST_CASE( SplineRoadCookTest, PrefabNestedPartIsTransformed )
{
    const test::ScopedScratchDomain           domain;
    StringBuilder<constant::buffer::kMax4096> piece;
    piece.appendFormat( "<Prefab formatVersion=\"0\" name=\"Piece\">%#</Prefab>", Util::makeRoadObject( "Piece", 25.0f, 5.0f ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "piece.prefab.xml" ), piece.view() ).has_value() );
    StringBuilder<constant::buffer::kMax1024> track;
    track.appendFormat( "<Prefab formatVersion=\"0\" name=\"Track\"><GameObject _schemaVersion=\"0\" _name=\"Track\" _bActive=\"true\"><_listComponent>"
                        "<SceneComponent _componentName=\"Root\" _localID=\"1\" _bActive=\"true\" /></_listComponent></GameObject>"
                        "<PrefabInstance name=\"Piece\" prefab=\"%#\" localID=\"#0000000000000001\" /></Prefab>",
                        test::ScopedScratchDomain::makeID( "piece.prefab.xml" ).str() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "track.prefab.xml" ), track.view() ).has_value() );

    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromFile( domain.makeDiskPath( "track.prefab.xml" ) ) );
    PrefabCache nestedPrefabs;
    SW_REQUIRE_TRUE( nestedPrefabs.flattenNestedInstances( asset ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, asset.getNestedInstances().size() );
    const string rootBefore   = asset.getStateData();
    const string cookedPrefab = Util::makeScratchID( "track.prefab.bin" );
    SW_REQUIRE_TRUE( SceneCookProcessor::applyToPrefab( asset, cookedPrefab ) );
    SW_EXPECT_EQUAL( rootBefore, asset.getStateData() );

    const SceneCookProcessor* const pTransform = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kCookTransform ) );
    SW_REQUIRE_NOT_NULL( pTransform );
    const string outputID = pTransform->makeOutputID( cookedPrefab );
    SW_REQUIRE_EQUAL( Util::makeScratchID( "track.prefab.road.mesh" ), outputID );
    const hashed_string section = SplineRoadBuilder::makeBakedSectionName( 1 ); // 펼친 노드 0 은 부품 1 이다

    // 스폰이 읽는 노드 상태에 구운 칸 · 충돌이 실렸다.
    GameObjectManager spawned;
    GameObject* const pPart = spawned.createGameObject( hashed_string( GameObject::kDefaultName ) );
    const ObjectLoadContext context = ObjectLoadContext::makePrefabSpawn();
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pPart, asset.getNestedInstances()[0]._resolvedStateXML, SerializeFormat::XML, context ) );
    Util::expectRoadBaked( *pPart, outputID, section );

    // 곁 출력: 같은 읽기 · 펼치기로 부품을 지어 굽는다. 구간은 미리보기 메시와 같다.
    PrefabAsset source;
    SW_REQUIRE_TRUE( source.loadFromFile( domain.makeDiskPath( "track.prefab.xml" ) ) );
    PrefabCache sourcePrefabs;
    SW_REQUIRE_TRUE( sourcePrefabs.flattenNestedInstances( source ) );
    SW_REQUIRE_TRUE( pTransform->writePrefabOutput( source, domain.makeDiskPath( "track.prefab.road.mesh" ) ) == CookOutputResult::Written );
    MeshAssetData baked{};
    SW_REQUIRE_TRUE( MeshAssetFormat::loadFromAsset( AssetID{ outputID }, baked ) );
    Util::expectBakedMatchesPreview( baked, section, *pPart );
}

/**
 * @brief [SplineRoadCookTest] 프리팹 안에서 길과 지형이 다른 부품이어도 지형 깎기가 굽힌다. 길 부품의 변환이 지형 부품의 높이장 참조를 바꾸고 곁 출력이 깎은 높이를 쓴다
 * @details 프리팹 변환은 펼친 프리팹을 스폰과 같은 길로 통째로 지어 부품끼리의 자리가 실행 때와 같다. 변이: 부품을 하나씩 따로 지으면 길이 지형을 찾지 못해 곁 출력이 `Skipped` 다.
 */
SW_TEST_CASE( SplineRoadCookTest, PrefabRoadFlattensATerrainInAnotherPart )
{
    constexpr uint32                kResolution = 65;
    constexpr float32               kHeightMin  = -10.0f;
    const test::ScopedScratchDomain domain;
    HeightfieldAsset                flat;
    flat._resolution = kResolution;
    flat._listHeight.assign( static_cast<size_t>( kResolution ) * kResolution, uint16{ 0 } );
    vector<uint8> bytes;
    flat.saveToMemory( bytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "flat.heightfield" ), bytes ).has_value() );

    StringBuilder<constant::buffer::kMax1024> terrain;
    terrain.appendFormat( "<Prefab formatVersion=\"0\" name=\"Ground\"><GameObject _schemaVersion=\"0\" _name=\"Ground\" _bActive=\"true\"><_listComponent><TerrainComponent _materialPath=\"guid:f8349c02da55a1d5c28265c9247af3a9\" _localPosition=\"-64,0,-64\" "
                          "_localRotation=\"0,0,0\" _localScale=\"1,1,1\" _attachOwner=\"None\" _attachComponent=\"None\" _heightfieldPath=\"%#\" _size=\"128,128\" _heightMin=\"%#\" _heightMax=\"10\" "
                          "_chunkCells=\"32\" /></_listComponent></GameObject></Prefab>",
                          test::ScopedScratchDomain::makeID( "flat.heightfield" ).str(), kHeightMin );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "ground.prefab.xml" ), terrain.view() ).has_value() );
    const string road = Util::makeFlattenRoadObject( "Road", 40.0f, 6.0f );
    StringBuilder<constant::buffer::kMax2048> roadPrefab;
    roadPrefab.appendFormat( "<Prefab formatVersion=\"0\" name=\"Road\">%#</Prefab>", road );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "road.prefab.xml" ), roadPrefab.view() ).has_value() );
    StringBuilder<constant::buffer::kMax1024> track;
    track.appendFormat( "<Prefab formatVersion=\"0\" name=\"Track\"><GameObject _schemaVersion=\"0\" _name=\"Track\" _bActive=\"true\"><_listComponent>"
                        "<SceneComponent _componentName=\"Root\" _localID=\"1\" _bActive=\"true\" /></_listComponent></GameObject>"
                        "<PrefabInstance name=\"Ground\" prefab=\"%#\" localID=\"#0000000000000001\" /><PrefabInstance name=\"Road\" prefab=\"%#\" localID=\"#0000000000000002\" /></Prefab>",
                        test::ScopedScratchDomain::makeID( "ground.prefab.xml" ).str(), test::ScopedScratchDomain::makeID( "road.prefab.xml" ).str() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "track.prefab.xml" ), track.view() ).has_value() );

    const SceneCookProcessor* const pTransform = SceneCookProcessorRegistry::find( CookCodeDigest::getName( SplineRoadBuilder::kTerrainCookTransform ) );
    SW_REQUIRE_NOT_NULL( pTransform );
    const string cookedPrefab = Util::makeScratchID( "track.prefab.bin" );
    const string outputID     = pTransform->makeOutputID( cookedPrefab );
    SW_REQUIRE_EQUAL( Util::makeScratchID( "track.prefab.cooked.heightfield" ), outputID );

    // 곁 출력: 길 부품이 다른 부품의 지형을 깎는다. 길 가운데(40, 0)는 길 높이 0, 먼 모서리는 원래 땅이다.
    PrefabAsset source;
    SW_REQUIRE_TRUE( source.loadFromFile( domain.makeDiskPath( "track.prefab.xml" ) ) );
    PrefabCache sourcePrefabs;
    SW_REQUIRE_TRUE( sourcePrefabs.flattenNestedInstances( source ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, source.getNestedInstances().size() );
    SW_REQUIRE_TRUE( pTransform->writePrefabOutput( source, domain.makeDiskPath( "track.prefab.cooked.heightfield" ) ) == CookOutputResult::Written );
    HeightfieldAsset cooked;
    SW_REQUIRE_TRUE( cooked.loadFromAsset( AssetID{ outputID } ) );
    TerrainHeightfield readBack;
    SW_REQUIRE_TRUE( readBack.initialize( cooked, float3{ -64.0f, 0.0f, -64.0f }, float2{ 128.0f, 128.0f }, kHeightMin, 10.0f ) );
    SW_EXPECT_NEAR( 0.0f, readBack.getHeightSamples()[static_cast<size_t>( 32 ) * kResolution + 52], 1.0e-2f );
    SW_EXPECT_NEAR( kHeightMin, readBack.getHeightSamples()[0], 1.0e-2f );

    // 오브젝트 고치기: 지형 부품(펼친 노드 0)의 상태가 곁 출력을 가리키고, 길 부품은 구운 메시를 받는다. 루트는 그대로다.
    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromFile( domain.makeDiskPath( "track.prefab.xml" ) ) );
    PrefabCache nestedPrefabs;
    SW_REQUIRE_TRUE( nestedPrefabs.flattenNestedInstances( asset ) );
    const string rootBefore = asset.getStateData();
    SW_REQUIRE_TRUE( SceneCookProcessor::applyToPrefab( asset, cookedPrefab ) );
    SW_EXPECT_EQUAL( rootBefore, asset.getStateData() );
    SW_EXPECT_TRUE( asset.getNestedInstances()[0]._resolvedStateXML.find( outputID ) != string::npos );
    SW_EXPECT_TRUE( asset.getNestedInstances()[1]._resolvedStateXML.find( Util::makeScratchID( "track.prefab.road.mesh" ) ) != string::npos );
}

SW_TEST_FILE_END()
