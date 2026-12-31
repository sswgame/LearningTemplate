// 형식별 읽기 입구가 에셋 id 를 합성에 넘기는가 — 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조는 id 로 읽을 때만 받는다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Animation/Facial/LiveLinkFaceLayout.h"
#include "Engine/Animation/Facial/VisemeTrack.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/TileMap/TileMapData.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"

SW_TEST_FILE_BEGIN( TestAssetEntrances )

using namespace sw;
using sw::test::ScopedScratchDomain;

namespace
{
    struct XEntranceTestUtil
    {
        /** 거짓인 로드 축 조건입니다 — 값은 바꾸지 않고 "이 합성은 품질에 기댄다" 는 기록만 남긴다. */
        static constexpr const utf8* kWhen = R"(<_when _if="region.us" _neverRead="1" />)";

        /** @brief 케이스 동안 프로세스 태그입니다(`kWhen` 이 거짓이 되는 지역). */
        static AssetTagSet makeTags()
        {
            AssetTagSet tags;
            tags.add( "region.kr" );
            return tags;
        }

        static bool isRecorded( const AssetID& id )
        {
            vector<AssetDigestEntry> listEntry;
            uint64 digestRevision{ 0 }; // 0 부터 모으면 지금 기록 모두다
            engine::EngineScopeUtil::getSubsystem<AssetComposition>().collectTagDependentChanges( digestRevision, listEntry );
            return ContainerUtil::containsIf( listEntry, [&id]( const AssetDigestEntry& entry )
            { return entry._assetID == id.str(); } );
        }

        static void write( const ScopedScratchDomain& domain, const utf8* pFile, string_view text )
        {
            SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFile ), text ).has_value() );
        }

        static string makeMaterial( const utf8* pName, const string& inner )
        {
            StringBuilder<constant::buffer::kMax512> builder;
            builder.appendFormat( R"(<MaterialDef formatVersion="0" name="%#" shaderPath="engine/shaders/surface/forward_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">%#</MaterialDef>)", pName, inner );
            return builder.toString();
        }

        static string makeScene( const utf8* pName, const string& inner )
        {
            return test::SceneXMLTestUtil::makeMinimal( pName, inner );
        }
    };
    using Util = XEntranceTestUtil;
} // namespace

/** @brief [AssetEntranceTest] 손 형식 · 리플렉션 형식 · 합치기 함수 없는 일반 형식이 에셋 id 로 읽으면 로드 축 조건에 기댄 합성이 기록된다(접속 대조 · 다시 읽기의 입력) */
SW_TEST_CASE( AssetEntranceTest, ReadingByIDRecordsTheComposition )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ Util::makeTags() };

    StringBuilder<constant::buffer::kMax512> retargetXML;
    retargetXML.appendFormat( R"(<RetargetProfile><root source="root" target="root" /><pelvis source="pelvis" target="hips" /><chains><item name="LeftArm"><source><item>a</item></source><target><item>b</item></target></item></chains>%#</RetargetProfile>)", Util::kWhen );
    Util::write( domain, "a.retarget.xml", retargetXML.view() );
    const AssetID retargetID = ScopedScratchDomain::makeID( "a.retarget.xml" );
    SW_REQUIRE_TRUE( SharedAssetCache<RetargetProfile>::load( retargetID.str() ).snapshot() != nullptr );
    SW_EXPECT_TRUE( Util::isRecorded( retargetID ) );

    StringBuilder<constant::buffer::kMax512> rigXML;
    rigXML.appendFormat( R"(<RigAsset><targets><item name="Grip" bone="hand.r" /></targets><nodes><item type="Position" name="Follow" bone="weapon" target="Grip" /></nodes>%#</RigAsset>)", Util::kWhen );
    Util::write( domain, "a.rig.xml", rigXML.view() );
    const AssetID rigID = ScopedScratchDomain::makeID( "a.rig.xml" );
    SW_REQUIRE_TRUE( SharedAssetCache<RigAsset>::load( rigID.str() ).snapshot() != nullptr );
    SW_EXPECT_TRUE( Util::isRecorded( rigID ) );

    StringBuilder<constant::buffer::kMax256> physicsXML;
    physicsXML.appendFormat( "<PhysicsAsset>%#</PhysicsAsset>", Util::kWhen );
    Util::write( domain, "a.physics.xml", physicsXML.view() );
    const AssetID physicsID = ScopedScratchDomain::makeID( "a.physics.xml" );
    SW_REQUIRE_TRUE( SharedAssetCache<PhysicsAsset>::load( physicsID.str() ).snapshot() != nullptr );
    SW_EXPECT_TRUE( Util::isRecorded( physicsID ) );

    Util::write( domain, "a.material", Util::makeMaterial( "A", Util::kWhen ) );
    const AssetID              materialID = ScopedScratchDomain::makeID( "a.material" );
    const shared_ptr<Material> material   = Material::create();
    SW_REQUIRE_TRUE( material->loadFromAsset( materialID ) );
    SW_EXPECT_TRUE( Util::isRecorded( materialID ) );

    Util::write( domain, "a.scene.xml", Util::makeScene( "A", Util::kWhen ) );
    const AssetID sceneID = ScopedScratchDomain::makeID( "a.scene.xml" );
    SceneDocument scene{};
    SW_REQUIRE_TRUE( scene.load( sceneID, SerializeFormat::XML ) );
    SW_EXPECT_TRUE( Util::isRecorded( sceneID ) );
}

/**
 * @brief [AssetEntranceTest] 데이터 에셋 로더(`ReflectedXMLFile::loadAsset`)와 루트 찾기 길(`DataDocumentUtil::parseAssetRoot`)로 읽는 형식도 id 로 읽으면 기록된다
 * @details 예전에는 이 형식들의 `loadFromAsset` 이 글을 읽은 뒤 id 없이 글 입구로 넘겨 층 · 다시 읽기 · 접속 대조를 조용히 받지 못했다(린트 `code-patterns` 의 assetEntrance 가 그 모양을 막는다).
 */
SW_TEST_CASE( AssetEntranceTest, SettingsAndRootFormatsRecordTheComposition )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ Util::makeTags() };

    StringBuilder<constant::buffer::kMax256> meshLODText;
    meshLODText.appendFormat( R"(<MeshLODSettings _refineHysteresis="0.1" _skinnedBoundsScale="1.2" _maxErrorPixels="1" _referenceViewHeight="1080">%#</MeshLODSettings>)", Util::kWhen );
    Util::write( domain, "a.meshlod.xml", meshLODText.view() );
    const AssetID   meshLODID = ScopedScratchDomain::makeID( "a.meshlod.xml" );
    MeshLODSettings meshLOD;
    SW_REQUIRE_TRUE( meshLOD.loadFromAsset( meshLODID ) );
    SW_EXPECT_TRUE( Util::isRecorded( meshLODID ) );

    StringBuilder<constant::buffer::kMax256> liveLinkXML;
    liveLinkXML.appendFormat( R"(<LiveLinkFaceLayout _packetVersion="6"><_listChannel><item>JawOpen</item></_listChannel>%#</LiveLinkFaceLayout>)", Util::kWhen );
    Util::write( domain, "a.livelinkface.xml", liveLinkXML.view() );
    const AssetID      layoutID = ScopedScratchDomain::makeID( "a.livelinkface.xml" );
    LiveLinkFaceLayout layout;
    SW_REQUIRE_TRUE( layout.loadFromAsset( layoutID ) );
    SW_EXPECT_TRUE( Util::isRecorded( layoutID ) );

    StringBuilder<constant::buffer::kMax256> visemeXML;
    visemeXML.appendFormat( R"(<VisemeTrack _frameRate="30"><_listViseme><item>AA</item></_listViseme><_listFrame><Frame>0.5</Frame></_listFrame>%#</VisemeTrack>)", Util::kWhen );
    Util::write( domain, "a.visemes.xml", visemeXML.view() );
    const AssetID trackID = ScopedScratchDomain::makeID( "a.visemes.xml" );
    VisemeTrack   track;
    SW_REQUIRE_TRUE( track.loadFromAsset( trackID ) );
    SW_EXPECT_EQUAL( 1u, track.getFrameCount() );
    SW_EXPECT_TRUE( Util::isRecorded( trackID ) );
}

/**
 * @brief [AssetEntranceTest] 이름이 `loadFromAsset` 이 아닌 입구(타일맵 `load`)도 id 로 읽으면 기록된다
 * @details 예전에는 타일맵이 글을 읽은 뒤 글 입구(`loadFromDetachedText`)로 넘겨 층 · 다시 읽기 · 접속 대조를 조용히 받지 못했다. 린트 assetEntrance 가 이제 `load…` 이름을 모두 본다.
 */
SW_TEST_CASE( AssetEntranceTest, TileMapLoadRecordsTheComposition )
{
    const ScopedScratchDomain                domain;
    const test::ScopedAssetTags              scope{ Util::makeTags() };
    StringBuilder<constant::buffer::kMax256> tileMapXML;
    tileMapXML.appendFormat( R"(<TileMap width="2" height="1">%#</TileMap>)", Util::kWhen );
    Util::write( domain, "a.tilemap.xml", tileMapXML.view() );
    const AssetID  tileMapID = ScopedScratchDomain::makeID( "a.tilemap.xml" );
    TileMapData tileMap;
    SW_REQUIRE_TRUE( tileMap.load( tileMapID ) );
    SW_EXPECT_EQUAL( 2, tileMap._width );
    SW_EXPECT_TRUE( Util::isRecorded( tileMapID ) );
}

/**
 * @brief [AssetEntranceTest] 타일맵은 공유 캐시의 한 벌이다 — 쥔 동안 다시 받으면 같은 객체라 씬의 미리 읽기가 워커에서 읽은 것을 시작하는 컴포넌트가 그대로 받는다
 * @details 결함: 캐시가 없어 디렉터 · 타일맵 컴포넌트가 시작할 때마다 게임 스레드에서 XML 을 풀었다. 변이: 부를 때마다 새로 읽으면 두 포인터가 달라 진다.
 */
SW_TEST_CASE( AssetEntranceTest, TileMapIsOneSharedCopy )
{
    const ScopedScratchDomain domain;
    Util::write( domain, "shared.tilemap.xml", R"(<TileMap width="2" height="1"></TileMap>)" );
    const string                        tileMapID = ScopedScratchDomain::makeID( "shared.tilemap.xml" ).str();
    const shared_ptr<const TileMapData> pHeld     = SharedAssetCache<TileMapData>::load( tileMapID ).snapshot();
    SW_REQUIRE_TRUE( pHeld != nullptr );
    SW_EXPECT_EQUAL( 2, pHeld->_width );
    SW_EXPECT_TRUE( SharedAssetCache<TileMapData>::load( tileMapID ).snapshot() == pHeld );
}

/** @brief [AssetEntranceTest] 결함: 디스크 도메인을 떼도 그 도메인 에셋의 합성 기록이 남아, 뒤에 도는 세션 테스트의 접속 대조가 GUID 없는 줄을 보냈다. 떼면 기록도 지운다 */
SW_TEST_CASE( AssetEntranceTest, UnmountingTheDomainForgetsItsRecords )
{
    const test::ScopedAssetTags scope{ Util::makeTags() };
    const AssetID               tileMapID = ScopedScratchDomain::makeID( "forget.tilemap.xml" );
    {
        const ScopedScratchDomain                domain;
        StringBuilder<constant::buffer::kMax256> tileMapXML;
        tileMapXML.appendFormat( R"(<TileMap width="2" height="1">%#</TileMap>)", Util::kWhen );
        Util::write( domain, "forget.tilemap.xml", tileMapXML.view() );
        TileMapData tileMap;
        SW_REQUIRE_TRUE( tileMap.load( tileMapID ) );
        SW_REQUIRE_TRUE( Util::isRecorded( tileMapID ) );
    }
    SW_EXPECT_FALSE( Util::isRecorded( tileMapID ) );
}

/** @brief [AssetEntranceTest] 글 입구는 id 가 없어 기록을 남기지 않는다 — 같은 글을 id 로 읽은 것과 갈린다 */
SW_TEST_CASE( AssetEntranceTest, ReadingTextRecordsNothing )
{
    const test::ScopedAssetTags              scope{ Util::makeTags() };
    PhysicsAsset                             physics;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<PhysicsAsset>%#</PhysicsAsset>", Util::kWhen );
    SW_REQUIRE_TRUE( physics.loadFromDetachedText( xml.view(), "testproject/text-only.physics.xml" ) );
    SW_EXPECT_FALSE( Util::isRecorded( AssetID{ "testproject/text-only.physics.xml" } ) );
}

/** @brief [AssetEntranceTest] 손 형식의 층은 그 형식의 규칙으로 얹는다 — 머티리얼은 범용 문서 입구로 읽어 층이 규칙을 못 찾고(`AssetLayer.NoRule`) 멈췄다 */
SW_TEST_CASE( AssetEntranceTest, LayerOverHandFormatUsesItsRule )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ Util::makeTags() };
    (void)domain.makeDiskFolder( "layers/night/testproject" ).str();

    Util::write( domain, "b.material", Util::makeMaterial( "Base", "" ) );
    Util::write( domain, "layers/night/testproject/b.material", R"(<MaterialDef _base="testproject/b.material" name="FromLayer" />)" );
    Util::write( domain, "b.retarget.xml", R"(<RetargetProfile><root source="root" target="root" /><pelvis source="pelvis" target="hips" /><chains><item name="LeftArm"><source><item>a</item></source><target><item>b</item></target></item></chains></RetargetProfile>)" );
    Util::write( domain, "layers/night/testproject/b.retarget.xml", R"(<RetargetProfile _base="testproject/b.retarget.xml"><pelvis target="hips_layer" /></RetargetProfile>)" );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( { ScopedScratchDomain::makeID( "layers/night" ).str() } ) );

    const shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromAsset( ScopedScratchDomain::makeID( "b.material" ) ) );
    SW_EXPECT_EQUAL( string( "FromLayer" ), material->getName() );

    const shared_ptr<const RetargetProfile> profile = SharedAssetCache<RetargetProfile>::load( ScopedScratchDomain::makeID( "b.retarget.xml" ).view() ).snapshot();
    SW_REQUIRE_TRUE( profile != nullptr );
    SW_EXPECT_TRUE( profile->toXML().find( "hips_layer" ) != string::npos );
    SW_EXPECT_TRUE( Util::isRecorded( ScopedScratchDomain::makeID( "b.retarget.xml" ) ) );
}

/** @brief [AssetEntranceTest] 씬 상속을 에셋 id 로 읽어도 저장이 쓰는 부모 id 는 남는다(펼친 글에는 `_base` 가 없다) */
SW_TEST_CASE( AssetEntranceTest, SceneKeepsItsBaseIDThroughTheRule )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ Util::makeTags() };
    Util::write( domain, "base.scene.xml", Util::makeScene( "Base", "<gameObjects />" ) );
    const string                             baseID = ScopedScratchDomain::makeID( "base.scene.xml" ).str();
    StringBuilder<constant::buffer::kMax256> sceneXML;
    sceneXML.appendFormat( R"(<Scene _base="%#" name="Child" />)", baseID );
    Util::write( domain, "child.scene.xml", sceneXML.view() );

    SceneDocument scene{};
    SW_REQUIRE_TRUE( scene.load( ScopedScratchDomain::makeID( "child.scene.xml" ), SerializeFormat::XML ) );
    SW_EXPECT_EQUAL( string( "Child" ), scene._name );
    SW_EXPECT_EQUAL( baseID, scene._baseScenePath );
}

/** @brief [AssetEntranceTest] 진짜 형식의 저장 입구를 지난다 — 조건을 푼 사본을 저장해도 파일에 조건이 남고, 다시 읽으면 같은 값이다 */
SW_TEST_CASE( AssetEntranceTest, FormatSaveKeepsConditionsInTheFile )
{
    const ScopedScratchDomain   domain;
    const test::ScopedAssetTags scope{ Util::makeTags() };
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( "quality", "low" ) );
    const AbsolutePath path = domain.makeDiskPath( "a.retarget.xml" );
    const string       text = R"(<RetargetProfile height_ratio="2"><_when _if="region.us" height_ratio="3" /><root source="root" target="root" /><pelvis source="pelvis" target="hips" />)"
                              R"(<chains><item name="LeftArm"><source><item>a</item></source><target><item>b</item></target></item></chains></RetargetProfile>)";
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, text ).has_value() );

    RetargetProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( text, path.str() ) );
    const optional<AbsolutePath> absPath = AbsolutePath::tryMake( path.str() );
    SW_REQUIRE_TRUE( absPath.has_value() );
    SW_REQUIRE_TRUE( profile.saveToFile( *absPath ) );

    string saved;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, saved ).has_value() );
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( saved ) );
    SW_EXPECT_EQUAL( string( "2" ), string( doc.getRoot().getAttributeText( "height_ratio" ) ) );
    SW_EXPECT_TRUE( doc.getRoot().findChild( DataInheritance::kWhenElement ).isValid() );

    RetargetProfile reread;
    SW_REQUIRE_TRUE( reread.loadFromDetachedText( saved, path.str() ) );
    SW_EXPECT_EQUAL( profile.toXML(), reread.toXML() );
}

SW_TEST_FILE_END()
