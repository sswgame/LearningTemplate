// SceneAssemblyTest — 씬 인스턴스 · 씬 상속 · 데이터 레이어: 펼쳐 읽기, id 가 겹치지 않음, 차이로 저장, 레이어 켜고 끄기(끌 때 상태 보존), 레이어 세이브 몫, 쿠킹본 왕복.
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/Streaming/SceneCellSplitter.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetTagsTestAccess.h"
#include "Unit/Engine/World/Object/Component/StateHashTestComponent.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Scene/SceneDocumentTestAccess.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSceneAssembly )

using namespace sw;

namespace
{
    /** @struct ObjectStateBatchTestAccess @brief `ObjectStateBatch` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ObjectStateBatchTestAccess
    {
        static constexpr const utf8* kFindBySavedName = "findBySavedName";

        static GameObject* findBySavedName( const ObjectStateBatch& self, const hashed_string& savedName ) { return test::ReflectedMethod<GameObject*( const hashed_string& )>::call( self, kFindBySavedName, savedName ); }
    };

    /** @struct GameObjectUnloadInfoTestAccess @brief `GameObjectUnloadInfo` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameObjectUnloadInfoTestAccess
    {
        static constexpr const utf8* kContains = "contains";

        static bool contains( const GameObjectUnloadInfo& self, uint64 objectID ) { return test::ReflectedMethod<bool( uint64 )>::call( self, kContains, objectID ); }
    };

    struct SceneAssemblyTestUtil
    {
        /** @brief 씬 컴포넌트 하나를 가진 씬 오브젝트입니다. */
        static string makeGameObject( const utf8* pID, const utf8* pName, const utf8* pPosition, const utf8* pExtraAttributes = "", const utf8* pExtraChildren = "", const utf8* pAttach = "" )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<node id=\"%#\" name=\"%#\" %#>%#", pID, pName, pExtraAttributes, pExtraChildren );
            builder.appendFormat( "<GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" _localPosition=\"%#\" %# /></_listComponent></GameObject></node>", pName,
                                  pPosition, pAttach );
            return builder.toString();
        }

        /** @brief 씬 오브젝트 글 @p listGameObject 를 차례로 담은 씬입니다. */
        static string makeScene( const utf8* pName, std::initializer_list<string_view> listGameObject, const utf8* pLayers = "", const utf8* pRootExtra = "" )
        {
            test::SceneSettingsFixture settings{};
            settings._extraChildren = pLayers;
            return test::SceneXMLTestUtil::makeGameObjectsXML( pName, listGameObject, settings, pRootExtra );
        }

        /** @brief 부모(1) 와 부모에 붙은 자식(2) 을 가진 내부 씬입니다. */
        static string makeInnerScene()
        {
            return makeScene( "Inner", { makeGameObject( "1", "Box", "0,1,0" ), makeGameObject( "2", "Lid", "0,2,0", "", "", "_attachOwner=\"Box\" _attachOwnerID=\"1\" _attachComponent=\"#0000000000000001\"" ) } );
        }

        static void write( const test::ScopedScratchDomain& domain, const utf8* pFile, const string& text )
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFile ), text ).has_value() );
        }

        /** @brief 길이 한도를 넘어 쓰지 못한 코덱을 흉내 냅니다(`ComponentStateCodec::_pWrite` 의 false). */
        static bool writeFailing( Component& /*component*/, vector<uint8>& outBytes, vector<uint64>* /*pListObjectIDRecord*/ )
        {
            outBytes.clear();
            return false;
        }
        static void restoreNothing( Component& /*component*/, vector<uint8>&& /*bytes*/, const shared_ptr<const ObjectIDRemap>& /*pRemap*/ ) {}

        // 오브젝트 id 둘을 상태 바이트에 싣는 코덱이다. 앞의 것은 구간 안에 놓는다.
        static constexpr StateFormatDesc kReferenceSection{ "SARF" };
        static inline uint64        s_writtenTargetID{ 0 };
        static inline uint64        s_writtenOtherID{ 0 };
        static inline uint64        s_restoredTargetID{ 0 };
        static inline uint64        s_restoredOtherID{ 0 };

        static bool writeReferences( Component& /*component*/, vector<uint8>& outBytes, vector<uint64>* pListObjectIDRecord )
        {
            Archive archive;
            archive.setObjectIDRecord( pListObjectIDRecord );
            StateIO io( archive );
            uint64  targetID = s_writtenTargetID;
            uint64  otherID  = s_writtenOtherID;
            io.section( kReferenceSection, [&targetID]( StateIO& body )
            { body.objectID( targetID ); } );
            io.objectID( otherID );
            archive.writeData( outBytes );
            return archive.isOk();
        }
        static void restoreReferences( Component& /*component*/, vector<uint8>&& bytes, const shared_ptr<const ObjectIDRemap>& pRemap )
        {
            Archive archive( bytes.data(), bytes.size() );
            archive.setObjectIDRemap( pRemap.get() );
            StateIO io( archive );
            io.section( kReferenceSection, []( StateIO& body )
            { body.objectID( s_restoredTargetID ); } );
            io.objectID( s_restoredOtherID );
        }

        static string instanceAttribute( const utf8* pFile )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "scene=\"%#\"", test::ScopedScratchDomain::makeID( pFile ).str() );
            return builder.toString();
        }

        static const SceneDocument::GameObjectNode* findNode( const SceneDocument& doc, string_view name )
        {
            for ( const SceneDocument::GameObjectNode& node : doc._listGameObjectNode )
            {
                if ( node._name == name )
                    return &node;
            }
            return nullptr;
        }

        static AbsolutePath makeAbsolute( const string& diskPath )
        {
            const optional<AbsolutePath> absPath = AbsolutePath::tryMake( diskPath );
            SW_EXPECT_TRUE( absPath.has_value() );
            return *absPath;
        }

        static constexpr const utf8* kCratePrefab =
            "<Prefab formatVersion=\"0\" name=\"Crate\"><GameObject _schemaVersion=\"0\" _name=\"Crate\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /></_listComponent></GameObject></Prefab>";

        /** @brief `crate.prefab.xml` 의 인스턴스입니다. 위치를 `5,0,0` 으로 덮어쓰고, 대상 없는 컴포넌트(…ff) · 부품(…aa) 항목을 함께 가진다. */
        static string makeCrateNode( const utf8* pExtraAttributes )
        {
            StringBuilder<constant::buffer::kMax1024> node;
            node.appendFormat( "<node id=\"1\" name=\"Box\" prefab=\"%#\" %#><PrefabOverrides><Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"5,0,0\" /></Override>"
                               "<Override key=\"#00000000000000ff\"><SceneComponent _localPosition=\"9,9,9\" /></Override>"
                               "<Part path=\"#00000000000000aa\"><PrefabOverrides><Remove key=\"#00000000000000bb\" /></PrefabOverrides></Part></PrefabOverrides></node>",
                               test::ScopedScratchDomain::makeID( "crate.prefab.xml" ).str(), pExtraAttributes );
            return node.toString();
        }

        /** @brief 씬 @p pBaseFile 을 물려받아 `Move`(3) 에 덮어쓰기 @p pEntries 만 얹는 씬입니다. */
        static string makeDerivedScene( const utf8* pBaseFile, const utf8* pEntries )
        {
            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( "<Scene _base=\"%#\" name=\"Derived\"><gameObjects><node id=\"3\" name=\"Move\"><PrefabOverrides>%#</PrefabOverrides></node></gameObjects></Scene>",
                               test::ScopedScratchDomain::makeID( pBaseFile ).str(), pEntries );
            return text.toString();
        }

        /** @brief 씬 상속의 자식 @p scene 을 에디터 저장과 같은 길로 @p pFile 에 적고 그 글을 돌려줍니다. */
        static string saveInherited( const test::ScopedScratchDomain& domain, Scene& scene, const utf8* pFile )
        {
            SceneDocument written{};
            SceneDocument parent{};
            SW_EXPECT_TRUE( scene.serializeToDocument( written ) );
            SW_EXPECT_TRUE( scene.tryMakeInheritedDocuments( written, parent ) );
            const AbsolutePath path = domain.makeDiskPath( pFile );
            SW_EXPECT_TRUE( written.saveDelta( makeAbsolute( path.str() ), parent ) );
            string text;
            SW_EXPECT_TRUE( FileUtil::readTextFile( path, text ).has_value() );
            return text;
        }

        /** @brief 씬 파일 @p pFile 을 지어 `Move` 의 X 위치가 @p expected 인지 봅니다. */
        static void expectMoveAt( const test::ScopedScratchDomain& domain, const utf8* pFile, float32 expected )
        {
            SceneDocument doc{};
            SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( pFile ) ) );
            Scene scene{ "Again" };
            SW_REQUIRE_TRUE( scene.instantiate( doc ) );
            const GameObject* pMove = scene.getObjectManager()->findGameObjectByName( hashed_string( "Move" ) );
            SW_REQUIRE_TRUE( pMove != nullptr && pMove->getPrimarySceneComponent() != nullptr );
            SW_EXPECT_NEAR( expected, pMove->getPrimarySceneComponent()->getLocalPosition()._x, 1e-4f );
        }
    };
    using Util = SceneAssemblyTestUtil;
} // namespace

/** @brief [SceneAssemblyTest] 같은 씬을 두 번 넣으면 파일 id · 이름이 인스턴스마다 다르고, 멤버 사이 부착은 자기 인스턴스 안에서 이어지며, 앵커 아래에 놓인다 */
SW_TEST_CASE( SceneAssemblyTest, InstancesDoNotShareIdsAndLinkInsideThemselves )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "inner.scene.xml", Util::makeInnerScene() );
    const string attribute = Util::instanceAttribute( "inner.scene.xml" );
    Util::write( domain, "outer.scene.xml", Util::makeScene( "Outer", { Util::makeGameObject( "1", "Left", "-5,0,0", attribute.c_str() ), Util::makeGameObject( "2", "Right", "5,0,0", attribute.c_str() ) } ) );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    SW_REQUIRE_EQUAL( size_t{ 6 }, doc._listGameObjectNode.size() ); // 앵커 둘 + 멤버 둘씩
    const SceneDocument::GameObjectNode* pLeftBox  = Util::findNode( doc, "Left/Box" );
    const SceneDocument::GameObjectNode* pRightBox = Util::findNode( doc, "Right/Box" );
    SW_REQUIRE_TRUE( pLeftBox != nullptr && pRightBox != nullptr );
    SW_EXPECT_NOT_EQUAL( pLeftBox->_fileID, pRightBox->_fileID );
    SW_EXPECT_EQUAL( string( "1/1" ), pLeftBox->_instancePartPath );
    SW_EXPECT_EQUAL( uint64{ 1 }, pLeftBox->_instanceAnchorFileID );

    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();
    GameObject*        pLeft   = objects.findGameObjectByName( hashed_string( "Left" ) );
    GameObject*        pBox    = objects.findGameObjectByName( hashed_string( "Left/Box" ) );
    GameObject*        pLid    = objects.findGameObjectByName( hashed_string( "Left/Lid" ) );
    GameObject*        pRLid   = objects.findGameObjectByName( hashed_string( "Right/Lid" ) );
    SW_REQUIRE_TRUE( pLeft != nullptr && pBox != nullptr && pLid != nullptr && pRLid != nullptr );
    SW_EXPECT_TRUE( pBox->getParent() == pLeft );
    SW_EXPECT_TRUE( pLid->getParent() == pBox ); // 내부 id 1 이 바깥 씬 오브젝트 1(Left)이나 오른쪽 Box 로 잘못 가지 않는다
    SW_EXPECT_TRUE( pRLid->getParent() != pBox );

    // 네트워크 씬 번호는 이름의 해시다 — 인스턴스마다 달라야 한다(`NetObjectTableSubsystem`).
    SW_EXPECT_NOT_EQUAL( NetObjectTableSubsystem::computeSceneID( *pLid ), NetObjectTableSubsystem::computeSceneID( *pRLid ) );
}

/** @brief [SceneAssemblyTest] 앵커의 `<Part path>` 가 멤버의 값을 덮어쓰고, 저장은 앵커와 차이만 적으며 다시 읽으면 같다 */
SW_TEST_CASE( SceneAssemblyTest, PartOverridesApplyAndSaveAsDifference )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "inner.scene.xml", Util::makeInnerScene() );
    const string attribute = Util::instanceAttribute( "inner.scene.xml" );
    Util::write( domain, "outer.scene.xml",
                 Util::makeScene( "Outer", { Util::makeGameObject( "1", "House", "0,0,0", attribute.c_str(),
                                                                    "<PrefabOverrides><Part path=\"1\"><PrefabOverrides><Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"7,7,7\" /></Override></PrefabOverrides></Part></PrefabOverrides>" ) } ) );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    const GameObject* pBox = scene.getObjectManager()->findGameObjectByName( hashed_string( "House/Box" ) );
    SW_REQUIRE_TRUE( pBox != nullptr && pBox->getPrimarySceneComponent() != nullptr );
    SW_EXPECT_NEAR( 7.0, pBox->getPrimarySceneComponent()->getWorldPosition()._x, 1e-4 );

    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, written._listGameObjectNode.size() ); // 멤버는 씬 오브젝트로 적지 않는다
    const AbsolutePath savedPath = domain.makeDiskPath( "saved.scene.xml" );
    SW_REQUIRE_TRUE( written.saveToFile( Util::makeAbsolute( savedPath.str() ) ) );
    string savedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( savedPath, savedText ).has_value() );
    SW_EXPECT_TRUE( savedText.find( "<Part path=\"1\"" ) != string::npos );
    SW_EXPECT_TRUE( savedText.find( "path=\"2\"" ) == string::npos ); // 고치지 않은 Lid 는 적지 않는다(부착 · 이름은 차이가 아니다)

    SceneDocument reread{};
    SW_REQUIRE_TRUE( reread.loadFromFile( savedPath ) );
    Scene sceneAgain{ "Saved" };
    SW_REQUIRE_TRUE( sceneAgain.instantiate( reread ) );
    const GameObject* pBoxAgain = sceneAgain.getObjectManager()->findGameObjectByName( hashed_string( "House/Box" ) );
    SW_REQUIRE_TRUE( pBoxAgain != nullptr );
    SW_EXPECT_NEAR( 7.0, pBoxAgain->getPrimarySceneComponent()->getWorldPosition()._x, 1e-4 );
}

/** @brief [SceneAssemblyTest] 프리팹에 대상이 없는 덮어쓰기(사라진 컴포넌트 · 부품)는 얹지 않고, 씬 저장에 그대로 남는다(유니티의 unused override) */
SW_TEST_CASE( SceneAssemblyTest, UnusedPrefabOverridesSurviveSaving )
{
    SW_EXPECT_LOG( "Prefab.OverrideComponentUnused" );
    SW_EXPECT_LOG( "Prefab.NestedPartOverrideUnused" );
    const test::ScopedScratchDomain domain;
    Util::write( domain, "crate.prefab.xml",
                 "<Prefab formatVersion=\"0\" name=\"Crate\"><GameObject _schemaVersion=\"0\" _name=\"Crate\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /></_listComponent></GameObject></Prefab>" );
    StringBuilder<constant::buffer::kMax1024> node;
    node.appendFormat( "<node id=\"1\" name=\"Box\" prefab=\"%#\"><PrefabOverrides><Override key=\"#00000000000000ff\"><SceneComponent _localPosition=\"9,9,9\" /></Override>"
                       "<Part path=\"#00000000000000aa\"><PrefabOverrides><Remove key=\"#00000000000000bb\" /></PrefabOverrides></Part></PrefabOverrides></node>",
                       test::ScopedScratchDomain::makeID( "crate.prefab.xml" ).str() );
    Util::write( domain, "outer.scene.xml", Util::makeScene( "Outer", { node.view() } ) );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    const SceneDocument::GameObjectNode* pBox = Util::findNode( written, "Box" );
    SW_REQUIRE_TRUE( pBox != nullptr );
    SW_EXPECT_TRUE( pBox->_prefabOverrideXML.find( "#00000000000000ff" ) != string::npos );
    SW_EXPECT_TRUE( pBox->_prefabOverrideXML.find( "#00000000000000aa" ) != string::npos );
    SW_EXPECT_TRUE( pBox->_prefabOverrideXML.find( "#00000000000000bb" ) != string::npos );
}

/**
 * @brief [SceneAssemblyTest] 실행 중에 프리팹 파일을 읽을 수 없게 된 뒤의 저장은 전체 상태와 함께 읽은 덮어쓰기를 남기고, 프리팹이 돌아오면 다시 차이로 적는다(유니티 Missing Prefab)
 * @details 변이: 전체 상태로 적을 때 읽은 덮어쓰기를 비우면 대상 없는 …ff · …aa · …bb 가 첫 저장에서 사라진다.
 */
SW_TEST_CASE( SceneAssemblyTest, UnusedOverridesSurviveSavingWithoutThePrefab )
{
    SW_EXPECT_LOG( "Prefab.OverrideComponentUnused" );
    SW_EXPECT_LOG( "Prefab.NestedPartOverrideUnused" );
    SW_EXPECT_LOG( "PrefabAsset.MissingPrefabRoot" );
    SW_EXPECT_LOG( "PrefabAsset.PrefabSourceCouldNot" );
    const test::ScopedScratchDomain domain;
    Util::write( domain, "crate.prefab.xml", Util::kCratePrefab );
    Util::write( domain, "outer.scene.xml", Util::makeScene( "Outer", { Util::makeCrateNode( "" ) } ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );

    PrefabCache& prefabs = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
    Util::write( domain, "crate.prefab.xml", "<Broken />" );
    (void)prefabs.evictDomain( test::ScopedScratchDomain::kDomain ); // 버린 수는 보지 않는다
    SceneDocument withoutPrefab{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( withoutPrefab ) );
    const SceneDocument::GameObjectNode* pFull = Util::findNode( withoutPrefab, "Box" );
    SW_REQUIRE_TRUE( pFull != nullptr );
    SW_EXPECT_TRUE( pFull->_embeddedXML.find( "_localPosition=\"5,0,0\"" ) != string::npos );
    for ( const utf8* pKept : { "#00000000000000ff", "#00000000000000aa", "#00000000000000bb" } )
    {
        SW_EXPECT_TRUE( pFull->_prefabOverrideXML.find( pKept ) != string::npos );
    }
    const AbsolutePath savedPath = domain.makeDiskPath( "saved.scene.xml" );
    SW_REQUIRE_TRUE( withoutPrefab.saveToFile( Util::makeAbsolute( savedPath.str() ) ) );

    Util::write( domain, "crate.prefab.xml", Util::kCratePrefab );
    (void)prefabs.evictDomain( test::ScopedScratchDomain::kDomain );
    SceneDocument reread{};
    SW_REQUIRE_TRUE( reread.loadFromFile( savedPath ) );
    Scene again{ "Again" };
    SW_REQUIRE_TRUE( again.instantiate( reread ) );
    SceneDocument withPrefab{};
    SW_REQUIRE_TRUE( again.serializeToDocument( withPrefab ) );
    const SceneDocument::GameObjectNode* pDelta = Util::findNode( withPrefab, "Box" );
    SW_REQUIRE_TRUE( pDelta != nullptr );
    SW_EXPECT_TRUE( pDelta->_embeddedXML.empty() );
    for ( const utf8* pKept : { "5,0,0", "#00000000000000ff", "#00000000000000aa", "#00000000000000bb" } )
    {
        SW_EXPECT_TRUE( pDelta->_prefabOverrideXML.find( pKept ) != string::npos );
    }
}

/**
 * @brief [SceneAssemblyTest] 레이어를 껐다 켠 프리팹 인스턴스의 저장에도 대상 없는 부품 덮어쓰기가 남는다
 * @details 변이: 떠 둔 노드에 읽은 `<Part>` 를 싣지 않으면 다시 켠 뒤의 저장에서 …aa · …bb 가 사라진다.
 */
SW_TEST_CASE( SceneAssemblyTest, UnusedPartOverridesSurviveLayerToggle )
{
    SW_EXPECT_LOG( "Prefab.OverrideComponentUnused" );
    SW_EXPECT_LOG( "Prefab.NestedPartOverrideUnused" );
    const test::ScopedScratchDomain domain;
    Util::write( domain, "crate.prefab.xml", Util::kCratePrefab );
    Util::write( domain, "outer.scene.xml",
                 Util::makeScene( "Outer", { Util::makeCrateNode( "layers=\"Winter\"" ) }, "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();
    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", false ) );
    layers.update( GameSeconds{ 0.0f } );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", true ) );
    layers.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( objects.findGameObjectByName( hashed_string( "Box" ) ) != nullptr );

    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    const SceneDocument::GameObjectNode* pBox = Util::findNode( written, "Box" );
    SW_REQUIRE_TRUE( pBox != nullptr );
    for ( const utf8* pKept : { "5,0,0", "#00000000000000ff", "#00000000000000aa", "#00000000000000bb" } )
    {
        SW_EXPECT_TRUE( pBox->_prefabOverrideXML.find( pKept ) != string::npos );
    }
}

/**
 * @brief [SceneAssemblyTest] 씬 인스턴스의 대상 없는 덮어쓰기(사라진 컴포넌트 · 내부 씬 오브젝트)도 저장에 남고, 레이어를 껐다 켠 뒤의 저장도 인스턴스를 풀지 않는다
 * @details 변이: 떠 둔 씬 오브젝트에 조립 기록을 싣지 않으면 다시 켠 뒤의 저장에서 `scene` 과 `<Part>` 가 사라진다.
 */
SW_TEST_CASE( SceneAssemblyTest, InstanceOverridesSurviveSavingAndLayerToggle )
{
    SW_EXPECT_LOG( "SceneDocument.InstancePartUnused" );
    const test::ScopedScratchDomain domain;
    Util::write( domain, "inner.scene.xml", Util::makeInnerScene() );
    string attribute = Util::instanceAttribute( "inner.scene.xml" );
    attribute.append( " layers=\"Winter\"" );
    Util::write( domain, "outer.scene.xml",
                 Util::makeScene( "Outer", { Util::makeGameObject( "1", "House", "0,0,0", attribute.c_str(),
                                                                   "<PrefabOverrides><Part path=\"1\"><PrefabOverrides><Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"7,7,7\" /></Override>"
                                                                   "<Remove key=\"#00000000000000ee\" /></PrefabOverrides></Part>"
                                                                   "<Part path=\"77\"><PrefabOverrides><Remove key=\"#00000000000000dd\" /></PrefabOverrides></Part></PrefabOverrides>" ) },
                                  "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();

    const auto expectKept = [&scene]()
    {
        SceneDocument written{};
        SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, written._listGameObjectNode.size() ); // 멤버는 씬 오브젝트로 적지 않는다
        const SceneDocument::GameObjectNode& house = written._listGameObjectNode.front();
        SW_EXPECT_FALSE( house._sceneInstance.empty() );
        for ( const utf8* pKept : { "7,7,7", "#00000000000000ee", "#00000000000000dd" } )
        {
            SW_EXPECT_TRUE( house._prefabOverrideXML.find( pKept ) != string::npos );
        }
    };
    expectKept();

    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", false ) );
    layers.update( GameSeconds{ 0.0f } );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", true ) );
    layers.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( objects.findGameObjectByName( hashed_string( "House/Box" ) ) != nullptr );
    expectKept();
}

/**
 * @brief [SceneAssemblyTest] 씬 인스턴스 멤버의 프리팹 부품은 내부 씬이 세운 부품과 견준다 — 내부 씬의 값은 바깥에 적지 않고, 되돌린 값은 되살아나지 않는다
 * @details 변이: 프리팹 원형과 견주면 내부 씬의 `3,3,3` 이 바깥에 박히고, 차이가 없어진 부품에 읽은 `7,7,7` 을 통째로 다시 붙이면 되돌린 값이 살아난다.
 */
SW_TEST_CASE( SceneAssemblyTest, InstanceMemberPartsAreComparedWithTheInnerScene )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "wheel.prefab.xml",
                 "<Prefab formatVersion=\"0\" name=\"Wheel\"><GameObject _schemaVersion=\"0\" _name=\"Wheel\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /></_listComponent></GameObject></Prefab>" );
    StringBuilder<constant::buffer::kMax1024> cart;
    cart.appendFormat( "<Prefab formatVersion=\"0\" name=\"Cart\"><GameObject _schemaVersion=\"0\" _name=\"Cart\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /></_listComponent></GameObject>"
                       "<PrefabInstance name=\"Wheel\" prefab=\"%#\" localID=\"#0000000000000001\" /></Prefab>",
                       test::ScopedScratchDomain::makeID( "wheel.prefab.xml" ).str() );
    Util::write( domain, "cart.prefab.xml", cart.toString() );
    StringBuilder<constant::buffer::kMax1024> innerNode;
    innerNode.appendFormat( "<node id=\"1\" name=\"Cart\" prefab=\"%#\"><PrefabOverrides><Part path=\"#0000000000000001\"><PrefabOverrides><Override key=\"#0000000000000001\">"
                            "<SceneComponent _localPosition=\"3,3,3\" /></Override></PrefabOverrides></Part></PrefabOverrides></node>",
                            test::ScopedScratchDomain::makeID( "cart.prefab.xml" ).str() );
    Util::write( domain, "inner.scene.xml", Util::makeScene( "Inner", { innerNode.view() } ) );
    const string attribute = Util::instanceAttribute( "inner.scene.xml" );
    Util::write( domain, "outer.scene.xml",
                 Util::makeScene( "Outer", { Util::makeGameObject( "1", "House", "0,0,0", attribute.c_str(),
                                                                   "<PrefabOverrides><Part path=\"1\"><PrefabOverrides><Part path=\"#0000000000000001\"><PrefabOverrides><Override key=\"#0000000000000001\">"
                                                                   "<SceneComponent _localPosition=\"7,7,7\" /></Override><Remove key=\"#00000000000000ee\" /></PrefabOverrides></Part></PrefabOverrides></Part>"
                                                                   "</PrefabOverrides>" ) } ) );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();
    const GameObject*  pCart   = objects.findGameObjectByName( hashed_string( "House/Cart" ) );
    SW_REQUIRE_TRUE( pCart != nullptr );
    vector<uint64> listPartID;
    objects.getSubsystem<PrefabInstanceRegistrySubsystem>().collectPartTreeOf( pCart->getObjectID(), listPartID );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPartID.size() );
    GameObject* pWheel = objects.findGameObjectByID( listPartID.front() );
    SW_REQUIRE_TRUE( pWheel != nullptr && pWheel->getPrimarySceneComponent() != nullptr );
    SW_EXPECT_NEAR( 7.0, pWheel->getPrimarySceneComponent()->getWorldPosition()._x, 1e-4 );

    const auto saveHouseOverrides = [&scene]() -> string
    {
        SceneDocument written{};
        SW_EXPECT_TRUE( scene.serializeToDocument( written ) );
        return written._listGameObjectNode.empty() ? string{} : written._listGameObjectNode.front()._prefabOverrideXML;
    };
    const string edited = saveHouseOverrides();
    SW_EXPECT_TRUE( edited.find( "7,7,7" ) != string::npos );
    SW_EXPECT_TRUE( edited.find( "#00000000000000ee" ) != string::npos );
    SW_EXPECT_TRUE( edited.find( "3,3,3" ) == string::npos );

    pWheel->getPrimarySceneComponent()->setLocalPosition( float3{ 3.0f, 3.0f, 3.0f } ); // 내부 씬의 값으로 되돌린다
    const string reverted = saveHouseOverrides();
    SW_EXPECT_TRUE( reverted.find( "7,7,7" ) == string::npos );
    SW_EXPECT_TRUE( reverted.find( "3,3,3" ) == string::npos );
    SW_EXPECT_TRUE( reverted.find( "#00000000000000ee" ) != string::npos );

    // 저장은 내부 씬과의 차이만 적으므로 로드는 안쪽 부품 덮어쓰기 위에 차례로 얹는다. 변이: 같은 경로의 것을 바꿔 끼우면 뒤의 대상 없는 항목이 `7,7,7` 을 지우고, 크기만 고친 바깥 것이 `3,3,3` 을 지운다.
    const auto expectWheel = [&domain, &attribute]( const utf8* pFile, const utf8* pOverrides, float32 expectedPosition, float32 expectedScale )
    {
        Util::write( domain, pFile, Util::makeScene( "Again", { Util::makeGameObject( "1", "House", "0,0,0", attribute.c_str(), pOverrides ) } ) );
        SceneDocument againDoc{};
        SW_REQUIRE_TRUE( againDoc.loadFromFile( domain.makeDiskPath( pFile ) ) );
        Scene again{ "Again" };
        SW_REQUIRE_TRUE( again.instantiate( againDoc ) );
        GameObjectManager& againObjects = *again.getObjectManager();
        const GameObject*  pAgainCart   = againObjects.findGameObjectByName( hashed_string( "House/Cart" ) );
        SW_REQUIRE_TRUE( pAgainCart != nullptr );
        vector<uint64> listAgainPartID;
        againObjects.getSubsystem<PrefabInstanceRegistrySubsystem>().collectPartTreeOf( pAgainCart->getObjectID(), listAgainPartID );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listAgainPartID.size() );
        const GameObject* pAgainWheel = againObjects.findGameObjectByID( listAgainPartID.front() );
        SW_REQUIRE_TRUE( pAgainWheel != nullptr && pAgainWheel->getPrimarySceneComponent() != nullptr );
        SW_EXPECT_NEAR( expectedPosition, pAgainWheel->getPrimarySceneComponent()->getLocalPosition()._x, 1e-4f );
        SW_EXPECT_NEAR( expectedScale, pAgainWheel->getPrimarySceneComponent()->getLocalScale()._x, 1e-4f );
    };
    expectWheel( "saved.scene.xml", edited.c_str(), 7.0f, 1.0f );
    expectWheel( "scaled.scene.xml",
                 "<PrefabOverrides><Part path=\"1\"><PrefabOverrides><Part path=\"#0000000000000001\"><PrefabOverrides><Override key=\"#0000000000000001\">"
                 "<SceneComponent _localScale=\"2,2,2\" /></Override></PrefabOverrides></Part></PrefabOverrides></Part></PrefabOverrides>",
                 3.0f, 2.0f );
}

/** @brief [SceneAssemblyTest] 씬이 자기를 포함하면 오류다(곧바로든 다른 씬을 거치든) */
SW_TEST_CASE( SceneAssemblyTest, SelfInclusionIsAnError )
{
    const test::ScopedScratchDomain domain;
    const string                    attributeA = Util::instanceAttribute( "a.scene.xml" );
    const string                    attributeB = Util::instanceAttribute( "b.scene.xml" );
    Util::write( domain, "a.scene.xml", Util::makeScene( "A", { Util::makeGameObject( "1", "ToB", "0,0,0", attributeB.c_str() ) } ) );
    Util::write( domain, "b.scene.xml", Util::makeScene( "B", { Util::makeGameObject( "1", "ToA", "0,0,0", attributeA.c_str() ) } ) );
    SW_EXPECT_LOG( "SceneDocument.InstanceCycle" );
    SW_EXPECT_LOG( "SceneDocument.InstanceNotLoaded" );
    SceneDocument doc{};
    SW_EXPECT_TRUE( doc.load( test::ScopedScratchDomain::makeID( "a.scene.xml" ), SerializeFormat::XML ) == false );
}

/** @brief [SceneAssemblyTest] 앵커에 상태가 없으면(자리가 없으면) 오류다 */
SW_TEST_CASE( SceneAssemblyTest, AnchorWithoutStateIsAnError )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "inner.scene.xml", Util::makeInnerScene() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<node id=\"1\" name=\"Bare\" %# />", Util::instanceAttribute( "inner.scene.xml" ) );
    Util::write( domain, "outer.scene.xml", Util::makeScene( "Outer", { text.view() } ) );
    SW_EXPECT_LOG( "SceneDocument.InstanceAnchorShape" );
    SceneDocument doc{};
    SW_EXPECT_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) == false );
}

/** @brief [SceneAssemblyTest] 씬 상속: 부모 위에 차이를 얹고, 저장은 차이로 남으며 다시 읽으면 같다 */
SW_TEST_CASE( SceneAssemblyTest, BaseSceneMergesAndSavesAsDelta )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "base.scene.xml", Util::makeScene( "Base", { Util::makeGameObject( "1", "Keep", "1,0,0" ), Util::makeGameObject( "2", "Gone", "2,0,0" ), Util::makeGameObject( "3", "Move", "3,0,0" ) } ) );
    StringBuilder<constant::buffer::kMax2048> childScene;
    childScene.appendFormat( "<Scene _base=\"%#\" name=\"Child\"><gameObjects><node id=\"2\" _op=\"Remove\" />%#%#</gameObjects></Scene>", test::ScopedScratchDomain::makeID( "base.scene.xml" ).str(),
                             Util::makeGameObject( "3", "Move", "9,0,0" ), Util::makeGameObject( "4", "New", "4,0,0" ) );
    Util::write( domain, "child.scene.xml", childScene.toString() );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.load( test::ScopedScratchDomain::makeID( "child.scene.xml" ), SerializeFormat::XML ) );
    SW_EXPECT_EQUAL( string( "Child" ), doc._name );
    SW_EXPECT_EQUAL( test::ScopedScratchDomain::makeID( "base.scene.xml" ).str(), doc._baseScenePath );
    SW_EXPECT_TRUE( Util::findNode( doc, "Keep" ) != nullptr );
    SW_EXPECT_TRUE( Util::findNode( doc, "Gone" ) == nullptr );
    SW_EXPECT_TRUE( Util::findNode( doc, "New" ) != nullptr );

    Scene scene{ "Child" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    SW_EXPECT_EQUAL( doc._baseScenePath, written._baseScenePath );

    SceneDocument parentSource{};
    SW_REQUIRE_TRUE( parentSource.load( test::ScopedScratchDomain::makeID( "base.scene.xml" ), SerializeFormat::XML ) );
    Scene parentScene{ "Base" };
    SW_REQUIRE_TRUE( parentScene.instantiate( parentSource ) );
    SceneDocument parent{};
    SW_REQUIRE_TRUE( parentScene.serializeToDocument( parent ) );
    const AbsolutePath savedPath = domain.makeDiskPath( "saved.scene.xml" );
    SW_REQUIRE_TRUE( written.saveDelta( Util::makeAbsolute( savedPath.str() ), parent ) );

    string savedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( savedPath, savedText ).has_value() );
    SW_EXPECT_TRUE( savedText.find( "_base=" ) != string::npos );
    SW_EXPECT_TRUE( savedText.find( "name=\"Keep\"" ) == string::npos ); // 부모와 같은 씬 오브젝트는 적지 않는다

    SceneDocument reread{};
    SW_REQUIRE_TRUE( reread.loadFromFile( savedPath ) );
    SW_EXPECT_TRUE( Util::findNode( reread, "Keep" ) != nullptr );
    SW_EXPECT_TRUE( Util::findNode( reread, "Gone" ) == nullptr );
    SW_EXPECT_TRUE( Util::findNode( reread, "New" ) != nullptr );
}

/** @brief [SceneAssemblyTest] 씬 상속: 자식은 물려받은 씬 오브젝트에 덮어쓰기(`<PrefabOverrides>`)만 적어 값을 바꾼다(허브가 서부 평원을 물려받는 꼴) */
SW_TEST_CASE( SceneAssemblyTest, BaseGameObjectTakesOverridesOnly )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "base.scene.xml", Util::makeScene( "Base", { Util::makeGameObject( "3", "Move", "3,0,0" ) } ) );
    StringBuilder<constant::buffer::kMax1024> childScene;
    childScene.appendFormat( "<Scene _base=\"%#\" name=\"Child\"><gameObjects><node id=\"3\" name=\"Move\"><PrefabOverrides><Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"9,0,0\" /></Override></PrefabOverrides></node></gameObjects></Scene>",
                             test::ScopedScratchDomain::makeID( "base.scene.xml" ).str() );
    Util::write( domain, "child.scene.xml", childScene.toString() );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.load( test::ScopedScratchDomain::makeID( "child.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Child" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    const GameObject* const pMove = scene.getObjectManager()->findGameObjectByName( hashed_string( "Move" ) );
    SW_REQUIRE_TRUE( pMove != nullptr && pMove->getPrimarySceneComponent() != nullptr );
    SW_EXPECT_NEAR( 9.0, pMove->getPrimarySceneComponent()->getWorldPosition()._x, 1e-4 );
}

/**
 * @brief [SceneAssemblyTest] 씬 상속의 저장은 물려받은 씬 오브젝트를 덮어쓴 것으로만 적는다 — 대상 없는 항목이 남고, 부모 파일의 덮어쓰기가 저장한 값 위에 다시 얹히지 않는다
 * @details 변이: 자식을 전체 상태로 적으면 …ee 가 사라지고, 다시 읽을 때 중간 씬의 `5,0,0` 이 저장한 값을 덮는다.
 */
SW_TEST_CASE( SceneAssemblyTest, InheritedGameObjectSavesAsOverrides )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "base.scene.xml", Util::makeScene( "Base", { Util::makeGameObject( "3", "Move", "3,0,0" ) } ) );
    Util::write( domain, "middle.scene.xml", Util::makeDerivedScene( "base.scene.xml", "<Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"5,0,0\" /></Override>" ) );
    Util::write( domain, "child.scene.xml",
                 Util::makeDerivedScene( "middle.scene.xml", "<Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"9,0,0\" /></Override><Remove key=\"#00000000000000ee\" />" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.load( test::ScopedScratchDomain::makeID( "child.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Child" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    const GameObject* pMove = scene.getObjectManager()->findGameObjectByName( hashed_string( "Move" ) );
    SW_REQUIRE_TRUE( pMove != nullptr && pMove->getPrimarySceneComponent() != nullptr );

    const string untouched = Util::saveInherited( domain, scene, "untouched.scene.xml" );
    SW_EXPECT_TRUE( untouched.find( "<GameObject" ) == string::npos ); // 전체 상태로 적으면 부모를 고쳐도 퍼지지 않는다
    SW_EXPECT_TRUE( untouched.find( "9,0,0" ) != string::npos );
    SW_EXPECT_TRUE( untouched.find( "#00000000000000ee" ) != string::npos );
    Util::expectMoveAt( domain, "untouched.scene.xml", 9.0f );

    pMove->getPrimarySceneComponent()->setLocalPosition( float3{ 7.0f, 0.0f, 0.0f } );
    const string edited = Util::saveInherited( domain, scene, "edited.scene.xml" );
    SW_EXPECT_TRUE( edited.find( "<GameObject" ) == string::npos );
    SW_EXPECT_TRUE( edited.find( "#00000000000000ee" ) != string::npos );
    Util::expectMoveAt( domain, "edited.scene.xml", 7.0f );
}

/** @brief [SceneAssemblyTest] 씬 상속: 중간 씬이 덮어쓴 값을 맨 아래 바탕의 값으로 되돌려도 저장에 남는다 — 적을 차이가 없으면 물려받은 덮어쓰기를 비운다고 적는다 */
SW_TEST_CASE( SceneAssemblyTest, InheritedOverrideCanBeRevertedToTheFoundation )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "base.scene.xml", Util::makeScene( "Base", { Util::makeGameObject( "3", "Move", "3,0,0" ) } ) );
    Util::write( domain, "middle.scene.xml", Util::makeDerivedScene( "base.scene.xml", "<Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"5,0,0\" /></Override>" ) );
    Util::write( domain, "child.scene.xml", Util::makeDerivedScene( "middle.scene.xml", "<Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"9,0,0\" /></Override>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.load( test::ScopedScratchDomain::makeID( "child.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Child" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    const GameObject* pMove = scene.getObjectManager()->findGameObjectByName( hashed_string( "Move" ) );
    SW_REQUIRE_TRUE( pMove != nullptr && pMove->getPrimarySceneComponent() != nullptr );
    pMove->getPrimarySceneComponent()->setLocalPosition( float3{ 3.0f, 0.0f, 0.0f } );
    (void)Util::saveInherited( domain, scene, "reverted.scene.xml" ); // 글이 아니라 다시 읽은 값을 본다
    Util::expectMoveAt( domain, "reverted.scene.xml", 3.0f );

    pMove->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } ); // 부모와 같으면 적을 것이 없다
    const string same = Util::saveInherited( domain, scene, "same.scene.xml" );
    SW_EXPECT_TRUE( same.find( "<PrefabOverrides" ) == string::npos );
    Util::expectMoveAt( domain, "same.scene.xml", 5.0f );
}

/**
 * @brief [SceneAssemblyTest] 씬 상속: 끈 레이어라 짓지 않은 물려받은 씬 오브젝트의 덮어쓰기도 저장에 남는다
 * @details 변이: 문서 쓰기가 상태 위의 차이(`_listInstanceOverrideXML`)를 적지 않으면 레이어를 끈 채 저장한 파일에서 `9,0,0` 이 사라진다.
 */
SW_TEST_CASE( SceneAssemblyTest, InheritedOverrideOfAnInactiveLayerSurvivesSaving )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "base.scene.xml",
                 Util::makeScene( "Base", { Util::makeGameObject( "3", "Move", "3,0,0", "layers=\"Winter\"" ) }, "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"false\" /></_listDataLayer>" ) );
    Util::write( domain, "child.scene.xml", Util::makeDerivedScene( "base.scene.xml", "<Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"9,0,0\" /></Override>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.load( test::ScopedScratchDomain::makeID( "child.scene.xml" ), SerializeFormat::XML ) );
    Scene scene{ "Child" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    SW_REQUIRE_TRUE( scene.getObjectManager()->findGameObjectByName( hashed_string( "Move" ) ) == nullptr );
    const string saved = Util::saveInherited( domain, scene, "saved.scene.xml" );
    SW_EXPECT_TRUE( saved.find( "9,0,0" ) != string::npos );
    SW_EXPECT_TRUE( saved.find( "<GameObject" ) == string::npos );
}

/** @brief [SceneAssemblyTest] 끈 레이어의 씬 오브젝트는 오르지 않고 저장에 그대로 남으며, 켜면 오르고 끄면 내린다 */
SW_TEST_CASE( SceneAssemblyTest, DataLayerLoadsOnlyWhenActive )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "layer.scene.xml",
                 Util::makeScene( "Layered", { Util::makeGameObject( "1", "Always", "0,0,0" ), Util::makeGameObject( "2", "Snow", "1,0,0", "layers=\"Winter\"" ), Util::makeGameObject( "3", "NightSnow", "2,0,0", "layers=\"Winter,Night\"" ) },
                                  "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"false\" /><SceneDataLayerDef _name=\"Night\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "layer.scene.xml" ) ) );

    Scene scene{ "Layered" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "Always" ) ) != nullptr );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "Snow" ) ) == nullptr );

    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, written._listGameObjectNode.size() ); // 끈 레이어의 씬 오브젝트를 잃지 않는다

    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", true ) );
    layers.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "Snow" ) ) != nullptr );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "NightSnow" ) ) != nullptr ); // 둘 다 켜졌다

    SW_REQUIRE_TRUE( layers.setLayerActive( "Night", false ) );
    layers.update( GameSeconds{ 0.0f } );
    const GameObject* pNightSnow = objects.findGameObjectByName( hashed_string( "NightSnow" ) );
    SW_EXPECT_TRUE( pNightSnow == nullptr || pNightSnow->isPendingDestroy() );
    const GameObject* pSnow = objects.findGameObjectByName( hashed_string( "Snow" ) );
    SW_EXPECT_TRUE( pSnow != nullptr && pSnow->isPendingDestroy() == false ); // Winter 는 켜져 있다
}

/** @brief [SceneAssemblyTest] 다음 씬을 올린 뒤 앞 씬을 내려도 다음 씬의 켜진 레이어 태그가 남는다 — 씬마다 제 몫만 거둔다 */
SW_TEST_CASE( SceneAssemblyTest, UnloadedSceneKeepsTheNextScenesLayerTags )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "tagged.scene.xml",
                 Util::makeScene( "Tagged", { Util::makeGameObject( "1", "Always", "0,0,0" ) }, "<_listDataLayer><SceneDataLayerDef _name=\"TagWinter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "tagged.scene.xml" ) ) );
    const AssetTags& tags = engine::EngineScopeUtil::getSubsystem<AssetTags>();

    unique_ptr<Scene> previous = make_unique<Scene>( "Previous" );
    SW_REQUIRE_TRUE( previous->instantiate( doc ) );
    unique_ptr<Scene> next = make_unique<Scene>( "Next" ); // 비동기 로드 순서 — 다음 씬이 다 선 뒤 앞 씬이 내려간다
    SW_REQUIRE_TRUE( next->instantiate( doc ) );
    previous.reset();
    SW_EXPECT_TRUE( tags.capture().contains( "layer.TagWinter" ) );
    next.reset();
    SW_EXPECT_FALSE( tags.capture().contains( "layer.TagWinter" ) );
}

/** @brief [SceneAssemblyTest] 선언하지 않은 레이어는 오류다 — 씬 오브젝트에 적어도, 켜려 해도 */
SW_TEST_CASE( SceneAssemblyTest, UndeclaredLayerIsAnError )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "bad.scene.xml", Util::makeScene( "Bad", { Util::makeGameObject( "1", "Snow", "0,0,0", "layers=\"Winter\"" ) } ) );
    SW_EXPECT_LOG( "SceneDocument.DataLayerNotDeclared" );
    SceneDocument doc{};
    SW_EXPECT_TRUE( doc.loadFromFile( domain.makeDiskPath( "bad.scene.xml" ) ) == false );

    Util::write( domain, "good.scene.xml", Util::makeScene( "Good", { Util::makeGameObject( "1", "Plain", "0,0,0" ) } ) );
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "good.scene.xml" ) ) );
    Scene scene{ "Good" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    SW_EXPECT_LOG( "SceneDataLayers.LayerNotDeclared" );
    SW_EXPECT_TRUE( scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().setLayerActive( "Winter", true ) == false );
}

/** @brief [SceneAssemblyTest] 조립 칸이 쿠킹본을 왕복한다(저작 칸은 비우고 펼친 결과만 싣는다) */
SW_TEST_CASE( SceneAssemblyTest, BinaryKeepsExpandedResult )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "inner.scene.xml", Util::makeInnerScene() );
    StringBuilder<constant::buffer::kMax512> attributeBuilder;
    attributeBuilder.appendFormat( "%# layers=\"Winter\"", Util::instanceAttribute( "inner.scene.xml" ) );
    const string attribute( attributeBuilder.view() );
    Util::write( domain, "outer.scene.xml", Util::makeScene( "Outer", { Util::makeGameObject( "1", "House", "0,0,0", attribute.c_str() ) }, "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    doc.stripAuthoringInstanceData();
    SW_REQUIRE_TRUE( doc.save( Util::makeAbsolute( domain.makeDiskPath( "outer.scene.bin" ).str() ), SerializeFormat::Binary ) );

    SceneDocument cooked{};
    SW_REQUIRE_TRUE( cooked.load( test::ScopedScratchDomain::makeID( "outer.scene.bin" ), SerializeFormat::Binary ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, cooked._listGameObjectNode.size() );
    const SceneDocument::GameObjectNode* pLid = Util::findNode( cooked, "House/Lid" );
    SW_REQUIRE_TRUE( pLid != nullptr );
    SW_EXPECT_EQUAL( uint64{ 1 }, pLid->_instanceAnchorFileID );
    SW_EXPECT_NOT_EQUAL( uint64{ 0 }, pLid->_idScope );
    SW_EXPECT_EQUAL( size_t{ 1 }, pLid->_listDataLayer.size() ); // 앵커의 레이어를 물려받았다
    SW_EXPECT_TRUE( pLid->_instancePartPath.empty() );

    Scene scene{ "Cooked" };
    SW_REQUIRE_TRUE( scene.instantiate( cooked ) );
    GameObject* pHouseLid = scene.getObjectManager()->findGameObjectByName( hashed_string( "House/Lid" ) );
    SW_REQUIRE_TRUE( pHouseLid != nullptr );
    SW_EXPECT_TRUE( pHouseLid->getParent() == scene.getObjectManager()->findGameObjectByName( hashed_string( "House/Box" ) ) );
}

/** @brief [SceneAssemblyTest] 에셋 리다이렉트를 조립 기록에 반영한다 — 씬 상속의 부모 · 씬 인스턴스 앵커의 씬 · 씬 오브젝트의 프리팹이 새 id 로, 맵에 없는 경로는 그대로다(감사 P0-4) */
SW_TEST_CASE( SceneAssemblyTest, RemapAssetPathsFollowsTheMove )
{
    Scene                   scene{ "RemapProbe" };
    Scene::AssemblySnapshot snapshot = scene.captureAssembly();
    snapshot._assembly._baseScenePath = "scratch/remap/base.scene.xml";
    snapshot._assembly._mapSceneInstance.insert_or_assign( uint64{ 7 }, Scene::SceneInstanceAnchor{ "scratch/remap/inner.scene.xml" } );
    snapshot._assembly._mapSceneInstance.insert_or_assign( uint64{ 8 }, Scene::SceneInstanceAnchor{ "scratch/remap/kept.scene.xml" } );
    scene.restoreAssembly( std::move( snapshot ) );
    scene.setGameObjectPrefabPath( 9, "scratch/remap/crate.prefab.xml", 77 );

    unordered_map<string, string> mapOldToNew;
    mapOldToNew.insert_or_assign( string( "scratch/remap/base.scene.xml" ), string( "scratch/moved/base.scene.xml" ) );
    mapOldToNew.insert_or_assign( string( "scratch/remap/inner.scene.xml" ), string( "scratch/moved/inner.scene.xml" ) );
    mapOldToNew.insert_or_assign( string( "scratch/remap/crate.prefab.xml" ), string( "scratch/moved/crate.prefab.xml" ) );
    SW_EXPECT_EQUAL( 3u, scene.remapAssetPaths( mapOldToNew ) );
    SW_EXPECT_EQUAL( string( "scratch/moved/base.scene.xml" ), scene.getBaseScenePath() );
    SW_EXPECT_TRUE( scene.getSceneInstancePath( 7 ) == "scratch/moved/inner.scene.xml" );
    SW_EXPECT_TRUE( scene.getSceneInstancePath( 8 ) == "scratch/remap/kept.scene.xml" );
    SW_EXPECT_TRUE( scene.getGameObjectPrefabPath( 9 ) == "scratch/moved/crate.prefab.xml" );
    SW_REQUIRE_NOT_NULL( scene.findGameObjectPrefab( 9 ) );
    SW_EXPECT_EQUAL( uint64{ 77 }, scene.findGameObjectPrefab( 9 )->_sourceHash ); // 파일을 옮겼을 뿐 내용은 그대로다
}

/**
 * @brief [SceneAssemblyTest] 레이어를 껐다 켜면 묶음 오브젝트는 끌 때의 상태(자리 · 런타임 칸)로 다시 선다 — 스트리밍 셀과 같이 내릴 때 떠 둔다. 저장은 문서 그대로다
 */
SW_TEST_CASE( SceneAssemblyTest, DataLayerKeepsStateWhenTurnedOffAndOn )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "layerstate.scene.xml",
                 Util::makeScene( "LayerState", { Util::makeGameObject( "1", "Always", "0,0,0" ), Util::makeGameObject( "2", "Snow", "1,0,0", "layers=\"Winter\"" ) },
                                  "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "layerstate.scene.xml" ) ) );
    Scene scene{ "LayerState" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();

    GameObject* pSnow = objects.findGameObjectByName( hashed_string( "Snow" ) );
    SW_REQUIRE_TRUE( pSnow != nullptr && pSnow->getPrimarySceneComponent() != nullptr );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( pSnow, Scene::PartType::DataLayer ) != nullptr );
    pSnow->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
    StateHashTestComponent* pState = pSnow->addComponent<StateHashTestComponent>();
    SW_REQUIRE_NOT_NULL( pState );
    pState->_steps = 2;
    // 내려간다는 알림은 뜨기 앞이다 — 여기서 고친 상태가 실린다(한쪽만 내려가는 관계를 푸는 자리).
    StateHashTestComponent* const         pUnloaded    = pState;
    const uint64                          snowID       = pState->getOwner().getObjectID();
    const Subscription                    subscription = pState->getOwner().getOrCreateEvents()._unloading.add( [pUnloaded, snowID]( const GameObjectUnloadInfo& info )
    { pUnloaded->_steps = GameObjectUnloadInfoTestAccess::contains( info, snowID ) ? 3 : 0; } );
    vector<SceneDocument::GameObjectNode> listSaved;
    SW_REQUIRE_TRUE( scene.captureCellNodes( vector<uint64>{ snowID }, listSaved ) );
    SW_EXPECT_EQUAL( 2, pState->_steps ); // 세이브에 싣는 뜨기는 알리지 않는다

    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", false ) );
    layers.update( GameSeconds{ 0.0f } );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "Snow" ) ) == nullptr );
    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    const SceneDocument::GameObjectNode* pWritten = Util::findNode( written, "Snow" );
    SW_REQUIRE_TRUE( pWritten != nullptr );
    SW_EXPECT_TRUE( pWritten->_statePurpose == SerializePurpose::Authoring ); // 끈 묶음은 문서 그대로 다시 쓴다 — 떠 둔 스냅숏을 저작 파일에 쓰지 않는다

    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", true ) );
    layers.update( GameSeconds{ 0.0f } );
    const GameObject* pBack = objects.findGameObjectByName( hashed_string( "Snow" ) );
    SW_REQUIRE_TRUE( pBack != nullptr && pBack->getPrimarySceneComponent() != nullptr );
    SW_EXPECT_EQUAL( 5.0f, pBack->getPrimarySceneComponent()->getLocalPosition()._x );
    const StateHashTestComponent* pBackState = pBack->getComponent<StateHashTestComponent>();
    SW_REQUIRE_NOT_NULL( pBackState );
    SW_EXPECT_EQUAL( 3, pBackState->_steps );
}

/**
 * @brief [SceneAssemblyTest] 떠 둔 컴포넌트 상태의 오브젝트 id 는 다시 지은 대상의 id 로 읽힌다. 다른 실행이 뜬 바이트면 대상 표에 없는 id 는 0 이다
 * @details 변이: 대상의 파일 id 를 싣지 않으면 다시 지은 대상 대신 옛 id 를 읽고, 실행 중 만든 대상(파일 id 없음)은 다른 실행에서 짝이 없다.
 */
SW_TEST_CASE( SceneAssemblyTest, CapturedStateReferencesFollowRebuiltObjects )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "stateref.scene.xml", Util::makeScene( "StateRef", { Util::makeGameObject( "1", "Holder", "0,0,0" ), Util::makeGameObject( "2", "Target", "1,0,0" ) } ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "stateref.scene.xml" ) ) );
    Scene scene{ "StateRef" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();
    GameObject* const  pHolder = objects.findGameObjectByName( hashed_string( "Holder" ) );
    GameObject* const  pTarget = objects.findGameObjectByName( hashed_string( "Target" ) );
    GameObject* const  pPlayer = objects.createGameObject( hashed_string( "Player" ) ); // 실행 중 만든 대상(묶음 밖, 파일 id 없음)
    SW_REQUIRE_TRUE( pHolder != nullptr && pTarget != nullptr && pPlayer != nullptr );
    SW_REQUIRE_NOT_NULL( pHolder->addComponent<StateHashTestComponent>() );
    objects.mergePendingAdds();
    const ComponentStateCodec codec{ "StateHashTestComponent", &StateHashTestComponent::StaticType, &Util::writeReferences, &Util::restoreReferences };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
    SW_REQUIRE_TRUE( registration.isActive() );

    const uint64 oldTargetID = pTarget->getObjectID();
    const uint64 playerID    = pPlayer->getObjectID();
    Util::s_writtenTargetID  = oldTargetID;
    Util::s_writtenOtherID   = playerID;

    vector<uint64>                         listObjectID{ pHolder->getObjectID(), oldTargetID };
    vector<SceneDocument::GameObjectNode> listNode;
    SW_REQUIRE_TRUE( scene.captureCellNodes( listObjectID, listNode ) );
    SW_EXPECT_TRUE( scene.findFileID( playerID ) != 0 ); // 가리킨 대상은 파일 id 를 받아 세이브의 파일 id 표에 실린다

    const auto rebuild = [&scene, &objects, &listObjectID, &listNode]() -> uint64
    {
        scene.unloadCell( listObjectID );
        objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
        listObjectID.clear();
        Util::s_restoredTargetID = 0;
        Util::s_restoredOtherID  = 0;
        SW_EXPECT_TRUE( scene.instantiateLayerNodes( listNode, listObjectID ) );
        const GameObject* const pBack = objects.findGameObjectByName( hashed_string( "Target" ) );
        return pBack != nullptr ? pBack->getObjectID() : 0;
    };

    const uint64 rebuiltID = rebuild();
    SW_REQUIRE_TRUE( rebuiltID != 0 && rebuiltID != oldTargetID );
    SW_EXPECT_EQUAL( rebuiltID, Util::s_restoredTargetID );
    SW_EXPECT_EQUAL( playerID, Util::s_restoredOtherID );

    // 세이브를 지난 노드도 같다. 대상이 없는 id 는 같은 실행이면 그대로고 다른 실행이면 0 이다.
    constexpr uint64 kUnknownID = 0x7fff0000u;
    Util::s_writtenTargetID     = rebuiltID;
    Util::s_writtenOtherID      = kUnknownID;
    SW_REQUIRE_TRUE( scene.captureCellNodes( listObjectID, listNode ) );
    vector<uint8> saved;
    SW_REQUIRE_TRUE( SceneDocumentTestAccess::writeSavedNodes( listNode, saved ) );
    SW_REQUIRE_TRUE( SceneDocumentTestAccess::readSavedNodes( saved.data(), saved.size(), listNode, "test" ) );
    const uint64 sameRunID = rebuild();
    SW_EXPECT_EQUAL( sameRunID, Util::s_restoredTargetID );
    SW_EXPECT_EQUAL( kUnknownID, Util::s_restoredOtherID );

    for ( SceneDocument::GameObjectNode& node : listNode )
    {
        node._stateProcessToken ^= 1u; // 다른 실행이 뜬 노드
    }
    const uint64 otherRunID = rebuild();
    SW_EXPECT_EQUAL( otherRunID, Util::s_restoredTargetID );
    SW_EXPECT_EQUAL( uint64{ 0 }, Util::s_restoredOtherID );
}

/**
 * @brief [SceneAssemblyTest] 컴포넌트 상태를 못 뜬 오브젝트는 뜨기가 false 이고,노드는 두되 상태를 잃은 것으로 표시하며, 세이브 쓰기가 그 노드를 거절한다
 * @details 변이: 못 뜬 오브젝트의 노드를 빼면 내리는 쪽이 그 오브젝트를 잃고, 표시 없이 두면 상태가 빠진 노드가 세이브 성공으로 나간다.
 */
SW_TEST_CASE( SceneAssemblyTest, UnwritableComponentStateMarksTheCapturedNodeLost )
{
    SW_EXPECT_LOG( "ComponentStateCodec.WriteFailed" );
    SW_EXPECT_LOG( "SceneDocument.SavedNodeStateLost" );
    const test::ScopedScratchDomain domain;
    Util::write( domain, "lostlive.scene.xml", Util::makeScene( "LostLive", { Util::makeGameObject( "1", "Crate", "0,0,0" ) } ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "lostlive.scene.xml" ) ) );
    Scene scene{ "LostLive" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObject* const pCrate = scene.getObjectManager()->findGameObjectByName( hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pCrate );
    SW_REQUIRE_NOT_NULL( pCrate->addComponent<StateHashTestComponent>() );
    const ComponentStateCodec codec{ "StateHashTestComponent", &StateHashTestComponent::StaticType, &Util::writeFailing, &Util::restoreNothing };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
    SW_REQUIRE_TRUE( registration.isActive() );

    vector<SceneDocument::GameObjectNode> listNode;
    SW_EXPECT_FALSE( scene.captureCellNodes( vector<uint64>{ pCrate->getObjectID() }, listNode ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listNode.size() );
    SW_EXPECT_TRUE( listNode[0]._bStateLost );
    vector<uint8> bytes;
    SW_EXPECT_FALSE( SceneDocumentTestAccess::writeSavedNodes( listNode, bytes ) );
}

/**
 * @brief [SceneAssemblyTest] 레이어를 끌 때 상태를 못 떠도 묶음은 내려가고, 그 잃은 노드를 든 묶음은 세이브에 싣는 쓰기가 거절한다
 * @details 내림을 막으면 매 갱신마다 같은 오류로 다시 시도한다. 변이: 잃은 노드를 그대로 싣으면 그 컴포넌트가 데이터의 처음 상태로 선 세이브가 성공으로 나간다.
 */
SW_TEST_CASE( SceneAssemblyTest, StateLostWhileUnloadingIsRefusedAtSave )
{
    SW_EXPECT_LOG( "ComponentStateCodec.WriteFailed" );
    SW_EXPECT_LOG( "Scene.UnloadStateNotHeld" );
    SW_EXPECT_LOG( "SceneDocument.SavedNodeStateLost" );
    const test::ScopedScratchDomain domain;
    Util::write( domain, "lostheld.scene.xml",
                 Util::makeScene( "LostHeld", { Util::makeGameObject( "1", "Always", "0,0,0" ), Util::makeGameObject( "2", "Snow", "1,0,0", "layers=\"Winter\"" ) },
                                  "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "lostheld.scene.xml" ) ) );
    Scene scene{ "LostHeld" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();
    GameObject* const        pSnow   = objects.findGameObjectByName( hashed_string( "Snow" ) );
    SW_REQUIRE_NOT_NULL( pSnow );
    SW_REQUIRE_NOT_NULL( pSnow->addComponent<StateHashTestComponent>() );
    const ComponentStateCodec codec{ "StateHashTestComponent", &StateHashTestComponent::StaticType, &Util::writeFailing, &Util::restoreNothing };
    const Subscription        registration = NamedEntryRegistry<ComponentStateCodec>::subscribeEntry(&codec );
    SW_REQUIRE_TRUE( registration.isActive() );

    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", false ) );
    layers.update( GameSeconds{ 0.0f } );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_TRUE( objects.findGameObjectByName( hashed_string( "Snow" ) ) == nullptr );

    SceneDataLayerSubsystem::SaveState written;
    SW_REQUIRE_TRUE( layers.captureSaveState( written ) ); // 내려간 묶음은 떠 둔 노드를 그대로 싣는다
    vector<uint8> bytes;
    SW_EXPECT_FALSE( StateIO::writeBytes( written, bytes ) );
}

/**
 * @brief [SceneAssemblyTest] 데이터 레이어 세이브 몫은 켜진 레이어와 묶음 상태를 싣고, 비운 매니저(복원) 위에서 묶음이 그 상태로 다시 선다 — 비워도 켜진 레이어 · 묶음은 남는다
 */
SW_TEST_CASE( SceneAssemblyTest, DataLayerSaveStateRestoresOverAClearedManager )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "layersave.scene.xml",
                 Util::makeScene( "LayerSave", { Util::makeGameObject( "1", "Always", "0,0,0" ), Util::makeGameObject( "2", "Snow", "1,0,0", "layers=\"Winter\"" ) },
                                  "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "layersave.scene.xml" ) ) );
    Scene scene{ "LayerSave" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();

    GameObject* pSnow = objects.findGameObjectByName( hashed_string( "Snow" ) );
    SW_REQUIRE_TRUE( pSnow != nullptr && pSnow->getPrimarySceneComponent() != nullptr );
    pSnow->getPrimarySceneComponent()->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );

    vector<uint8> bytes;
    SceneDataLayerSubsystem::SaveState written;
    SW_REQUIRE_TRUE( layers.captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneDataLayerSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneDataLayerSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );
    pSnow->getPrimarySceneComponent()->setLocalPosition( float3{ 9.0f, 0.0f, 0.0f } ); // 저장 뒤에 바꾼다 — 복원이 덮는다

    objects.clear( ObjectDestructionTestAccess::getKey() );
    scene.rebindRestoredFileIDs( {} );
    SW_EXPECT_TRUE( layers.isLayerActive( "Winter" ) ); // 비워도 켜진 레이어는 남는다
    layers.applySaveState( std::move( state ) );
    layers.update( GameSeconds{ 0.0f } );
    vector<GameObject*> listSnow;
    objects.collectGameObjectsByBaseName( "Snow", listSnow );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSnow.size() );
    SW_REQUIRE_TRUE( listSnow[0]->getPrimarySceneComponent() != nullptr );
    SW_EXPECT_EQUAL( 5.0f, listSnow[0]->getPrimarySceneComponent()->getLocalPosition()._x );
    SW_EXPECT_TRUE( scene.getPartMembership().findInChain( listSnow[0], Scene::PartType::DataLayer ) != nullptr );
}

/** @brief [ScenePartMembershipTest] 오브젝트는 한 묶음에만 든다 — 다시 넣으면 옮고, 조상 걷기는 가장 가까운 묶음이나 물은 종류의 묶음을 준다 */
SW_TEST_CASE( ScenePartMembershipTest, ObjectBelongsToOnePart )
{
    Scene             scene{ "Parts" };
    GameObject* const pRoot  = scene.getObjectManager()->createGameObject( hashed_string( "Root" ) );
    GameObject* const pChild = scene.getObjectManager()->createGameObject( hashed_string( "Child" ) );
    SW_REQUIRE_TRUE( pRoot != nullptr && pChild != nullptr );
    SW_REQUIRE_NOT_NULL( pRoot->addComponent<SceneComponent>() );
    SW_REQUIRE_NOT_NULL( pChild->addComponent<SceneComponent>() );
    SW_REQUIRE_TRUE( pChild->attachToParent( pRoot ) );
    const uint64 rootID  = pRoot->getObjectID();
    const uint64 childID = pChild->getObjectID();

    Scene::PartMembership membership;
    membership.set( rootID, Scene::Part{ rootID, 0, Scene::PartType::SubLevel } );
    SW_EXPECT_TRUE( membership.find( childID ) == nullptr ); // 자신만 본다
    SW_REQUIRE_NOT_NULL( membership.findInChain( pChild ) );
    SW_EXPECT_TRUE( membership.findInChain( pChild )->_type == Scene::PartType::SubLevel );

    membership.set( vector<uint64>{ childID }, Scene::Part{ rootID, 3, Scene::PartType::Cell } );
    SW_EXPECT_TRUE( membership.findInChain( pChild )->_type == Scene::PartType::Cell );
    SW_EXPECT_TRUE( membership.findInChain( pChild, Scene::PartType::SubLevel ) == membership.find( rootID ) );
    SW_EXPECT_TRUE( membership.findInChain( pChild, Scene::PartType::DataLayer ) == nullptr );

    membership.set( childID, Scene::Part{ 0, 1, Scene::PartType::DataLayer } ); // 옮긴다
    SW_EXPECT_TRUE( membership.findInChain( pChild, Scene::PartType::Cell ) == nullptr );
    const optional<Scene::Part> taken = membership.take( childID );
    SW_REQUIRE_TRUE( taken.has_value() );
    SW_EXPECT_EQUAL( 1u, taken->_index );
    SW_EXPECT_FALSE( membership.take( childID ).has_value() );
    membership.erase( vector<uint64>{ rootID, childID } );
    SW_EXPECT_TRUE( membership.findInChain( pChild ) == nullptr );
}

/** @brief [SceneFileIDTableTest] 두 방향이 함께 바뀐다 — 파일 id 를 바꾸거나 지우면 옛 파일 id 로 찾히지 않고, 같은 파일 id 를 나중에 받은 오브젝트는 앞 오브젝트를 지워도 남는다 */
SW_TEST_CASE( SceneFileIDTableTest, BothDirectionsChangeTogether )
{
    Scene::FileIDTable table;
    table.set( 10, 1 );
    table.set( 11, 2 );
    SW_EXPECT_EQUAL( uint64{ 1 }, table.findFileID( 10 ) );
    SW_EXPECT_EQUAL( uint64{ 11 }, table.findObjectID( 2 ) );

    table.set( 10, 3 ); // 다시 걸면 옛 파일 id 는 비어야 한다
    SW_EXPECT_EQUAL( uint64{ 0 }, table.findObjectID( 1 ) );
    SW_EXPECT_EQUAL( uint64{ 10 }, table.findObjectID( 3 ) );

    table.set( 12, 2 ); // 사라진 11 의 기록이 남은 채 다시 지은 오브젝트가 같은 파일 id 를 받는다
    SW_EXPECT_EQUAL( uint64{ 12 }, table.findObjectID( 2 ) );
    table.erase( 11 );
    SW_EXPECT_EQUAL( uint64{ 12 }, table.findObjectID( 2 ) );
    table.erase( 12 );
    SW_EXPECT_EQUAL( uint64{ 0 }, table.findObjectID( 2 ) );
    table.erase( 10 );
    SW_EXPECT_TRUE( table.getFileIDs().empty() );
    SW_EXPECT_EQUAL( uint64{ 0 }, table.findObjectID( 3 ) );
}

/** @brief [SceneFileIDTableTest] 지금껏 쓴 가장 큰 파일 id 는 올라가기만 하고, 넓은 id 는 걸기 앞에 알렸으면 다시 걸어도 세지 않는다 */
SW_TEST_CASE( SceneFileIDTableTest, MaxUsedIDNeverDropsAndSkipsWideIDs )
{
    constexpr uint64 kWideFileID = 0xF000000000000001ull;
    Scene::FileIDTable table;
    SW_EXPECT_EQUAL( uint64{ 0 }, table.getMaxUsedFileID() );
    table.set( 10, 5 );
    table.erase( 10 ); // 지운 오브젝트의 id 를 다시 주지 않는다
    SW_EXPECT_EQUAL( uint64{ 5 }, table.getMaxUsedFileID() );
    table.recordUsed( 3 );
    SW_EXPECT_EQUAL( uint64{ 5 }, table.getMaxUsedFileID() );
    table.recordUsed( 9 ); // 오브젝트 없이 든 씬 오브젝트(내려간 셀 · 끈 레이어)
    SW_EXPECT_EQUAL( uint64{ 9 }, table.getMaxUsedFileID() );
    table.recordWide( kWideFileID );
    table.set( 11, kWideFileID );
    table.erase( 11 );
    table.set( 12, kWideFileID ); // 세이브 복원이 다시 만든 오브젝트에 다시 건다
    table.recordUsed( kWideFileID );
    SW_EXPECT_EQUAL( uint64{ 9 }, table.getMaxUsedFileID() );

    const Scene::FileIDTable copy = table; // 되돌리기 스냅숏이 함께 든다
    table                         = Scene::FileIDTable{};
    SW_EXPECT_EQUAL( uint64{ 0 }, table.getMaxUsedFileID() );
    SW_EXPECT_EQUAL( uint64{ 9 }, copy.getMaxUsedFileID() );
}

/**
 * @brief [GameObjectDataLayerTableTest] 표를 바꾸는 모든 길이 개정 번호를 올리고, 바뀌지 않으면 올리지 않으며, 통째로 되돌려도 번호가 내려가지 않는다
 * @details 결함: 데이터 레이어 창이 프레임마다 표 전체를 세었다. 번호가 틀어지면(바뀌었는데 안 오르면) 창이 옛 개수를 보인다.
 */
SW_TEST_CASE( GameObjectDataLayerTableTest, EveryChangeRaisesTheRevision )
{
    GameObjectDataLayerTable table;
    uint64                    revision = table.getRevision();
    SW_EXPECT_TRUE( revision != 0 ); // 0 은 읽는 쪽의 "아직 세지 않음"

    table.set( 10, { "A" } );
    SW_EXPECT_TRUE( table.getRevision() > revision );
    revision = table.getRevision();
    table.set( 10, { "A", "B" } );
    SW_EXPECT_TRUE( table.getRevision() > revision );
    revision = table.getRevision();

    table.erase( 99 ); // 없는 항목은 바뀌지 않는다
    SW_EXPECT_EQUAL( revision, table.getRevision() );
    table.erase( 10 );
    SW_EXPECT_TRUE( table.getRevision() > revision );

    table.set( 11, { "A" } );
    revision = table.getRevision();
    table.set( 11, {} ); // 빈 목록은 항목을 지운다
    SW_EXPECT_TRUE( table.getRevision() > revision );
    SW_EXPECT_TRUE( table.find( 11 ) == nullptr );

    table.set( 12, { "A" } );
    const GameObjectDataLayerTable captured = table;
    revision                                = table.getRevision();
    table                                   = GameObjectDataLayerTable{}; // 비우기도 대입이다
    SW_EXPECT_TRUE( table.getRevision() > revision );
    SW_EXPECT_TRUE( table.find( 12 ) == nullptr );
    revision = table.getRevision();
    table    = captured; // 복원은 옛 번호로 돌아가지 않는다
    SW_EXPECT_TRUE( table.getRevision() > revision );
    SW_EXPECT_TRUE( table.find( 12 ) != nullptr );
}

/** @brief [GameObjectDataLayerTableTest] 씬의 레이어 편집 · 조립 되돌리기가 개정 번호를 올린다(데이터 레이어 창이 이 번호로 센 개수를 다시 쓴다) */
SW_TEST_CASE( GameObjectDataLayerTableTest, SceneEditsAndRestoreRaiseTheRevision )
{
    Scene             scene{ "Revision" };
    GameObject* const pObject = scene.getObjectManager()->createGameObject( hashed_string( "Tagged" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const auto getRevision = [&scene]() { return scene.captureAssembly()._assembly._objectDataLayerTable.getRevision(); };
    const auto hasLayerA   = [&scene, pObject]()
    {
        const vector<string>* const pListLayer = scene.findGameObjectDataLayers( pObject->getObjectID() );
        return pListLayer != nullptr && *pListLayer == vector<string>{ "A" };
    };
    uint64 revision = getRevision();

    SW_REQUIRE_TRUE( scene.setGameObjectDataLayers( pObject->getObjectID(), { "A" } ) );
    SW_EXPECT_TRUE( getRevision() > revision );
    SW_EXPECT_TRUE( hasLayerA() );

    const Scene::AssemblySnapshot snapshot = scene.captureAssembly();
    SW_REQUIRE_TRUE( scene.setGameObjectDataLayers( pObject->getObjectID(), {} ) );
    revision = getRevision();
    scene.restoreAssembly( snapshot );
    SW_EXPECT_TRUE( getRevision() > revision );
    SW_EXPECT_TRUE( hasLayerA() );
}

/** @brief [SceneAssemblyTest] 씬 인스턴스 멤버의 넓은 파일 id 는 세이브 복원이 다시 붙여도 다음 파일 id 를 끌어올리지 않는다 */
SW_TEST_CASE( SceneAssemblyTest, RestoredInstanceMembersDoNotRaiseTheNextFileID )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "inner.scene.xml", Util::makeInnerScene() );
    Util::write( domain, "outer.scene.xml", Util::makeScene( "Outer", { Util::makeGameObject( "4", "House", "0,0,0", Util::instanceAttribute( "inner.scene.xml" ).c_str() ) } ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    const SceneDocument::GameObjectNode* pLid = Util::findNode( doc, "House/Lid" );
    SW_REQUIRE_TRUE( pLid != nullptr && pLid->_instanceAnchorFileID != 0 );
    const uint64 lidFileID = pLid->_fileID;
    Scene        scene{ "Restored" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager& objects = *scene.getObjectManager();
    objects.mergePendingAdds();

    objects.clear( ObjectDestructionTestAccess::getKey() );
    GameObject* pLidObject = objects.createGameObject( hashed_string( "House/Lid" ) );
    SW_REQUIRE_NOT_NULL( pLidObject );
    objects.mergePendingAdds();
    scene.rebindRestoredFileIDs( {
        SceneDocument::StateReference{ pLidObject->getObjectID(), lidFileID }
    } );
    SW_EXPECT_EQUAL( lidFileID, scene.findFileID( pLidObject->getObjectID() ) );
    GameObject* pSpawned = objects.createGameObject( hashed_string( "Spawned" ) );
    SW_REQUIRE_NOT_NULL( pSpawned );
    objects.mergePendingAdds();
    SW_EXPECT_EQUAL( uint64{ 5 }, scene.getOrAssignFileID( pSpawned->getObjectID() ) );
}

/** @brief [ObjectStateBatchTest] 배치에 든 저장 id · 이름은 해석기에 묻지 않고, 없는 것만 묻는다 — 이미 올라 있는 오브젝트를 배치마다 기록하지 않는다 */
SW_TEST_CASE( ObjectStateBatchTest, ResolverIsAskedOnlyForWhatTheBatchLacks )
{
    Scene              scene{ "Resolver" };
    GameObjectManager& objects  = *scene.getObjectManager();
    GameObject*        pInBatch = objects.createGameObject( hashed_string( "InBatch" ) );
    GameObject*        pOutside = objects.createGameObject( hashed_string( "Outside" ) );
    uint32             askCount = 0;
    ObjectStateBatch   batch{ ObjectIDSpace::Saved };
    batch.setExternalResolver( SW_DELEGATE_LAMBDA( SavedObjectResolver, [&askCount, pOutside]( uint64 savedID, const hashed_string& savedName ) -> GameObject*
    {
        ++askCount;
        return savedID == 7 || savedName == hashed_string( "Outside" ) ? pOutside : nullptr;
    } ) );
    batch.addReferenceTarget( pInBatch, 5, hashed_string( "InBatch" ) );
    SW_EXPECT_TRUE( batch.findBySavedID( 5 ) == pInBatch );
    SW_EXPECT_TRUE( ObjectStateBatchTestAccess::findBySavedName( batch, hashed_string( "InBatch" ) ) == pInBatch );
    SW_EXPECT_EQUAL( 0u, askCount );
    SW_EXPECT_TRUE( batch.findBySavedID( 7 ) == pOutside );
    SW_EXPECT_TRUE( ObjectStateBatchTestAccess::findBySavedName( batch, hashed_string( "Outside" ) ) == pOutside );
    SW_EXPECT_TRUE( batch.findBySavedID( 8 ) == nullptr );
    SW_EXPECT_TRUE( batch.findBySavedID( 0 ) == nullptr );
    SW_EXPECT_EQUAL( 3u, askCount ); // id 0 은 "id 없음" 이라 묻지 않는다

    // 둘째가 오면 색인을 만든다 — 첫째도 그 안에 있어야 한다.
    batch.addReferenceTarget( pOutside, 7, hashed_string( "Outside" ) );
    SW_EXPECT_TRUE( batch.findBySavedID( 5 ) == pInBatch );
    SW_EXPECT_TRUE( batch.findBySavedID( 7 ) == pOutside );
    SW_EXPECT_TRUE( ObjectStateBatchTestAccess::findBySavedName( batch, hashed_string( "InBatch" ) ) == pInBatch );
    SW_EXPECT_TRUE( ObjectStateBatchTestAccess::findBySavedName( batch, hashed_string( "Outside" ) ) == pOutside );
    SW_EXPECT_EQUAL( 3u, askCount );
    batch.abandon();
}

/** @brief [SceneAssemblyTest] 디스크 입구(쿠커가 쓴다)도 에셋 id 입구처럼 조건을 푼다 — 날것으로 읽으면 개발 실행에서 빠진 씬 오브젝트가 쿠킹본에만 남는다 */
SW_TEST_CASE( SceneAssemblyTest, DiskReadResolvesConditionsLikeTheAssetRead )
{
    const test::ScopedScratchDomain domain;
    AssetTags&                      tags     = engine::EngineScopeUtil::getSubsystem<AssetTags>();
    const AssetTagSet               previous = AssetTagsTestAccess::exchange( tags, tags.capture() );
    SW_EXPECT_TRUE( tags.setAxisValue( "platform", "android" ) );
    Util::write( domain, "conditional.scene.xml",
                 Util::makeScene( "Conditional", { Util::makeGameObject( "1", "Kept", "0,0,0" ), Util::makeGameObject( "2", "DesktopOnly", "0,0,0", "", "<_when _if=\"platform.android\" _op=\"Remove\"/>" ) } ) );
    SceneDocument fromDisk{};
    SceneDocument fromID{};
    SW_EXPECT_TRUE( fromDisk.loadFromFile( domain.makeDiskPath( "conditional.scene.xml" ) ) );
    SW_EXPECT_TRUE( fromID.load( test::ScopedScratchDomain::makeID( "conditional.scene.xml" ), SerializeFormat::XML ) );
    (void)AssetTagsTestAccess::exchange( tags, previous );
    SW_EXPECT_EQUAL( size_t{ 1 }, fromID._listGameObjectNode.size() );
    SW_EXPECT_EQUAL( fromID._listGameObjectNode.size(), fromDisk._listGameObjectNode.size() );
}

/** @brief [SceneAssemblyTest] 부분 경로의 앵커가 uint64 를 넘으면 거절한다 — 감아 읽으면 18446744073709551617 이 앵커 1 이 되어 다른 인스턴스의 id 범위와 겹친다 */
SW_TEST_CASE( SceneAssemblyTest, InstancePartPathRejectsOverflowingAnchor )
{
    uint64      anchorFileID{ 0 };
    string_view relativePath;
    SW_EXPECT_TRUE( SceneDocument::splitInstancePartPath( "18446744073709551615/7", anchorFileID, relativePath ) );
    SW_EXPECT_EQUAL( ~uint64{ 0 }, anchorFileID );
    SW_EXPECT_TRUE( relativePath == "7" );
    SW_EXPECT_FALSE( SceneDocument::splitInstancePartPath( "18446744073709551617/7", anchorFileID, relativePath ) );
    SW_EXPECT_FALSE( SceneDocument::splitInstancePartPath( "123456789012345678901/7", anchorFileID, relativePath ) );
    SW_EXPECT_FALSE( SceneDocument::splitInstancePartPath( "+5/7", anchorFileID, relativePath ) );
    SW_EXPECT_FALSE( SceneDocument::splitInstancePartPath( "/7", anchorFileID, relativePath ) );
    SW_EXPECT_FALSE( SceneDocument::splitInstancePartPath( "0/7", anchorFileID, relativePath ) );
}

/** @brief [SceneAssemblyTest] 상한을 넘는 파일 id 는 읽지 않는다 — 받으면 다음 파일 id(가장 큰 id + 1)가 0 으로 감긴다. 멤버의 넓은 id 는 상한을 보지 않는다 */
SW_TEST_CASE( SceneAssemblyTest, FileIDAboveTheLimitIsRejected )
{
    SceneDocument::GameObjectNode member{};
    member._fileID               = ~uint64{ 0 };
    member._name                 = "Wide";
    member._instanceAnchorFileID = 1;
    SceneDocument::GameObjectNode local{};
    local._fileID = SceneDocument::kMaxLocalFileID;
    local._name   = "Local";

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( SceneDocumentTestAccess::writeSavedNodes( { member, local }, bytes ) );
    vector<SceneDocument::GameObjectNode> listRead;
    SW_EXPECT_TRUE( SceneDocumentTestAccess::readSavedNodes( bytes.data(), bytes.size(), listRead, "limit.save" ) );

    local._fileID = SceneDocument::kMaxLocalFileID + 1;
    SW_REQUIRE_TRUE( SceneDocumentTestAccess::writeSavedNodes( { local }, bytes ) );
    SW_EXPECT_LOG( "SceneDocument.FileIDTooLarge" );
    SW_EXPECT_FALSE( SceneDocumentTestAccess::readSavedNodes( bytes.data(), bytes.size(), listRead, "limit.save" ) );
}

/** @brief [SceneAssemblyTest] 연결을 끊은 인스턴스의 부품은 씬 오브젝트로 적히므로 참조용 파일 id 도 받는다 — 저장과 참조가 같은 판정을 쓴다 */
SW_TEST_CASE( SceneAssemblyTest, DetachedNestedPartGetsTheFileIDItIsSavedWith )
{
    Scene              scene{ "DetachedPart" };
    GameObjectManager& objects = *scene.getObjectManager();
    GameObject*        pOwner  = objects.createGameObject( hashed_string( "Owner" ) );
    GameObject*        pPart   = objects.createGameObject( hashed_string( "Part" ) );
    SW_REQUIRE_TRUE( pOwner != nullptr && pPart != nullptr );
    objects.mergePendingAdds();
    // 주인은 프리팹 씬 오브젝트도 부품도 아니다 — 다시 스폰할 인스턴스가 없다.
    objects.getSubsystem<PrefabInstanceRegistrySubsystem>().registerNestedPart( pPart->getObjectID(), pOwner->getObjectID(), "scratch/part.prefab.xml", "1", 0 );

    const uint64 partFileID = scene.getOrAssignFileID( pPart->getObjectID() );
    SW_EXPECT_NOT_EQUAL( uint64{ 0 }, partFileID );
    ObjectSavedIDMap mapSavedID;
    scene.collectSavedIDMap( mapSavedID ); // 저장이 적는 id 표
    const auto partIt = mapSavedID.find( pPart->getObjectID() );
    SW_REQUIRE_TRUE( partIt != mapSavedID.end() );
    SW_EXPECT_EQUAL( partFileID, partIt->second );
}

/** @brief [SceneAssemblyTest] 상태를 얹지 못한 씬 오브젝트는 오브젝트로 남고, 저장은 읽은 원문을 그대로 쓴다 — 빠진 칸이 파일에서 사라지지 않는다 */
SW_TEST_CASE( SceneAssemblyTest, StateThatFailsToApplyIsWrittenBackAsRead )
{
    const test::ScopedScratchDomain domain;
    const string broken = "<node id=\"2\" name=\"Broken\"><GameObject _schemaVersion=\"0\" _name=\"Broken\" _bActive=\"true\" _retiredField=\"1\"><_listComponent><SceneComponent _localID=\"1\" "
                          "_localPosition=\"3,0,0\" /></_listComponent></GameObject></node>";
    Util::write( domain, "held.scene.xml", Util::makeScene( "Held", { Util::makeGameObject( "1", "Kept", "0,0,0" ), broken } ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "held.scene.xml" ) ) );

    SW_EXPECT_LOG( "Schema.OrphansRejected" );
    SW_EXPECT_LOG( "Scene.EmbeddedStateApplyFailed" );
    Scene scene{ "Held" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    SW_EXPECT_TRUE( scene.getObjectManager()->findGameObjectByName( hashed_string( "Broken" ) ) != nullptr );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene.getUnresolvedGameObjectCount() );

    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, written._listGameObjectNode.size() );
    const SceneDocument::GameObjectNode* pBroken = Util::findNode( written, "Broken" );
    SW_REQUIRE_TRUE( pBroken != nullptr );
    SW_EXPECT_EQUAL( uint64{ 2 }, pBroken->_fileID );
    SW_EXPECT_TRUE( pBroken->_embeddedXML.find( "_retiredField" ) != string::npos );
}

/** @brief [SceneAssemblyTest] 상태를 얹지 못한 레이어 씬 오브젝트는 레이어를 껐다 켜도 저장이 읽은 원문을 쓴다 — 떠 둔 스냅숏으로 다시 선 오브젝트가 빠진 칸을 지우지 않는다 */
SW_TEST_CASE( SceneAssemblyTest, StateHeldLayerObjectKeepsItsOriginalAcrossLayerToggle )
{
    const test::ScopedScratchDomain domain;
    const string broken = "<node id=\"2\" name=\"Broken\" layers=\"Winter\"><GameObject _schemaVersion=\"0\" _name=\"Broken\" _bActive=\"true\" _retiredField=\"1\"><_listComponent><SceneComponent "
                          "_localID=\"1\" _localPosition=\"3,0,0\" /></_listComponent></GameObject></node>";
    Util::write( domain, "heldlayer.scene.xml",
                 Util::makeScene( "HeldLayer", { Util::makeGameObject( "1", "Kept", "0,0,0" ), broken },
                                  "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "heldlayer.scene.xml" ) ) );

    SW_EXPECT_LOG( "Schema.OrphansRejected" );
    SW_EXPECT_LOG( "Scene.EmbeddedStateApplyFailed" );
    Scene scene{ "HeldLayer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();
    SW_REQUIRE_TRUE( objects.findGameObjectByName( hashed_string( "Broken" ) ) != nullptr );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene.getUnresolvedGameObjectCount() );

    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", false ) );
    layers.update( GameSeconds{ 0.0f } );
    objects.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( size_t{ 0 }, scene.getUnresolvedGameObjectCount() ); // 원문은 묶음이 들고 있다 — 지운 오브젝트 몫이 씬 표에 남지 않는다

    SW_REQUIRE_TRUE( layers.setLayerActive( "Winter", true ) );
    layers.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( objects.findGameObjectByName( hashed_string( "Broken" ) ) != nullptr );
    SW_EXPECT_EQUAL( size_t{ 1 }, scene.getUnresolvedGameObjectCount() );

    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    const SceneDocument::GameObjectNode* pBroken = Util::findNode( written, "Broken" );
    SW_REQUIRE_TRUE( pBroken != nullptr );
    SW_EXPECT_EQUAL( uint64{ 2 }, pBroken->_fileID );
    SW_EXPECT_TRUE( pBroken->_embeddedXML.find( "_retiredField" ) != string::npos );
}

/**
 * @brief [SceneAssemblyTest] 상태를 얹지 못한 씬 오브젝트의 원문은 게임 세이브를 읽어 오브젝트를 다시 만들어도 남는다 — 늘 올라 있는 것과 레이어 묶음의 것 모두
 * @details 세이브는 원문을 싣지 않는다. 다시 만든 오브젝트가 같은 파일 id 를 받으면 씬이 든 원문이 그대로 붙는다(`GameStateSnapshot` 의 복원 차례를 흉내 낸다).
 */
SW_TEST_CASE( SceneAssemblyTest, StateHeldOriginalsSurviveGameSaveRestore )
{
    const test::ScopedScratchDomain domain;
    const auto makeBroken = []( const utf8* pID, const utf8* pName, const utf8* pLayers )
    {
        StringBuilder<constant::buffer::kMax1024> builder;
        builder.appendFormat( "<node id=\"%#\" name=\"%#\"%#><GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\" _retiredField=\"1\">", pID, pName, pLayers, pName );
        builder.append( "<_listComponent><SceneComponent _localID=\"1\" _localPosition=\"3,0,0\" /></_listComponent></GameObject></node>" );
        return builder.toString();
    };
    Util::write( domain, "heldsave.scene.xml",
                 Util::makeScene( "HeldSave", { makeBroken( "1", "BrokenAlways", "" ), makeBroken( "2", "BrokenLayer", " layers=\"Winter\"" ) },
                                  "<_listDataLayer><SceneDataLayerDef _name=\"Winter\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "heldsave.scene.xml" ) ) );

    SW_EXPECT_LOG( "Schema.OrphansRejected" );
    SW_EXPECT_LOG( "Scene.EmbeddedStateApplyFailed" );
    Scene scene{ "HeldSave" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&       objects = *scene.getObjectManager();
    SceneDataLayerSubsystem& layers  = objects.getSubsystem<SceneDataLayerSubsystem>();
    objects.mergePendingAdds();
    SW_REQUIRE_EQUAL( size_t{ 2 }, scene.getUnresolvedGameObjectCount() );

    vector<uint8> bytes;
    SceneDataLayerSubsystem::SaveState written;
    SW_REQUIRE_TRUE( layers.captureSaveState( written ) );
    SW_REQUIRE_TRUE( StateIO::writeBytes( written, bytes ) );
    SceneDataLayerSubsystem::SaveState state;
    SW_REQUIRE_TRUE( SceneDataLayerSubsystem::readSaveState( bytes.data(), bytes.size(), state ) );

    // 복원: 매니저를 비우고 씬 섹션의 오브젝트를 새 id 로 다시 만든 뒤 파일 id 를 다시 붙이고, 레이어 묶음은 세이브의 상태로 다시 짓는다.
    objects.clear( ObjectDestructionTestAccess::getKey() );
    GameObject* pAlways = objects.createGameObject( hashed_string( "BrokenAlways" ) );
    SW_REQUIRE_NOT_NULL( pAlways );
    objects.mergePendingAdds();
    scene.rebindRestoredFileIDs( {
        SceneDocument::StateReference{ pAlways->getObjectID(), 1 }
    } );
    layers.applySaveState( std::move( state ) );
    layers.update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( objects.findGameObjectByName( hashed_string( "BrokenLayer" ) ) != nullptr );
    SW_EXPECT_EQUAL( size_t{ 2 }, scene.getUnresolvedGameObjectCount() );

    SceneDocument savedDocument{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( savedDocument ) );
    for ( const char* pName : { "BrokenAlways", "BrokenLayer" } )
    {
        const SceneDocument::GameObjectNode* pNode = Util::findNode( savedDocument, pName );
        SW_REQUIRE_TRUE( pNode != nullptr );
        SW_EXPECT_TRUE( pNode->_embeddedXML.find( "_retiredField" ) != string::npos );
    }
}

/** @brief [SceneAssemblyTest] 에셋 리다이렉트가 짓지 않은 레이어 묶음의 씬 오브젝트도 고친다 — 저장이 그 묶음을 읽은 그대로 다시 쓴다 */
SW_TEST_CASE( SceneAssemblyTest, RemapAssetPathsReachesUnbuiltLayerNodes )
{
    SceneDocument     doc{};
    SceneDataLayerDef winter{};
    winter._name = "Winter";
    doc._sceneSettings._listDataLayer.push_back( winter );
    SceneDocument::GameObjectNode crate{};
    crate._fileID = 1;
    crate._name   = "Crate";
    crate._prefab = "scratch/remap/crate.prefab.xml";
    crate._listDataLayer.push_back( "Winter" );
    doc._listGameObjectNode.push_back( crate );

    Scene scene{ "RemapLayer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) ); // Winter 는 꺼져 있다 — 묶음은 짓지 않는다
    unordered_map<string, string> mapOldToNew;
    mapOldToNew.insert_or_assign( string( "scratch/remap/crate.prefab.xml" ), string( "scratch/moved/crate.prefab.xml" ) );
    SW_EXPECT_EQUAL( 1u, scene.remapAssetPaths( mapOldToNew ) );

    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    const SceneDocument::GameObjectNode* pCrate = Util::findNode( written, "Crate" );
    SW_REQUIRE_TRUE( pCrate != nullptr );
    SW_EXPECT_EQUAL( string( "scratch/moved/crate.prefab.xml" ), pCrate->_prefab );
}

/** @brief [SceneAssemblyTest] 선언하지 않은 레이어나 빈 레이어 집합의 씬 오브젝트는 묶음에 들지 않는다 — 켤 수 없는 묶음 · 이름 없는 묶음이 생기지 않는다(메모리 문서는 문서 읽기 검사를 거치지 않는다) */
SW_TEST_CASE( SceneAssemblyTest, UndeclaredOrEmptyLayerNodeIsRefused )
{
    SW_EXPECT_LOG( "SceneDataLayers.NodeLayerNotDeclared" );
    SceneDocument     doc{};
    SceneDataLayerDef winter{};
    winter._name = "Winter";
    doc._sceneSettings._listDataLayer.push_back( winter );
    Scene scene{ "UndeclaredLayer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );

    vector<SceneDocument::GameObjectNode> listNode( 3 );
    listNode[0]._fileID = 1;
    listNode[0]._name   = "Crate";
    listNode[0]._listDataLayer.push_back( "Winter" );
    listNode[1]._fileID = 2;
    listNode[1]._name   = "Typo";
    listNode[1]._listDataLayer.push_back( "Wintr" );
    listNode[2]._fileID = 3;
    listNode[2]._name   = "NoLayer";
    SceneDataLayerSubsystem& dataLayers = scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>();
    dataLayers.beginScene( scene, doc._sceneSettings, listNode, false );
    SW_REQUIRE_EQUAL( size_t{ 1 }, dataLayers.getGroups().size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, dataLayers.getGroups()[0]._listLayer.size() );
    SW_EXPECT_EQUAL( string( "Winter" ), dataLayers.getGroups()[0]._listLayer[0] );
    SW_EXPECT_EQUAL( size_t{ 1 }, dataLayers.getGroups()[0]._listNode.size() );
}

/** @brief [SceneAssemblyTest] 펼친 인스턴스의 레이어 선언은 바깥 씬 파일에 적지 않는다 — 적으면 내부 씬의 레이어 · 처음 상태가 바깥에 굳는다 */
SW_TEST_CASE( SceneAssemblyTest, InheritedDataLayersAreNotSavedInTheOuterScene )
{
    const test::ScopedScratchDomain domain;
    Util::write( domain, "inner.scene.xml",
                 Util::makeScene( "Inner", { Util::makeGameObject( "1", "Box", "0,1,0" ) }, "<_listDataLayer><SceneDataLayerDef _name=\"InnerOnly\" _bInitiallyActive=\"true\" /></_listDataLayer>" ) );
    Util::write( domain, "outer.scene.xml", Util::makeScene( "Outer", { Util::makeGameObject( "4", "House", "0,0,0", Util::instanceAttribute( "inner.scene.xml" ).c_str() ) } ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "outer.scene.xml" ) ) );
    SW_REQUIRE_TRUE( doc._sceneSettings.findDataLayer( "InnerOnly" ) != nullptr ); // 짓기에는 쓴다

    Scene scene{ "Outer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    SceneDocument written{};
    SW_REQUIRE_TRUE( scene.serializeToDocument( written ) );
    const AbsolutePath savedPath = domain.makeDiskPath( "saved.scene.xml" );
    SW_REQUIRE_TRUE( written.saveToFile( Util::makeAbsolute( savedPath.str() ) ) );
    string savedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( savedPath, savedText ).has_value() );
    SW_EXPECT_TRUE( savedText.find( "InnerOnly" ) == string::npos );
}

/** @brief [SceneAssemblyTest] 셀 키가 레이어 이름의 가름 글자로 겹치지 않는다 — 레이어 `A|B` 하나와 레이어 `A` · `B` 둘은 다른 셀이다 */
SW_TEST_CASE( SceneAssemblyTest, CellKeyKeepsLayerSetsApart )
{
    const test::ScopedScratchDomain domain;
    StringBuilder<constant::buffer::kMax1024> gameObjectElements;
    gameObjectElements.appendFormat( "<gameObjects>%#%#</gameObjects>", Util::makeGameObject( "1", "Joined", "1,0,1", "layers=\"A|B\"" ), Util::makeGameObject( "2", "Both", "1,0,1", "layers=\"A,B\"" ) );
    test::SceneSettingsFixture settings{};
    settings._bStreaming                   = true;
    settings._maxCellLoadsPerFrame         = 8;
    settings._addToWorldBudgetMicroseconds = 2000;
    settings._cellSize                     = 10;
    settings._loadingRadius                = 10;
    settings._extraChildren = "<_listDataLayer><SceneDataLayerDef _name=\"A|B\" /><SceneDataLayerDef _name=\"A\" /><SceneDataLayerDef _name=\"B\" /></_listDataLayer>";
    Util::write( domain, "cellkey.scene.xml", test::SceneXMLTestUtil::makeMinimal( "CellKey", gameObjectElements.view(), settings ) );
    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "cellkey.scene.xml" ) ) );
    SW_REQUIRE_TRUE( SceneCellSplitter::split( SceneEngineSubsystems::makeFromBoundEngine(), doc, "cellkey.scene.xml" ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, doc._listStreamingCell.size() );
}

SW_TEST_FILE_END()
