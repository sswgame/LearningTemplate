#include "pch.h"

#include "Core/Container/string.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"

#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Editor/Base/Config/EditorThemeTokens.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorThemeTokenBase )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorThemeTokensTestAccess @brief `EditorThemeTokens` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorThemeTokensTestAccess
    {
        static constexpr const utf8* kLoadThemeFile = "loadThemeFile";

        static expected<EditorThemeConfig> loadThemeFile( const DiskPath& absolutePath ) { return test::ReflectedMethod<expected<EditorThemeConfig>( const DiskPath& )>::callStatic<EditorThemeTokens>( kLoadThemeFile, absolutePath ); }
    };

    struct EditorThemeTokenBaseTestUtil
    {
        static constexpr string_view kParent = R"({
            "_name": "parentset", "_displayName": "Parent",
            "_color": { "Base.Text": "#FFFFFF", "Base.Back": "#000000" },
            "_metric": { "Typography.FontSize": 14, "Typography.IconScale": 1, "Layout.Density": 1, "Spacing.Gap": 4 }
        })";

        [[nodiscard]] static AbsolutePath writeTheme( string_view name, string_view text )
        {
            fixed_string<constant::buffer::kMax256> fileName;
            formatstring( fileName, "%#%#", name, EditorThemeTokens::kExtension );
            const AbsolutePath path = test::TestRunner::makeScratchPath( fileName );
            return FileUtil::writeFile( path, text ).has_value() ? path : AbsolutePath{};
        }
    };
    using Util = EditorThemeTokenBaseTestUtil;
} // namespace

/** @brief [EditorThemeTokenBaseTest] 자식 벌은 다른 값만 적는다 — 적은 키는 자식 값, 나머지는 부모 값이고 이름은 물려받지 않는다 */
SW_TEST_CASE( EditorThemeTokenBaseTest, ChildOverridesOnlyWrittenKeys )
{
    SW_REQUIRE_FALSE( Util::writeTheme( "parentset", Util::kParent ).empty() );
    const AbsolutePath childPath = Util::writeTheme( "childset", R"({
        "_name": "childset", "_displayName": "Child", "_base": "parentset.tokens.json",
        "_color": { "Base.Back": "#102030" },
        "_metric": { "Spacing.Gap": 8 }
    })" );
    SW_REQUIRE_FALSE( childPath.empty() );

    const expected<EditorThemeConfig> loaded = EditorThemeTokensTestAccess::loadThemeFile( childPath );
    SW_REQUIRE_TRUE_MSG( loaded.has_value(), loaded.has_value() ? string_view{} : loaded.error().message() );
    const EditorThemeConfig& config = *loaded;
    SW_EXPECT_EQUAL( string( "childset" ), config._name );
    const float32* pGap = config.findMetric( hashed_string( "Spacing.Gap" ) );
    SW_REQUIRE_NOT_NULL( pGap );
    SW_EXPECT_NEAR( 8.0f, *pGap, 0.0f );
    const float32* pFontSize = config.findMetric( hashed_string( "Typography.FontSize" ) );
    SW_REQUIRE_NOT_NULL( pFontSize );
    SW_EXPECT_NEAR( 14.0f, *pFontSize, 0.0f );

    // 키 묶음은 부모와 같다 — 벌끼리의 키 대조가 그대로 돈다.
    const expected<EditorThemeConfig> parentConfig = EditorThemeTokensTestAccess::loadThemeFile( test::TestRunner::makeScratchPath( "parentset.tokens.json" ) );
    SW_REQUIRE_TRUE( parentConfig.has_value() );
    string mismatchKey;
    SW_EXPECT_FALSE( EditorThemeTokens::tryGetKeyMismatch( *parentConfig, config, mismatchKey ) );
}

/** @brief [EditorThemeTokenBaseTest] 없는 부모와 순환은 읽기 실패다(설정 층의 `_base` 규칙). 자식 칸만으로 읽지 않는다 */
SW_TEST_CASE( EditorThemeTokenBaseTest, MissingParentAndCycleFail )
{
    const AbsolutePath orphanPath = Util::writeTheme( "orphanset", R"({ "_name": "orphanset", "_base": "nosuchset.tokens.json", "_color": { "Base.Text": "#FFFFFF" }, "_metric": { "Spacing.Gap": 8 } })" );
    SW_REQUIRE_FALSE( orphanPath.empty() );
    SW_EXPECT_LOG( "Config.BaseMissing" );
    const expected<EditorThemeConfig> orphan = EditorThemeTokensTestAccess::loadThemeFile( orphanPath );
    SW_REQUIRE_FALSE( orphan.has_value() );
    SW_EXPECT_TRUE( orphan.error().type() == Error::Type::InvalidArgument );

    SW_REQUIRE_FALSE( Util::writeTheme( "cycleb", R"({ "_name": "cycleb", "_base": "cyclea.tokens.json" })" ).empty() );
    const AbsolutePath cyclePath = Util::writeTheme( "cyclea", R"({ "_name": "cyclea", "_base": "cycleb.tokens.json" })" );
    SW_REQUIRE_FALSE( cyclePath.empty() );
    SW_EXPECT_LOG( "Config.BaseCycle" );
    const expected<EditorThemeConfig> cycle = EditorThemeTokensTestAccess::loadThemeFile( cyclePath );
    SW_REQUIRE_FALSE( cycle.has_value() );
    SW_EXPECT_TRUE( cycle.error().type() == Error::Type::InvalidArgument );
}

/** @brief [EditorThemeTokenBaseTest] 이름을 빠뜨린 자식은 부모 이름을 물려받으므로 파일 이름과 맞지 않아 읽기 실패다 */
SW_TEST_CASE( EditorThemeTokenBaseTest, ChildWithoutNameFails )
{
    SW_REQUIRE_FALSE( Util::writeTheme( "namedparent", R"({ "_name": "namedparent", "_color": { "Base.Text": "#FFFFFF" }, "_metric": { "Typography.FontSize": 14, "Typography.IconScale": 1, "Layout.Density": 1 } })" ).empty() );
    const AbsolutePath childPath = Util::writeTheme( "namelesschild", R"({ "_base": "namedparent.tokens.json", "_color": { "Base.Text": "#000000" } })" );
    SW_REQUIRE_FALSE( childPath.empty() );
    const expected<EditorThemeConfig> child = EditorThemeTokensTestAccess::loadThemeFile( childPath );
    SW_REQUIRE_FALSE( child.has_value() );
    SW_EXPECT_TRUE( child.error().message().find( "_name" ) != string_view::npos );
}

SW_TEST_FILE_END()
