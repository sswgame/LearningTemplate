#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/World/Environment/Water/WaterSurfaceBuilder.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

SW_TEST_FILE_BEGIN( TestWaterSurfaceBuilder )

// 물 수면 쿠킹: 구운 수면 구간 = 미리보기 수면(같은 원점 · 지형), 쿠킹 변환이 물마다 구운 수면과 구간을 적는다.

using namespace sw;

namespace
{
    struct WaterSurfaceBuilderTestUtil
    {
        static constexpr const utf8* kSceneObjects =
            "<entities>"
            "<entity id=\"7\" name=\"Lake\"><GameObject _schemaVersion=\"0\" _name=\"Lake\" _bActive=\"true\"><_listComponent>"
            "<WaterBodyComponent _materialPath=\"guid:1546675df109d0a941207e13ed3a21b6\" _localPosition=\"3,1,2\" _shape=\"Lake\" _size=\"8,6\" _cellSize=\"2\" /></_listComponent></GameObject></entity>"
            "<entity id=\"8\" name=\"River\"><GameObject _schemaVersion=\"0\" _name=\"River\" _bActive=\"true\"><_listComponent>"
            "<WaterBodyComponent _materialPath=\"guid:1546675df109d0a941207e13ed3a21b6\" _shape=\"River\" _cellSize=\"1\" _riverWidth=\"4\"><_listRiverPoint><item>0,0,0</item><item>10,1,0</item><item>10,1,10</item></_listRiverPoint></WaterBodyComponent>"
            "</_listComponent></GameObject></entity>"
            "<entity id=\"9\" name=\"Other\"><GameObject _schemaVersion=\"0\" _name=\"Other\" _bActive=\"true\"><_listComponent><SceneComponent /></_listComponent></GameObject></entity>"
            "</entities>";

        static string makeScene() { return test::makeMinimalSceneXML( "WaterCook", kSceneObjects ); }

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

    const SceneCookTransform* const pTransform = SceneCookTransformRegistry::find( CookCodeDigest::getName( WaterSurfaceBuilder::kCookTransform ) );
    SW_REQUIRE_NOT_NULL( pTransform );
    StringBuilder<constant::buffer::kMax256> cookedScene;
    cookedScene.appendFormat( "%#/water.scene.bin", test::ScopedScratchDomain::kDomain );
    const string outputID = pTransform->makeOutputID( cookedScene.view() );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromDiskFile( scenePath ) );
    Scene built{ "WaterCook" };
    SW_REQUIRE_TRUE( built.instantiate( doc ) );
    vector<SceneCookObject> listObject;
    SceneCookTransform::collectSceneObjects( built, doc, listObject );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listObject.size() );

    SW_REQUIRE_TRUE( pTransform->_pWrite( listObject, domain.makeDiskPath( "water.scene.water.mesh" ) ) == CookOutputResult::Written );
    MeshAssetData baked{};
    SW_REQUIRE_TRUE( MeshAssetFormat::loadFromAsset( AssetID{ outputID }, baked ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, baked._listSection.size() );

    SW_REQUIRE_TRUE( SceneCookTransform::applyToObjects( listObject, cookedScene.view() ) );
    GameObjectManager& objects = *built.getObjectManager();
    for ( const uint64 key : { uint64{ 7 }, uint64{ 8 } } )
    {
        const GameObject* const pObject = objects.findGameObjectByName( hashed_string( key == 7 ? "Lake" : "River" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        const WaterBodyComponent* const pWater = pObject->getComponent<WaterBodyComponent>();
        SW_REQUIRE_NOT_NULL( pWater );
        const hashed_string section = WaterSurfaceBuilder::makeBakedSectionName( key, 0 );
        SW_EXPECT_EQUAL( outputID, pWater->getBakedSurface().path() );
        SW_EXPECT_TRUE( pWater->getBakedSection() == section );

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
        if ( bInsideLeg == false || water.computeFlowVelocity( x, z, flow ) == false )
            continue;
        SW_EXPECT_NEAR( flow._x, vertex._arrColor[0], 1.0e-4f );
        SW_EXPECT_NEAR( flow._z, vertex._arrColor[1], 1.0e-4f );
        ++compared;
    }
    SW_EXPECT_TRUE( compared > 0u );
}

SW_TEST_FILE_END()
