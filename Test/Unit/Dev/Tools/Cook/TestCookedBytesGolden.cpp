// CookedBytesGoldenTest — 쿠킹본(씬 · 프리팹) 파일 바이트의 내용 해시를 상수와 견준다. 칸 차례 · 길이 접두 · 값 부호화가 바뀌면 진다.
#include "pch.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"

#include "Dev/Tools/Cook/SceneCooker.h"

#include "Engine/Data/Content/ContentHash.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"

SW_TEST_FILE_BEGIN( TestCookedBytesGolden )

using namespace sw;

namespace
{
    struct CookedBytesGoldenTestUtil
    {
        // 뜻한 형식 · 칸 변경이면 `App --test --test-filter=CookedBytesGoldenTest.*` 를 돌려 실패 글의 `actual` 값을 여기에 적는다.
        // 입력에 쓴 엔진 컴포넌트(`SceneComponent` · `InstancedMeshComponent`)의 칸을 바꿔도 값이 바뀐다.
        static constexpr const utf8* kSceneHash  = "ad975235b8d595e2";
        static constexpr const utf8* kPrefabHash = "5934404c039b552d";

        /** @brief 지역 id 1 의 씬 컴포넌트를 가진 오브젝트 상태입니다. 지역 id 를 모두 적어 난수 · 실행 순서에 기대는 값이 없다. */
        static string makeState( const utf8* pName, const utf8* pRootAttributes, const utf8* pExtraComponents = "" )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" %# />%#</_listComponent></GameObject>", pName,
                                  pRootAttributes, pExtraComponents );
            return builder.toString();
        }

        /** @brief 부착 · 다른 오브젝트의 컴포넌트 핸들 · 데이터 레이어 · 시퀀스 칸(인스턴스) · 구조체 칸(렌더 플래그)을 가진 씬입니다. */
        static string makeScene()
        {
            StringBuilder<constant::buffer::kMax4096> nodes;
            nodes.appendFormat( "<node id=\"1\" name=\"Root\">%#</node>",
                                makeState( "Root", "_localPosition=\"1,2,3\" _localRotation=\"0.5,0,0\" _localScale=\"2,2,2\"", "<HandleTargetTestComponent _localID=\"2\" _value=\"42\" />" ) );
            nodes.appendFormat( "<node id=\"2\" name=\"Child\">%#</node>",
                                makeState( "Child", "_localPosition=\"0,1,0\" _attachOwner=\"Root\" _attachOwnerID=\"1\" _attachComponent=\"#0000000000000001\"",
                                           "<HandleHolderTestComponent _localID=\"2\" _target=\"1:#0000000000000002\" />" ) );
            nodes.append( "<node id=\"3\" name=\"Rocks\" layers=\"Winter\"><GameObject _schemaVersion=\"0\" _name=\"Rocks\" _bActive=\"true\"><_listComponent>"
                          "<InstancedMeshComponent _localID=\"1\" _localPosition=\"0,0,5\" _meshID=\"Cube\">"
                          "<_listInstance><InstancedMeshTransform _position=\"1,0,0\" /><InstancedMeshTransform _position=\"2,0,0\" _scale=\"3,3,3\" /></_listInstance>"
                          "<_renderFlags _bCastShadow=\"false\" _renderLayerMask=\"2\" _lightingChannels=\"4\" />"
                          "</InstancedMeshComponent></_listComponent></GameObject></node>" );

            test::SceneSettingsFixture settings{};
            settings._bStreaming                   = true;
            settings._cellSize                     = 64;
            settings._loadingRadius                = 128;
            settings._maxCellLoadsPerFrame         = 1;
            settings._addToWorldBudgetMicroseconds = 1000;
            settings._extraChildren                = "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>";
            return test::SceneXMLTestUtil::makeGameObjectsXML( "Golden", { nodes.view() }, settings );
        }

        /** @brief 씬 글을 읽어 상태를 굽고 셀 하나를 더해 @p pFile 에 쓴 바이트의 해시를 @p outHash 에 받습니다. */
        static void cookScene( const test::ScopedScratchDomain& domain, const utf8* pFile, string& outHash )
        {
            SceneDocument doc{};
            SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "golden.scene.xml" ) ) );
            const optional<uint32> cookedCount = SceneCooker::cookGameObjectState( SceneEngineSubsystems::makeFromBoundEngine(), doc, "golden.scene.bin" );
            SW_REQUIRE_TRUE( cookedCount.has_value() );
            SW_REQUIRE_EQUAL( uint32{ 3 }, *cookedCount ); // XML 로 남은 오브젝트가 있으면 컴포넌트 바이트가 빠진다

            // 셀은 쿠커가 나눠 만든다. 셀 색인 · 셀 내용의 바이트를 덮으려고 고정 값 하나를 얹는다.
            SceneDocument::GameObjectNode cellNode = doc._listGameObjectNode[1];
            cellNode._fileID                       = 4;
            SceneDocument::StreamingCell cell{};
            cell._cell          = StreamingCellCoord{ 1, -2 };
            cell._hlodFileID    = 3;
            cell._contentBounds = StreamingCellBounds{ 64.0f, -128.0f, 128.0f, -64.0f };
            cell._listDataLayer.push_back( "Winter" );
            cell._listGameObjectNode.push_back( cellNode );
            doc._listStreamingCell.push_back( cell );

            const AbsolutePath outputPath = domain.makeDiskPath( pFile );
            SW_REQUIRE_TRUE( doc.save( outputPath, SerializeFormat::Binary ) );
            outHash = hashFile( outputPath );
        }

        /** @brief 저장한 상태 글 · 펼친 중첩 노드 둘(덮어쓰기 · 손자)을 가진 쿠킹 프리팹을 @p pFile 에 쓴 바이트의 해시를 @p outHash 에 받습니다. */
        static void cookPrefab( const test::ScopedScratchDomain& domain, const utf8* pFile, string& outHash )
        {
            PrefabAsset asset;
            SW_REQUIRE_TRUE( asset.loadFromFile( domain.makeDiskPath( "cart.prefab.xml" ) ) );
            PrefabCache cache;
            SW_REQUIRE_TRUE( cache.flattenNestedInstances( asset ) );
            SW_REQUIRE_EQUAL( size_t{ 2 }, asset.getNestedInstances().size() );

            const AbsolutePath outputPath = domain.makeDiskPath( pFile );
            SW_REQUIRE_TRUE( asset.save( outputPath, SerializeFormat::Binary ) );
            outHash = hashFile( outputPath );
        }

        /** @brief cart → wheel → hub 로 중첩한 프리팹 셋을 씁니다. */
        static void writePrefabs( const test::ScopedScratchDomain& domain )
        {
            writePrefab( domain, "hub.prefab.xml", "Hub", makeState( "Hub", "_localPosition=\"0,0,1\"" ), "" );

            StringBuilder<constant::buffer::kMax512> hubNode;
            hubNode.appendFormat( "<PrefabInstance name=\"Hub\" prefab=\"%#\" attach=\"#0000000000000001\" localID=\"#0000000000000002\" />",
                                  test::ScopedScratchDomain::makeID( "hub.prefab.xml" ).str() );
            writePrefab( domain, "wheel.prefab.xml", "Wheel", makeState( "Wheel", "_localPosition=\"4,5,6\"" ), hubNode.view() );

            StringBuilder<constant::buffer::kMax512> wheelNode;
            wheelNode.appendFormat( "<PrefabInstance name=\"Wheel\" prefab=\"%#\" attach=\"#0000000000000001\" localID=\"#0000000000000003\"><PrefabOverrides>"
                                    "<Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"7,8,9\" /></Override></PrefabOverrides></PrefabInstance>",
                                    test::ScopedScratchDomain::makeID( "wheel.prefab.xml" ).str() );
            const string cartState = makeState( "Cart", "_localPosition=\"1,2,3\"",
                                                "<HandleTargetTestComponent _localID=\"2\" _value=\"42\" /><HandleHolderTestComponent _localID=\"3\" _target=\"0:#0000000000000002\" />" );
            writePrefab( domain, "cart.prefab.xml", "Cart", cartState, wheelNode.view() );
        }

        static void writePrefab( const test::ScopedScratchDomain& domain, const utf8* pFile, const utf8* pName, const string& state, string_view nestedNode )
        {
            StringBuilder<constant::buffer::kMax2048> builder;
            builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"%#\">%#%#</Prefab>", pName, state, nestedNode );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFile ), builder.toString() ).has_value() );
        }

        static string hashFile( const AbsolutePath& path )
        {
            vector<uint8> bytes;
            SW_EXPECT_TRUE( FileUtil::readFile( path, bytes ).has_value() );
            return HexUtil::encodeUint64( ContentHash::computeBytesHash( bytes ) );
        }
    };
    using Util = CookedBytesGoldenTestUtil;
} // namespace

/**
 * @brief [CookedBytesGoldenTest] 고정 씬 글을 쿠킹한 파일 바이트가 적어 둔 해시와 같다
 * @details 두 번 굽는 동안 런타임 오브젝트 · 컴포넌트 id 가 달라진다. 첫 단언은 그 값이나 초기화하지 않은 바이트가 파일에 섞였는지 본다.
 */
SW_TEST_CASE( CookedBytesGoldenTest, SceneBytesMatchGolden )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "golden.scene.xml" ), Util::makeScene() ).has_value() );

    string firstHash;
    string secondHash;
    Util::cookScene( domain, "first.scene.bin", firstHash );
    Util::cookScene( domain, "second.scene.bin", secondHash );
    SW_EXPECT_EQUAL( firstHash, secondHash );
    SW_EXPECT_EQUAL( string( Util::kSceneHash ), firstHash );
}

/** @brief [CookedBytesGoldenTest] 고정 프리팹 글을 펼쳐 쿠킹한 파일 바이트가 적어 둔 해시와 같다 */
SW_TEST_CASE( CookedBytesGoldenTest, PrefabBytesMatchGolden )
{
    const test::ScopedScratchDomain domain;
    Util::writePrefabs( domain );

    string firstHash;
    string secondHash;
    Util::cookPrefab( domain, "first.prefab.bin", firstHash );
    Util::cookPrefab( domain, "second.prefab.bin", secondHash );
    SW_EXPECT_EQUAL( firstHash, secondHash );
    SW_EXPECT_EQUAL( string( Util::kPrefabHash ), firstHash );
}

SW_TEST_FILE_END()
