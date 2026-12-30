// ContentPackList — 게임이 싣는 팩 목록(게임 팩 + <Depends> 로 닿는 팩)과 목록 전체의 종류 찾기.
// 같은 규칙의 파이썬 쪽(Scripts/assets/pack_files.py 의 read_pack_list)이 같은 사례 파일에서 같은 목록을 내야 한다 — 둘을 고치면 사례 파일로 함께 본다.
#include "pch.h"

#include "Core/File/ProcessRoots.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestContentPackList )

using namespace sw;

namespace
{
    /** @struct ContentPackListTestAccess @brief `ContentPackList` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ContentPackListTestAccess
    {
        static constexpr const utf8* kGetGamePackRoot = "getGamePackRoot";

        static const string& getGamePackRoot( const ContentPackList& self ) { return test::ReflectedMethod<const string&()>::call( self, kGetGamePackRoot ); }
    };

    /** @brief 목록의 팩 루트를 목록 차례로 모읍니다. */
    vector<string> collectRoots( const ContentPackList& list )
    {
        vector<string> listPackRoot;
        for ( const ContentPackList::Entry& pack : list.getPacks() )
        {
            listPackRoot.push_back( pack._packRoot );
        }
        return listPackRoot;
    }

    /** @brief 팩 루트 → 매니페스트 글 표로 목록을 읽습니다. 표에 없는 팩은 매니페스트가 없는 팩이다. */
    expected<ContentPackList> loadFromTexts( string_view gamePackRoot, const vector<pair<string, string>>& listManifest, const vector<string>& listDLCPackRoot = {} )
    {
        return ContentPackList::loadWith( gamePackRoot, listDLCPackRoot, [&listManifest]( string_view packRoot ) -> expected<ContentPackManifest>
        {
            for ( const auto& [pack, text] : listManifest )
            {
                if ( pack == packRoot )
                    return ContentPackManifest::parseText( text, pack );
            }
            return sw::unexpected( Error{ Error::Type::NotFound, "the pack has no readable manifest", packRoot } );
        } );
    }

    /** @brief 종류 찾기 케이스의 GUID 풀기입니다. 표에 없는 GUID 는 없는 에셋이다. */
    optional<string> resolveTestAsset( const AssetGUID& guid )
    {
        static constexpr pair<string_view, string_view> kArrAsset[] = {
            {"0000000000000000000000000000a001", "game/hub/hub.items.xml"},
            {"0000000000000000000000000000a002",    "game/a/a.quests.xml"},
            {"0000000000000000000000000000a003",     "game/a/a.items.xml"},
            {"0000000000000000000000000000a004",    "game/b/b.quests.xml"},
            {"0000000000000000000000000000a005",       "game/b/crops.xml"},
        };
        const string text = guid.toString();
        for ( const auto& [guidText, assetID] : kArrAsset )
        {
            if ( guidText == text )
                return string{ assetID };
        }
        return nullopt;
    }

    /** @brief @p list 에서 종류 @p type 을 위 표로 찾습니다. */
    expected<ContentPackList::TypeMatch> findTestType( const ContentPackList& list, string_view type, string_view owner )
    {
        return list.findType( type, owner, SW_DELEGATE_FUNCTION( ContentPackList::ResolveAssetDelegate, &resolveTestAsset ) );
    }
} // namespace

/**
 * @brief [ContentPackListTest] 공통 사례 파일(`ContentPackListCases.json`)마다 파이썬 `read_pack_list`(`Scripts/Test/assets/test_pack_files.py`)와 같은 목록 · 자동화 전용 팩을 낸다
 * @details 두 쪽 규칙이 갈리면 두 테스트 가운데 하나가 진다.
 */
SW_TEST_CASE( ContentPackListTest, SharedCasesMatchThePythonTool )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( document.loadFromFile( ProcessRoots::get()._project.join( "Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json" ) ) );
    const JSONValue listCase = document.getRoot().get( "_listCase" );
    SW_REQUIRE_TRUE( listCase.isArray() && listCase.size() > 0 );
    for ( size_t caseIndex = 0; caseIndex < listCase.size(); ++caseIndex )
    {
        const JSONValue              testCase  = listCase.at( caseIndex );
        const string                 name      = testCase.get( "_name" ).asString();
        const JSONValue              manifests = testCase.get( "_listManifest" );
        vector<pair<string, string>> listManifest;
        for ( size_t index = 0; index < manifests.size(); ++index )
        {
            listManifest.emplace_back( manifests.at( index ).get( "_pack" ).asString(), manifests.at( index ).get( "_text" ).asString() );
        }
        const expected<ContentPackList> list = loadFromTexts( testCase.get( "_game" ).asString(), listManifest );
        if ( testCase.get( "_bError" ).read<bool>() == true )
        {
            SW_EXPECT_FALSE_MSG( list.has_value(), name.c_str() );
            continue;
        }
        SW_REQUIRE_TRUE_MSG( list.has_value(), name.c_str() );
        const vector<string> listActual = collectRoots( *list );
        vector<string>       listActualAutomation;
        for ( const ContentPackList::Entry& pack : list->getPacks() )
        {
            if ( pack._manifest.isAutomationOnly() )
                listActualAutomation.push_back( pack._packRoot );
        }
        vector<string>  listExpected;
        vector<string>  listExpectedAutomation;
        const JSONValue expectedPacks      = testCase.get( "_listPack" );
        const JSONValue expectedAutomation = testCase.get( "_listAutomationOnly" );
        for ( size_t index = 0; index < expectedPacks.size(); ++index )
        {
            listExpected.push_back( expectedPacks.at( index ).asString() );
        }
        for ( size_t index = 0; index < expectedAutomation.size(); ++index )
        {
            listExpectedAutomation.push_back( expectedAutomation.at( index ).asString() );
        }
        SW_EXPECT_TRUE_MSG( listActual == listExpected, name.c_str() );
        SW_EXPECT_TRUE_MSG( listActualAutomation == listExpectedAutomation, name.c_str() );
        SW_EXPECT_EQUAL( listExpected.front(), ContentPackListTestAccess::getGamePackRoot( *list ) );
    }
}

/** @brief [ContentPackListTest] 종류 찾기는 목록 전체를 한 매니페스트처럼 본다 — 소유 줄이 공용 줄을 대신하고(다른 소유는 공용 줄 그대로), 두 팩이 같은 줄이면 오류 */
SW_TEST_CASE( ContentPackListTest, FindTypeLooksAtEveryPackOfTheGame )
{
    vector<pair<string, string>> listManifest;
    listManifest.emplace_back( "game/hub", R"(<ContentPack><Depends pack="game/a"/><Depends pack="game/b"/><Data asset="0000000000000000000000000000a001"/></ContentPack>)" );
    listManifest.emplace_back( "game/a", R"(<ContentPack><Data owner="a" asset="0000000000000000000000000000a002"/><Data type="crops" owner="a" folder="data/crops"/>)"
                                         R"(<Data owner="a" asset="0000000000000000000000000000a003"/></ContentPack>)" );
    listManifest.emplace_back( "game/b", R"(<ContentPack><Data owner="b" asset="0000000000000000000000000000a004"/><Data owner="a" asset="0000000000000000000000000000a005"/></ContentPack>)" );
    const expected<ContentPackList> list = loadFromTexts( "game/hub", listManifest );
    SW_REQUIRE_TRUE( list.has_value() );

    const expected<ContentPackList::TypeMatch> shared = findTestType( *list, "items", {} );
    SW_REQUIRE_TRUE( shared.has_value() );
    SW_EXPECT_EQUAL( string{ "game/hub" }, *shared->_pPackRoot );

    const expected<ContentPackList::TypeMatch> replaced = findTestType( *list, "items", "a" ); // 공용과 소유 둘 다 — 소유 줄이다
    SW_REQUIRE_TRUE( replaced.has_value() );
    SW_EXPECT_EQUAL( string{ "game/a" }, *replaced->_pPackRoot );
    const expected<ContentPackList::TypeMatch> kept = findTestType( *list, "items", "b" ); // 소유 줄이 없는 묶음은 공용 줄 그대로다
    SW_REQUIRE_TRUE( kept.has_value() );
    SW_EXPECT_EQUAL( string{ "game/hub" }, *kept->_pPackRoot );
    SW_EXPECT_TRUE( findTestType( *list, "crops", "a" ).error().type() == Error::Type::AlreadyExists ); // 두 팩이 같은 (종류, 소유)
    SW_EXPECT_TRUE( findTestType( *list, "dialogues", {} ).error().type() == Error::Type::NotFound );

    const expected<ContentPackList::TypeMatch> owned = findTestType( *list, "quests", "b" );
    SW_REQUIRE_TRUE( owned.has_value() );
    SW_EXPECT_EQUAL( string{ "game/b" }, *owned->_pPackRoot );

    SW_EXPECT_TRUE( list->contains( "GAME/B/" ) );
    SW_EXPECT_FALSE( list->contains( "common" ) );
}

/** @brief [ContentPackListTest] 한 팩 안의 같은 (종류, 소유) 두 줄은 오류다. 색인에 없는 GUID 줄은 못 찾은 종류의 까닭으로 알린다 */
SW_TEST_CASE( ContentPackListTest, FindTypeRejectsATypeListedTwiceInOnePack )
{
    vector<pair<string, string>> listManifest;
    listManifest.emplace_back( "game/b", R"(<ContentPack><Data asset="0000000000000000000000000000a005"/><Data type="crops" folder="data/crops"/><Data asset="0000000000000000000000000000afff"/></ContentPack>)" );
    const expected<ContentPackList> list = loadFromTexts( "game/b", listManifest );
    SW_REQUIRE_TRUE( list.has_value() );
    SW_EXPECT_TRUE( findTestType( *list, "crops", {} ).error().type() == Error::Type::AlreadyExists );
    const expected<ContentPackList::TypeMatch> unknown = findTestType( *list, "items", {} );
    SW_REQUIRE_FALSE( unknown.has_value() );
    SW_EXPECT_TRUE( unknown.error().type() == Error::Type::NotFound );
    SW_EXPECT_TRUE( StringUtil::contains( unknown.error().message(), "asset index" ) );
}

/** @brief [ContentPackListTest] 데이터 종류는 파일 접미사다(접미사가 없으면 줄기). 매니페스트는 파일 줄에 종류를 적지 못하고 폴더 줄에는 꼭 적는다 */
SW_TEST_CASE( ContentPackListTest, TypeIsTheFileSuffix )
{
    SW_EXPECT_EQUAL( string{ "monsters" }, ContentPackManifest::makeAssetType( "game/definitions/a/a.monsters.xml" ) );
    SW_EXPECT_EQUAL( string{ "monsters" }, ContentPackManifest::makeAssetType( "game/definitions/a/a.b.monsters.xml" ) );
    SW_EXPECT_EQUAL( string{ "flags" }, ContentPackManifest::makeAssetType( "engine/definitions/flags.xml" ) );

    const auto isValid = []( string_view text )
    { return ContentPackManifest::parseText( text, "test" ).has_value(); };
    SW_EXPECT_TRUE( isValid( R"(<ContentPack><Data owner="a" asset="0000000000000000000000000000a001"/><Data type="appearance" folder="data/a"/></ContentPack>)" ) );
    SW_EXPECT_FALSE( isValid( R"(<ContentPack><Data type="items" asset="0000000000000000000000000000a001"/></ContentPack>)" ) );
    SW_EXPECT_FALSE( isValid( R"(<ContentPack><Data folder="data/a"/></ContentPack>)" ) );
    SW_EXPECT_FALSE( isValid( R"(<ContentPack><Data type="appearance" folder="data/a" asset="0000000000000000000000000000a001"/></ContentPack>)" ) );
    SW_EXPECT_FALSE( isValid( R"(<ContentPack><Data owner="a"/></ContentPack>)" ) );
}

/** @brief [ContentPackListTest] 붙은 DLC 팩은 본편 팩을 모두 담은 뒤에 이어지고 제 의존도 따라간다 — 본편 차례는 DLC 와 상관없이 같다 */
SW_TEST_CASE( ContentPackListTest, DLCPacksFollowTheBaseGamePacks )
{
    vector<pair<string, string>> listManifest;
    listManifest.emplace_back( "game", R"(<ContentPack><Depends pack="common"/></ContentPack>)" );
    listManifest.emplace_back( "common", R"(<ContentPack><Depends pack="engine"/></ContentPack>)" );
    listManifest.emplace_back( "engine", "<ContentPack/>" );
    listManifest.emplace_back( "dlc/summer", R"(<ContentPack dlcAppID="20"><Depends pack="game"/><Depends pack="dev/dlc/summer" automationOnly="true"/></ContentPack>)" );
    listManifest.emplace_back( "dev/dlc/summer", R"(<ContentPack automationOnly="true"/>)" );
    listManifest.emplace_back( "dlc/winter", R"(<ContentPack dlcAppID="10"/>)" );

    const vector<string> listDLC = ContentPackList::selectDLCPackRoots( { "dlc/winter", "game", "dev/dlc/summer", "dlc/summer" } );
    SW_EXPECT_TRUE( ( listDLC == vector<string>{ "dlc/summer", "dlc/winter" } ) );
    const expected<ContentPackList> list = loadFromTexts( "game", listManifest, listDLC );
    SW_REQUIRE_TRUE( list.has_value() );
    SW_EXPECT_TRUE( ( collectRoots( *list ) == vector<string>{ "game", "common", "engine", "dlc/summer", "dev/dlc/summer", "dlc/winter" } ) );
    SW_EXPECT_EQUAL( 20u, list->getPacks()[3]._manifest.getDLCAppID() );
}

/** @brief [ContentPackListTest] 두 DLC 가 같은 AppID 를 적으면 오류다 — 하나를 산 플레이어에게 둘 다 붙는다 */
SW_TEST_CASE( ContentPackListTest, TwoDLCPacksCannotShareAnAppID )
{
    vector<pair<string, string>> listManifest;
    listManifest.emplace_back( "game", "<ContentPack/>" );
    listManifest.emplace_back( "dlc/summer", R"(<ContentPack dlcAppID="10"/>)" );
    listManifest.emplace_back( "dlc/winter", R"(<ContentPack dlcAppID="10"/>)" );
    const expected<ContentPackList> list = loadFromTexts( "game", listManifest, { "dlc/summer", "dlc/winter" } );
    SW_REQUIRE_FALSE( list.has_value() );
    SW_EXPECT_TRUE( list.error().type() == Error::Type::AlreadyExists );
}

/** @brief [ContentPackListTest] DLC 팩은 AppID 를 꼭 적고 다른 팩(그 DLC 의 개발 전용 팩 포함)은 적지 못한다. DLC 를 의존으로 적은 팩은 오류다 — 사지 않은 플레이어가 그 팩 없이 기동한다 */
SW_TEST_CASE( ContentPackListTest, OnlyDLCPacksCarryAnAppID )
{
    const auto isValid = []( string_view packRoot, string_view text )
    {
        const expected<ContentPackManifest> manifest = ContentPackManifest::parseText( text, packRoot );
        return manifest.has_value() && manifest->validateForPack( packRoot ).has_value();
    };
    SW_EXPECT_TRUE( isValid( "dlc/winter", R"(<ContentPack dlcAppID="10"/>)" ) );
    SW_EXPECT_FALSE( isValid( "dlc/winter", "<ContentPack/>" ) );
    SW_EXPECT_FALSE( isValid( "DLC/Winter/", R"(<ContentPack dlcAppID="0"/>)" ) );
    SW_EXPECT_FALSE( isValid( "game", R"(<ContentPack dlcAppID="10"/>)" ) );
    SW_EXPECT_FALSE( isValid( "dev/dlc/winter", R"(<ContentPack dlcAppID="10"/>)" ) );
    SW_EXPECT_TRUE( isValid( "dev/dlc/winter", R"(<ContentPack automationOnly="true"/>)" ) );
    SW_EXPECT_FALSE( isValid( "game", R"(<ContentPack><Depends pack="dlc/winter"/></ContentPack>)" ) );
    SW_EXPECT_FALSE( isValid( "dlc/summer", R"(<ContentPack dlcAppID="20"><Depends pack="dlc/winter"/></ContentPack>)" ) );
}

/** @brief [ContentPackListTest] 팩마다 한 줄인 종류는 목록 차례로 모든 팩의 것을 준다 — 아무 팩도 적지 않았으면 빈 목록, 소유를 단 줄은 오류 */
SW_TEST_CASE( ContentPackListTest, TypeInEveryPackFollowsThePackOrder )
{
    vector<pair<string, string>> listManifest;
    listManifest.emplace_back( "game/hub", R"(<ContentPack><Depends pack="game/a"/><Depends pack="game/b"/><Data type="minigames" folder="data/m"/><Data type="quests" folder="data/q"/></ContentPack>)" );
    listManifest.emplace_back( "game/a", R"(<ContentPack><Data type="quests" owner="a" folder="data/q"/></ContentPack>)" );
    listManifest.emplace_back( "game/b", R"(<ContentPack><Data type="minigames" folder="data/m"/></ContentPack>)" );
    const expected<ContentPackList> list = loadFromTexts( "game/hub", listManifest );
    SW_REQUIRE_TRUE( list.has_value() );

    const expected<vector<string>> listMinigame = list->resolveTypeInEveryPack( "minigames" );
    SW_REQUIRE_TRUE( listMinigame.has_value() );
    SW_EXPECT_TRUE( ( *listMinigame == vector<string>{ "game/hub/data/m", "game/b/data/m" } ) );
    const expected<vector<string>> listCrop = list->resolveTypeInEveryPack( "crops" );
    SW_REQUIRE_TRUE( listCrop.has_value() );
    SW_EXPECT_TRUE( listCrop->empty() );
    SW_EXPECT_TRUE( list->resolveTypeInEveryPack( "quests" ).error().type() == Error::Type::InvalidArgument );
}

/** @brief [ContentPackListTest] 데이터 줄은 제 팩의 에셋만 가리킨다 — 다른 팩의 에셋 · 팩 루트 자체 · 이름만 같은 이웃 팩은 오류, 팩 안이면 그 id */
SW_TEST_CASE( ContentPackListTest, EntryAssetMustLieInsideItsPack )
{
    ContentPackEntry entry;
    entry._guid = AssetGUID::tryParse( "0000000000000000000000000000a001" );
    SW_REQUIRE_TRUE( entry._guid.has_value() );

    const expected<string> inside = ContentPackManifest::makeEntryID( "game/", entry, string{ "game/definitions/velmora/velmora.quests.xml" } );
    SW_REQUIRE_TRUE( inside.has_value() );
    SW_EXPECT_EQUAL( string{ "game/definitions/velmora/velmora.quests.xml" }, *inside );

    SW_EXPECT_TRUE( ContentPackManifest::makeEntryID( "game", entry, string{ "common/data/quests.xml" } ).error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( ContentPackManifest::makeEntryID( "game", entry, string{ "gameextra/data/quests.xml" } ).error().type() == Error::Type::InvalidArgument );
    SW_EXPECT_TRUE( ContentPackManifest::makeEntryID( "game", entry, string{ "game" } ).error().type() == Error::Type::InvalidArgument );
}

SW_TEST_FILE_END()
