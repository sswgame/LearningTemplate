#include "pch.h"

#include "Engine/Data/Asset/AssetPackIndex.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAssetPackIndex )

using namespace sw;

SW_TEST_CASE( AssetPackIndexTest, TextIsSortedByGUIDAndReadsBack )
{
    const AssetGUID low  = *AssetGUID::tryParse( "00000000000000000000000000000001" );
    const AssetGUID high = *AssetGUID::tryParse( "ff000000000000000000000000000000" );
    AssetPackIndex  index;
    index._listEntry.push_back( AssetIndexEntry{ high, "prefabs/b.prefab.xml" } );
    index._listEntry.push_back( AssetIndexEntry{ low, "textures/a.dds" } );
    index._listRedirect.push_back( AssetIdentityRedirect{ AssetGUID::create(), low } );
    const expected<string> text = index.makeText();
    SW_REQUIRE_TRUE( text.has_value() );
    SW_EXPECT_TRUE( text->find( "00000000000000000000000000000001" ) < text->find( "ff000000000000000000000000000000" ) ); // 같은 입력은 같은 바이트

    const expected<AssetPackIndex> read = AssetPackIndex::parseText( *text, "test" );
    SW_REQUIRE_TRUE( read.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, read->_listEntry.size() );
    SW_EXPECT_TRUE( read->_listEntry[0]._guid == low );
    SW_EXPECT_EQUAL( string( "textures/a.dds" ), read->_listEntry[0]._assetID );
    SW_EXPECT_EQUAL( string( "prefabs/b.prefab.xml" ), read->_listEntry[1]._assetID );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read->_listRedirect.size() ); // 정체성 대체 줄도 색인이 나른다
    SW_EXPECT_TRUE( read->_listRedirect[0]._from == index._listRedirect[0]._from );
    SW_EXPECT_TRUE( read->_listRedirect[0]._to == low );
}

/** @brief [AssetPackIndexTest] 도메인 팩의 글은 도메인을 뺀 경로를 적고, 같은 도메인으로 읽으면 전체 에셋 id 다. 그 도메인 밖의 줄은 쓰지 않는다 */
SW_TEST_CASE( AssetPackIndexTest, DomainIsLeftOutOfTheTextOnly )
{
    AssetPackIndex index;
    index._listEntry.push_back( AssetIndexEntry{ AssetGUID::create(), "game/x/textures/a.dds" } );
    const expected<string> text = index.makeText( "game/x" );
    SW_REQUIRE_TRUE( text.has_value() );
    SW_EXPECT_TRUE( text->find( "path=\"textures/a.dds\"" ) != string::npos );
    const expected<AssetPackIndex> read = AssetPackIndex::parseText( *text, "test", "game/x" );
    SW_REQUIRE_TRUE( read.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read->_listEntry.size() );
    SW_EXPECT_EQUAL( string( "game/x/textures/a.dds" ), read->_listEntry[0]._assetID );
    SW_EXPECT_FALSE( index.makeText( "game/y" ).has_value() );
}

SW_TEST_CASE( AssetPackIndexTest, RefusesRepeatedLinesAndOtherShapes )
{
    const AssetGUID guid = AssetGUID::create();
    AssetPackIndex  repeatedGUID;
    repeatedGUID._listEntry.push_back( AssetIndexEntry{ guid, "a.xml" } );
    repeatedGUID._listEntry.push_back( AssetIndexEntry{ guid, "b.xml" } );
    SW_EXPECT_FALSE( repeatedGUID.makeText().has_value() );

    AssetPackIndex repeatedPath;
    repeatedPath._listEntry.push_back( AssetIndexEntry{ AssetGUID::create(), "a.xml" } );
    repeatedPath._listEntry.push_back( AssetIndexEntry{ AssetGUID::create(), "A.xml" } );
    SW_EXPECT_FALSE( repeatedPath.makeText().has_value() );

    SW_EXPECT_FALSE( AssetPackIndex::parseText( "<AssetIndex formatVersion=\"1\"/>", "newer" ).has_value() );
    SW_EXPECT_FALSE( AssetPackIndex::parseText( "<AssetIndex formatVersion=\"0\"><Asset guid=\"nope\" path=\"a.xml\"/></AssetIndex>", "bad guid" ).has_value() );
    SW_EXPECT_FALSE( AssetPackIndex::parseText( "<Other formatVersion=\"0\"/>", "other root" ).has_value() );
}

SW_TEST_FILE_END()
