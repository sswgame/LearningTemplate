#include "pch.h"

#include "Editor/Common/Config/EditorThemeTokens.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Config/EditorThemeColorKey.h"
#include "Editor/Common/Config/EditorThemeConfig.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Foundation/EngineConstants.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Serialization/Compose/AssetComposition.h"

#include <algorithm>

namespace sw::editor
{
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
            static bool addThemeName( void* pContext, const DirectoryEntry& entry )
            {
                string_view fileName;
                PathText::getFileNamePart( entry._path, fileName );
                const string_view extension{ EditorThemeTokens::kExtension };
                if ( entry._bDirectory == false && StringUtil::endsWith( fileName, extension, TextCase::IgnoreCase ) )
                    static_cast<vector<string>*>( pContext )->emplace_back( fileName.substr( 0, fileName.size() - extension.size() ) );
                return true;
            }

            /** @brief 벌 하나를 `_base` 사슬 끝까지 읽어 합칩니다(자식의 키가 이긴다). 없는 부모 · 순환 · 깊이 초과 · 틀린 파일이면 그 파일이 대상인 오류입니다. */
            [[nodiscard]] static expected<EditorThemeDef> readThemeChain( const DiskPath& absolutePath )
            {
                // 깊이 상한은 데이터 상속과 같은 사본이다(`AssetComposition::findInheritanceMaxDepth`) — 없으면 대신 설정을 읽지 않고 진다.
                const optional<uint32> maxDepth = editor::getSubsystem<AssetComposition>().findInheritanceMaxDepth();
                if ( maxDepth.has_value() == false )
                    return unexpected( Error{ ErrorKind::Unsupported, "the inheritance depth limit is not set yet", absolutePath.str() } );
                vector<DiskPath>       listPath;
                vector<EditorThemeDef> listLayer; // 자식부터
                DiskPath               path = absolutePath;
                while ( path.empty() == false )
                {
                    if ( VectorUtil::contains( listPath, path ) || listPath.size() >= *maxDepth )
                        return unexpected( Error{ ErrorKind::Cycle, "the _base chain is a cycle or too deep", path.str() } );
                    listPath.push_back( path );
                    EditorThemeDef&  layer  = listLayer.emplace_back();
                    const ReadResult result = ConfigSubsystem::readConfigFile( layer, path );
                    if ( result == ReadResult::Missing )
                        return unexpected( Error{ ErrorKind::NotFound, "theme token file not found", path.str() } );
                    if ( result != ReadResult::Read )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "not a valid theme token file", path.str() } );
                    if ( layer._base.empty() )
                        break;
                    path = path.getParent().join( layer._base ).appendSuffix( EditorThemeTokens::kExtension );
                }
                EditorThemeDef merged = std::move( listLayer.back() );
                listLayer.pop_back();
                while ( listLayer.empty() == false )
                {
                    const EditorThemeDef& layer = listLayer.back();
                    merged._name                = layer._name;
                    merged._displayName         = layer._displayName;
                    for ( const auto& [key, text] : layer._color )
                    {
                        merged._color[key] = text;
                    }
                    for ( const auto& [key, value] : layer._metric )
                    {
                        merged._metric[key] = value;
                    }
                    listLayer.pop_back();
                }
                return merged;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    DiskPath EditorThemeTokens::getFolderPath()
    {
        return EditorPaths::findContentFolder( PathText::joinPath( constant::path::kEditorPack, kFolderName ) );
    }

    void EditorThemeTokens::listThemeNames( vector<string>& outListName )
    {
        outListName.clear();
        const DiskPath folder = getFolderPath();
        if ( folder.empty() )
            return;
        // 폴더가 없으면 목록이 비고, 부르는 쪽이 기본 벌을 찾다 실패를 남긴다.
        (void)FileUtil::forEachDirectoryEntry( folder, ScanDepth::TopOnly, &EditorThemeTokensInternal::addThemeName, &outListName );
        VectorUtil::sort( outListName );
    }

    expected<EditorThemeConfig> EditorThemeTokens::loadTheme( string_view name )
    {
        const DiskPath folder = getFolderPath();
        if ( folder.empty() )
            return unexpected( Error{ ErrorKind::NotFound, "the content root is not mounted" } );
        expected<EditorThemeConfig> config = loadThemeFile( folder.join( name ).appendSuffix( kExtension ) );
        if ( config.has_value() == false )
            return config;
        // 코드가 쓰는 키는 컴파일 때 목록으로 막았다 — 목록과 벌이 어긋나면 그리기 전에(기동에서) 진다.
        for ( const utf8* pKey : EditorThemeColorKey::List::kArrName )
        {
            if ( config->findColor( hashed_string( pKey ) ) == nullptr )
                return unexpected( Error{ ErrorKind::NotFound, "the theme has no _color the code names (EditorThemeColorKeyList)", pKey } );
        }
        for ( const utf8* pKey : EditorThemeMetricKey::List::kArrName )
        {
            if ( config->findMetric( hashed_string( pKey ) ) == nullptr )
                return unexpected( Error{ ErrorKind::NotFound, "the theme has no _metric the code names (EditorThemeMetricKeyList)", pKey } );
        }
        return config;
    }

    bool EditorThemeTokens::loadThemeAsset( const AssetID& id, EditorThemeConfig& outConfig )
    {
        const string&            assetID   = id.str();
        const optional<DiskPath> themeFile = editor::getSubsystem<AssetPaths>().findLooseFile( assetID );
        if ( themeFile.has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorThemeTokens.ThemeTokensNotLoaded", "Theme tokens were not loaded: %# is not a loose file", assetID.c_str() );
            return false;
        }
        expected<EditorThemeConfig> config = loadThemeFile( *themeFile );
        if ( config.has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorThemeTokens.ThemeTokensNotLoaded", "Theme tokens were not loaded: %# (%#)", config.error().message(), config.error().detail() );
            return false;
        }
        outConfig = std::move( *config );
        return true;
    }

    expected<EditorThemeConfig> EditorThemeTokens::loadThemeFile( const DiskPath& absolutePath )
    {
        const expected<EditorThemeDef> def = EditorThemeTokensInternal::readThemeChain( absolutePath );
        if ( def.has_value() == false )
            return unexpected( def.error() );
        expected<EditorThemeConfig> config = resolve( *def );
        if ( config.has_value() == false )
        {
            Error error = config.error();
            error.prependDetail( ": " ).prependDetail( absolutePath.str() ); // 어느 파일인지
            return unexpected( error );
        }
        return config;
    }

    expected<EditorThemeConfig> EditorThemeTokens::resolve( const EditorThemeDef& def )
    {
        if ( def._name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_name is empty" } );
        if ( def._color.empty() || def._metric.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "_color and _metric must not be empty" } );
        EditorThemeConfig resolved{};
        for ( const auto& [key, text] : def._color )
        {
            Color color{};
            if ( EditorThemeTokensInternal::isValidKey( key ) == false || Color::fromHex( text, color ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a _color key needs a Namespace.Key name and #RRGGBB or #RRGGBBAA", key }.appendDetail( " = " ).appendDetail( text ) );
            resolved._mapColor[hashed_string( string_view( key ) )] = color;
        }
        for ( const auto& [key, value] : def._metric )
        {
            if ( EditorThemeTokensInternal::isValidKey( key ) == false || value < 0.0f )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a _metric key needs a Namespace.Key name and a value of 0 or more", key } );
            resolved._mapMetric[hashed_string( string_view( key ) )] = value;
        }
        for ( const EditorThemeMetricKey key : EditorThemeTokensInternal::kArrPositiveMetric )
        {
            const float32* pValue = resolved.findMetric( hashed_string( key.c_str() ) );
            if ( pValue == nullptr || *pValue <= 0.0f )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the _metric must be present and positive", key.c_str() } );
        }
        resolved._name        = def._name;
        resolved._displayName = def._displayName.empty() ? def._name : def._displayName;
        return resolved;
    }

    bool EditorThemeTokens::findKeyMismatch( const EditorThemeConfig& reference, const EditorThemeConfig& other, string& outKey )
    {
        const auto findMissing = []( const auto& mapFrom, const auto& mapIn, string& outMissing )
        {
            for ( const auto& [key, value] : mapFrom )
            {
                if ( mapIn.find( key ) == mapIn.end() )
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
    SW_ASSET_TYPE( EditorThemeSubsystem, AssetTypeDef::makeDataFile( "editortheme", AssetPathRule{ "editor/theme/", {}, EditorThemeTokens::kExtension }, AssetTypeLoader::with<EditorThemeConfig, &EditorThemeTokens::loadThemeAsset>( MemoryTag::Editor ) ) );
} // namespace sw::editor
