// EditorThemeKeys — 코드가 키로 가리키는 테마 토큰(`SW_THEME_COLOR` · `SW_THEME_COLOR_KEY` · `SW_THEME_METRIC`)과 데이터가 이름으로 가리키는 색(컴포넌트 아이콘 `Component.<이름>`)이
// 모든 토큰 벌에 있고, 벌에 있는 키는 코드나 데이터 어딘가가 쓴다.
// 코드의 오타 · 빠진 줄은 컴파일(`EditorThemeColorKey.h` 의 목록)과 벌 읽기(`EditorThemeTokens::loadTheme`)가 먼저 막는다 — 여기서는 데이터가 드는 색과 남은 줄을 본다.
#include "pch.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorComponentIconTable.h"
#include "Editor/Common/Config/EditorDefaultAssets.h"
#include "Editor/Common/Config/EditorThemeColorKey.h"
#include "Editor/Common/Config/EditorThemeConfig.h"
#include "Editor/Common/Config/EditorThemeTokens.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorThemeKeys )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct ThemeKeyScan
    {
        unordered_set<string> _uniqueColorKey;  ///< 코드의 색 매크로 호출(이름공간 리터럴, 키 리터럴) → `Ns.Key`
        unordered_set<string> _uniqueMetricKey; ///< 코드의 수치 매크로 호출
        string                _allText;         ///< 소스 전체 — 매크로 밖에서 키 글자(`"Typography.FontSize"`)로 쓰는 곳을 찾는다
    };

    /** @brief @p text 의 @p position 에서 공백을 건너뛰고 문자열 리터럴 하나를 읽습니다. 리터럴이 아니면 false 입니다. */
    bool readLiteral( string_view text, size_t& inoutPosition, string& outValue )
    {
        while ( inoutPosition < text.size() && CharUtil::isSpace( text[inoutPosition] ) )
        {
            ++inoutPosition;
        }
        if ( inoutPosition >= text.size() || text[inoutPosition] != '"' )
            return false;
        const size_t end = text.find( '"', inoutPosition + 1 );
        if ( end == string_view::npos )
            return false;
        outValue      = string( text.substr( inoutPosition + 1, end - inoutPosition - 1 ) );
        inoutPosition = end + 1;
        return true;
    }

    /** @brief @p text 에서 매크로 호출(리터럴 둘)의 키를 모읍니다. 매크로 정의 · 주석처럼 리터럴 둘이 오지 않는 자리는 건너뛴다. */
    void collectMacroKeys( string_view text, string_view macro, unordered_set<string>& outSetKey )
    {
        for ( size_t position = text.find( macro ); position != string_view::npos; position = text.find( macro, position + 1 ) )
        {
            size_t cursor = position + macro.size();
            while ( cursor < text.size() && text[cursor] == ' ' )
            {
                ++cursor;
            }
            if ( cursor >= text.size() || text[cursor] != '(' )
                continue;
            ++cursor;
            string ns;
            string key;
            if ( readLiteral( text, cursor, ns ) == false )
                continue;
            while ( cursor < text.size() && text[cursor] == ' ' )
            {
                ++cursor;
            }
            if ( cursor >= text.size() || text[cursor] != ',' )
                continue;
            ++cursor;
            if ( readLiteral( text, cursor, key ) )
            {
                StringBuilder<constant::buffer::kMax128> keyBuilder;
                keyBuilder.appendFormat( "%#.%#", ns, key );
                outSetKey.insert( string( keyBuilder.view() ) );
            }
        }
    }

    ThemeKeyScan scanSource()
    {
        ThemeKeyScan         scan;
        vector<AbsolutePath> listFile;
        // SW_ASSERT 안에 두면 Release 에서 식째 빠져 파일을 하나도 모으지 않는다 — 부르고 나서 결과를 단언한다.
        const bool bCollected = FileUtil::collectFiles( ProcessRoots::get()._project.join( "Source" ), "", listFile, ScanDepth::Recursive );
        SW_EXPECT_TRUE( bCollected );
        for ( const AbsolutePath& filePath : listFile )
        {
            const bool bCode = PathText::hasExtension( filePath.str(), ".cpp" ) || PathText::hasExtension( filePath.str(), ".h" ) || PathText::hasExtension( filePath.str(), ".inl" );
            string     text;
            const bool bSkipped = bCode == false || StringUtil::contains( filePath.str(), "graphify-out" );
            if ( bSkipped || FileUtil::readTextFile( filePath, text ).has_value() == false )
                continue;
            collectMacroKeys( text, "SW_THEME_COLOR_KEY", scan._uniqueColorKey );
            collectMacroKeys( text, "SW_THEME_COLOR", scan._uniqueColorKey );
            collectMacroKeys( text, "SW_THEME_METRIC_KEY", scan._uniqueMetricKey );
            collectMacroKeys( text, "SW_THEME_METRIC", scan._uniqueMetricKey );
            if ( StringUtil::endsWith( filePath.str(), "EditorThemeColorKey.h" ) == false ) // 목록에 적힌 것은 쓰임이 아니다
                scan._allText += text;
        }
        // 데이터가 이름으로 드는 색: 컴포넌트 아이콘 표의 색과 컴포넌트 선언의 `IconColor=` 메타(키는 `Component.<이름>`).
        EditorComponentIconTable componentTable;
        EditorDefaultAssets      assets;
        SW_EXPECT_TRUE( EditorDefaultAssets::load( assets ) );
        SW_EXPECT_TRUE( componentTable.loadFromAsset( AssetID{ assets._componentIconTable.get() } ) );
        scan._uniqueColorKey.insert( EditorComponentIconTable::makeColorKey( componentTable._neutralColor ) );
        for ( const EditorComponentCategoryIcon& row : componentTable._listCategory )
        {
            scan._uniqueColorKey.insert( EditorComponentIconTable::makeColorKey( row._color ) );
        }
        editor::getSubsystem<TypeRegistry>().forEachType(
            [&scan]( const TypeInfo& type )
        {
            if ( const string* pColor = type.findCustomMeta( "IconColor" ) )
                scan._uniqueColorKey.insert( EditorComponentIconTable::makeColorKey( *pColor ) );
        } );
        // 열거값마다 적은 색(`ENUMERATOR( Color = "Signal.Error" )`)도 데이터가 이름으로 드는 색이다 — 컴파일러가 목록과 대조하지 못한다.
        editor::getSubsystem<TypeRegistry>().forEachEnum(
            [&scan]( const EnumInfo& info )
        {
            for ( const EnumeratorInfo& enumerator : info._listEnumerator )
            {
                const hashed_string& color = info.findEnumeratorEditorMetadata( enumerator._name )._color;
                if ( color.empty() == false )
                    scan._uniqueColorKey.insert( string( color.toString() ) );
            }
        } );
        return scan;
    }

    /** @brief 토큰 벌을 모두 읽습니다 — 에디터가 쓰는 길(`EditorThemeTokens` 의 폴더 찾기 · 읽기)과 같다. 프로젝트 루트로 경로를 지으면 Release 의 콘텐츠 탑재와 어긋났다. */
    vector<EditorThemeConfig> loadAllThemes()
    {
        vector<string> listName;
        EditorThemeTokens::listThemeNames( listName );
        vector<EditorThemeConfig> listTheme;
        for ( const string& name : listName )
        {
            expected<EditorThemeConfig> config = EditorThemeTokens::loadTheme( name );
            SW_EXPECT_TRUE_MSG( config.has_value(), config.has_value() ? string_view{} : config.error().message() );
            if ( config.has_value() )
                listTheme.push_back( std::move( *config ) );
        }
        return listTheme;
    }
} // namespace

SW_TEST_CASE( EditorThemeKeys, EveryCodeKeyIsInEveryTheme )
{
    static_assert( EditorThemeColorKey::findIndex( "Base.Nothing" ) == EditorThemeColorKey::kCount, "a key outside the list is not found" );
    static_assert( SW_THEME_COLOR_KEY( "Base", "Accent" ).isEmpty() == false && EditorThemeMetricKey{}.isEmpty(), "keys come from the list" );
    const ThemeKeyScan              scan      = scanSource();
    const vector<EditorThemeConfig> listTheme = loadAllThemes();
    SW_REQUIRE_TRUE( listTheme.size() >= 3 );
    SW_REQUIRE_TRUE( scan._uniqueColorKey.size() > 10 ); // 소스를 못 훑었으면 아래가 아무것도 증명하지 못한다
    for ( const EditorThemeConfig& theme : listTheme )
    {
        for ( const string& key : scan._uniqueColorKey )
        {
            fixed_string<constant::buffer::kMax256> message;
            message.assignFormatTruncated( "%# has no _color %#", theme._name, key );
            SW_EXPECT_TRUE_MSG( theme.findColor( hashed_string( string_view( key ) ) ) != nullptr, message.c_str() );
        }
        for ( const string& key : scan._uniqueMetricKey )
        {
            fixed_string<constant::buffer::kMax256> message;
            message.assignFormatTruncated( "%# has no _metric %#", theme._name, key );
            SW_EXPECT_TRUE_MSG( theme.findMetric( hashed_string( string_view( key ) ) ) != nullptr, message.c_str() );
        }
    }
}

SW_TEST_CASE( EditorThemeKeys, EveryThemeKeyIsUsedAndEveryThemeHasTheSameKeys )
{
    const ThemeKeyScan              scan      = scanSource();
    const vector<EditorThemeConfig> listTheme = loadAllThemes();
    SW_REQUIRE_TRUE( listTheme.empty() == false );
    for ( const EditorThemeConfig& theme : listTheme )
    {
        string                                  mismatchKey;
        const bool                              bMismatch = EditorThemeTokens::findKeyMismatch( listTheme.front(), theme, mismatchKey );
        fixed_string<constant::buffer::kMax256> message;
        message.assignFormatTruncated( "%# differs in key %#", theme._name, mismatchKey );
        SW_EXPECT_FALSE_MSG( bMismatch, message.c_str() );
    }
    // 남은 키: 매크로로도, 키 글자로도(`"Typography.FontSize"` — 테마 서브시스템보다 먼저 읽는 곳) 쓰지 않는 토큰은 지운다.
    const auto isUsed = [&scan]( const string& key, const unordered_set<string>& uniqueMacroKey )
    {
        fixed_string<constant::buffer::kMax128> quotedKey;
        quotedKey.assignFormatTruncated( "\"%#\"", key );
        return uniqueMacroKey.count( key ) > 0 || scan._allText.find( quotedKey.view() ) != string::npos;
    };
    for ( const auto& [key, color] : listTheme.front()._mapColor )
    {
        fixed_string<constant::buffer::kMax256> message;
        message.assignFormatTruncated( "_color %# is in the theme but no code uses it", key.c_str() );
        SW_EXPECT_TRUE_MSG( isUsed( key.c_str(), scan._uniqueColorKey ), message.c_str() );
    }
    for ( const auto& [key, value] : listTheme.front()._mapMetric )
    {
        fixed_string<constant::buffer::kMax256> message;
        message.assignFormatTruncated( "_metric %# is in the theme but no code uses it", key.c_str() );
        SW_EXPECT_TRUE_MSG( isUsed( key.c_str(), scan._uniqueMetricKey ), message.c_str() );
    }
}

/** @brief 빈 키의 intern 키는 빈 키이고(목록 마지막 여분 칸), 목록 키는 제 글을 intern 한 키와 같다. */
SW_TEST_CASE( EditorThemeKeys, InternedKeyOfAnEmptyNameIsEmpty )
{
    SW_EXPECT_TRUE( EditorThemeColorKey{}.getInterned().empty() );
    SW_EXPECT_TRUE( EditorThemeMetricKey{}.getInterned().empty() );
    constexpr EditorThemeColorKey accent = SW_THEME_COLOR_KEY( "Base", "Accent" );
    SW_EXPECT_TRUE( accent.getInterned() == hashed_string{ accent.c_str() } );
}

/** @brief 테마 이름은 테마 폴더 안 파일 이름 하나다 — 환경설정에 적힌 `../` · 구분자 · 드라이브 이름으로 폴더 밖 파일을 읽지 않는다 */
SW_TEST_CASE( EditorThemeKeys, AThemeNameCannotLeaveTheThemeFolder )
{
    vector<string> listName;
    EditorThemeTokens::listThemeNames( listName );
    SW_REQUIRE_TRUE( listName.empty() == false );
    StringBuilder<constant::buffer::kMax256> outsideName;
    outsideName.appendFormat( "../%#/%#", EditorThemeTokens::kFolderName, listName.front() ); // 폴더 밖으로 나갔다 들어오면 같은 파일이라 이름 검사만 거절할 수 있다
    for ( const string_view name : { outsideName.view(), string_view{ ".." }, string_view{ "a/b" }, string_view{ "a\\b" }, string_view{ "C:dark" }, string_view{} } )
    {
        const expected<EditorThemeConfig> config = EditorThemeTokens::loadTheme( name );
        SW_EXPECT_FALSE( config.has_value() );
        if ( config.has_value() == false )
            SW_EXPECT_TRUE( config.error().kind() == ErrorKind::InvalidArgument );
    }
    SW_EXPECT_TRUE( EditorThemeTokens::loadTheme( listName.front() ).has_value() );
}

SW_TEST_FILE_END()
