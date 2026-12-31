#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/Container/map.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/World/WaterSurfaceBuilder.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainComponentTestAccess.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainTestServices.h"
#include "Unit/Engine/World/Environment/Water/WaterBodyComponentTestAccess.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

SW_TEST_FILE_BEGIN( TestWaterSurfaceBuilder )

// 물 수면 쿠킹: 구운 수면 구간 = 미리보기 수면(같은 원점 · 지형), 쿠킹 변환이 물마다 구운 수면과 구간을 적는다.

using namespace sw;

namespace
{
    struct WaterSurfaceBuilderTestUtil
    {
        static constexpr const utf8* kGameObjectNodes =
            "<gameObjects>"
            "<node id=\"7\" name=\"Lake\"><GameObject _schemaVersion=\"0\" _name=\"Lake\" _bActive=\"true\"><_listComponent>"
            "<WaterBodyComponent _materialPath=\"guid:1546675df109d0a941207e13ed3a21b6\" _localPosition=\"3,1,2\" _shape=\"Lake\" _size=\"8,6\" _cellSize=\"2\" /></_listComponent></GameObject></node>"
            "<node id=\"8\" name=\"River\"><GameObject _schemaVersion=\"0\" _name=\"River\" _bActive=\"true\"><_listComponent>"
            "<WaterBodyComponent _materialPath=\"guid:1546675df109d0a941207e13ed3a21b6\" _shape=\"River\" _cellSize=\"1\" _riverWidth=\"4\"><_listRiverPoint><item>0,0,0</item><item>10,1,0</item><item>10,1,10</item></_listRiverPoint></WaterBodyComponent>"
            "</_listComponent></GameObject></node>"
            "<node id=\"9\" name=\"Other\"><GameObject _schemaVersion=\"0\" _name=\"Other\" _bActive=\"true\"><_listComponent><SceneComponent /></_listComponent></GameObject></node>"
            "</gameObjects>";

        static string makeScene() { return test::SceneXMLTestUtil::makeMinimal( "WaterCook", kGameObjectNodes ); }

        /** @brief @p data 의 삼각형을 모서리마다 정점 하나인 목록으로 펼쳐, 옛 길(@p bTangents 면 탄젠트 구하기 → 용접)로 다시 지은 결과가 바이트까지 같은지 봅니다. */
        static bool isSameAsWeldedTriangleList( const MeshAssetData& data, bool bTangents )
        {
            vector<MeshVertex> listCorner;
            for ( const uint32 index : data._listIndex )
            {
                listCorner.push_back( data._listVertex[index] );
            }
            if ( bTangents )
                MeshTangentBuilder::computeTangents( listCorner );
            vector<MeshVertex> listVertex;
            vector<uint32>     listIndex;
            MeshTangentBuilder::weldTriangleList( listCorner, listVertex, listIndex );
            const bool bSameSize = listVertex.size() == data._listVertex.size() && listIndex.size() == data._listIndex.size();
            return bSameSize && Memory::compare( listVertex.data(), data._listVertex.data(), listVertex.size() * sizeof( MeshVertex ) ) == 0 &&
                   Memory::compare( listIndex.data(), data._listIndex.data(), listIndex.size() * sizeof( uint32 ) ) == 0;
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
    using Util = WaterSurfaceBuilderTestUtil;
} // namespace

/**
 * @brief [WaterSurfaceCookTest] 곁 출력은 씬의 물마다 구간 하나를 파일 하나에 굽고, 그 구간은 같은 원점으로 지은 미리보기 수면과 정점 · 차례가 같다. 쿠킹 변환은 물마다 구운 수면과 구간을 적는다
 * @details 변이: 미리보기와 쿠킹이 다른 원점(월드 · 로컬)을 쓰면 호수 정점 깊이 · 자리 단언이 진다. 구간 이름 규칙이 두 함수에서 어긋나면 구간 찾기가 진다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, BakedSurfaceMatchesPreview )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              scenePath = domain.makeDiskPath( "water.scene.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( scenePath, Util::makeScene() ).has_value() );

    const SceneCookProcessor* const pTransform = SceneCookProcessorRegistry::find( CookCodeDigest::getName( WaterSurfaceBuilder::kCookTransform ) );
    SW_REQUIRE_NOT_NULL( pTransform );
    StringBuilder<constant::buffer::kMax256> cookedScene;
    cookedScene.appendFormat( "%#/water.scene.bin", test::ScopedScratchDomain::kDomain );
    const string outputID = pTransform->makeOutputID( cookedScene.view() );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( scenePath ) );
    Scene built{ "WaterCook" };
    SW_REQUIRE_TRUE( built.instantiate( doc ) );
    vector<SceneCookObject> listObject;
    SceneCookProcessor::collectGameObjects( built, doc, listObject );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listObject.size() );

    SW_REQUIRE_TRUE( pTransform->_pWrite( listObject, domain.makeDiskPath( "water.scene.water.mesh" ) ) == CookOutputResult::Written );
    MeshAssetData baked{};
    SW_REQUIRE_TRUE( MeshAssetFormat::loadFromAsset( AssetID{ outputID }, baked ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, baked._listSection.size() );

    SW_REQUIRE_TRUE( SceneCookProcessor::applyToObjects( listObject, cookedScene.view() ) );
    GameObjectManager& objects = *built.getObjectManager();
    for ( const uint64 key : { uint64{ 7 }, uint64{ 8 } } )
    {
        const GameObject* const pObject = objects.findGameObjectByName( hashed_string( key == 7 ? "Lake" : "River" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        const WaterBodyComponent* const pWater = pObject->getComponent<WaterBodyComponent>();
        SW_REQUIRE_NOT_NULL( pWater );
        const hashed_string section = WaterSurfaceBuilder::makeBakedSectionName( key, 0 );
        SW_EXPECT_EQUAL( outputID, WaterBodyComponentTestAccess::getBakedSurface( *pWater ).path() );
        SW_EXPECT_TRUE( WaterBodyComponentTestAccess::getBakedSection( *pWater ) == section );

        // 구운 구간 = 미리보기(같은 원점, 지형 없음).
        MeshAssetData preview{};
        SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( *pWater, pWater->getWorldPosition(), nullptr, preview ) );
        const MeshSection* const pSection = Util::findSection( baked, section );
        SW_REQUIRE_NOT_NULL( pSection );
        SW_REQUIRE_EQUAL( preview._listIndex.size(), static_cast<size_t>( pSection->_indexCount ) );
        const uint32 vertexBase = baked._listIndex[pSection->_firstIndex] - preview._listIndex[0];
        for ( size_t index = 0; index < preview._listIndex.size(); index += 7 )
        {
            const MeshVertex& bakedVertex   = baked._listVertex[baked._listIndex[pSection->_firstIndex + index]];
            const MeshVertex& previewVertex = preview._listVertex[preview._listIndex[index]];
            SW_EXPECT_EQUAL( vertexBase + preview._listIndex[index], baked._listIndex[pSection->_firstIndex + index] );
            for ( uint32 axis = 0; axis < 3; ++axis )
            {
                SW_EXPECT_NEAR( previewVertex._arrPosition[axis], bakedVertex._arrPosition[axis], 1.0e-5f );
            }
            for ( uint32 channel = 0; channel < 4; ++channel )
            {
                SW_EXPECT_NEAR( previewVertex._arrColor[channel], bakedVertex._arrColor[channel], 1.0e-4f ); // rg 흐름 방향, a 깊이
            }
        }
    }
    const GameObject* const pOther = objects.findGameObjectByName( hashed_string( "Other" ) );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_EXPECT_TRUE( pOther->getComponent<WaterBodyComponent>() == nullptr );
}

/**
 * @brief [WaterSurfaceCookTest] 바로 지은 인덱스 수면은 삼각형 목록으로 펼쳐 용접한 결과와 바이트까지 같다(호수 · 굽이와 낙차와 장애물이 있는 강 · 바다)
 * @details 변이: 정점 번호를 격자 차례로 두거나, 같은 자리 정점을 둘로 내거나, 강의 탄젠트를 빼면 바이트 비교가 진다. 사각형의 감는 차례가 바뀌면 호수 첫 삼각형 단언이 진다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, IndexedSurfaceMatchesWeldedTriangleList )
{
    GameObject         lakeOwner;
    GameObject         riverOwner;
    GameObject         oceanOwner;
    WaterBodyComponent lake{ lakeOwner };
    WaterBodyComponent river{ riverOwner };
    WaterBodyComponent ocean{ oceanOwner };
    lake.setSize( float2{ 8.0f, 6.0f } ); // 셀 1 m = 8 × 6 칸
    river.setShape( WaterBodyShape::River );
    river.setRiverPath( { float3{ 0.0f, 5.0f, 0.0f }, float3{ 10.0f, 5.0f, 0.0f }, float3{ 10.0f, 0.0f, 0.0f }, float3{ 20.0f, 0.0f, 0.0f }, float3{ 20.0f, 0.0f, 20.0f } }, 4.0f );
    river.setFlow( 1.0f, 0.0f );
    WaterBodyComponentTestAccess::setFlowObstacle( river, WaterFlowObstacle{ float2{ 15.0f, 0.0f }, float2{ 15.0f, 0.0f }, 0.5f } );
    ocean.setShape( WaterBodyShape::Ocean );
    ocean.setSize( float2{ 640.0f, 640.0f } );

    MeshAssetData lakeSurface{};
    MeshAssetData riverSurface{};
    MeshAssetData oceanSurface{};
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( lake, float3{}, nullptr, lakeSurface ) );
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( river, float3{}, nullptr, riverSurface ) );
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( ocean, float3{}, nullptr, oceanSurface ) );

    SW_EXPECT_TRUE( Util::isSameAsWeldedTriangleList( lakeSurface, false ) );
    SW_EXPECT_TRUE( Util::isSameAsWeldedTriangleList( riverSurface, true ) );
    SW_EXPECT_TRUE( Util::isSameAsWeldedTriangleList( oceanSurface, false ) );

    SW_REQUIRE_EQUAL( size_t{ 9 * 7 }, lakeSurface._listVertex.size() );
    SW_REQUIRE_EQUAL( size_t{ 8 * 6 * 6 }, lakeSurface._listIndex.size() );
    // 첫 사각형의 첫 삼각형은 (x0, z0) → (x0, z1) → (x1, z1) 이다.
    const float2 arrExpected[3] = { float2{ -4.0f, -3.0f }, float2{ -4.0f, -2.0f }, float2{ -3.0f, -2.0f } };
    for ( uint32 corner = 0; corner < 3; ++corner )
    {
        const float3 position = lakeSurface._listVertex[lakeSurface._listIndex[corner]].getPosition();
        SW_EXPECT_NEAR( arrExpected[corner]._x, position._x, 1.0e-5f );
        SW_EXPECT_NEAR( arrExpected[corner]._y, position._z, 1.0e-5f );
    }
}

/**
 * @brief [WaterSurfaceCookTest] 워커에 넘긴 물 · 지형 사본으로 지은 수면은 원본으로 지은 수면과 바이트까지 같다(지형 위 호수 · 둑에 닿은 장애물이 있는 강 · 바다)
 * @details 변이: 사본에 지형이 빠지면 호수 깊이가, 원점이 빠지면 둑에 닿은 벽 둘레의 강 흐름이, 저작 칸이 빠지면 모양이 갈린다. 깊이를 굽지 않는 바다에도 높이장을 넘기면 지형 단언이 진다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, CopiedInputBuildsTheSameSurface )
{
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, 65, "water.heightfield" );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent*               pTerrain = manager.createGameObject( hashed_string( "Terrain" ) )->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setHeightfieldPath( heightfieldID );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    const TerrainHeightfield& field  = pTerrain->getHeightfield();
    const float2              size   = field.getSize();
    const float3              center = field.getOrigin() + float3{ 0.5f * size._x, field.getSampleHeight( 32, 32 ) + 1.5f, 0.5f * size._y };

    WaterBodyComponent* pWater = manager.createGameObject( hashed_string( "Water" ) )->addComponent<WaterBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWater );
    pWater->setLocalPosition( center );
    pWater->setMaterialPath( "guid:1546675df109d0a941207e13ed3a21b6" );
    pWater->setSize( float2{ 12.0f, 8.0f } );
    pWater->setFlow( 1.0f, 0.0f );
    pWater->setRiverPath( { float3{ 0.0f, 0.0f, 0.0f }, float3{ 10.0f, 0.0f, 0.0f }, float3{ 10.0f, -1.0f, 8.0f } }, 4.0f );
    WaterBodyComponentTestAccess::setFlowObstacle( *pWater, WaterFlowObstacle{ float2{ 5.0f, -4.0f }, float2{ 5.0f, 0.0f }, 0.25f } ); // 한 끝이 물 밖이다
    for ( const WaterBodyShape shape : { WaterBodyShape::Lake, WaterBodyShape::River, WaterBodyShape::Ocean } )
    {
        pWater->setShape( shape );
        WaterBodyComponentTestAccess::rebuildSurface( *pWater ); // 원점을 지금 자리로 맞춘다
        SW_EXPECT_EQUAL( shape != WaterBodyShape::Ocean, WaterBodyComponentTestAccess::isBuiltOnTerrain( *pWater ) );
        WaterBodyComponentTestAccess::launchPreviewBuild( *pWater );
        WaterBodyComponentTestAccess::finishSurfaceBuild( *pWater );
        const shared_ptr<Mesh> mesh = WaterBodyComponentTestAccess::findSurfaceMesh( *pWater );
        SW_REQUIRE_TRUE( mesh != nullptr );

        MeshAssetData expected{};
        SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( *pWater, center, &field, expected ) );
        const vector<MeshVertex>& listVertex = mesh->getCPUView().getVertices();
        SW_EXPECT_TRUE( mesh->getIndices() == expected._listIndex );
        SW_REQUIRE_EQUAL( expected._listVertex.size(), listVertex.size() );
        SW_EXPECT_EQUAL( 0, Memory::compare( expected._listVertex.data(), listVertex.data(), listVertex.size() * sizeof( MeshVertex ) ) );
        if ( shape == WaterBodyShape::Lake )
            SW_EXPECT_NEAR( 1.5f, listVertex[0]._arrColor[3], 1.0e-3f ); // 열린 물이 아니라 지형에서 잰 깊이다
    }
}

/**
 * @brief [WaterSurfaceCookTest] 긴 강도 길이 방향 샘플 수가 상한(`kMaxRiverSampleCount`) 안이라 삼각형 수가 길이에 따라 끝없이 늘지 않는다
 * @details 변이: 셀 크기 간격 그대로 뽑으면 20 km 강(셀 1 m, 폭 4 m)이 사각형 8 만 개가 되어 상한 단언이 진다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, LongRiverSampleCountIsBounded )
{
    GameObject waterOwner;
    WaterBodyComponent water{ waterOwner };
    water.setShape( WaterBodyShape::River );
    constexpr float32 kRiverWidth = 4.0f;
    water.setRiverPath( { float3{ 0.0f, 0.0f, 0.0f }, float3{ 20000.0f, 0.0f, 0.0f } }, kRiverWidth );
    MeshAssetData surface{};
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( water, float3{}, nullptr, surface ) );
    const size_t acrossCells  = static_cast<size_t>( kRiverWidth / water.getCellSize() );
    const size_t maxQuadCount = ( static_cast<size_t>( WaterSurfaceBuilder::kMaxRiverSampleCount ) + 1 ) * acrossCells;
    SW_EXPECT_TRUE( surface._listIndex.size() <= maxQuadCount * 6 );
}

/**
 * @brief [WaterSurfaceCookTest] 강 정점 색의 흐름 방향(화면)은 그 자리의 흐름 질의 방향(부력)과 같다
 * @details 꺾인 점 둘레의 칸은 정점이 이웃 샘플의 차로 방향을 내 다를 수 있어 구간 안쪽만 견준다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, RiverVertexFlowMatchesFlowQuery )
{
    GameObject         waterOwner;
    WaterBodyComponent water{ waterOwner };
    water.setShape( WaterBodyShape::River );
    water.setRiverPath( { float3{ 0.0f, 0.0f, 0.0f }, float3{ 10.0f, 0.0f, 0.0f }, float3{ 10.0f, 0.0f, 10.0f } }, 2.0f );
    water.setFlow( 1.0f, 0.0f );
    MeshAssetData surface{};
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( water, float3{}, nullptr, surface ) );
    uint32 compared = 0;
    for ( const MeshVertex& vertex : surface._listVertex )
    {
        const float32 x = vertex._arrPosition[0];
        const float32 z = vertex._arrPosition[2];
        float3        flow{};
        const bool    bFirstLeg  = 2.0f < x && x < 8.0f && z < 2.0f;
        const bool    bSecondLeg = 2.0f < z && z < 8.0f && x > 8.0f;
        const bool bInsideLeg = bFirstLeg || bSecondLeg;
        if ( bInsideLeg == false || water.tryComputeFlowVelocity( x, z, flow ) == false )
            continue;
        SW_EXPECT_NEAR( flow._x, vertex._arrColor[0], 1.0e-4f );
        SW_EXPECT_NEAR( flow._z, vertex._arrColor[1], 1.0e-4f );
        ++compared;
    }
    SW_EXPECT_TRUE( compared > 0u );
}

/**
 * @brief [WaterSurfaceCookTest] 경로에 겹친 점이 있어도 흐름 질의와 수면은 겹친 점이 없는 경로와 같다
 * @details 변이: 길이 0 구간을 건너뛰지 않으면 시작의 겹친 점은 방향 0 을, 꺾인 점의 겹친 점은 한쪽 구간만의 방향을 내고 띠에 샘플이 더 생긴다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, DuplicateRiverPointsAreIgnored )
{
    const float3       kStart{ 0.0f, 0.0f, 0.0f };
    const float3       kJoint{ 10.0f, 0.0f, 0.0f };
    const float3       kEnd{ 10.0f, 0.0f, 10.0f };
    GameObject         cleanOwner;
    GameObject         doubledOwner;
    WaterBodyComponent clean{ cleanOwner };
    WaterBodyComponent doubled{ doubledOwner };
    clean.setShape( WaterBodyShape::River );
    doubled.setShape( WaterBodyShape::River );
    clean.setRiverPath( { kStart, kJoint, kEnd }, 2.0f );
    doubled.setRiverPath( { kStart, kStart, kJoint, kJoint, kEnd, kEnd }, 2.0f );
    clean.setFlow( 1.0f, 0.0f );
    doubled.setFlow( 1.0f, 0.0f );

    // 시작점 곁 · 굽이 바깥 · 끝점 곁
    for ( const float2& point : { float2{ 0.0f, 0.5f }, float2{ 10.5f, -0.5f }, float2{ 9.5f, 10.0f } } )
    {
        float3 expected{};
        float3 actual{};
        SW_REQUIRE_TRUE( clean.tryComputeFlowVelocity( point._x, point._y, expected ) );
        SW_REQUIRE_TRUE( doubled.tryComputeFlowVelocity( point._x, point._y, actual ) );
        SW_EXPECT_NEAR( expected._x, actual._x, 1.0e-4f );
        SW_EXPECT_NEAR( expected._z, actual._z, 1.0e-4f );
    }

    MeshAssetData cleanSurface{};
    MeshAssetData doubledSurface{};
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( clean, float3{}, nullptr, cleanSurface ) );
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( doubled, float3{}, nullptr, doubledSurface ) );
    SW_REQUIRE_EQUAL( cleanSurface._listVertex.size(), doubledSurface._listVertex.size() );
    for ( size_t index = 0; index < cleanSurface._listVertex.size(); ++index )
    {
        SW_EXPECT_NEAR( cleanSurface._listVertex[index]._arrPosition[0], doubledSurface._listVertex[index]._arrPosition[0], 1.0e-4f );
        SW_EXPECT_NEAR( cleanSurface._listVertex[index]._arrPosition[2], doubledSurface._listVertex[index]._arrPosition[2], 1.0e-4f );
    }
}

/**
 * @brief [WaterSurfaceCookTest] 수평 자리가 같고 높이만 다른 점(폭포)은 겹친 점이 아니라 낙차의 위아래 모서리를 모두 남긴다
 * @details 변이: 겹친 점을 수평 거리로 판정하면 위 모서리(x 10, y 5) 샘플이 빠져 낙차가 셀 하나 길이의 비탈이 된다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, VerticalDropKeepsBothEdges )
{
    GameObject         waterOwner;
    WaterBodyComponent water{ waterOwner };
    water.setShape( WaterBodyShape::River );
    water.setRiverPath( { float3{ 0.0f, 5.0f, 0.0f }, float3{ 10.0f, 5.0f, 0.0f }, float3{ 10.0f, 0.0f, 0.0f }, float3{ 20.0f, 0.0f, 0.0f } }, 2.0f );
    MeshAssetData surface{};
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( water, float3{}, nullptr, surface ) );
    bool bTopEdge    = false;
    bool bBottomEdge = false;
    for ( const MeshVertex& vertex : surface._listVertex )
    {
        if ( MathUtil::abs( vertex._arrPosition[0] - 10.0f ) > 1.0e-4f )
            continue;
        bTopEdge    = bTopEdge || MathUtil::abs( vertex._arrPosition[1] - 5.0f ) <= 1.0e-4f;
        bBottomEdge = bBottomEdge || MathUtil::abs( vertex._arrPosition[1] ) <= 1.0e-4f;
    }
    SW_EXPECT_TRUE( bTopEdge );
    SW_EXPECT_TRUE( bBottomEdge );
}

/**
 * @brief [WaterSurfaceCookTest] 폭포 띠의 옆 가장자리만 정점 색 b 가 1 을 넘고, 평평한 강은 어느 정점도 넘지 않는다
 * @details 변이: 가장자리 표시를 빼면 셰이더가 흩어짐을 그릴 곳이 없고, 안쪽 정점까지 두 배면 낙수 전체가 비친다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, FallSideEdgesAreMarkedForBreakup )
{
    GameObject         fallOwner;
    GameObject         flatOwner;
    WaterBodyComponent fall{ fallOwner };
    WaterBodyComponent flat{ flatOwner };
    fall.setShape( WaterBodyShape::River );
    flat.setShape( WaterBodyShape::River );
    fall.setRiverPath( { float3{ 0.0f, 5.0f, 0.0f }, float3{ 10.0f, 5.0f, 0.0f }, float3{ 10.0f, 0.0f, 0.0f }, float3{ 20.0f, 0.0f, 0.0f } }, 4.0f );
    flat.setRiverPath( { float3{ 0.0f, 0.0f, 0.0f }, float3{ 20.0f, 0.0f, 0.0f } }, 4.0f );
    fall.setFlow( 1.0f, 0.0f );
    flat.setFlow( 1.0f, 0.0f );
    MeshAssetData fallSurface{};
    MeshAssetData flatSurface{};
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( fall, float3{}, nullptr, fallSurface ) );
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( flat, float3{}, nullptr, flatSurface ) );
    bool bEdgeMarked = false;
    for ( const MeshVertex& vertex : fallSurface._listVertex )
    {
        if ( vertex._arrColor[2] <= 1.0f )
            continue;
        bEdgeMarked = true;
        SW_EXPECT_NEAR( 2.0f, MathUtil::abs( vertex._arrPosition[2] ), 1.0e-3f );
    }
    SW_EXPECT_TRUE( bEdgeMarked );
    for ( const MeshVertex& vertex : flatSurface._listVertex )
    {
        SW_EXPECT_TRUE( vertex._arrColor[2] <= 1.0f );
    }
}

/**
 * @brief [WaterSurfaceCookTest] 바다 LOD 격자에는 틈(T 접합)이 없다 — 삼각형 하나만 쓰는 변은 바깥 테두리뿐이다
 * @details 변이: 단 경계의 중점 잇기를 빼면 안쪽 단의 반 변에 한쪽만 쓰는 변이 생긴다. 위에서 본 감는 방향이 뒤집히면 넓이 부호 단언이 진다.
 */
SW_TEST_CASE( WaterSurfaceCookTest, OceanLevelsAreWatertight )
{
    GameObject         owner;
    WaterBodyComponent ocean{ owner };
    ocean.setShape( WaterBodyShape::Ocean );
    ocean.setSize( float2{ 128.0f, 128.0f } ); // 반 폭 64 m = 2 단(안쪽 32 m 셀 1, 바깥 64 m 셀 2)
    MeshAssetData surface{};
    SW_REQUIRE_TRUE( WaterSurfaceBuilder::buildSurface( ocean, float3{}, nullptr, surface ) );

    map<uint64, uint32> mapEdgeUse;
    for ( size_t index = 0; index + 2 < surface._listIndex.size(); index += 3 )
    {
        const uint32 arrCorner[3] = { surface._listIndex[index], surface._listIndex[index + 1], surface._listIndex[index + 2] };
        const float32* pA         = surface._listVertex[arrCorner[0]]._arrPosition;
        const float32* pB         = surface._listVertex[arrCorner[1]]._arrPosition;
        const float32* pC         = surface._listVertex[arrCorner[2]]._arrPosition;
        SW_EXPECT_TRUE( ( pB[2] - pA[2] ) * ( pC[0] - pA[0] ) - ( pB[0] - pA[0] ) * ( pC[2] - pA[2] ) > 0.0f ); // 위를 본다
        for ( uint32 edge = 0; edge < 3; ++edge )
        {
            const uint32 from = arrCorner[edge];
            const uint32 to   = arrCorner[( edge + 1 ) % 3];
            mapEdgeUse[( static_cast<uint64>( MathUtil::min( from, to ) ) << 32 ) | MathUtil::max( from, to )] += 1;
        }
    }
    for ( const auto& [key, useCount] : mapEdgeUse )
    {
        if ( useCount != 1 )
            continue;
        const float32* pFrom = surface._listVertex[static_cast<uint32>( key >> 32 )]._arrPosition;
        const float32* pTo   = surface._listVertex[static_cast<uint32>( key )]._arrPosition;
        const bool     bOuterX = MathUtil::abs( pFrom[0] - pTo[0] ) < 1.0e-3f && MathUtil::abs( MathUtil::abs( pFrom[0] ) - 64.0f ) < 1.0e-3f;
        const bool     bOuterZ = MathUtil::abs( pFrom[2] - pTo[2] ) < 1.0e-3f && MathUtil::abs( MathUtil::abs( pFrom[2] ) - 64.0f ) < 1.0e-3f;
        SW_EXPECT_TRUE( bOuterX || bOuterZ );
    }
}

SW_TEST_FILE_END()
