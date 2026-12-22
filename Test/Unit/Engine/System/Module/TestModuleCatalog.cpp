#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Engine/System/Module/ModuleCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModuleCatalog )

using namespace sw;

namespace
{
    struct ModuleCatalogTestUtil
    {
        /** @brief 모듈 표의 `module` 줄 하나입니다(`resolve_modules.py` 머리말의 칸 순서). 까닭이 비면 그 실행에서 켜져 있습니다. */
        static string makeLine( const utf8* pName, const utf8* pKind = "Kit", const utf8* pDependencies = "", const utf8* pClientReason = "", const utf8* pServerReason = "" )
        {
            StringBuilder<constant::buffer::kMax512> line;
            line.appendFormat( "module\t%#\t%#\t1.2.3\t1\t-\t%#\t%#\t%#\tdesc\n", pName, pKind, pDependencies, pClientReason, pServerReason );
            return string( line.view() );
        }

        /** @brief `makeLine` 줄들을 이어 표 하나로 만듭니다(`sw::string` 에는 `operator+` 가 없다). */
        static string makeTable( std::initializer_list<string> listLine )
        {
            string table;
            for ( const string& line : listLine )
            {
                table += line;
            }
            return table;
        }

        static void parse( ModuleCatalog& catalog, const string& table )
        {
            const expected<void> parsed = catalog.parseTable( table, {} );
            SW_REQUIRE_TRUE_MSG( parsed.has_value(), describe( parsed ).c_str() );
        }

        /** @brief 실패한 결과의 글(`문장: 대상`)입니다. 성공이면 빈 글입니다. */
        static string describe( const expected<void>& result ) { return result.has_value() ? string() : toString( result.error() ); }

        static ModuleResolution selectClient( const ModuleCatalog& catalog )
        {
            ModuleResolution resolution;
            catalog.select( static_cast<uint8>( ModuleTarget::Client ), resolution );
            return resolution;
        }
    };
    using Util = ModuleCatalogTestUtil;
} // namespace

// ---------------------------------------------------------------------- 판

SW_TEST_CASE( ModuleVersionTest, ParsesOnlyThreeNumbers )
{
    ModuleVersion version;
    SW_REQUIRE_TRUE( ModuleVersion::parse( "1.20.3", version ) );
    SW_EXPECT_EQUAL( 20u, version._minor );
    SW_EXPECT_TRUE( version.toString() == "1.20.3" );
    SW_EXPECT_FALSE( ModuleVersion::parse( "", version ) );
    SW_EXPECT_FALSE( ModuleVersion::parse( "1.2", version ) );
    SW_EXPECT_FALSE( ModuleVersion::parse( "1.2.3.4", version ) );
    SW_EXPECT_FALSE( ModuleVersion::parse( "1..3", version ) );
    SW_EXPECT_FALSE( ModuleVersion::parse( "1.2.", version ) );
    SW_EXPECT_FALSE( ModuleVersion::parse( "a.b.c", version ) );
    SW_EXPECT_FALSE( ModuleVersion::parse( "99999999.0.0", version ) );
}

SW_TEST_CASE( ModuleVersionTest, ComparesMajorThenMinorThenPatch )
{
    const ModuleVersion version{ 2, 3, 4 };
    SW_EXPECT_TRUE( version.isAtLeast( ModuleVersion{ 2, 3, 4 } ) );
    SW_EXPECT_TRUE( version.isAtLeast( ModuleVersion{ 1, 9, 9 } ) );
    SW_EXPECT_TRUE( version.isAtLeast( ModuleVersion{ 2, 2, 9 } ) );
    SW_EXPECT_FALSE( version.isAtLeast( ModuleVersion{ 2, 3, 5 } ) );
    SW_EXPECT_FALSE( version.isAtLeast( ModuleVersion{ 3, 0, 0 } ) );
}

// ---------------------------------------------------------------------- 모듈 표

SW_TEST_CASE( ModuleCatalogTest, ParsesATable )
{
    ModuleCatalog catalog;
    // 빌드(Windows)가 쓴 CRLF 와, `ProcessRoots` 가 읽는 앞 두 줄을 함께 둔다.
    Util::parse( catalog, "source\tD:/x\r\ngame\tHub\r\nresolve\tpython\t-m\tScripts\r\n"
                          "module\tGame_Kit\tKit\t1.2.3\t0\t1\tBase,GameFramework\t\tnot built for the Server target\tdesc\r\n" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, catalog.getManifestCount() );
    const ModuleManifest* const pManifest = catalog.findManifest( "Game_Kit" );
    SW_REQUIRE_TRUE( pManifest != nullptr );
    SW_EXPECT_TRUE( pManifest->_kind == ModuleKind::Kit );
    SW_EXPECT_EQUAL( 2u, pManifest->_version._minor );
    SW_EXPECT_FALSE( pManifest->_bEnabledByDefault );
    SW_EXPECT_TRUE( pManifest->_bHasOverride && pManifest->_bOverrideEnabled );
    const vector<string> listDependency{ "Base", "GameFramework" };
    SW_EXPECT_TRUE( pManifest->_listDependency == listDependency );
    SW_EXPECT_TRUE( pManifest->_clientOffReason.empty() );
    SW_EXPECT_TRUE( pManifest->_serverOffReason == "not built for the Server target" );
    SW_EXPECT_TRUE( pManifest->_description == "desc" );
    const vector<string> listCommand{ "python", "-m", "Scripts" };
    SW_EXPECT_TRUE( catalog.getPreviewCommand() == listCommand );
}

SW_TEST_CASE( ModuleCatalogTest, BrokenLinesAreErrors )
{
    for ( const utf8* pLine : { "modul\tA\tKit\t1.0.0\t1\t-\t\t\t\t",   // 모르는 줄
                                "module\tA\tKit\t1.0.0\t1\t-\t\t\t",     // 칸 부족
                                "module\tA\tKitt\t1.0.0\t1\t-\t\t\t\t", // 모르는 종류
                                "module\tA\tKit\t1.0\t1\t-\t\t\t\t",    // 판
                                "module\tA\tKit\t1.0.0\ty\t-\t\t\t\t" } ) // 깃발
    {
        ModuleCatalog catalog;
        SW_EXPECT_FALSE_MSG( catalog.parseTable( pLine, {} ).has_value(), pLine );
    }
    ModuleCatalog twice;
    const string  error = Util::describe( twice.parseTable( Util::makeTable( { Util::makeLine( "A" ), Util::makeLine( "A" ) } ), {} ) );
    SW_EXPECT_TRUE( error.find( "declared twice" ) != string::npos );
}

SW_TEST_CASE( ModuleCatalogTest, SelectKeepsTableOrderAndFollowsTheHostTarget )
{
    ModuleCatalog catalog;
    Util::parse( catalog, Util::makeTable( { Util::makeLine( "Base" ), Util::makeLine( "ClientOnly", "Kit", "Base", "", "not built for the Server target" ),
                                             Util::makeLine( "Zed", "Kit", "", "disabled by default", "disabled by default" ),
                                             Util::makeLine( "Ask", "Kit", "", "disabled by the project", "disabled by the project" ) } ) );
    const ModuleResolution client = Util::selectClient( catalog );
    const vector<string>   listClient{ "Base", "ClientOnly" };
    SW_EXPECT_TRUE( client._listLoadOrder == listClient );
    SW_REQUIRE_EQUAL( size_t{ 2 }, client._listInactive.size() );
    SW_EXPECT_TRUE( client._listInactive[0]._name == "Ask" ); // 이름 순이다
    SW_EXPECT_TRUE( client._listInactive[1]._reason == "disabled by default" );

    ModuleResolution server;
    catalog.select( static_cast<uint8>( ModuleTarget::Server ), server );
    SW_EXPECT_TRUE( server.isActive( "Base" ) );
    SW_EXPECT_FALSE( server.isActive( "ClientOnly" ) );
}

// 매니페스트에서 끈 개발 기능은 로드 목록에 들지 않는다 — DLL 이 오르지 않아 등록(`SW_DEV_FEATURE`)이 없고 붙은 것도 없다(풀기는 `DevFeatureRegistryTest` 가 본다).
SW_TEST_CASE( ModuleCatalogTest, DisabledDevFeatureIsNotLoaded )
{
    ModuleCatalog catalog;
    Util::parse( catalog, Util::makeLine( "DevFeature_Off", "DevFeature", "", "disabled by default", "disabled by default" ) );
    SW_EXPECT_TRUE( Util::selectClient( catalog )._listLoadOrder.empty() );
}

/** @brief [ModuleCatalogTest] 하나만 남기면 그 모듈과 건너 의존이 로드 순서대로 남고, 켜진 모듈이 아닌 이름이면 비어 있다(테스트 자식이 여는 모듈) */
SW_TEST_CASE( ModuleCatalogTest, KeepOnlyLeavesTheModuleAndItsDependencies )
{
    ModuleCatalog catalog;
    Util::parse( catalog, Util::makeTable( { Util::makeLine( "Base" ), Util::makeLine( "Middle", "Kit", "Base" ), Util::makeLine( "Other", "Kit", "Base" ),
                                             Util::makeLine( "Top", "Kit", "Middle" ) } ) );

    ModuleResolution resolution = Util::selectClient( catalog );
    ModuleResolution kept       = resolution;
    kept.keepOnly( catalog, "Top" );
    const vector<string> listExpected{ "Base", "Middle", "Top" };
    SW_EXPECT_TRUE( kept._listLoadOrder == listExpected );
    resolution.keepOnly( catalog, "Engine" );
    SW_EXPECT_TRUE( resolution._listLoadOrder.empty() );
}

SW_TEST_CASE( ModuleCatalogTest, MissingTableIsAnError )
{
    SW_EXPECT_LOG( "File.NotFound" );
    ModuleCatalog catalog;
    const string  error = Util::describe( catalog.loadTable( test::makeScratchPath( "SwNoSuchModuleTable.txt" ) ) );
    SW_EXPECT_TRUE( error.find( "cannot be read" ) != string::npos );
}

SW_TEST_FILE_END()
