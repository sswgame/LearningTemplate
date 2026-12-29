#include "pch.h"

#include "Engine/Data/Content/AssetIndex.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/AssetIndexTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestAssetIndex )

using namespace sw;

namespace
{
    struct AssetIndexTestUtil
    {
        static AssetGUID makeGUID( const utf8* pText ) { return *AssetGUID::tryParse( pText ); }

        static AssetIndexLayer makeLayer( const utf8* pName, const vector<AssetIndexEntry>& listEntry ) { return AssetIndexLayer{ pName, listEntry }; }
    };
} // namespace

/**
 * @brief [AssetIndexTest] 마운트 순서로 합친 색인에서 뒤 층(패치 · DLC)이 이긴다 — 옮긴 에셋은 새 경로로 풀리고, 옛 경로는 다른 에셋을 가리키지 않는다
 */
SW_TEST_CASE( AssetIndexTest, LaterLayerWinsAndMovedAssetLeavesNoStalePath )
{
    using Util               = AssetIndexTestUtil;
    const AssetGUID moved    = Util::makeGUID( "00000000000000000000000000000001" );
    const AssetGUID kept     = Util::makeGUID( "00000000000000000000000000000002" );
    const AssetGUID occupant = Util::makeGUID( "00000000000000000000000000000003" );
    const AssetGUID lost     = Util::makeGUID( "00000000000000000000000000000004" );

    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( Util::makeLayer( "engine/assetindex.xml", {
                                                                       {moved,   "engine/a/old.xml"},
                                                                       { kept,  "engine/a/kept.xml"},
                                                                       { lost, "engine/a/taken.xml"}
    } ) );
    listLayer.push_back( Util::makeLayer( "patch", {
                                                       {   moved,   "engine/b/new.xml"},
                                                       {occupant, "engine/a/taken.xml"}
    } ) );
    const expected<AssetIndex> registry = AssetIndex::merge( listLayer );
    SW_REQUIRE_TRUE( registry.has_value() );

    SW_EXPECT_EQUAL( string( "engine/b/new.xml" ), registry->findPath( moved ).value_or( string{} ) );
    SW_EXPECT_FALSE( registry->findGUID( "engine/a/old.xml" ).has_value() ); // 옛 자리는 비었다
    SW_EXPECT_TRUE( registry->findGUID( "ENGINE/A/KEPT.XML" ) == kept );     // 경로 찾기는 대소문자를 가리지 않는다
    SW_EXPECT_TRUE( registry->findGUID( "engine/a/taken.xml" ) == occupant );
    SW_EXPECT_FALSE( registry->findPath( lost ).has_value() ); // 자리를 뺏긴 에셋은 풀리지 않는다(다른 파일을 가리키지 않는다)
    SW_EXPECT_EQUAL( size_t{ 3 }, registry->getCount() );
}

/**
 * @brief [AssetIndexTest] 한 층 안에서 GUID · 경로가 겹치면 합치지 않는다 — 고르지 않고 오류다
 */
SW_TEST_CASE( AssetIndexTest, RepeatedGUIDOrPathInOneLayerIsAnError )
{
    using Util           = AssetIndexTestUtil;
    const AssetGUID guid = Util::makeGUID( "0000000000000000000000000000000a" );
    {
        vector<AssetIndexLayer> listLayer;
        listLayer.push_back( Util::makeLayer( "one", {
                                                         {guid, "engine/a.xml"},
                                                         {guid, "engine/b.xml"}
        } ) );
        SW_EXPECT_FALSE( AssetIndex::merge( listLayer ).has_value() );
    }
    {
        vector<AssetIndexLayer> listLayer;
        listLayer.push_back( Util::makeLayer( "one", {
                                                         {                                                guid, "engine/a.xml"},
                                                         {Util::makeGUID( "0000000000000000000000000000000b" ), "Engine/A.xml"}
        } ) );
        SW_EXPECT_FALSE( AssetIndex::merge( listLayer ).has_value() );
    }
}

/**
 * @brief [AssetIndexTest] 참조 글 표기는 `guid:<소문자 32 자>` 하나다 — 다른 철자는 GUID 표기가 아니거나 틀린 표기다
 */
SW_TEST_CASE( AssetIndexTest, ReferenceTextHasOneSpelling )
{
    const AssetGUID guid = AssetIndexTestUtil::makeGUID( "0123456789abcdef0123456789abcdef" );
    SW_EXPECT_EQUAL( string( "guid:0123456789abcdef0123456789abcdef" ), AssetIndex::makeReferenceText( guid ) );
    SW_EXPECT_TRUE( AssetIndex::isReferenceText( "guid:0123456789abcdef0123456789abcdef" ) );
    SW_EXPECT_TRUE( AssetIndex::parseReferenceText( "guid:0123456789abcdef0123456789abcdef" ) == guid );
    SW_EXPECT_FALSE( AssetIndex::isReferenceText( "engine/a.xml" ) );
    SW_EXPECT_TRUE( AssetIndex::isReferenceText( "guid:NOPE" ) ); // 꼴은 GUID 참조인데 읽지 못한다 — 부르는 쪽이 오류로 멈춘다
    SW_EXPECT_FALSE( AssetIndex::parseReferenceText( "guid:NOPE" ).has_value() );
    SW_EXPECT_FALSE( AssetIndex::parseReferenceText( "guid:0123456789ABCDEF0123456789ABCDEF" ).has_value() );
}

/**
 * @brief [AssetIndexTest] 프로세스 표에 건 색인으로 GUID ↔ 경로를 풀고, 빈 색인을 걸면 풀리지 않는다
 */
SW_TEST_CASE( AssetIndexTest, InstalledTableResolvesBothWays )
{
    const AssetGUID         guid = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000c1" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexTestUtil::makeLayer( "one", {
                                                                   { guid, "common/data/x.xml" }
    } ) );
    expected<AssetIndex> registry = AssetIndex::merge( listLayer );
    SW_REQUIRE_TRUE( registry.has_value() );
    const test::ScopedAssetIndex scope{ std::move( *registry ) }; // 기동이 건 표는 끝에 되돌린다
    SW_EXPECT_EQUAL( string( "common/data/x.xml" ), AssetIndex::resolve( guid ).value_or( string{} ) );
    SW_EXPECT_TRUE( AssetIndex::resolveGUID( "common/data/x.xml" ) == guid );
    (void)AssetIndexTestAccess::install( AssetIndex{} );
    SW_EXPECT_FALSE( AssetIndex::resolve( guid ).has_value() );
}

/**
 * @brief [AssetIndexTest] 개발 실행 중 옮기기 · 새 정체성이 프로세스 표를 고친다 — 옮긴 에셋은 새 경로로 풀리고 옛 경로에는 GUID 가 없다
 */
SW_TEST_CASE( AssetIndexTest, MoveAndRecordUpdateTheInstalledTable )
{
    const AssetGUID         moved   = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000d1" );
    const AssetGUID         created = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000d2" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexTestUtil::makeLayer( "one", {
                                                                   { moved, "common/data/old.xml" }
    } ) );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    SW_EXPECT_TRUE( AssetIndex::move( "common/data/old.xml", "common/data/sub/new.xml" ) );
    SW_EXPECT_EQUAL( string( "common/data/sub/new.xml" ), AssetIndex::resolve( moved ).value_or( string{} ) );
    SW_EXPECT_FALSE( AssetIndex::resolveGUID( "common/data/old.xml" ).has_value() );
    SW_EXPECT_FALSE( AssetIndex::move( "common/data/unknown.xml", "common/data/x.xml" ) );

    AssetIndex::record( created, "common/data/created.xml" );
    SW_EXPECT_TRUE( AssetIndex::resolveGUID( "common/data/created.xml" ) == created );
}

/**
 * @brief [AssetIndexTest] 층을 다시 합쳐 건 표(모드 적용 · 해제)에도 그 전에 옮기고 만든 줄이 남는다 — 옮긴 에셋이 옛 경로로 돌아가지 않는다
 * @details 변이: 다시 지은 표를 `install` 로 바꾸면 기동 스캔 층에 없는 두 줄이 사라져 아래 단언이 진다.
 */
SW_TEST_CASE( AssetIndexTest, RebuiltTableKeepsRecordedEdits )
{
    const AssetGUID         moved   = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000e1" );
    const AssetGUID         created = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000e2" );
    const AssetGUID         modded  = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000e3" );
    vector<AssetIndexLayer> listBase;
    listBase.push_back( AssetIndexTestUtil::makeLayer( "scan", {
                                                                   { moved, "common/data/old.xml" }
    } ) );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listBase ) ) };
    SW_REQUIRE_TRUE( AssetIndex::move( "common/data/old.xml", "common/data/new.xml" ) );
    AssetIndex::record( created, "common/data/created.xml" );

    vector<AssetIndexLayer> listRebuilt = listBase;
    listRebuilt.push_back( AssetIndexTestUtil::makeLayer( "mod", {
                                                                     { modded, "mods/a/x.xml" }
    } ) );
    (void)AssetIndex::installRebuilt( std::move( *AssetIndex::merge( listRebuilt ) ) );
    SW_EXPECT_EQUAL( string( "common/data/new.xml" ), AssetIndex::resolve( moved ).value_or( string{} ) );
    SW_EXPECT_FALSE( AssetIndex::resolveGUID( "common/data/old.xml" ).has_value() );
    SW_EXPECT_TRUE( AssetIndex::resolveGUID( "common/data/created.xml" ) == created );
    SW_EXPECT_TRUE( AssetIndex::resolveGUID( "mods/a/x.xml" ) == modded );

    // 한 번 더 다시 지어도(모드 해제) 편집 기록이 새 표로 넘어가 남는다.
    (void)AssetIndex::installRebuilt( std::move( *AssetIndex::merge( listBase ) ) );
    SW_EXPECT_EQUAL( string( "common/data/new.xml" ), AssetIndex::resolve( moved ).value_or( string{} ) );
    SW_EXPECT_TRUE( AssetIndex::resolveGUID( "common/data/created.xml" ) == created );
    SW_EXPECT_FALSE( AssetIndex::resolveGUID( "mods/a/x.xml" ).has_value() );
}

/**
 * @brief [AssetIndexTest] 참조 글 읽기 하나 — GUID 글은 지금 경로로, 경로 글은 정체성을 찾아, 색인에 없는 경로는 경로만, 틀린 글 · 없는 GUID 는 까닭이 다른 오류다. 쓰기는 그 짝이다
 */
SW_TEST_CASE( AssetIndexTest, ReferenceTextReadsAndWritesOneWay )
{
    using Util                          = AssetIndexTestUtil;
    const AssetGUID            guid     = Util::makeGUID( "0000000000000000000000000000f00d" );
    const expected<AssetIndex> registry = AssetIndex::merge( vector<AssetIndexLayer>{
        Util::makeLayer( "one", { { guid, "engine/shaders/surface/toon.hlsl" } }
          )
    } );
    SW_REQUIRE_TRUE( registry.has_value() );
    const test::ScopedAssetIndex scope{ *registry };

    const expected<AssetReferenceTarget> byGUID   = AssetIndex::readReferenceText( " guid:0000000000000000000000000000f00d " );
    const expected<AssetReferenceTarget> byPath    = AssetIndex::readReferenceText( "engine/shaders/surface/toon.hlsl" );
    const expected<AssetReferenceTarget> unindexed = AssetIndex::readReferenceText( "game/hub" );
    const expected<AssetReferenceTarget> empty     = AssetIndex::readReferenceText( "" );
    SW_EXPECT_TRUE( AssetIndex::readReferenceText( "guid:NOPE" ).error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( AssetIndex::readReferenceText( "guid:0000000000000000000000000000dead" ).error().type() == Error::Type::NotFound );
    const string indexedText   = AssetIndex::makeIndexedReferenceText( "engine/shaders/surface/toon.hlsl" );
    const string unindexedText = AssetIndex::makeIndexedReferenceText( "game/hub" );

    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000f00d" ), indexedText );
    SW_EXPECT_EQUAL( string( "game/hub" ), unindexedText );
    SW_REQUIRE_TRUE( byGUID.has_value() && byPath.has_value() && unindexed.has_value() && empty.has_value() );
    SW_EXPECT_EQUAL( string( "engine/shaders/surface/toon.hlsl" ), byGUID->_path );
    SW_EXPECT_TRUE( byPath->_guid == guid );
    SW_EXPECT_FALSE( unindexed->_guid.has_value() );
    SW_EXPECT_TRUE( empty->_path.empty() && empty->_guid.has_value() == false );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000f00d" ), AssetIndex::makeReferenceText( byPath->_path, byPath->_guid ) );
    SW_EXPECT_EQUAL( string( "game/hub" ), AssetIndex::makeReferenceText( unindexed->_path, unindexed->_guid ) );
    SW_EXPECT_EQUAL( string( "engine/shaders/surface/toon.hlsl" ), AssetIndex::toCurrentPath( "guid:0000000000000000000000000000f00d" ) );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000dead" ), AssetIndex::toCurrentPath( "guid:0000000000000000000000000000dead" ) ); // 풀 수 없으면 글 그대로
}

/**
 * @brief [AssetIndexTest] 글 안의 GUID 참조만 지금 경로로 바꾼다 — 따옴표 · 괄호 곁의 참조도 바꾸고, 다른 낱말의 꼬리(`myguid:`)와 나머지 글은 그대로다. 색인에 없거나 틀린 참조는 오류다
 * @details 변이: 풀지 못한 참조를 글 그대로 남기면 로그 단언(`ExpectLog` 의 `contains`)이 `guid:` 글을 찾다가 0 줄로 지고 까닭이 드러나지 않는다.
 */
SW_TEST_CASE( AssetIndexTest, ExpandReferenceTextsReplacesOnlyGUIDReferences )
{
    using Util                          = AssetIndexTestUtil;
    const AssetGUID            guid     = Util::makeGUID( "0000000000000000000000000000f00e" );
    const expected<AssetIndex> registry = AssetIndex::merge( vector<AssetIndexLayer>{
        Util::makeLayer( "one", { { guid, "dev/game/maps/a.scene.xml" } }
          )
    } );
    SW_REQUIRE_TRUE( registry.has_value() );
    const test::ScopedAssetIndex scope{ *registry };

    const expected<string> quoted  = AssetIndex::expandReferenceTexts( "'guid:0000000000000000000000000000f00e' (2 emitters), again guid:0000000000000000000000000000f00e" );
    const expected<string> plain   = AssetIndex::expandReferenceTexts( "charactereditor/presets" );
    const expected<string> tail    = AssetIndex::expandReferenceTexts( "myguid:0000000000000000000000000000f00e" );
    const expected<string> empty   = AssetIndex::expandReferenceTexts( "" );
    const expected<string> unknown = AssetIndex::expandReferenceTexts( "saved guid:0000000000000000000000000000dead" );
    const expected<string> broken  = AssetIndex::expandReferenceTexts( "saved guid:NOPE" );
    const expected<string> longer  = AssetIndex::expandReferenceTexts( "saved guid:0000000000000000000000000000f00e0" ); // 33 자
    const expected<string> dotted  = AssetIndex::expandReferenceTexts( "guid:0000000000000000000000000000f00e.xml" );

    SW_REQUIRE_TRUE( quoted.has_value() && plain.has_value() && tail.has_value() && empty.has_value() );
    SW_EXPECT_EQUAL( string( "'dev/game/maps/a.scene.xml' (2 emitters), again dev/game/maps/a.scene.xml" ), *quoted );
    SW_EXPECT_EQUAL( string( "charactereditor/presets" ), *plain );
    SW_EXPECT_EQUAL( string( "myguid:0000000000000000000000000000f00e" ), *tail );
    SW_EXPECT_TRUE( empty->empty() );
    SW_REQUIRE_TRUE( unknown.has_value() == false && broken.has_value() == false );
    SW_EXPECT_TRUE( unknown.error().type() == Error::Type::NotFound );
    SW_EXPECT_TRUE( broken.error().type() == Error::Type::InvalidArgument );
    SW_REQUIRE_TRUE( longer.has_value() == false && dotted.has_value() == false );
    SW_EXPECT_TRUE( longer.error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( dotted.error().type() == Error::Type::InvalidArgument );
}

/**
 * @brief [AssetIndexTest] 정체성 대체 줄은 그 GUID 의 에셋이 없을 때만 따라간다(사슬은 접는다) — 살아 있는 에셋이 먼저이고, 푼 참조는 남은 쪽의 GUID 로 다시 쓰인다. 순환은 합치기 오류다
 */
SW_TEST_CASE( AssetIndexTest, IdentityRedirectsFollowOnlyMissingAssets )
{
    using Util              = AssetIndexTestUtil;
    const AssetGUID merged  = Util::makeGUID( "0000000000000000000000000000fe01" );
    const AssetGUID between = Util::makeGUID( "0000000000000000000000000000fe02" );
    const AssetGUID kept    = Util::makeGUID( "0000000000000000000000000000fe03" );
    const AssetGUID alive   = Util::makeGUID( "0000000000000000000000000000fe04" );

    AssetIndexLayer layer = Util::makeLayer( "one", {
                                                        { kept,  "common/kept.xml"},
                                                        {alive, "common/alive.xml"}
    } );
    layer._listRedirect   = {
        AssetIdentityRedirect{ merged, between},
        AssetIdentityRedirect{between,    kept},
        AssetIdentityRedirect{  alive,    kept}
    };
    const expected<AssetIndex> registry = AssetIndex::merge( vector<AssetIndexLayer>{ layer } );
    SW_REQUIRE_TRUE( registry.has_value() );
    SW_EXPECT_EQUAL( string( "common/kept.xml" ), registry->findPath( merged ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "common/alive.xml" ), registry->findPath( alive ).value_or( string{} ) );

    const test::ScopedAssetIndex         scope{ *registry };
    const expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( AssetIndex::makeReferenceText( merged ) );
    SW_REQUIRE_TRUE( target.has_value() );
    SW_EXPECT_TRUE( target->_guid == kept );

    AssetIndexLayer loop = Util::makeLayer( "loop", {} );
    loop._listRedirect   = {
        AssetIdentityRedirect{ merged, between},
        AssetIdentityRedirect{between,  merged}
    };
    SW_EXPECT_FALSE( AssetIndex::merge( vector<AssetIndexLayer>{ loop } ).has_value() );
}

/**
 * @brief [AssetIndexTest] 한 층 안에서 옛 GUID 가 겹치는 대체 줄 · 자기 자신으로 가는 대체 줄은 합치지 않는다. 뒤 줄이 앞 줄을 조용히 이기지 않는다
 */
SW_TEST_CASE( AssetIndexTest, RepeatedOrSelfRedirectInOneLayerIsAnError )
{
    using Util            = AssetIndexTestUtil;
    const AssetGUID from  = Util::makeGUID( "0000000000000000000000000000fd01" );
    const AssetGUID first = Util::makeGUID( "0000000000000000000000000000fd02" );
    const AssetGUID other = Util::makeGUID( "0000000000000000000000000000fd03" );

    AssetIndexLayer repeated = Util::makeLayer( "repeated", {} );
    repeated._listRedirect   = {
        AssetIdentityRedirect{ from, first },
        AssetIdentityRedirect{ from, other }
    };
    SW_EXPECT_FALSE( AssetIndex::merge( vector<AssetIndexLayer>{ repeated } ).has_value() );

    AssetIndexLayer self = Util::makeLayer( "self", {} );
    self._listRedirect   = { AssetIdentityRedirect{ from, from } };
    SW_EXPECT_FALSE( AssetIndex::merge( vector<AssetIndexLayer>{ self } ).has_value() );
}

/**
 * @brief [AssetIndexTest] 다른 에셋이 쓰는 경로로 옮기지 않는다. 덮어쓰면 그 에셋의 줄이 지워져 그 GUID 참조가 모두 풀리지 않는다
 */
SW_TEST_CASE( AssetIndexTest, MoveOntoAnotherAssetIsRefused )
{
    const AssetGUID         moved    = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000e1" );
    const AssetGUID         occupant = AssetIndexTestUtil::makeGUID( "000000000000000000000000000000e2" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexTestUtil::makeLayer( "one", {
                                                                   {    moved,   "common/data/a.xml" },
                                                                   { occupant, "common/data/b.xml" }
    } ) );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    SW_EXPECT_LOG( "AssetIndex.MoveOntoOtherAsset" );
    SW_EXPECT_FALSE( AssetIndex::move( "common/data/a.xml", "common/data/b.xml" ) );
    const optional<string> occupantPath = AssetIndex::resolve( occupant );
    const optional<string> movedPath    = AssetIndex::resolve( moved );

    SW_EXPECT_EQUAL( string( "common/data/b.xml" ), occupantPath.value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "common/data/a.xml" ), movedPath.value_or( string{} ) );
}

SW_TEST_FILE_END()
