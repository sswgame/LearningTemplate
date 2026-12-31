// PrefabVariantTest — 프리팹 변형(`_base`): 부모 위에 차이를 얹어 읽고, 저장 · 쿠킹본 · 다시 읽기가 같은 값을 잇는다.
#include "pch.h"

#include "Core/Base/expected.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPrefabVariant )

using namespace sw;

namespace
{
    /** @struct PrefabAssetTestAccess @brief `PrefabAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PrefabAssetTestAccess
    {
        static constexpr const utf8* kFindFileFormat = "findFileFormat";

        static optional<SerializeFormat> findFileFormat( string_view path ) { return test::ReflectedMethod<optional<SerializeFormat>( string_view )>::callStatic<PrefabAsset>( kFindFileFormat, path ); }
    };

    /** @struct PrefabCacheTestAccess @brief `PrefabCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PrefabCacheTestAccess
    {
        static constexpr const utf8* kLoadFieldOrigin = "loadFieldOrigin";

        static string loadFieldOrigin( PrefabCache& self, string_view assetRelativePath, string_view componentKey, string_view fieldName ) { return test::ReflectedMethod<string( string_view, string_view, string_view )>::call( self, kLoadFieldOrigin, assetRelativePath, componentKey, fieldName ); }
    };

    struct PrefabVariantTestUtil
    {
        static string makeBase( const utf8* pPosition )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"Base\"><GameObject _schemaVersion=\"0\" _name=\"Base\" _bActive=\"true\"><_listComponent>"
                                  "<SceneComponent _componentName=\"Root\" _localID=\"1\" _bActive=\"true\" _localScale=\"2,2,2\" _localPosition=\"%#\" /></_listComponent></GameObject></Prefab>",
                                  pPosition );
            return builder.toString();
        }

        static string makeVariant( const string& baseID, string_view overrides )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( "<Prefab formatVersion=\"0\" _base=\"%#\" name=\"Child\">%#</Prefab>", baseID, overrides );
            return builder.toString();
        }

        static constexpr const utf8* kMoveRoot = "<PrefabOverrides><Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"9,9,9\" /></Override></PrefabOverrides>";

        /** @brief 부모 `base.prefab.xml` 과 자식 `child.prefab.xml` 을 씁니다. */
        static void writePair( const test::ScopedScratchDomain& domain, const utf8* pOverrides = kMoveRoot )
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.prefab.xml" ), makeBase( "1,2,3" ) ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "child.prefab.xml" ), makeVariant( test::ScopedScratchDomain::makeID( "base.prefab.xml" ).str(), pOverrides ) ).has_value() );
        }

        /** @brief 칸 하나를 상태 글에서 읽습니다. */
        static string readRootField( const PrefabAsset& asset, const utf8* pField )
        {
            XMLDocument doc;
            SW_EXPECT_TRUE( doc.parse( asset.getStateData() ) );
            return string{ doc.getRoot().findChild( "_listComponent" ).findChild().getAttributeText( pField ) };
        }

        static AbsolutePath makeAbsolute( const string& diskPath )
        {
            const optional<AbsolutePath> absPath = AbsolutePath::tryMake( diskPath );
            SW_EXPECT_TRUE( absPath.has_value() );
            return *absPath;
        }
    };
    using Util = PrefabVariantTestUtil;
} // namespace

/** @brief [PrefabVariantTest] 변형을 읽으면 상태는 부모 위에 차이를 얹은 값이고, 이름은 변형의 것이다 */
SW_TEST_CASE( PrefabVariantTest, VariantReadsAsMergedState )
{
    const test::ScopedScratchDomain domain;
    Util::writePair( domain );
    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.load( test::ScopedScratchDomain::makeID( "child.prefab.xml" ), SerializeFormat::XML ) );
    SW_EXPECT_EQUAL( string( "Child" ), asset.getName() );
    SW_EXPECT_EQUAL( test::ScopedScratchDomain::makeID( "base.prefab.xml" ).str(), asset.getBasePath() );
    SW_EXPECT_EQUAL( string( "9,9,9" ), Util::readRootField( asset, "_localPosition" ) );
    SW_EXPECT_EQUAL( string( "2,2,2" ), Util::readRootField( asset, "_localScale" ) ); // 적지 않은 칸은 부모 것
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( asset.getStateData() ) );
    SW_EXPECT_EQUAL( string( "Child" ), string( doc.getRoot().getAttributeText( "_name" ) ) );
}

/** @brief [PrefabVariantTest] 쿠킹본은 원본을 합쳐 읽은 것과 같은 상태이고 부모를 가리키지 않는다 */
SW_TEST_CASE( PrefabVariantTest, CookedBinaryMatchesTheMergedSource )
{
    const test::ScopedScratchDomain domain;
    Util::writePair( domain );
    PrefabAsset source;
    SW_REQUIRE_TRUE( source.loadFromFile( domain.makeDiskPath( "child.prefab.xml" ) ) );
    SW_REQUIRE_TRUE( source.save( Util::makeAbsolute( domain.makeDiskPath( "child.prefab.bin" ).str() ), SerializeFormat::Binary ) );
    PrefabAsset cooked;
    SW_REQUIRE_TRUE( cooked.load( test::ScopedScratchDomain::makeID( "child.prefab.bin" ), SerializeFormat::Binary ) );
    SW_EXPECT_EQUAL( source.getName(), cooked.getName() );
    SW_EXPECT_TRUE( cooked.getBasePath().empty() );
    SW_EXPECT_EQUAL( Util::readRootField( source, "_localPosition" ), Util::readRootField( cooked, "_localPosition" ) );
    SW_EXPECT_EQUAL( Util::readRootField( source, "_localScale" ), Util::readRootField( cooked, "_localScale" ) );
}

/** @brief [PrefabVariantTest] 저장은 변형으로 남는다 — 파일에 부모 경로와 다른 칸만 적고, 다시 읽으면 같은 값이다. 부모의 다른 칸을 고치면 따라간다 */
SW_TEST_CASE( PrefabVariantTest, SaveKeepsVariantAndRoundTrips )
{
    const test::ScopedScratchDomain domain;
    Util::writePair( domain );
    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.load( test::ScopedScratchDomain::makeID( "child.prefab.xml" ), SerializeFormat::XML ) );
    const AbsolutePath savedPath = domain.makeDiskPath( "saved.prefab.xml" );
    SW_REQUIRE_TRUE( asset.saveToFile( Util::makeAbsolute( savedPath.str() ) ) );

    string savedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( savedPath, savedText ).has_value() );
    SW_EXPECT_EQUAL( asset.getBasePath(), DataInheritance::findBasePath( savedText ) );
    SW_EXPECT_TRUE( savedText.find( "<GameObject" ) == string::npos );
    SW_EXPECT_TRUE( savedText.find( "_localScale" ) == string::npos ); // 부모와 같은 칸은 쓰지 않는다

    PrefabAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromFile( savedPath ) );
    string before;
    string after;
    SW_REQUIRE_TRUE( asset.tryMakeBaseState( before ) );
    SW_REQUIRE_TRUE( reread.tryMakeBaseState( after ) );
    SW_EXPECT_EQUAL( before, after );
}

/** @brief [PrefabVariantTest] 부모 없는 저장은 형식 기본값과 같은 칸을 쓰지 않고, 다시 읽으면 같은 값이다 */
SW_TEST_CASE( PrefabVariantTest, SaveOmitsDefaultValues )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.prefab.xml" ), Util::makeBase( "1,2,3" ) ).has_value() );
    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromFile( domain.makeDiskPath( "base.prefab.xml" ) ) );
    const AbsolutePath savedPath = domain.makeDiskPath( "saved.prefab.xml" );
    SW_REQUIRE_TRUE( asset.saveToFile( Util::makeAbsolute( savedPath.str() ) ) );

    string savedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( savedPath, savedText ).has_value() );
    SW_EXPECT_TRUE( savedText.find( "_localPosition=\"1,2,3\"" ) != string::npos );
    SW_EXPECT_TRUE( savedText.find( "_bActive" ) == string::npos ); // 기본값(켜짐)이다

    PrefabAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromFile( savedPath ) );
    string before;
    string after;
    SW_REQUIRE_TRUE( asset.tryMakeBaseState( before ) );
    SW_REQUIRE_TRUE( reread.tryMakeBaseState( after ) );
    SW_EXPECT_EQUAL( before, after );
}

/** @brief [PrefabVariantTest] 오브젝트에서 만든 프리팹에는 바깥 오브젝트를 가리키는 핸들이 빠진다 — 저장한 실행의 런타임 id 가 파일에 남지 않는다 */
SW_TEST_CASE( PrefabVariantTest, PrefabFromObjectDropsOutsideReference )
{
    const test::ScopedScratchDomain domain;
    GameObjectManager               manager;
    GameObject*                     pOutside = manager.createGameObject( hashed_string( "Outside" ) );
    GameObject*                     pMonitor = manager.createGameObject( hashed_string( "Monitor" ) );
    SW_REQUIRE_TRUE( pOutside != nullptr && pMonitor != nullptr );
    CameraComponent* pCamera = pMonitor->addComponent<CameraComponent>();
    SW_REQUIRE_TRUE( pCamera != nullptr );
    CameraRenderOutput output = pCamera->getRenderOutput();
    output._visibilityObject  = pOutside->getHandle();
    pCamera->setRenderOutput( output );
    const expected<string> state = ObjectStateSerializer::save( pMonitor, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( state.has_value() );
    SW_REQUIRE_TRUE( state->find( "_visibilityObject" ) != string::npos ); // 원본 상태에는 참조가 있다

    PrefabAsset asset;
    asset.setFromGameObject( pMonitor );
    SW_REQUIRE_TRUE( asset.isValid() );
    const AbsolutePath savedPath = domain.makeDiskPath( "monitor.prefab.xml" );
    SW_REQUIRE_TRUE( asset.saveToFile( Util::makeAbsolute( savedPath.str() ) ) );

    PrefabAsset reread;
    SW_REQUIRE_TRUE( reread.loadFromFile( savedPath ) );
    GameObject* pSpawned = manager.createGameObject( hashed_string( "Spawned" ) );
    SW_REQUIRE_TRUE( reread.applyStateTo( pSpawned ) );
    const CameraComponent* pSpawnedCamera = pSpawned->getComponent<CameraComponent>();
    SW_REQUIRE_TRUE( pSpawnedCamera != nullptr );
    SW_EXPECT_TRUE( pSpawnedCamera->getRenderOutput()._visibilityObject == GameObjectHandle{} );
}

/** @brief [PrefabVariantTest] 없는 부모 · 순환 · 없는 대상은 로드 오류다. 본문과 부모를 함께 적은 파일도 오류다 */
SW_TEST_CASE( PrefabVariantTest, BadVariantsFailToLoad )
{
    const test::ScopedScratchDomain domain;
    const string                    idA = test::ScopedScratchDomain::makeID( "a.prefab.xml" ).str();
    const string                    idB = test::ScopedScratchDomain::makeID( "b.prefab.xml" ).str();
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "orphan.prefab.xml" ), Util::makeVariant( test::ScopedScratchDomain::makeID( "missing.prefab.xml" ).str(), "" ) ).has_value() );
        PrefabAsset asset;
        SW_EXPECT_LOG( "PrefabAsset.PrefabNotLoaded" );
        SW_EXPECT_LOG( "DataInheritance.BaseNotFound" );
        SW_EXPECT_FALSE( asset.loadFromFile( domain.makeDiskPath( "orphan.prefab.xml" ) ) );
    }
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "a.prefab.xml" ), Util::makeVariant( idB, "" ) ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "b.prefab.xml" ), Util::makeVariant( idA, "" ) ).has_value() );
        PrefabAsset asset;
        SW_EXPECT_LOG( "DataInheritance.Cycle" );
        SW_EXPECT_FALSE( asset.loadFromFile( domain.makeDiskPath( "a.prefab.xml" ) ) );
    }
    {
        Util::writePair( domain, "<PrefabOverrides><Remove key=\"#00000000000000ff\" /></PrefabOverrides>" );
        PrefabAsset asset;
        SW_EXPECT_LOG( "PrefabOverrides.VariantTargetMissing" );
        SW_EXPECT_FALSE( asset.loadFromFile( domain.makeDiskPath( "child.prefab.xml" ) ) );
    }
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "both.prefab.xml" ), Util::makeVariant( test::ScopedScratchDomain::makeID( "base.prefab.xml" ).str(), "<GameObject _schemaVersion=\"0\" _name=\"X\" />" ) ).has_value() );
        PrefabAsset asset;
        SW_EXPECT_LOG( "PrefabAsset.VariantHasBody" );
        SW_EXPECT_FALSE( asset.loadFromFile( domain.makeDiskPath( "both.prefab.xml" ) ) );
    }
}

/**
 * @brief [PrefabVariantTest] 캐시로 읽은 변형의 부모는 캐시에 들고, 같은 부모의 다음 변형은 디스크를 다시 읽지 않는다
 * @details 음성 대조: 부모를 캐시 없이 읽으면 `isCached` 가 거짓이고 둘째 변형이 덮어쓴 파일의 값("3,3,3")을 받는다.
 */
SW_TEST_CASE( PrefabVariantTest, VariantsOfOneBaseReadItOnce )
{
    const test::ScopedScratchDomain domain;
    Util::writePair( domain );
    const AssetID baseID = test::ScopedScratchDomain::makeID( "base.prefab.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "sibling.prefab.xml" ), Util::makeVariant( baseID.str(), "" ) ).has_value() );
    PrefabCache cache;
    SW_REQUIRE_TRUE( cache.loadPrefab( test::ScopedScratchDomain::makeID( "child.prefab.xml" ).view() ) != nullptr );
    SW_EXPECT_TRUE( cache.isCached( baseID.view() ) );

    string edited = Util::makeBase( "1,2,3" );
    edited.replace( edited.find( "2,2,2" ), 5, "3,3,3" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.prefab.xml" ), edited ).has_value() );
    const shared_ptr<const PrefabAsset> pSibling = cache.loadPrefab( test::ScopedScratchDomain::makeID( "sibling.prefab.xml" ).view() );
    SW_REQUIRE_TRUE( pSibling != nullptr );
    SW_EXPECT_EQUAL( string( "2,2,2" ), Util::readRootField( *pSibling, "_localScale" ) );
}

/**
 * @brief [PrefabVariantTest] 부모가 캐시에 들어 있어도 변형 사슬의 깊이 상한은 그대로다
 * @details 캐시에 든 부모는 그 위 사슬을 다시 걷지 않으므로, 부모의 깊이를 보지 않으면 아래부터 차례로 읽은 사슬은 상한 없이 로드된다.
 */
SW_TEST_CASE( PrefabVariantTest, CachedBaseStillCountsTowardDepthLimit )
{
    const test::ScopedScratchDomain domain;
    const optional<uint32>          maxDepth = engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth();
    SW_REQUIRE_TRUE( maxDepth.has_value() );
    const auto makeLinkID = []( uint32 depth )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "link%#.prefab.xml", depth );
        return test::ScopedScratchDomain::makeID( name.c_str() ).str();
    };
    const auto writeLink = [&domain]( uint32 depth, const string& text )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "link%#.prefab.xml", depth );
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( name.c_str() ), text ).has_value() );
    };
    writeLink( 0, Util::makeBase( "1,2,3" ) );
    for ( uint32 depth = 1; depth <= *maxDepth + 1; ++depth )
    {
        writeLink( depth, Util::makeVariant( makeLinkID( depth - 1 ), "" ) );
    }

    PrefabCache cache;
    for ( uint32 depth = 0; depth <= *maxDepth; ++depth )
    {
        SW_REQUIRE_TRUE( cache.loadPrefab( makeLinkID( depth ) ) != nullptr );
    }
    SW_EXPECT_LOG( "DataInheritance.TooDeep" );
    SW_EXPECT_LOG( "PrefabAsset.PrefabSourceCouldNot" );
    SW_EXPECT_TRUE( cache.loadPrefab( makeLinkID( *maxDepth + 1 ) ) == nullptr );
}

/**
 * @brief [PrefabVariantTest] 부모가 자기 변형을 중첩으로 놓으면 순환 오류로 끝나고, 부모는 그 노드 없이 로드된다
 * @details 부모를 캐시로 읽으면 검증 중인 부모로 다시 들어갈 수 있다 — 재귀가 끝나지 않거나 순환을 놓치면 안 된다.
 */
SW_TEST_CASE( PrefabVariantTest, BaseThatPlacesItsOwnVariantIsACircle )
{
    const test::ScopedScratchDomain          domain;
    const string                             baseID    = test::ScopedScratchDomain::makeID( "nestedbase.prefab.xml" ).str();
    const string                             variantID = test::ScopedScratchDomain::makeID( "child.prefab.xml" ).str();
    string                                   baseText  = Util::makeBase( "1,2,3" );
    StringBuilder<constant::buffer::kMax256> node;
    node.appendFormat( "<PrefabInstance name=\"Loop\" prefab=\"%#\" localID=\"#0000000000000001\" />", variantID );
    baseText.insert( baseText.rfind( "</Prefab>" ), node.c_str(), node.size() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "nestedbase.prefab.xml" ), baseText ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "child.prefab.xml" ), Util::makeVariant( baseID, "" ) ).has_value() );

    SW_EXPECT_LOG( "PrefabAsset.CircularNestedPrefabReference" );
    SW_EXPECT_LOG( "PrefabAsset.PrefabPartCircularNested" );
    SW_EXPECT_LOG( "PrefabAsset.NestedPrefabCouldNot2" );
    PrefabCache cache;
    SW_EXPECT_TRUE( cache.loadPrefab( variantID ) == nullptr );
    SW_EXPECT_TRUE( cache.loadPrefab( baseID ) != nullptr );
}

/** @brief [PrefabVariantTest] 부모를 고치고 다시 읽으면 캐시된 변형도 고친 부모로 합쳐진다. 적은 칸은 변형 값이 남는다 */
SW_TEST_CASE( PrefabVariantTest, ReloadOfBaseReachesCachedVariant )
{
    const test::ScopedScratchDomain domain;
    Util::writePair( domain );
    const AssetID baseID  = test::ScopedScratchDomain::makeID( "base.prefab.xml" );
    const AssetID childID = test::ScopedScratchDomain::makeID( "child.prefab.xml" );
    PrefabCache   cache;
    SW_REQUIRE_TRUE( cache.loadPrefab( childID.view() ) != nullptr );

    const string edited = "<Prefab formatVersion=\"0\" name=\"Base\"><GameObject _schemaVersion=\"0\" _name=\"Base\" _bActive=\"true\"><_listComponent>"
                          "<SceneComponent _componentName=\"Root\" _localID=\"1\" _bActive=\"true\" _localScale=\"5,5,5\" _localPosition=\"1,2,3\" /></_listComponent></GameObject></Prefab>";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.prefab.xml" ), edited ).has_value() );
    SW_EXPECT_TRUE( cache.reload( baseID ) == ReloadResult::Reloaded ); // 부모는 변형을 읽으며 캐시에 들었다

    const shared_ptr<const PrefabAsset> pChild = cache.loadPrefab( childID.view() );
    SW_REQUIRE_TRUE( pChild != nullptr );
    SW_EXPECT_EQUAL( string( "5,5,5" ), Util::readRootField( *pChild, "_localScale" ) );
    SW_EXPECT_EQUAL( string( "9,9,9" ), Util::readRootField( *pChild, "_localPosition" ) );
}

/**
 * @brief [PrefabVariantTest] 스크래치 도메인을 떼면 엔진 프리팹 캐시에서 그 도메인의 부모 · 변형 칸이 사라지고, 다음 픽스처가 같은 id 에 쓴 새 부모를 읽는다
 * @details 프리팹 캐시는 강한 참조라 떼기가 칸을 남기면 둘째 픽스처가 첫째의 판을 받는다(GameModeReplayKeyTest 두 케이스가 섞인 차례에서 그렇게 졌다).
 *          음성 대조: `AssetPaths::unmountDiskDomain` 의 알림(`onDiskDomainUnmounted`) 줄을 빼면 칸이 남아 `isCached` 단언과 둘째 위치("4,5,6")가 진다.
 */
SW_TEST_CASE( PrefabVariantTest, UnmountedDomainDropsCachedPrefabs )
{
    PrefabCache&  cache   = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
    const AssetID baseID  = test::ScopedScratchDomain::makeID( "base.prefab.xml" );
    const AssetID childID = test::ScopedScratchDomain::makeID( "child.prefab.xml" );
    {
        const test::ScopedScratchDomain domain;
        Util::writePair( domain );
        SW_REQUIRE_TRUE( cache.loadPrefab( childID.view() ) != nullptr );
        const shared_ptr<const PrefabAsset> pBase = cache.loadPrefab( baseID.view() );
        SW_REQUIRE_TRUE( pBase != nullptr );
        SW_EXPECT_EQUAL( string( "1,2,3" ), Util::readRootField( *pBase, "_localPosition" ) );
    }
    SW_EXPECT_FALSE( cache.isCached( baseID.view() ) );
    SW_EXPECT_FALSE( cache.isCached( childID.view() ) );
    {
        const test::ScopedScratchDomain domain;
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "base.prefab.xml" ), Util::makeBase( "4,5,6" ) ).has_value() );
        const shared_ptr<const PrefabAsset> pBase = cache.loadPrefab( baseID.view() );
        SW_REQUIRE_TRUE( pBase != nullptr );
        SW_EXPECT_EQUAL( string( "4,5,6" ), Util::readRootField( *pBase, "_localPosition" ) );
    }
}

/** @brief [PrefabVariantTest] 칸의 출처는 그 칸을 적은 프리팹이다 */
SW_TEST_CASE( PrefabVariantTest, FieldOriginFollowsTheChain )
{
    const test::ScopedScratchDomain domain;
    Util::writePair( domain );
    const string baseID  = test::ScopedScratchDomain::makeID( "base.prefab.xml" ).str();
    const string childID = test::ScopedScratchDomain::makeID( "child.prefab.xml" ).str();
    PrefabCache  cache;
    SW_EXPECT_EQUAL( childID, PrefabCacheTestAccess::loadFieldOrigin( cache, childID, "#0000000000000001", "_localPosition" ) );
    SW_EXPECT_EQUAL( baseID, PrefabCacheTestAccess::loadFieldOrigin( cache, childID, "#0000000000000001", "_localScale" ) );
    SW_EXPECT_EQUAL( baseID, PrefabCacheTestAccess::loadFieldOrigin( cache, childID, "", "_bActive" ) );
}

/** @brief [PrefabVariantTest] 변형은 부모의 중첩 인스턴스를 물려받고 자기 노드를 뒤에 더한다 — 저장은 자기 노드만 적는다 */
SW_TEST_CASE( PrefabVariantTest, NestedInstancesAreInherited )
{
    const test::ScopedScratchDomain domain;
    const string                    partID = test::ScopedScratchDomain::makeID( "part.prefab.xml" ).str();
    const string                    baseID = test::ScopedScratchDomain::makeID( "nestedbase.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "part.prefab.xml" ), Util::makeBase( "0,0,0" ) ).has_value() );
    string                                   baseText = Util::makeBase( "1,2,3" );
    StringBuilder<constant::buffer::kMax256> inheritedNode;
    inheritedNode.appendFormat( "<PrefabInstance name=\"Inherited\" prefab=\"%#\" localID=\"#0000000000000001\" />", partID );
    baseText.insert( baseText.rfind( "</Prefab>" ), inheritedNode.c_str(), inheritedNode.size() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "nestedbase.prefab.xml" ), baseText ).has_value() );
    StringBuilder<constant::buffer::kMax256> ownNode;
    ownNode.appendFormat( "<PrefabInstance name=\"Own\" prefab=\"%#\" localID=\"#0000000000000002\" />", partID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "child.prefab.xml" ), Util::makeVariant( baseID, ownNode.view() ) ).has_value() );

    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.loadFromFile( domain.makeDiskPath( "child.prefab.xml" ) ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, asset.getNestedInstances().size() );
    SW_EXPECT_EQUAL( string( "Inherited" ), asset.getNestedInstances()[0]._name );
    SW_EXPECT_EQUAL( string( "Own" ), asset.getNestedInstances()[1]._name );

    const AbsolutePath savedPath = domain.makeDiskPath( "saved.prefab.xml" );
    SW_REQUIRE_TRUE( asset.saveToFile( Util::makeAbsolute( savedPath.str() ) ) );
    string savedText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( savedPath, savedText ).has_value() );
    SW_EXPECT_TRUE( savedText.find( "Inherited" ) == string::npos );
    SW_EXPECT_TRUE( savedText.find( "Own" ) != string::npos );
}

/**
 * @brief [PrefabVariantTest] 프리팹 파일 형식은 종류의 접미사 칸이 정한다 — 가장 긴 접미사가 이기고, 프리팹 접미사가 아니면 형식이 없다
 * @details 음성 대조: 접미사 찾기가 가장 긴 것을 고르지 않으면 `.prefab.xml` 이 `.prefab`(쿠킹본)으로 읽혀 XML 기대가 진다. JSON 은 프리팹 파일 형식이 아니다.
 */
SW_TEST_CASE( PrefabVariantTest, FileFormatComesFromTheSuffixRow )
{
    SW_EXPECT_FALSE( PrefabAssetTestAccess::findFileFormat( "game/prefabs/crate.prefab.json" ).has_value() );
    SW_EXPECT_TRUE( PrefabAssetTestAccess::findFileFormat( "game/prefabs/crate.PREFAB.XML" ) == SerializeFormat::XML );
    SW_EXPECT_TRUE( PrefabAssetTestAccess::findFileFormat( "game/prefabs/crate.prefab.bin" ) == SerializeFormat::Binary );
    SW_EXPECT_TRUE( PrefabAssetTestAccess::findFileFormat( "game/prefabs/crate.prefab" ) == SerializeFormat::Binary );
    SW_EXPECT_FALSE( PrefabAssetTestAccess::findFileFormat( "game/scenes/hub.scene.xml" ).has_value() );
}

SW_TEST_FILE_END()
