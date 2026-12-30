/**
 * @file AssetReferenceFields.cpp
 * @brief 에셋 참조 칸 목록의 읽기 · 뽑기 · 있음 판정 · 고쳐 쓰기를 구현합니다. 뽑기는 `Scripts/assets/asset_reference_scan.py` 의 `_extract*` 와 같은 규칙이다.
 */
#include "pch.h"

#include "Dev/Tools/Asset/AssetReferenceFields.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetConfigPatternText.h"
#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/AssetIdentityProjectRules.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/ScriptReadMembers/AssetReferenceFields.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 리플렉션 파서가 낸 경로 칸 표 파일의 스키마입니다. 쓰는 쪽은 `Scripts/generators/build_steps.py` 다. */
    REFLECT()
    struct AssetReferenceFieldTable
    {
        REFLECT_BODY();

        PROPERTY( Name = "_generated" )
        string _generated; ///< 이 파일을 낸 생성기
        PROPERTY( Required )
        vector<AssetReferenceFieldOwner> _listOwner;
    };

    namespace
    {
        struct AssetReferenceFieldsInternal
        {
            /**
             * @brief 경로 낱말을 가르는 글자입니다(값 하나에 경로 여럿 — 쉼표 · 세미콜론 · 공백). 에셋 id 글자(`AssetReferenceFields::isAssetIDChar`) 안에는 오지 않는다.
             * @details `( ) =` 는 명령 글 안의 경로(`object.spawn(prefab=<경로>)`)를 가른다. `#` 뒤는 파일 안의 항목 id 다(`DataCatalogInheritance`) - 참조는 앞의 파일이다.
             *          `'` 는 로그 글이 경로를 감싼 따옴표다(`ExpectLog` 의 `contains="'<경로>' (2 emitters)"`) — 가르지 않으면 그 참조를 검사 · 린트가 못 본다.
             */
            static constexpr string_view kTokenSeparators = ",; \t\r\n#()='";
            /** @brief 이 글자가 든 낱말은 경로가 아니라 틀입니다(`{bind:…}` · CMake `${…}` · 와일드카드). */
            static constexpr string_view kTemplateCharacters = "{}$*%<>";
            /** @brief CMake 인자 앞에 올 수 있는 글자(줄 처음 말고)와 값이 끝나는 글자입니다. */
            static constexpr string_view kCMakeArgumentBoundary = " \t\r\n\"(";
            static constexpr string_view kCMakeValueEnd         = " \t\r\n\")";

            static vector<size_t> makeLineStarts( string_view text )
            {
                vector<size_t> listLineStart{ 0 };
                for ( size_t index = 0; index < text.size(); ++index )
                {
                    if ( text[index] == '\n' )
                        listLineStart.push_back( index + 1 );
                }
                return listLineStart;
            }

            /** @brief 태그 끝에서 거슬러 건너뛸 바이트(`>` · 빈칸)입니다. */
            static bool isTagTailByte( utf8 character ) { return character == '>' || CharUtil::isJSONSpace( character ); }

            /** @brief JSON 키 이름에 올 수 있는 바이트입니다(`:` 는 XML 이름 바이트지만 키를 끝낸다). */
            static bool isJSONKeyByte( utf8 character ) { return CharUtil::isXMLNameByte( character ) && character != ':'; }

            static uint32 getLineOf( const vector<size_t>& listLineStart, size_t offset )
            {
                const auto itNext = std::upper_bound( listLineStart.begin(), listLineStart.end(), offset );
                return static_cast<uint32>( itNext - listLineStart.begin() );
            }

            /** @brief JSON 문자열 `"…"` 의 내용 끝(닫는 따옴표 자리)입니다. 닫히지 않으면 npos. */
            static size_t findStringEnd( string_view text, size_t contentStart )
            {
                for ( size_t index = contentStart; index < text.size(); ++index )
                {
                    if ( text[index] == '\\' )
                        ++index;
                    else if ( text[index] == '"' )
                        return index;
                }
                return string_view::npos;
            }

            /**
             * @brief JSON 글의 문자열 값마다 @p callback( 점으로 이은 키 길, 내용 시작, 내용 끝 ) 을 부릅니다. 배열은 키 길에 들지 않고 키 글은 값이 아니다.
             * @details 글 자리가 있어야 그 자리만 고쳐 쓸 수 있다(문서 읽기 `JSONDocument` 는 자리를 주지 않고, 다시 쓰면 설정 파일의 꼴이 바뀐다). 파이썬 `iterate_json_strings` 와 같은 규칙이다.
             */
            template <typename Callback>
            static void forEachJSONString( string_view text, Callback&& callback )
            {
                struct Frame
                {
                    bool   _bObject{ false };
                    size_t _pathLength{ 0 }; ///< 열 때의 키 길 길이
                };
                vector<Frame> listFrame;
                string        keyPath;
                bool          bExpectKey = false;
                for ( size_t cursor = 0; cursor < text.size(); ++cursor )
                {
                    const utf8 character = text[cursor];
                    if ( character == '{' || character == '[' )
                    {
                        listFrame.push_back( Frame{ character == '{', keyPath.size() } );
                        bExpectKey = character == '{';
                    }
                    else if ( character == '}' || character == ']' )
                    {
                        if ( listFrame.empty() == false )
                        {
                            keyPath.resize( listFrame.back()._pathLength );
                            listFrame.pop_back();
                        }
                        bExpectKey = false;
                    }
                    else if ( character == ',' )
                    {
                        bExpectKey = listFrame.empty() == false && listFrame.back()._bObject;
                    }
                    else if ( character == '"' )
                    {
                        const size_t closing    = findStringEnd( text, cursor + 1 );
                        const size_t contentEnd = closing == string_view::npos ? text.size() : closing;
                        if ( bExpectKey && listFrame.empty() == false )
                        {
                            keyPath.resize( listFrame.back()._pathLength );
                            if ( keyPath.empty() == false )
                                keyPath.push_back( '.' );
                            keyPath.append( text.data() + cursor + 1, contentEnd - cursor - 1 );
                            bExpectKey = false;
                        }
                        else
                        {
                            callback( string_view{ keyPath }, cursor + 1, contentEnd );
                        }
                        cursor = contentEnd;
                    }
                }
            }
        };
    } // namespace

    void AssetReferenceFields::IDSet::addFile( string_view assetID )
    {
        const string lowered = PathUtil::normalizePath( assetID ).str();
        // 이미 든 폴더에서 멈춘다(그 위 폴더들도 이미 들어 있다)
        PathRules::forEachAncestorFolder( lowered, [this]( string_view folder )
        { return _uniqueFolder.insert( string( folder ) ).second; } );
        _uniqueFile.insert( lowered );
    }

    bool AssetReferenceFields::IDSet::contains( string_view assetID ) const
    {
        return ContainerUtil::contains( _uniqueFile, assetID ) || ContainerUtil::contains( _uniqueFolder, assetID );
    }

    void AssetReferenceFieldsConfig::validate( ValidationContext& context ) const
    {
        const auto validateTexts = [&context]( const vector<string>& listText, const utf8* pKey )
        {
            if ( ContainerUtil::containsIf( listText, []( const string& text )
            { return text.empty(); } ) )
                context.addError( "AssetReferenceFields.ElementNotText", "'%#' has an empty entry", pKey );
        };
        validateTexts( _listUncheckedDomain, "_listUncheckedDomain" );
        validateTexts( _listTextExtension, "_listTextExtension" );
        validateTexts( _listCMakeFile, "_listCMakeFile" );
        validateTexts( _listCMakeArgument, "_listCMakeArgument" );
        validateTexts( _listTagAttribute, "_listTagAttribute" );
        validateTexts( _listConfigFile, "_listConfigFile" );
        for ( const AssetReferenceConfigPattern& entry : _listConfigPattern )
        {
            if ( entry._filePattern.empty() || entry._keyPath.empty() )
                context.addError( "AssetReferenceFields.ConfigPatternIncomplete", "'_listConfigPattern' has an entry without _filePattern or _keyPath" );
        }
    }

    bool AssetReferenceFields::load( const AbsolutePath& projectRoot )
    {
        // 새 값에 다 읽은 뒤에만 옮긴다 — 생성 표에서 멈추면 앞 칸(정체성 규칙 · 도메인)만 바뀐 규칙이 남는다.
        return StagedRead::into( *this, [&projectRoot]( AssetReferenceFields& staged )
        { return staged.loadFresh( projectRoot ); } );
    }

    bool AssetReferenceFields::loadFresh( const AbsolutePath& projectRoot )
    {
        const AbsolutePath path = projectRoot.join( kConfigFile );
        const ReadResult   read = ConfigReader::readConfigFile( _config, path );
        if ( read == ReadResult::Missing )
            SW_LOG_ERROR_ID( "AssetReferenceFields.ConfigMissing", "Asset reference fields %# are missing", path.str() );
        const bool bValid = AssetIdentityProjectRules::load( projectRoot, _identityRules ) && read == ReadResult::Read; // 틀린 칸은 읽기 · 검사가 이름과 함께 남겼다
        if ( bValid == false )
            return false;
        _listDomain = AssetPaths::collectReferenceDomains();
        // 작업 도메인은 경로지만 실행마다의 사본이라 있는지 보지 않는다. 이름은 도메인 역할 표가 정한다(파이썬 `asset_reference_scan.load_config` 와 같다).
        const string scratchDomain{ AssetPaths::getDomainName( AssetDomainRole::Scratch ) };
        _listDomain.push_back( scratchDomain );
        _config._listUncheckedDomain.push_back( scratchDomain );
        return loadGeneratedProperties( projectRoot );
    }

    const AssetReferenceFields& AssetReferenceFields::getLoaded( const EngineDefaultAssetsSubsystem& startup )
    {
        return startup.getSettings<ProjectDevSettings<AssetReferenceFields>>();
    }

    bool AssetReferenceFields::loadGeneratedProperties( const AbsolutePath& projectRoot )
    {
        const AbsolutePath path = projectRoot.join( kGeneratedFile );
        string             text;
        if ( FileUtil::readTextFile( path, text ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetReferenceFields.GeneratedUnreadable", "Generated asset reference fields %# could not be read", path.str() );
            return false;
        }
        auto [table, bValid] = JSONFields::readText<AssetReferenceFieldTable>( text, path.str() );
        if ( bValid == false )
            return false; // 틀린 칸은 읽기가 이름과 함께 남겼다
        vector<string> listWriteTargetProperty;
        for ( AssetReferenceFieldOwner& owner : table._listOwner )
        {
            const auto isEmptyText = []( const string& name )
            { return name.empty(); };
            if ( ContainerUtil::containsIf( owner._listProperty, isEmptyText ) || ContainerUtil::containsIf( owner._listWriteTargetProperty, isEmptyText ) )
            {
                SW_LOG_ERROR_ID( "AssetReferenceFields.GeneratedInvalid", "생성 경로 칸 표 %#: 주인 '%#' 에 빈 칸 이름이 있다", path.str(), owner._owner );
                return false;
            }
            for ( string& field : owner._listProperty )
            {
                (void)_uniqueField.insert( std::move( field ) );
            }
            listWriteTargetProperty.insert( listWriteTargetProperty.end(), owner._listWriteTargetProperty.begin(), owner._listWriteTargetProperty.end() );
        }
        _listWriteTargetProperty = std::move( listWriteTargetProperty );
        return true;
    }

    bool AssetReferenceFields::isField( string_view name ) const
    {
        return ContainerUtil::find( _uniqueField, name ) != _uniqueField.end();
    }

    bool AssetReferenceFields::isTagAttribute( string_view tag, string_view attribute ) const
    {
        if ( isField( attribute ) )
            return true;
        return ContainerUtil::containsIf( _config._listTagAttribute, [tag, attribute]( const string& entry )
        {
            const string_view text{ entry };
            const size_t      dot = text.find( '.' );
            return dot != string_view::npos && text.substr( 0, dot ) == tag && text.substr( dot + 1 ) == attribute;
        } );
    }

    bool AssetReferenceFields::isTextAsset( string_view assetID ) const
    {
        const string lowered = PathUtil::normalizePath( assetID ).str();
        return ContainerUtil::containsIf( _config._listTextExtension, [&lowered]( const string& extension )
        { return StringUtil::endsWith( lowered, extension ); } );
    }

    bool AssetReferenceFields::isReferrer( string_view assetID ) const
    {
        const string lowered = PathUtil::normalizePath( assetID ).str();
        // 리다이렉트 표(`redirects.xml`)는 옛 id 를 적는 글이다 — 있는지 검사하거나 옮기기가 고칠 참조가 아니다(`from` 은 다른 형식의 경로 칸 이름이기도 하다).
        if ( isTextAsset( lowered ) == false )
            return false;
        const bool bUnchecked = isChecked( lowered ) == false || AssetRedirect::isTable( lowered );
        return bUnchecked == false;
    }

    bool AssetReferenceFields::isGeneratedReferrerName( string_view assetID ) const
    {
        // 임포터가 쓴 글(머티리얼 · 프리팹)은 그 원본 종류가 `_bGeneratedReferrers` 면 훑지 않는다 — 참조를 맞추는 것은 임포터의 몫이다.
        const string      lowered  = PathUtil::normalizePath( assetID ).str();
        const string_view fileName = PathUtil::getFileNamePart( lowered );
        return ContainerUtil::containsIf( _identityRules._listImportedFolder, [fileName]( const AssetImportedFolder& folder )
        {
            return folder._bGeneratedReferrers && ContainerUtil::containsIf( folder._listOutputSuffix, [fileName]( const string& suffix )
            { return StringUtil::endsWith( fileName, suffix ); } );
        } );
    }

    bool AssetReferenceFields::isChecked( string_view path ) const
    {
        return startsWithDomain( path, _config._listUncheckedDomain ) == false;
    }

    bool AssetReferenceFields::isConfigReferrer( string_view projectRelativePath ) const
    {
        return AssetImportRules::matchesAnyPathPattern( _config._listConfigFile, projectRelativePath );
    }

    bool AssetReferenceFields::hasConfigPatterns( string_view projectRelativePath ) const
    {
        return ContainerUtil::containsIf( _config._listConfigPattern, [projectRelativePath]( const AssetReferenceConfigPattern& entry )
        { return AssetImportRules::matchesPathPattern( entry._filePattern, projectRelativePath ); } );
    }

    bool AssetReferenceFields::isWriteTarget( string_view field ) const
    {
        return ContainerUtil::containsIf( _listWriteTargetProperty, [field]( const string& target )
        { return field == target; } );
    }

    optional<vector<AssetReferenceFields::PatternMiss>> AssetReferenceFields::findUnmatchedPatterns( string_view projectRelativePath, string_view text, const IDSet& assets ) const
    {
        vector<PatternMiss>                        listMiss;
        vector<const AssetReferenceConfigPattern*> listEntry;
        for ( const AssetReferenceConfigPattern& entry : _config._listConfigPattern )
        {
            const bool bMustMatch = entry._bMayMatchNothing == false && entry._type != AssetConfigPatternType::FileName;
            if ( bMustMatch && AssetImportRules::matchesPathPattern( entry._filePattern, projectRelativePath ) )
                listEntry.push_back( &entry );
        }
        if ( listEntry.empty() )
            return listMiss;
        const optional<AssetConfigPatternText> patternText = AssetConfigPatternText::parse( text );
        if ( patternText.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetReferenceFields.ConfigPatternUnreadable", "Config %# declares asset patterns in %# but is not valid JSON", projectRelativePath, kConfigFile );
            return nullopt;
        }
        const vector<string> listOwnerID( assets.getFiles().begin(), assets.getFiles().end() );
        vector<string>       listDomainRelative; // 도메인 기준 패턴(팩 청크)이 맞출 글 — 처음 쓸 때 짓는다
        for ( const AssetReferenceConfigPattern* pEntry : listEntry )
        {
            const bool bDomainRelative = pEntry->_type == AssetConfigPatternType::DomainRelative;
            if ( bDomainRelative && listDomainRelative.empty() )
            {
                for ( const string& ownerID : listOwnerID )
                {
                    const string_view relative = AssetPaths::parseDomain( ownerID )._relative;
                    if ( relative.empty() == false && relative != ownerID )
                        listDomainRelative.emplace_back( relative );
                }
            }
            const vector<string>& listCandidate = bDomainRelative ? listDomainRelative : listOwnerID;
            for ( const AssetConfigPatternText::Values& values : patternText->collectPatterns( pEntry->_keyPath, pEntry->_withinKey ) )
            {
                // 담기 패턴이 비면(임포트 규칙 필터는 포함 목록이 비면 모두 포함) 뺄 패턴을 그 안으로 좁히지 않는다.
                const vector<string>& listWithin = values._listWithin;
                for ( const string& pattern : values._listPattern )
                {
                    const bool bMatched = ContainerUtil::containsIf( listCandidate, [&pattern, &listWithin]( const string& candidate )
                    { return AssetImportRules::matchesPathPattern( pattern, candidate ) && ( listWithin.empty() || AssetImportRules::matchesAnyPathPattern( listWithin, candidate ) ); } );
                    if ( bMatched == false )
                        listMiss.push_back( PatternMiss{ pEntry->_keyPath, StringUtil::toLower( pattern ) } );
                }
            }
        }
        return listMiss;
    }

    optional<vector<string>> AssetReferenceFields::collectConfigFiles( const AbsolutePath& projectRoot ) const
    {
        vector<string> listConfigFile;
        const size_t   prefixLength = projectRoot.str().size() + 1;
        const bool     bListed      = FileUtil::forEachFolderEntry( projectRoot.join( config::kDirConfig ), ScanDepth::Recursive, [this, &listConfigFile, prefixLength]( const FileUtil::FolderEntry& entry )
        {
            const string_view relativePath  = entry._path.size() > prefixLength ? entry._path.substr( prefixLength ) : string_view{};
            const bool        bReferrerFile = entry._bFolder == false && ( isConfigReferrer( relativePath ) || hasConfigPatterns( relativePath ) );
            if ( bReferrerFile )
                listConfigFile.emplace_back( relativePath );
            return true;
        } );
        if ( bListed == false )
        {
            SW_LOG_ERROR_ID( "AssetReferenceFields.ConfigUnlisted", "Asset reference rules: the files under %# could not be listed", config::kDirConfig );
            return nullopt;
        }
        return listConfigFile;
    }

    vector<AssetReferenceFields::UndeclaredValue> AssetReferenceFields::findUndeclaredPathValues( string_view projectRelativePath, string_view text ) const
    {
        vector<UndeclaredValue> listValue;
        if ( isConfigReferrer( projectRelativePath ) == false )
            return listValue;
        vector<string_view> listDeclared;
        for ( const AssetReferenceConfigPattern& entry : _config._listConfigPattern )
        {
            if ( AssetImportRules::matchesPathPattern( entry._filePattern, projectRelativePath ) )
                listDeclared.push_back( entry._keyPath );
        }
        // 파일의 JSON 글마다 찾는 반복 안이라(큰 설정 파일은 글이 수만) 정렬해 이진 탐색으로 찾는다.
        VectorUtil::sortUnique( listDeclared );
        AssetReferenceFieldsInternal::forEachJSONString( text, [this, text, &listDeclared, &listValue]( string_view keyPath, size_t start, size_t end )
        {
            const string_view value = text.substr( start, end - start );
            // 경로 · 패턴에는 빈칸이 오지 않는다(에셋 이름 규칙) — 설명 글(`$schema_note`)의 `*` 는 패턴이 아니다.
            if ( ContainerUtil::containsIf( value, []( utf8 character )
            { return CharUtil::isJSONSpace( character ); } ) )
                return;
            // 임포트 원본의 id(`raw/…`)도 경로다. 참조 도메인 목록(`_listDomain`)에는 원본 도메인이 없어 원본 경로 칸이 선언을 비켜 갔다(모델 임포트 규칙).
            // 도메인 이름뿐인 `dev/<도메인>` · `dev/dlc`(에셋 검색 목록)는 에셋을 가리키지 않는다.
            // 도메인 이름만 든 값(`"raw"`)은 형식 이름일 수 있어 `/` 가 있을 때만 본다(파이썬 `find_undeclared_path_values` 와 같다).
            const string      normalized  = PathUtil::normalizePath( value ).str();
            const bool        bRootPath   = normalized.find( '/' ) != string::npos && AssetPaths::findRootType( normalized ) == ContentRootType::Source;
            const bool        bDomainPath = startsWithDomain( normalized, _listDomain ) && AssetPaths::isSearchDomain( normalized ) == false;
            const bool        bPathShape  = value.find( '*' ) != string_view::npos || bDomainPath || bRootPath;
            const size_t      lastDot     = keyPath.rfind( '.' );
            const string_view field       = lastDot == string_view::npos ? keyPath : keyPath.substr( lastDot + 1 );
            const bool        bUndeclared = bPathShape && isField( field ) == false && std::binary_search( listDeclared.begin(), listDeclared.end(), keyPath ) == false;
            if ( bUndeclared )
                listValue.push_back( UndeclaredValue{ string( keyPath ), string( value ) } );
        } );
        return listValue;
    }

    uint32 AssetReferenceFields::rewriteConfigPatterns( string_view projectRelativePath, string& inoutText, const vector<RewriteRule>& listRule ) const
    {
        vector<const AssetReferenceConfigPattern*> listEntry;
        for ( const AssetReferenceConfigPattern& entry : _config._listConfigPattern )
        {
            if ( entry._type == AssetConfigPatternType::AssetID && AssetImportRules::matchesPathPattern( entry._filePattern, projectRelativePath ) )
                listEntry.push_back( &entry );
        }
        if ( listEntry.empty() || AssetConfigPatternText::parse( inoutText ).has_value() == false )
            return 0;
        struct Edit
        {
            size_t _start{ 0 };
            size_t _end{ 0 };
            string _text;
        };
        vector<Edit> listEdit;
        AssetReferenceFieldsInternal::forEachJSONString( inoutText, [&]( string_view keyPath, size_t start, size_t end )
        {
            const bool bDeclared = ContainerUtil::containsIf( listEntry, [keyPath]( const AssetReferenceConfigPattern* pEntry )
            { return pEntry->_keyPath == keyPath; } );
            if ( bDeclared == false )
                return;
            const string_view written = string_view{ inoutText }.substr( start, end - start );
            const string      lowered = StringUtil::toLower( written );
            // 와일드카드 앞의 글자 그대로인 앞머리만 맞춘다 — 옛 자리는 와일드카드를 담지 않으므로 같은 글이면 그 부분이 글자 그대로다(`rewrite` 와 같은 `/` · `.` 경계).
            const auto* const pRule = VectorUtil::findIf( listRule, [&lowered]( const RewriteRule& rule )
            {
                const bool bBoundary = lowered.size() > rule._oldPath.size() && ( lowered[rule._oldPath.size()] == '/' || lowered[rule._oldPath.size()] == '.' );
                return lowered == rule._oldPath || ( rule._bPrefix && bBoundary && StringUtil::startsWith( lowered, rule._oldPath ) );
            } );
            if ( pRule == nullptr )
                return;
            string rewritten = pRule->_newPath;
            rewritten += written.substr( pRule->_oldPath.size() );
            listEdit.push_back( Edit{ start, end, std::move( rewritten ) } );
        } );
        for ( auto itEdit = listEdit.rbegin(); itEdit != listEdit.rend(); ++itEdit )
        {
            inoutText.replace( itEdit->_start, itEdit->_end - itEdit->_start, itEdit->_text );
        }
        return static_cast<uint32>( listEdit.size() );
    }

    AssetReferenceSyntax AssetReferenceFields::getSyntaxOf( string_view path )
    {
        if ( PathUtil::hasExtension( path, ".json" ) )
            return AssetReferenceSyntax::JSON;
        const bool bCMake = PathUtil::hasExtension( path, ".cmake" ) || StringUtil::endsWith( PathUtil::normalizeSeparators( path ), "/CMakeLists.txt" ) || path == "CMakeLists.txt";
        return bCMake ? AssetReferenceSyntax::CMake : AssetReferenceSyntax::XML;
    }

    bool AssetReferenceFields::isAssetIDChar( utf8 ch )
    {
        return CharUtil::isIdentifierChar( ch ) || CharUtil::isAnyOf( ch, "./-" );
    }

    bool AssetReferenceFields::startsWithDomain( string_view path, const vector<string>& listDomain )
    {
        return ContainerUtil::containsIf( listDomain, [path]( const string& domain )
        { return AssetPaths::isUnderDomain( path, domain ); } );
    }

    string_view AssetReferenceFields::takeReferenceToken( string_view text )
    {
        size_t end = AssetIndex::kReferencePrefix.size();
        while ( end < text.size() && isAssetIDChar( text[end] ) )
        {
            ++end;
        }
        return text.substr( 0, end );
    }

    expected<string> AssetReferenceFields::expandReferenceTexts( string_view text )
    {
        string expanded;
        size_t copiedEnd = 0;
        for ( size_t found = text.find( AssetIndex::kReferencePrefix ); found != string_view::npos; found = text.find( AssetIndex::kReferencePrefix, found + AssetIndex::kReferencePrefix.size() ) )
        {
            // 참조는 글자 경계에서만 시작한다 — 다른 낱말의 꼬리(`myguid:…`)를 참조로 읽지 않는다.
            if ( found > 0 && isAssetIDChar( text[found - 1] ) )
                continue;
            const string_view                    reference = takeReferenceToken( text.substr( found ) );
            const expected<AssetReferenceTarget> target    = AssetIndex::readReferenceText( reference );
            if ( target.has_value() == false )
                return unexpected( target.error() );
            expanded.append( text.substr( copiedEnd, found - copiedEnd ) ).append( target->_path );
            copiedEnd = found + reference.size();
        }
        expanded.append( text.substr( copiedEnd ) );
        return expanded;
    }

    void AssetReferenceFields::appendTokens( string_view text, size_t valueStart, size_t valueEnd, string_view field, const vector<size_t>& listLineStart,
                                             vector<Reference>& outListReference ) const
    {
        size_t cursor = valueStart;
        while ( cursor < valueEnd )
        {
            while ( cursor < valueEnd && CharUtil::isAnyOf( text[cursor], AssetReferenceFieldsInternal::kTokenSeparators ) )
            {
                ++cursor;
            }
            const size_t tokenStart = cursor;
            while ( cursor < valueEnd && CharUtil::isAnyOf( text[cursor], AssetReferenceFieldsInternal::kTokenSeparators ) == false )
            {
                ++cursor;
            }
            const string_view token = text.substr( tokenStart, cursor - tokenStart );
            const bool        bTemplate =
                ContainerUtil::containsIf( token, []( utf8 character )
            { return CharUtil::isAnyOf( character, AssetReferenceFieldsInternal::kTemplateCharacters ); } );
            if ( token.empty() || bTemplate )
                continue;
            Reference reference;
            if ( AssetIndex::isReferenceText( token ) )
            {
                // GUID 참조 — 지금 경로는 런타임 색인이 안다. 풀리지 않으면 글 그대로 두어 있음 판정이 잡는다(고르거나 버리지 않는다).
                // 글 칸(`_listTagAttribute` — 명령 글 · 전역 변수 값)의 `guid:` 도 같다: 받는 쪽이 푸는 참조라 검사 · 쿠킹이 따라간다.
                reference._guid                 = AssetIndex::parseReferenceText( token );
                const optional<string> resolved = reference._guid.and_then( AssetIndex::resolve );
                reference._path                 = resolved.has_value() ? PathUtil::normalizePath( *resolved ).str() : string( token );
            }
            else
            {
                reference._path = PathUtil::normalizePath( token ).str();
                if ( startsWithDomain( reference._path, _listDomain ) == false )
                    continue;
            }
            reference._line   = AssetReferenceFieldsInternal::getLineOf( listLineStart, tokenStart );
            reference._field  = string( field );
            reference._offset = tokenStart;
            reference._length = token.size();
            outListReference.push_back( std::move( reference ) );
        }
    }

    void AssetReferenceFields::extractXML( string_view text, const vector<size_t>& listLineStart, vector<Reference>& outListReference ) const
    {
        vector<string> listOpenProperty; // 열린 경로 요소(안의 글이 값이다). `<item>` 은 부모 칸 이름으로 쌓는다
        size_t         cursor = 0;
        while ( cursor < text.size() )
        {
            const size_t tagStart = text.find( '<', cursor );
            const size_t textEnd  = tagStart == string_view::npos ? text.size() : tagStart;
            if ( listOpenProperty.empty() == false && textEnd > cursor )
                appendTokens( text, cursor, textEnd, listOpenProperty.back(), listLineStart, outListReference );
            if ( tagStart == string_view::npos )
                break;
            const string_view rest = text.substr( tagStart );
            if ( StringUtil::startsWith( rest, "<?" ) || StringUtil::startsWith( rest, "<!" ) )
            {
                const size_t markupEnd = XMLDocument::findMarkupEnd( text, tagStart );
                cursor                 = markupEnd == string_view::npos ? text.size() : markupEnd;
                continue;
            }
            const size_t closeAt  = XMLDocument::findTagEnd( text, tagStart );
            const size_t tagEnd   = closeAt == string_view::npos ? text.size() : closeAt + 1; // `>` 다음 자리(Scripts/assets/asset_reference_scan.py `_find_tag_end` 와 같다)
            const bool   bClosing = tagStart + 1 < text.size() && text[tagStart + 1] == '/';
            size_t       position = tagStart + ( bClosing ? 2 : 1 );
            while ( position < tagEnd && CharUtil::isJSONSpace( text[position] ) )
            {
                ++position;
            }
            const size_t nameStart = position;
            if ( position >= tagEnd || CharUtil::isXMLNameStartByte( text[position] ) == false )
            {
                cursor = tagStart + 1;
                continue;
            }
            while ( position < tagEnd && CharUtil::isXMLNameByte( text[position] ) )
            {
                ++position;
            }
            const string_view name = text.substr( nameStart, position - nameStart );
            if ( bClosing )
            {
                if ( listOpenProperty.empty() == false && listOpenProperty.back() == name )
                    listOpenProperty.pop_back();
                cursor = tagEnd;
                continue;
            }

            // 속성: `이름 = "값"` · `이름 = '값'`. 모양이 아닌 글자는 하나씩 건너뛴다.
            while ( position < tagEnd )
            {
                if ( CharUtil::isXMLNameStartByte( text[position] ) == false )
                {
                    ++position;
                    continue;
                }
                const size_t attributeStart = position;
                while ( position < tagEnd && CharUtil::isXMLNameByte( text[position] ) )
                {
                    ++position;
                }
                const string_view attribute = text.substr( attributeStart, position - attributeStart );
                size_t            equals    = position;
                while ( equals < tagEnd && CharUtil::isJSONSpace( text[equals] ) )
                {
                    ++equals;
                }
                if ( equals >= tagEnd || text[equals] != '=' )
                    continue;
                size_t quote = equals + 1;
                while ( quote < tagEnd && CharUtil::isJSONSpace( text[quote] ) )
                {
                    ++quote;
                }
                const bool bQuoted = quote < tagEnd && ( text[quote] == '"' || text[quote] == '\'' );
                if ( bQuoted == false )
                {
                    position = quote;
                    continue;
                }
                const size_t valueEnd = text.find( text[quote], quote + 1 );
                if ( valueEnd == string_view::npos || valueEnd >= tagEnd )
                    break;
                if ( isTagAttribute( name, attribute ) )
                    appendTokens( text, quote + 1, valueEnd, attribute, listLineStart, outListReference );
                position = valueEnd + 1;
            }

            size_t last = tagEnd - 1; // `>` 자리
            while ( last > tagStart && AssetReferenceFieldsInternal::isTagTailByte( text[last] ) )
            {
                --last;
            }
            const bool bSelfClosing = text[last] == '/';
            if ( bSelfClosing == false )
            {
                if ( isField( name ) )
                    listOpenProperty.emplace_back( name );
                else if ( listOpenProperty.empty() == false && name == string_view{ kXMLItemTag } )
                    listOpenProperty.push_back( listOpenProperty.back() );
            }
            cursor = tagEnd;
        }
    }

    void AssetReferenceFields::extractJSON( string_view text, const vector<size_t>& listLineStart, vector<Reference>& outListReference ) const
    {
        size_t cursor = 0;
        while ( ( cursor = text.find( '"', cursor ) ) != string_view::npos )
        {
            // 키 `"이름"` 뒤에 `:` 가 오는지 본다. 아니면 다음 따옴표부터 다시(정규식 finditer 와 같은 뜻).
            const size_t keyStart = cursor + 1;
            size_t       keyEnd   = keyStart;
            if ( keyEnd >= text.size() || CharUtil::isXMLNameStartByte( text[keyEnd] ) == false )
            {
                ++cursor;
                continue;
            }
            while ( keyEnd < text.size() && AssetReferenceFieldsInternal::isJSONKeyByte( text[keyEnd] ) )
            {
                ++keyEnd;
            }
            size_t colon = keyEnd + 1;
            while ( colon < text.size() && CharUtil::isJSONSpace( text[colon] ) )
            {
                ++colon;
            }
            const bool bKeyCloses    = keyEnd < text.size() && text[keyEnd] == '"';
            const bool bColonFollows = colon < text.size() && text[colon] == ':';
            if ( bKeyCloses == false || bColonFollows == false )
            {
                ++cursor;
                continue;
            }
            size_t valueStart = colon + 1;
            while ( valueStart < text.size() && CharUtil::isJSONSpace( text[valueStart] ) )
            {
                ++valueStart;
            }
            cursor                = valueStart;
            const string_view key = text.substr( keyStart, keyEnd - keyStart );
            if ( valueStart >= text.size() || isField( key ) == false )
                continue;
            if ( text[valueStart] == '"' )
            {
                const size_t valueEnd = AssetReferenceFieldsInternal::findStringEnd( text, valueStart + 1 );
                if ( valueEnd != string_view::npos )
                    appendTokens( text, valueStart + 1, valueEnd, key, listLineStart, outListReference );
            }
            else if ( text[valueStart] == '[' )
            {
                const size_t arrayEnd = MathUtil::min( text.find( ']', valueStart ), text.size() );
                size_t       element  = valueStart;
                while ( ( element = text.find( '"', element ) ) != string_view::npos && element < arrayEnd )
                {
                    const size_t elementEnd = AssetReferenceFieldsInternal::findStringEnd( text, element + 1 );
                    if ( elementEnd == string_view::npos || elementEnd > arrayEnd )
                        break;
                    appendTokens( text, element + 1, elementEnd, key, listLineStart, outListReference );
                    element = elementEnd + 1;
                }
            }
        }
    }

    void AssetReferenceFields::extractCMake( string_view text, const vector<size_t>& listLineStart, vector<Reference>& outListReference ) const
    {
        for ( const string& argument : _config._listCMakeArgument )
        {
            StringBuilder<constant::buffer::kMax128> prefixBuilder;
            prefixBuilder.appendFormat( "%#=", argument );
            const string_view prefix = prefixBuilder.view();
            size_t            start  = text.find( prefix );
            while ( start != string_view::npos )
            {
                const bool   bBoundary  = start == 0 || CharUtil::isAnyOf( text[start - 1], AssetReferenceFieldsInternal::kCMakeArgumentBoundary );
                const size_t valueStart = start + prefix.size();
                size_t       valueEnd   = valueStart;
                while ( valueEnd < text.size() && CharUtil::isAnyOf( text[valueEnd], AssetReferenceFieldsInternal::kCMakeValueEnd ) == false )
                {
                    ++valueEnd;
                }
                if ( bBoundary )
                    appendTokens( text, valueStart, valueEnd, argument, listLineStart, outListReference );
                start = text.find( prefix, valueEnd );
            }
        }
    }

    void AssetReferenceFields::extract( string_view text, AssetReferenceSyntax syntax, vector<Reference>& outListReference ) const
    {
        const vector<size_t> listLineStart = AssetReferenceFieldsInternal::makeLineStarts( text );
        switch ( syntax )
        {
            case AssetReferenceSyntax::XML:
            {
                extractXML( text, listLineStart, outListReference );
                return;
            }
            case AssetReferenceSyntax::JSON:
            {
                extractJSON( text, listLineStart, outListReference );
                return;
            }
            case AssetReferenceSyntax::CMake:
            {
                extractCMake( text, listLineStart, outListReference );
                return;
            }
        }
    }

    vector<AssetReferenceFields::RewriteRule> AssetReferenceFields::makeRewriteRules( string_view oldID, string_view newID, bool bFolder ) const
    {
        const string        oldPath = PathUtil::normalizePath( oldID ).str();
        const string        newPath = PathUtil::normalizePath( newID ).str();
        vector<RewriteRule> listRule{
            RewriteRule{ oldPath, newPath, bFolder }
        };
        // 원본을 옮기면 그 산출물 자리도 옮긴다. 산출물은 원본과 같은 콘텐츠 경로(`Content/`)에 있다 — 원본 도메인 줄은 `raw/` 를 뗀 자리,
        // 팩 포함 줄(음성)은 사람이 적는 뿌리의 원본 자리 그대로다.
        const string          oldContentID = AssetIdentityRules::findImportSourceContentID( oldPath );
        const string          newContentID = AssetIdentityRules::findImportSourceContentID( newPath );
        const ContentRootType oldRoot      = AssetPaths::findRootType( oldPath );
        const ContentRootType newRoot      = AssetPaths::findRootType( newPath );
        for ( const AssetImportedFolder& imported : _identityRules._listImportedFolder )
        {
            const bool  bAuthored = oldRoot != ContentRootType::Source && newRoot != ContentRootType::Source;
            string_view oldBody   = imported._bPackedSource ? ( bAuthored ? string_view{ oldPath } : string_view{} ) : string_view{ oldContentID };
            string_view newBody   = imported._bPackedSource ? ( bAuthored ? string_view{ newPath } : string_view{} ) : string_view{ newContentID };
            if ( oldBody.empty() || newBody.empty() )
                continue;
            if ( bFolder == false )
            {
                const auto findSourceExtension = [&imported]( string_view path )
                {
                    const string* const pExtension = VectorUtil::findIf( imported._listSourceExtension, [path]( const string& extension )
                    { return StringUtil::endsWith( path, extension ); } );
                    return pExtension == nullptr ? size_t{ 0 } : pExtension->size();
                };
                const size_t oldExtension = findSourceExtension( oldBody );
                const size_t newExtension = findSourceExtension( newBody );
                if ( oldExtension == 0 || newExtension == 0 )
                    continue;
                oldBody.remove_suffix( oldExtension );
                newBody.remove_suffix( newExtension );
            }
            // 산출물은 `<이름>.mesh` · `<이름>/…` 라 접두로 바꾼다. 두 줄이 같은 원본을 내면(`.vrm`) 같은 규칙이라 한 번만 둔다.
            const auto addRule = [&listRule]( string oldPrefix, string newPrefix )
            {
                RewriteRule rule{ std::move( oldPrefix ), std::move( newPrefix ), true };
                const bool  bNewRule = rule._oldPath.empty() == false && rule._newPath.empty() == false && ContainerUtil::containsIf( listRule, [&rule]( const RewriteRule& existing )
                { return existing._oldPath == rule._oldPath && existing._newPath == rule._newPath; } ) == false;
                if ( bNewRule )
                    listRule.push_back( std::move( rule ) );
            };
            addRule( AssetPaths::normalizeAssetID( oldBody ), AssetPaths::normalizeAssetID( newBody ) );
            if ( bFolder )
                continue; // 폴더째면 형식 폴더의 손 에셋까지 접두에 걸린다 — 에디터는 파일마다 부른다(`collectFolderMoves`)
            for ( const AssetFormatFolder& format : imported._listFormatFolder )
            {
                addRule( imported.makeFormatFolderID( oldBody, format._folder ), imported.makeFormatFolderID( newBody, format._folder ) );
            }
        }
        return listRule;
    }

    uint32 AssetReferenceFields::rewrite( string& inoutText, AssetReferenceSyntax syntax, const vector<RewriteRule>& listRule ) const
    {
        vector<Reference> listReference;
        extract( inoutText, syntax, listReference );
        // 뒤에서부터 바꿔 앞 참조의 자리가 밀리지 않게 한다. CMake 는 인자마다 따로 뽑아 글 순서가 아니므로 자리로 정렬한다.
        VectorUtil::sort( listReference, []( const Reference& left, const Reference& right )
        { return left._offset < right._offset; } );
        // 폴더를 옮기면 규칙 수와 참조 수가 함께 는다 — 참조마다 규칙을 훑지 않고 같은 글 · 접두(`/` · `.` 앞까지)를 해시로 찾는다. 여럿이 맞으면 앞 규칙이다.
        unordered_map<string_view, size_t> mapExactRule;
        unordered_map<string_view, size_t> mapPrefixRule;
        mapExactRule.reserve( listRule.size() );
        for ( size_t ruleIndex = 0; ruleIndex < listRule.size(); ++ruleIndex )
        {
            mapExactRule.emplace( listRule[ruleIndex]._oldPath, ruleIndex );
            if ( listRule[ruleIndex]._bPrefix )
                mapPrefixRule.emplace( listRule[ruleIndex]._oldPath, ruleIndex );
        }
        uint32 rewriteCount{ 0 };
        for ( auto itReference = listReference.rbegin(); itReference != listReference.rend(); ++itReference )
        {
            // GUID 참조는 옮겨도 그대로다 — 글이 경로가 아니다.
            if ( AssetIndex::isReferenceText( string_view{ inoutText }.substr( itReference->_offset, itReference->_length ) ) )
                continue;
            const string_view path      = itReference->_path;
            const auto        itExact   = mapExactRule.find( path );
            size_t            ruleIndex = itExact != mapExactRule.end() ? itExact->second : listRule.size();
            for ( size_t boundary = path.find_first_of( "/." ); boundary != string_view::npos; boundary = path.find_first_of( "/.", boundary + 1 ) )
            {
                const auto itPrefix = mapPrefixRule.find( path.substr( 0, boundary ) );
                if ( itPrefix != mapPrefixRule.end() && itPrefix->second < ruleIndex )
                    ruleIndex = itPrefix->second;
            }
            if ( ruleIndex == listRule.size() )
                continue;
            const RewriteRule& rule      = listRule[ruleIndex];
            string             rewritten = rule._newPath;
            rewritten += path.substr( rule._oldPath.size() );
            inoutText.replace( itReference->_offset, itReference->_length, rewritten );
            ++rewriteCount;
        }
        return rewriteCount;
    }
} // namespace sw

#include "AssetReferenceFields.cpp.gen.inl"
