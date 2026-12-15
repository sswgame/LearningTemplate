#include "pch.h"

#include "Engine/Content/AssetPath.h"
#include "Engine/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAssetPath )

// 에셋 경로 정규화와 도메인 표의 최장 일치 가르기.

using namespace sw;

SW_TEST_CASE( AssetPathTest, NormalizesAndRejectsEscapes )
{
    const optional<AssetPath> path = AssetPath::tryMake( "Common", ".\\Textures//Rock.DDS" );
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_EQUAL( string( "common" ), path->domain() );
    SW_EXPECT_EQUAL( string( "textures/rock.dds" ), path->relative() );

    SW_EXPECT_FALSE( AssetPath::tryMake( "", "" ).has_value() );
    SW_EXPECT_FALSE( AssetPath::tryMake( "", "../x" ).has_value() );
    SW_EXPECT_FALSE( AssetPath::tryMake( "", "a/../x" ).has_value() );
    SW_EXPECT_FALSE( AssetPath::tryMake( "", "/x" ).has_value() );
    SW_EXPECT_FALSE( AssetPath::tryMake( "", "C:/x" ).has_value() );
}

SW_TEST_CASE( DomainTableTest, SplitUsesLongestRegisteredDomain )
{
    DomainTable table;
    SW_REQUIRE_TRUE( table.add( "engine", 2, true ) );
    SW_REQUIRE_TRUE( table.add( "game/hub", 0, true ) );
    SW_REQUIRE_TRUE( table.add( "game", 5, true ) );
    SW_EXPECT_FALSE( table.add( "Engine", 9, true ) ); // 글자만 다른 같은 이름

    const optional<AssetPath> deep = table.split( "Game/Hub/maps/a.scene" );
    SW_REQUIRE_TRUE( deep.has_value() );
    SW_EXPECT_EQUAL( string( "game/hub" ), deep->domain() );
    SW_EXPECT_EQUAL( string( "maps/a.scene" ), deep->relative() );

    const optional<AssetPath> shallow = table.split( "game/other/x" );
    SW_REQUIRE_TRUE( shallow.has_value() );
    SW_EXPECT_EQUAL( string( "game" ), shallow->domain() );

    // 도메인 이름을 앞에 둔 다른 글자(`engineer/x`)는 도메인이 아니다.
    const optional<AssetPath> none = table.split( "engineer/x" );
    SW_REQUIRE_TRUE( none.has_value() );
    SW_EXPECT_FALSE( none->hasDomain() );

    SW_EXPECT_EQUAL( string( "game/hub" ), table.listByPriority().front()->_name );
}

/**
 * @brief [AssetPathTest] 도메인 가르기가 팩 머리 목록으로 두 마디 도메인을 고르고, 그 밖은 첫 마디를 도메인으로 보는지 검증
 * @details 음성 대조: 머리 목록 대신 `game` 만 보면 `dlc/winter/…` 가 한 마디 도메인 `dlc` 로 갈린다. 목록에 없는 `game` 은 한 마디 도메인이다(코드가 이름을 알지 않는다).
 */
SW_TEST_CASE( AssetPathTest, ParseDomainUsesPackHeadList )
{
    const vector<string> listPackDomain{ "game", "dlc" };

    const AssetDomainParts game = AssetPaths::parseDomain( "game/hub/maps/a.scene.xml", listPackDomain );
    SW_EXPECT_TRUE( game._kind == AssetDomainKind::Pack );
    SW_EXPECT_TRUE( game._head == "game" );
    SW_EXPECT_TRUE( game._domain == "game/hub" );
    SW_EXPECT_TRUE( game._relative == "maps/a.scene.xml" );

    const AssetDomainParts dlc = AssetPaths::parseDomain( "dlc/winter/b.mesh", listPackDomain );
    SW_EXPECT_TRUE( dlc._kind == AssetDomainKind::Pack );
    SW_EXPECT_TRUE( dlc._domain == "dlc/winter" );
    SW_EXPECT_TRUE( dlc._relative == "b.mesh" );

    const AssetDomainParts packOnly = AssetPaths::parseDomain( "game/hub", listPackDomain );
    SW_EXPECT_TRUE( packOnly._kind == AssetDomainKind::Pack );
    SW_EXPECT_TRUE( packOnly._domain == "game/hub" );
    SW_EXPECT_TRUE( packOnly._relative.empty() );

    const AssetDomainParts layer = AssetPaths::parseDomain( "common/prefabs/c.prefab.xml", listPackDomain );
    SW_EXPECT_TRUE( layer._kind == AssetDomainKind::Layer );
    SW_EXPECT_TRUE( layer._domain == "common" );
    SW_EXPECT_TRUE( layer._relative == "prefabs/c.prefab.xml" );

    const AssetDomainParts notListed = AssetPaths::parseDomain( "game/hub/a.xml", vector<string>{} );
    SW_EXPECT_TRUE( notListed._kind == AssetDomainKind::Layer );
    SW_EXPECT_TRUE( notListed._domain == "game" );

    const AssetDomainParts bare = AssetPaths::parseDomain( "redirects.xml", listPackDomain );
    SW_EXPECT_TRUE( bare._kind == AssetDomainKind::None );
    SW_EXPECT_TRUE( bare._domain.empty() );
    SW_EXPECT_TRUE( bare._relative == "redirects.xml" );

    const AssetDomainParts empty = AssetPaths::parseDomain( "", listPackDomain );
    SW_EXPECT_TRUE( empty._kind == AssetDomainKind::None );
    SW_EXPECT_TRUE( empty._relative.empty() );
}

SW_TEST_FILE_END()
