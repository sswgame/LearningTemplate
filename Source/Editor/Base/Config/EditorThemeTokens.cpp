#include "pch.h"

#include "Editor/Base/Config/EditorThemeTokens.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/System/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    /**
     * @brief `<이름>.tokens.json` 한 벌입니다(라이트 · 다크 · 고대비 등). 값은 키(`Namespace.Key`) → 값 표 둘이다.
     * @details 지역화 문구 표(`*.strings.xml` · `SW_LOCKEY`)와 같은 모양이다 — 코드는 키만 가리키고(`SW_THEME_COLOR` · `SW_THEME_METRIC`), 값은 이 파일에만 있다.
     *          토큰을 더할 때 C++ 형식 · 접근자를 늘리지 않고, 테마를 바꾸는 일은 표를 갈아 끼우는 일이다.
     *          모든 벌은 같은 키 묶음을 가져야 한다(읽을 때 대조). 코드가 쓰는 키는 목록(`EditorThemeColorKey.h`)에 있어야 컴파일되고, 벌을 읽을 때(`loadTheme`) 그 목록이 모두 있는지 본다.
     *          파일 맨 위의 `_base`(`"dark.tokens.json"`)로 다른 벌을 바탕 삼고 다른 값만 적는다. 규칙과 합치기는 모든 JSON 설정과 같은 `PlatformConfigOverride::applyBaseFile` 이고,
     *          `_color` · `_metric` 은 키마다 자식이 이긴다. `_name` 도 물려받으므로 자식 파일은 `_name` · `_displayName` 을 늘 적는다(`_name` 은 파일 이름과 맞춰 본다).
     */
    REFLECT()
    struct EditorThemeDef
    {
        REFLECT_BODY();
        PROPERTY()
        string _name{}; ///< 파일 이름과 같다(`dark`). 설정(`EditorAppearanceConfig::_themeName`)이 이 이름을 저장한다
        PROPERTY()
        string _displayName{}; ///< 테마 대화상자에 보이는 이름
        PROPERTY()
        unordered_map<string, string> _color{}; ///< `Base.Text` → sRGB 16진 글자(`#RRGGBB` · `#RRGGBBAA`)
        PROPERTY()
        unordered_map<string, float32> _metric{}; ///< `Spacing.FramePaddingX` → 96 DPI 픽셀 또는 비율(`Typography.IconScale` · `Layout.Density`)
    };

    namespace
    {
        struct EditorThemeTokensInternal
        {
            /** @brief 0 이 될 수 없는 수치 키입니다(글꼴 크기 · 아이콘 비율 · 밀도). 0 이면 글자가 사라지거나 여백이 무너진다. */
            static constexpr EditorThemeMetricKey kArrPositiveMetric[] = { SW_THEME_METRIC_KEY( "Typography", "FontSize" ), SW_THEME_METRIC_KEY( "Typography", "IconScale" ),
                                                                           SW_THEME_METRIC_KEY( "Layout", "Density" ) };

            /** @brief 키가 `Namespace.Key` 모양인지 봅니다(점 하나, 양쪽이 비지 않음). 지역화 키와 같은 모양이다. */
            static bool isValidKey( string_view key )
            {
                const size_t dot = key.find( '.' );
                return dot != string_view::npos && dot > 0 && dot + 1 < key.size() && key.find( '.', dot + 1 ) == string_view::npos;
            }

            /** @brief 폴더 순회 콜백입니다. 토큰 파일이면 접미사를 뺀 이름을 목록(@p pContext)에 더합니다. */
            static bool addThemeName( void* pContext, const FileUtil::FolderEntry& entry )
            {
                const string_view fileName = PathUtil::getFileNamePart( entry._path );
                const string_view extension{ EditorThemeTokens::kExtension };
                if ( entry._bFolder == false && StringUtil::endsWith( fileName, extension, TextCase::IgnoreCase ) )
                    static_cast<vector<string>*>( pContext )->emplace_back( fileName.substr( 0, fileName.size() - extension.size() ) );
                return true;
            }

            /** @brief 읽은 토큰을 실행 값으로 해석합니다. 키가 `Namespace.Key` 모양이 아니거나 색 글자가 형식에 맞지 않거나 필수 수치가 양수가 아니면 그 키가 대상인 오류입니다. */
            static expected<EditorThemeConfig> resolve( const EditorThemeDef& def )
            {
                if ( def._name.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "_name is empty" } );
                if ( def._color.empty() || def._metric.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "_color and _metric must not be empty" } );
                EditorThemeConfig resolved{};
                for ( const auto& [key, text] : def._color )
                {
                    Color color{};
                    if ( EditorThemeTokensInternal::isValidKey( key ) == false || Color::fromHex( text, color ) == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a _color key needs a Namespace.Key name and #RRGGBB or #RRGGBBAA", key }.appendDetail( " = " ).appendDetail( text ) );
                    resolved._mapColor[hashed_string( string_view( key ) )] = color;
                }
                for ( const auto& [key, value] : def._metric )
                {
                    if ( EditorThemeTokensInternal::isValidKey( key ) == false || value < 0.0f )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a _metric key needs a Namespace.Key name and a value of 0 or more", key } );
                    resolved._mapMetric[hashed_string( string_view( key ) )] = value;
                }
                for ( const EditorThemeMetricKey key : EditorThemeTokensInternal::kArrPositiveMetric )
                {
                    const float32* pValue = resolved.findMetric( key.getInterned() );
                    if ( pValue == nullptr || *pValue <= 0.0f )
                        return unexpected( Error{ Error::Type::InvalidArgument, "the _metric must be present and positive", key.c_str() } );
                }
                resolved._name        = def._name;
                resolved._displayName = def._displayName.empty() ? def._name : def._displayName;
                return resolved;
            }
        };
    } // namespace

    DiskPath EditorThemeTokens::getFolderPath()
    {
        return EditorPaths::findContentFolder( PathUtil::joinPath( constant::path::kEditorPack, kFolderName ) );
    }

    void EditorThemeTokens::listThemeNames( vector<string>& outListName )
    {
        outListName.clear();
        const DiskPath folder = getFolderPath();
        if ( folder.empty() )
            return;
        // 폴더가 없으면 목록이 비고, 부르는 쪽이 기본 벌을 찾다 실패를 남긴다.
        (void)FileUtil::forEachFolderEntry( folder, ScanDepth::TopOnly, &EditorThemeTokensInternal::addThemeName, &outListName );
        VectorUtil::sort( outListName );
    }

    expected<EditorThemeConfig> EditorThemeTokens::loadTheme( string_view name )
    {
        const DiskPath folder = getFolderPath();
        if ( folder.empty() )
            return unexpected( Error{ Error::Type::NotFound, "the content root is not mounted" } );
        // 이름은 환경설정 파일(`EditorAppearanceConfig::_themeName`)에서 온다 — 구분자 · `..` 로 테마 폴더 밖 파일을 읽지 않는다.
        if ( PathUtil::isPlainFileName( name ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "a theme name must be a plain file name in the theme folder", name } );
        expected<EditorThemeConfig> config = loadThemeFile( folder.join( name ).appendSuffix( kExtension ) );
        if ( config.has_value() == false )
            return config;
        // 코드가 쓰는 키는 컴파일 때 목록으로 막았다 — 목록과 벌이 어긋나면 그리기 전에(기동에서) 진다.
        for ( const utf8* pKey : EditorThemeColorKey::List::kArrName )
        {
            if ( config->findColor( hashed_string( pKey ) ) == nullptr )
                return unexpected( Error{ Error::Type::NotFound, "the theme has no _color the code names (EditorThemeColorKeyList)", pKey } );
        }
        for ( const utf8* pKey : EditorThemeMetricKey::List::kArrName )
        {
            if ( config->findMetric( hashed_string( pKey ) ) == nullptr )
                return unexpected( Error{ Error::Type::NotFound, "the theme has no _metric the code names (EditorThemeMetricKeyList)", pKey } );
        }
        return config;
    }

    bool EditorThemeTokens::loadThemeAsset( const AssetID& id, EditorThemeConfig& outConfig )
    {
        const string&            assetID   = id.str();
        const optional<DiskPath> themeFile = editor::EditorSubsystem::getSubsystem<AssetPaths>().findLooseFile( assetID );
        if ( themeFile.has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorThemeTokens.ThemeTokensNotLoaded", "Theme tokens were not loaded: %# is not a loose file", assetID.c_str() );
            return false;
        }
        expected<EditorThemeConfig> config = loadThemeFile( *themeFile );
        if ( config.has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorThemeTokens.ThemeTokensNotLoaded", "Theme tokens were not loaded: %#", config.error() );
            return false;
        }
        outConfig = std::move( *config );
        return true;
    }

    expected<EditorThemeConfig> EditorThemeTokens::loadThemeFile( const DiskPath& absolutePath )
    {
        // `_base` 사슬은 설정 읽기가 합친다(`PlatformConfigOverride::applyBaseFile`). 없는 부모 · 순환은 거기서 오류를 남기고 `Invalid` 다.
        EditorThemeDef   def;
        const ReadResult result = ConfigSubsystem::readConfigFile( def, absolutePath );
        if ( result == ReadResult::Missing )
            return unexpected( Error{ Error::Type::NotFound, "theme token file not found", absolutePath.str() } );
        if ( result != ReadResult::Read )
            return unexpected( Error{ Error::Type::InvalidArgument, "not a valid theme token file (see the errors above)", absolutePath.str() } );
        // 합치기는 `_name` 도 물려준다. 자식이 이름을 빠뜨리면 부모 이름으로 서므로 파일 이름과 맞춰 본다.
        const string_view fileName = PathUtil::getFileNamePart( absolutePath.str() );
        const string_view extension{ kExtension };
        if ( StringUtil::endsWith( fileName, extension, TextCase::IgnoreCase ) == false || fileName.substr( 0, fileName.size() - extension.size() ) != string_view( def._name ) )
            return unexpected( Error{ Error::Type::InvalidArgument, "_name must be the file name without the extension", absolutePath.str() }.appendDetail( " _name = " ).appendDetail( def._name ) );
        expected<EditorThemeConfig> config = EditorThemeTokensInternal::resolve( def );
        if ( config.has_value() == false )
        {
            Error error = config.error();
            error.prependDetail( ": " ).prependDetail( absolutePath.str() ); // 어느 파일인지
            return unexpected( error );
        }
        return config;
    }

    bool EditorThemeTokens::tryGetKeyMismatch( const EditorThemeConfig& reference, const EditorThemeConfig& other, string& outKey )
    {
        const auto findMissing = []( const auto& mapFrom, const auto& mapIn, string& outMissing )
        {
            for ( const auto& [key, value] : mapFrom )
            {
                if ( ContainerUtil::contains( mapIn, key ) == false )
                {
                    outMissing = key.c_str();
                    return true;
                }
            }
            return false;
        };
        return findMissing( reference._mapColor, other._mapColor, outKey ) || findMissing( other._mapColor, reference._mapColor, outKey ) ||
               findMissing( reference._mapMetric, other._mapMetric, outKey ) || findMissing( other._mapMetric, reference._mapMetric, outKey );
    }

    /**
     * @brief 에디터 테마 토큰 파일(`editor/theme/<이름>.tokens.json`)의 데이터 종류입니다.
     * @details 스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다. 에디터만 읽는 데이터라 에디터 팩에 두고 에디터 쪽에서 등록합니다.
     */
    SW_ASSET_TYPE( EditorThemeSubsystem, AssetTypeDesc::makeDataFile( "editortheme", AssetTypeDesc::PathRule{ "editor/theme/", {}, EditorThemeTokens::kExtension }, AssetTypeLoader::with<EditorThemeConfig, &EditorThemeTokens::loadThemeAsset>( MemoryTag::Editor ) ) );
} // namespace sw::editor

#include "EditorThemeTokens.cpp.gen.inl"
