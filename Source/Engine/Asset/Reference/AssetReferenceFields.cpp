/**
 * @file AssetReferenceFields.cpp
 * @brief 에셋 참조 칸 목록의 읽기 · 뽑기 · 있음 판정 · 고쳐 쓰기를 구현합니다. 뽑기는 `Scripts/lint/asset_reference_scan.py` 의 `_extract*` 와 같은 규칙이다.
 */
#include "pch.h"

#include "Engine/Asset/Reference/AssetReferenceFields.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/EngineDefaultSettings.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AssetReferenceFieldsInternal
        {
            /**
             * @brief 경로 낱말을 가르는 글자입니다(값 하나에 경로 여럿 — 쉼표 · 세미콜론 · 공백). 에셋 id 글자(`AssetPaths::isAssetIDChar`) 안에는 오지 않는다.
             * @details `( ) =` 는 명령 글 안의 경로(`object.spawn(prefab=<경로>)`)를 가른다. `#` 뒤는 파일 안의 항목 id 다(`DataCatalogInheritance`) - 참조는 앞의 파일이다.
             */
            static constexpr string_view kTokenSeparators = ",; \t\r\n#()=";
            /** @brief 이 글자가 든 낱말은 경로가 아니라 틀입니다(`{bind:…}` · CMake `${…}` · 와일드카드). */
            static constexpr string_view kTemplateCharacters = "{}$*%<>";
            /** @brief CMake 인자 앞에 올 수 있는 글자(줄 처음 말고)와 값이 끝나는 글자입니다. */
            static constexpr string_view kCMakeArgumentBoundary = " \t\r\n\"(";
            static constexpr string_view kCMakeValueEnd         = " \t\r\n\")";
            /** @brief 목록 원소 요소의 이름입니다(`<_listX><item>경로</item></_listX>` — 리플렉션 컨테이너 직렬화). */
            static constexpr string_view kItemElement = "item";

            /**
             * @brief 엔진 설정의 `_listAssetSearchPriority` 가 모두 @p listDomain 안에 있으면 true 입니다. 아니거나 읽지 못하면 오류를 남기고 false 입니다.
             * @details 우선순위는 도메인 목록의 부분집합이라 따로 적는다(순서가 정보다). 어긋나면 검색은 찾는데 참조 검사는 경로로 보지 않는 도메인이 생긴다.
             */
            static bool isSearchPriorityInDomains( const AbsolutePath& projectRoot, const vector<string>& listDomain )
            {
                const AbsolutePath path = projectRoot.join( AssetReferenceFields::kEngineConfigFile );
                JSONDocument       document;
                if ( document.loadFromFile( path ) == false )
                {
                    SW_LOG_ERROR_ID( "AssetReferenceFields.EngineConfigUnreadable", "Engine config %# could not be read", path.str() );
                    return false;
                }
                const JSONValue priority = document.getRoot().get( "_listAssetSearchPriority" );
                if ( priority.isArray() == false )
                {
                    SW_LOG_ERROR_ID( "AssetReferenceFields.NoSearchPriority", "Engine config %# needs _listAssetSearchPriority", path.str() );
                    return false;
                }
                bool bValid = true;
                for ( size_t index = 0; index < priority.size(); ++index )
                {
                    const auto domain = priority.at( index ).read<string>();
                    if ( domain.has_value() && VectorUtil::contains( listDomain, *domain ) )
                        continue;
                    SW_LOG_ERROR_ID( "AssetReferenceFields.PriorityNotDomain", "Engine config %#: _listAssetSearchPriority entry %# is not in _listDomain of %#", path.str(),
                                     static_cast<uint32>( index ), AssetReferenceFields::kConfigFile );
                    bValid = false;
                }
                return bValid;
            }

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

            static uint32 getLineOf( const vector<size_t>& listLineStart, size_t offset )
            {
                const auto itNext = std::upper_bound( listLineStart.begin(), listLineStart.end(), offset );
                return static_cast<uint32>( itNext - listLineStart.begin() );
            }

            /** @brief `>` 다음 자리입니다. 따옴표 안의 `>` 는 건너뛴다. */
            static size_t findTagEnd( string_view text, size_t tagStart )
            {
                utf8 quote = '\0';
                for ( size_t index = tagStart + 1; index < text.size(); ++index )
                {
                    const utf8 character = text[index];
                    if ( quote != '\0' )
                    {
                        if ( character == quote )
                            quote = '\0';
                    }
                    else if ( character == '"' || character == '\'' )
                    {
                        quote = character;
                    }
                    else if ( character == '>' )
                    {
                        return index + 1;
                    }
                }
                return text.size();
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

            /** @brief @p value 에서 키 길 @p listKey(@p keyIndex 부터)를 따라 내려간 객체들을 모읍니다. 가는 길의 배열은 원소마다 내려간다. */
            static void collectObjects( const JSONValue& value, const vector<string_view>& listKey, size_t keyIndex, vector<JSONValue>& outListObject )
            {
                if ( value.isArray() )
                {
                    for ( size_t index = 0; index < value.size(); ++index )
                    {
                        collectObjects( value.at( index ), listKey, keyIndex, outListObject );
                    }
                    return;
                }
                if ( value.isObject() == false )
                    return;
                if ( keyIndex == listKey.size() )
                {
                    outListObject.push_back( value );
                    return;
                }
                const JSONValue child = value.get( listKey[keyIndex] );
                if ( child.isValid() )
                    collectObjects( child, listKey, keyIndex + 1, outListObject );
            }

            /** @brief 칸 값의 글(글 하나 · 글 배열의 원소)에 뿌리 @p root 를 붙여 돌려줍니다. */
            static vector<string> readRootedTexts( const JSONValue& value, string_view root )
            {
                vector<string> listText;
                const auto     append = [&listText, root]( const JSONValue& element )
                {
                    if ( element.isString() == false )
                        return;
                    if ( root.empty() )
                    {
                        listText.push_back( element.asString() );
                        return;
                    }
                    StringBuilder<constant::buffer::kMax256> builder;
                    builder.appendFormat( "%#/%#", root, element.asString() );
                    listText.push_back( string( builder.view() ) );
                };
                if ( value.isArray() )
                {
                    for ( size_t index = 0; index < value.size(); ++index )
                    {
                        append( value.at( index ) );
                    }
                }
                else
                {
                    append( value );
                }
                return listText;
            }

            /** @brief 뿌리를 붙인 글 @p path 입니다. 뿌리가 비면 그대로다. */
            static string makeRooted( string_view root, string_view path )
            {
                if ( root.empty() )
                    return string( path );
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "%#/%#", root, path );
                return string( builder.view() );
            }

            /**
             * @brief 패턴 앞에 붙일 뿌리(@p entry 의 `_rootKey` 칸 글, 끝 `/` 없이)입니다. 칸을 적지 않았으면 빈 글이다.
             * @return 적었는데 없거나 비었으면 오류를 남기고 비어 있습니다.
             */
            static optional<string> readPatternRoot( const JSONDocument& document, const AssetReferenceConfigPattern& entry, string_view projectRelativePath )
            {
                if ( entry._rootKey.empty() )
                    return string{};
                const JSONValue rootValue = document.getRoot().get( entry._rootKey );
                string          root      = rootValue.isString() ? PathText::trimTrailingSlashes( rootValue.asString() ) : string{};
                if ( root.empty() )
                {
                    SW_LOG_ERROR_ID( "AssetReferenceFields.ConfigPatternNoRoot", "Config %#: the pattern root '%#' (%# of %#) is missing or empty", projectRelativePath, entry._rootKey,
                                     entry._keyPath, AssetReferenceFields::kConfigFile );
                    return nullopt;
                }
                return root;
            }

            /** @brief 도메인(`engine` · 두 마디 `game/<팩>`) 뒤 경로입니다. 도메인뿐이면 빈 글이다(파이썬 `_strip_domain`). */
            static string_view stripDomain( string_view assetID, const vector<string>& listPackDomain )
            {
                const size_t firstSlash = assetID.find( '/' );
                if ( firstSlash == string_view::npos )
                    return {};
                if ( VectorUtil::contains( listPackDomain, string( assetID.substr( 0, firstSlash ) ) ) == false )
                    return assetID.substr( firstSlash + 1 );
                const size_t secondSlash = assetID.find( '/', firstSlash + 1 );
                return secondSlash == string_view::npos ? string_view{} : assetID.substr( secondSlash + 1 );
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
                        size_t contentEnd = cursor + 1;
                        while ( contentEnd < text.size() && text[contentEnd] != '"' )
                        {
                            contentEnd += text[contentEnd] == '\\' ? 2 : 1;
                        }
                        contentEnd = std::min( contentEnd, text.size() );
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
} // namespace sw

namespace sw
{
    void AssetIDSet::addFile( string_view assetID )
    {
        const string lowered = PathText::normalizePath( assetID ).str();
        size_t       slash   = lowered.rfind( '/' );
        while ( slash != string::npos && slash > 0 )
        {
            if ( _setFolder.insert( lowered.substr( 0, slash ) ).second == false )
                break; // 위 폴더들은 이미 들어 있다
            slash = lowered.rfind( '/', slash - 1 );
        }
        _setFile.insert( lowered );
    }

    bool AssetIDSet::contains( string_view assetID ) const
    {
        const string key( assetID );
        return _setFile.find( key ) != _setFile.end() || _setFolder.find( key ) != _setFolder.end();
    }

    void AssetReferenceFieldsConfig::validate( ValidationContext& context ) const
    {
        const auto validateTexts = [&context]( const vector<string>& listText, const utf8* pKey )
        {
            if ( VectorUtil::containsIf( listText, []( const string& text )
            { return text.empty(); } ) )
                context.addError( "AssetReferenceFields.ElementNotText", "'%#' has an empty entry", pKey );
        };
        validateTexts( _listDomain, "_listDomain" );
        validateTexts( _listUncheckedDomain, "_listUncheckedDomain" );
        validateTexts( _listTextExtension, "_listTextExtension" );
        validateTexts( _listCMakeFile, "_listCMakeFile" );
        validateTexts( _listCMakeArgument, "_listCMakeArgument" );
        validateTexts( _listTagAttribute, "_listTagAttribute" );
        validateTexts( _listConfigFile, "_listConfigFile" );
        validateTexts( _listWriteTargetField, "_listWriteTargetField" );
        for ( const AssetReferenceConfigPattern& entry : _listConfigPattern )
        {
            if ( entry._filePattern.empty() || entry._keyPath.empty() )
                context.addError( "AssetReferenceFields.ConfigPatternIncomplete", "'_listConfigPattern' has an entry without _filePattern or _keyPath" );
        }
        // 공용 팩은 쿠커가 읽는 컴파일 상수다. 도메인 목록에서 빠지면 참조 검사가 그 팩의 경로를 경로로 보지 않는다.
        for ( const utf8* pShared : constant::path::kArrSharedPack )
        {
            if ( VectorUtil::contains( _listDomain, string( pShared ) ) == false )
                context.addError( "AssetReferenceFields.SharedPackNotDomain", "'_listDomain' has no '%#' (constant::path::kArrSharedPack)", pShared );
        }
    }

    bool AssetReferenceFields::load( const AbsolutePath& projectRoot )
    {
        const AbsolutePath         path = projectRoot.join( kConfigFile );
        AssetReferenceFieldsConfig config;
        const ReadResult           read = ConfigSubsystem::readConfigFile( config, path );
        if ( read == ReadResult::Missing )
            SW_LOG_ERROR_ID( "AssetReferenceFields.ConfigMissing", "Asset reference fields %# are missing", path.str() );
        const bool bValid = _identityRules.load( projectRoot ) && read == ReadResult::Read; // 틀린 칸은 읽기 · 검사가 이름과 함께 남겼다
        if ( bValid == false )
            return false;
        if ( AssetReferenceFieldsInternal::isSearchPriorityInDomains( projectRoot, config._listDomain ) == false )
            return false;
        _listDomain           = std::move( config._listDomain );
        _listUncheckedDomain  = std::move( config._listUncheckedDomain );
        _listTextExtension    = std::move( config._listTextExtension );
        _listCMakeFile        = std::move( config._listCMakeFile );
        _listCMakeArgument    = std::move( config._listCMakeArgument );
        _listTagAttribute     = std::move( config._listTagAttribute );
        _listConfigFile       = std::move( config._listConfigFile );
        _listConfigPattern    = std::move( config._listConfigPattern );
        _listWriteTargetField = std::move( config._listWriteTargetField );
        _setField.clear();
        return loadGeneratedProperties( projectRoot );
    }

    const AssetReferenceFields& AssetReferenceFields::getProjectRules()
    {
        return ProjectDevSettings<AssetReferenceFields>::get();
    }

    bool AssetReferenceFields::loadGeneratedProperties( const AbsolutePath& projectRoot )
    {
        const AbsolutePath path = projectRoot.join( kGeneratedFile );
        JSONDocument       document;
        if ( document.loadFromFile( path ) == false )
        {
            SW_LOG_ERROR_ID( "AssetReferenceFields.GeneratedUnreadable", "Generated asset reference fields %# could not be read", path.str() );
            return false;
        }
        const JSONValue listOwner = document.getRoot().get( "listOwner" );
        if ( listOwner.isArray() == false )
        {
            SW_LOG_ERROR_ID( "AssetReferenceFields.GeneratedInvalid", "Generated asset reference fields %# need listOwner", path.str() );
            return false;
        }
        for ( size_t ownerIndex = 0; ownerIndex < listOwner.size(); ++ownerIndex )
        {
            const JSONValue listField = listOwner.at( ownerIndex ).get( "listField" );
            if ( listField.isArray() == false )
            {
                SW_LOG_ERROR_ID( "AssetReferenceFields.GeneratedInvalid2", "Generated asset reference fields %#: owner %# needs listField", path.str(), static_cast<uint32>( ownerIndex ) );
                return false;
            }
            for ( size_t fieldIndex = 0; fieldIndex < listField.size(); ++fieldIndex )
            {
                const auto field = listField.at( fieldIndex ).read<string>();
                if ( field.has_value() == false || field->empty() )
                {
                    SW_LOG_ERROR_ID( "AssetReferenceFields.GeneratedInvalid3", "Generated asset reference fields %#: owner %# field %# is not a non-empty string", path.str(), static_cast<uint32>( ownerIndex ),
                                     static_cast<uint32>( fieldIndex ) );
                    return false;
                }
                _setField.insert( *field );
            }
        }
        return true;
    }

    bool AssetReferenceFields::isField( string_view name ) const
    {
        return ContainerUtil::find( _setField, name ) != _setField.end();
    }

    bool AssetReferenceFields::isTagAttribute( string_view tag, string_view attribute ) const
    {
        if ( isField( attribute ) )
            return true;
        return std::any_of( _listTagAttribute.begin(), _listTagAttribute.end(), [tag, attribute]( const string& entry )
        {
            const string_view text{ entry };
            const size_t      dot = text.find( '.' );
            return dot != string_view::npos && text.substr( 0, dot ) == tag && text.substr( dot + 1 ) == attribute;
        } );
    }

    bool AssetReferenceFields::isTextAsset( string_view assetID ) const
    {
        const string lowered = PathText::normalizePath( assetID ).str();
        return std::any_of( _listTextExtension.begin(), _listTextExtension.end(), [&lowered]( const string& extension )
        { return StringUtil::endsWith( lowered, extension ); } );
    }

    bool AssetReferenceFields::isReferrer( string_view assetID ) const
    {
        const string lowered = PathText::normalizePath( assetID ).str();
        // 리다이렉트 표(`redirects.xml`)는 옛 id 를 적는 글이다 — 있는지 검사하거나 옮기기가 고칠 참조가 아니다(`from` 은 다른 형식의 경로 칸 이름이기도 하다).
        if ( isTextAsset( lowered ) == false || AssetPaths::startsWithDomain( lowered, _listUncheckedDomain ) || AssetRedirect::isTable( lowered ) )
            return false;
        // 파생 뿌리의 글(임포터가 쓴 머티리얼 · 프리팹)은 그 원본 종류가 `_bGeneratedReferrers` 면 훑지 않는다 — 참조를 맞추는 것은 임포터의 몫이다.
        if ( AssetIdentityRules::isUnderDerivedFolder( lowered ) == false )
            return true;
        const string_view fileName = PathText::getFileNamePart( lowered );
        return std::none_of( _identityRules._listImportedFolder.begin(), _identityRules._listImportedFolder.end(), [fileName]( const AssetImportedFolder& folder )
        {
            return folder._bGeneratedReferrers && std::any_of( folder._listOutputSuffix.begin(), folder._listOutputSuffix.end(), [fileName]( const string& suffix )
            { return StringUtil::endsWith( fileName, suffix ); } );
        } );
    }

    bool AssetReferenceFields::isChecked( string_view path ) const
    {
        return AssetPaths::startsWithDomain( path, _listUncheckedDomain ) == false;
    }

    bool AssetReferenceFields::isConfigReferrer( string_view projectRelativePath ) const
    {
        return StringUtil::matchesAnyPathPattern( _listConfigFile, projectRelativePath );
    }

    bool AssetReferenceFields::hasConfigPatterns( string_view projectRelativePath ) const
    {
        return std::any_of( _listConfigPattern.begin(), _listConfigPattern.end(), [projectRelativePath]( const AssetReferenceConfigPattern& entry )
        { return StringUtil::matchesPathPattern( entry._filePattern, projectRelativePath ); } );
    }

    bool AssetReferenceFields::isWriteTarget( string_view field ) const
    {
        return VectorUtil::contains( _listWriteTargetField, string( field ) );
    }

    optional<vector<AssetPatternMiss>> AssetReferenceFields::findUnmatchedPatterns( string_view projectRelativePath, string_view text, const AssetIDSet& assets ) const
    {
        vector<AssetPatternMiss>                   listMiss;
        vector<const AssetReferenceConfigPattern*> listEntry;
        for ( const AssetReferenceConfigPattern& entry : _listConfigPattern )
        {
            if ( entry._bMayMatchNothing == false && entry._kind != AssetConfigPatternKind::FileName && StringUtil::matchesPathPattern( entry._filePattern, projectRelativePath ) )
                listEntry.push_back( &entry );
        }
        if ( listEntry.empty() )
            return listMiss;
        JSONDocument document;
        if ( document.parse( text ) == false )
        {
            SW_LOG_ERROR_ID( "AssetReferenceFields.ConfigPatternUnreadable", "Config %# declares asset patterns in %# but is not valid JSON", projectRelativePath, kConfigFile );
            return nullopt;
        }
        // 산출물(`imported/<도메인>/…`)은 원본이 속한 팩 자리(`<도메인>/…`)로 맞춘다 — 쿠커 `PackReachableSet` 의 항상 담기와 같은 판정이다.
        vector<string> listOwnerID;
        listOwnerID.reserve( assets.getFiles().size() );
        for ( const string& assetID : assets.getFiles() )
        {
            string contentID = AssetIdentityRules::findImportedContentID( assetID );
            listOwnerID.push_back( contentID.empty() ? assetID : std::move( contentID ) );
        }
        vector<string> listDomainRelative; // 도메인 기준 패턴(팩 청크)이 맞출 글 — 처음 쓸 때 짓는다
        for ( const AssetReferenceConfigPattern* pEntry : listEntry )
        {
            const optional<string> root = AssetReferenceFieldsInternal::readPatternRoot( document, *pEntry, projectRelativePath );
            if ( root.has_value() == false )
                return nullopt;
            const bool bDomainRelative = pEntry->_kind == AssetConfigPatternKind::DomainRelative;
            if ( bDomainRelative && listDomainRelative.empty() )
            {
                for ( const string& ownerID : listOwnerID )
                {
                    const string_view relative = AssetReferenceFieldsInternal::stripDomain( ownerID, _identityRules._listPackDomain );
                    if ( relative.empty() == false )
                        listDomainRelative.emplace_back( relative );
                }
            }
            const vector<string>& listCandidate = bDomainRelative ? listDomainRelative : listOwnerID;
            vector<string_view>   listKey       = StringUtil::split( pEntry->_keyPath, ".", StringUtil::kSplitDropEmpty );
            if ( listKey.empty() )
                continue; // 빈 키 길은 읽기 검사(`AssetReferenceFieldsConfig::validate`)가 거절했다
            const string_view key = listKey.back();
            listKey.pop_back();
            vector<JSONValue> listObject;
            AssetReferenceFieldsInternal::collectObjects( document.getRoot(), listKey, 0, listObject );
            for ( const JSONValue& object : listObject )
            {
                // 담기 패턴이 비면(임포트 규칙 필터는 포함 목록이 비면 모두 포함) 뺄 패턴을 그 안으로 좁히지 않는다.
                const vector<string> listWithin =
                    pEntry->_withinKey.empty() ? vector<string>{} : AssetReferenceFieldsInternal::readRootedTexts( object.get( pEntry->_withinKey ), *root );
                for ( const string& pattern : AssetReferenceFieldsInternal::readRootedTexts( object.get( key ), *root ) )
                {
                    const bool bMatched = std::any_of( listCandidate.begin(), listCandidate.end(), [&pattern, &listWithin]( const string& candidate )
                    { return StringUtil::matchesPathPattern( pattern, candidate ) && ( listWithin.empty() || StringUtil::matchesAnyPathPattern( listWithin, candidate ) ); } );
                    if ( bMatched == false )
                        listMiss.push_back( AssetPatternMiss{ pEntry->_keyPath, StringUtil::toLower( pattern ) } );
                }
            }
        }
        return listMiss;
    }

    optional<vector<string>> AssetReferenceFields::collectConfigFiles( const AbsolutePath& projectRoot ) const
    {
        vector<string> listConfigFile;
        const size_t   prefixLength = projectRoot.str().size() + 1;
        const bool     bListed      = FileUtil::forEachFolderEntry( projectRoot.join( config::kDirConfig ), ScanDepth::Recursive, [this, &listConfigFile, prefixLength]( const FolderEntry& entry )
                 {
            const string_view relativePath = entry._path.size() > prefixLength ? entry._path.substr( prefixLength ) : string_view{};
            if ( entry._bFolder == false && ( isConfigReferrer( relativePath ) || hasConfigPatterns( relativePath ) ) )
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

    vector<AssetUndeclaredValue> AssetReferenceFields::findUndeclaredPathValues( string_view projectRelativePath, string_view text ) const
    {
        vector<AssetUndeclaredValue> listValue;
        if ( isConfigReferrer( projectRelativePath ) == false )
            return listValue;
        vector<string_view> listDeclared;
        for ( const AssetReferenceConfigPattern& entry : _listConfigPattern )
        {
            if ( StringUtil::matchesPathPattern( entry._filePattern, projectRelativePath ) )
                listDeclared.push_back( entry._keyPath );
        }
        AssetReferenceFieldsInternal::forEachJSONString( text, [this, text, &listDeclared, &listValue]( string_view keyPath, size_t start, size_t end )
        {
            const string_view value = text.substr( start, end - start );
            // 경로 · 패턴에는 빈칸이 오지 않는다(에셋 이름 규칙) — 설명 글(`$schema_note`)의 `*` 는 패턴이 아니다.
            if ( std::any_of( value.begin(), value.end(), []( utf8 character )
            { return CharUtil::isSpace( character ); } ) )
                return;
            // 원본 · 파생 뿌리의 id(`raw/…` · `imported/…`)도 경로다. 참조 도메인 목록(`_listDomain`)에는 원본 도메인이 없어 원본 경로 칸이 선언을 비켜 갔다(L7 의 모델 임포트 규칙).
            // 도메인 이름만 든 값(`"raw"`)은 형식 이름일 수 있어 `/` 가 있을 때만 본다(파이썬 `find_undeclared_path_values` 와 같다).
            const string      normalized = PathText::normalizePath( value ).str();
            const bool        bRootPath  = normalized.find( '/' ) != string::npos && AssetPaths::findRootKind( normalized ) != ContentRootKind::Authored;
            const bool        bPathShape = value.find( '*' ) != string_view::npos || AssetPaths::startsWithDomain( normalized, _listDomain ) || bRootPath;
            const size_t      lastDot    = keyPath.rfind( '.' );
            const string_view field      = lastDot == string_view::npos ? keyPath : keyPath.substr( lastDot + 1 );
            if ( bPathShape && isField( field ) == false && VectorUtil::contains( listDeclared, keyPath ) == false )
                listValue.push_back( AssetUndeclaredValue{ string( keyPath ), string( value ) } );
        } );
        return listValue;
    }

    AssetPatternRewrite AssetReferenceFields::rewriteConfigPatterns( string_view projectRelativePath, string& inoutText, const vector<AssetReferenceRewriteRule>& listRule ) const
    {
        AssetPatternRewrite                        result;
        vector<const AssetReferenceConfigPattern*> listEntry;
        for ( const AssetReferenceConfigPattern& entry : _listConfigPattern )
        {
            if ( entry._kind == AssetConfigPatternKind::AssetID && StringUtil::matchesPathPattern( entry._filePattern, projectRelativePath ) )
                listEntry.push_back( &entry );
        }
        JSONDocument document;
        if ( listEntry.empty() || document.parse( inoutText ) == false )
            return result;
        struct Edit
        {
            size_t _start{ 0 };
            size_t _end{ 0 };
            string _text;
        };
        vector<Edit> listEdit;
        bool         bRootMissing = false;
        AssetReferenceFieldsInternal::forEachJSONString( inoutText, [&]( string_view keyPath, size_t start, size_t end )
        {
            const auto itEntry = std::find_if( listEntry.begin(), listEntry.end(), [keyPath]( const AssetReferenceConfigPattern* pEntry )
            { return pEntry->_keyPath == keyPath; } );
            if ( itEntry == listEntry.end() || bRootMissing )
                return;
            const optional<string> root = AssetReferenceFieldsInternal::readPatternRoot( document, **itEntry, projectRelativePath );
            if ( root.has_value() == false )
            {
                bRootMissing = true;
                return;
            }
            const string_view written = string_view{ inoutText }.substr( start, end - start );
            const string      rooted  = AssetReferenceFieldsInternal::makeRooted( *root, written );
            const string      lowered = StringUtil::toLower( rooted );
            // 와일드카드 앞의 글자 그대로인 앞머리만 맞춘다 — 옛 자리는 와일드카드를 담지 않으므로 같은 글이면 그 부분이 글자 그대로다(`rewrite` 와 같은 `/` · `.` 경계).
            const auto itRule = std::find_if( listRule.begin(), listRule.end(), [&lowered]( const AssetReferenceRewriteRule& rule )
            {
                const bool bBoundary = lowered.size() > rule._oldPath.size() && ( lowered[rule._oldPath.size()] == '/' || lowered[rule._oldPath.size()] == '.' );
                return lowered == rule._oldPath || ( rule._bPrefix && bBoundary && StringUtil::startsWith( lowered, rule._oldPath ) );
            } );
            if ( itRule == listRule.end() )
                return;
            string rewritten = itRule->_newPath;
            rewritten += string_view{ rooted }.substr( itRule->_oldPath.size() );
            if ( root->empty() == false )
            {
                const bool bUnderRoot = rewritten.size() > root->size() && rewritten[root->size()] == '/' && StringUtil::startsWith( rewritten, *root, TextCase::IgnoreCase );
                if ( bUnderRoot == false )
                {
                    StringBuilder<constant::buffer::kMax512> builder;
                    builder.appendFormat( "%#: %# = '%#' would move outside its root '%#' (%#)", projectRelativePath, keyPath, written, *root, rewritten );
                    result._listUnfixed.push_back( string( builder.view() ) );
                    return;
                }
                rewritten.erase( 0, root->size() + 1 );
            }
            listEdit.push_back( Edit{ start, end, std::move( rewritten ) } );
        } );
        if ( bRootMissing )
            return AssetPatternRewrite{}; // 이유는 readPatternRoot 가 남겼다 — 고치지 않는다
        for ( auto itEdit = listEdit.rbegin(); itEdit != listEdit.rend(); ++itEdit )
        {
            inoutText.replace( itEdit->_start, itEdit->_end - itEdit->_start, itEdit->_text );
        }
        result._rewriteCount = static_cast<uint32>( listEdit.size() );
        return result;
    }

    AssetReferenceSyntax AssetReferenceFields::getSyntaxOf( string_view path )
    {
        if ( PathText::hasExtension( path, ".json" ) )
            return AssetReferenceSyntax::JSON;
        const bool bCMake = PathText::hasExtension( path, ".cmake" ) || StringUtil::endsWith( PathText::normalizeSeparators( path ), "/CMakeLists.txt" ) || path == "CMakeLists.txt";
        return bCMake ? AssetReferenceSyntax::CMake : AssetReferenceSyntax::XML;
    }

    void AssetReferenceFields::appendTokens( string_view text, size_t valueStart, size_t valueEnd, string_view field, const vector<size_t>& listLineStart,
                                             vector<AssetReference>& outListReference, bool bFreeText ) const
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
                std::any_of( token.begin(), token.end(), []( utf8 character )
            { return CharUtil::isAnyOf( character, AssetReferenceFieldsInternal::kTemplateCharacters ); } );
            if ( token.empty() || bTemplate )
                continue;
            AssetReference reference;
            if ( bFreeText == false && AssetIndex::isReferenceText( token ) )
            {
                // GUID 참조 — 지금 경로는 런타임 색인이 안다. 풀리지 않으면 글 그대로 두어 있음 판정이 잡는다(고르거나 버리지 않는다).
                reference._guid                 = AssetIndex::parseReferenceText( token );
                const optional<string> resolved = reference._guid.has_value() ? AssetIndex::resolve( *reference._guid ) : optional<string>{};
                reference._path                 = resolved.has_value() ? PathText::normalizePath( *resolved ).str() : string( token );
            }
            else
            {
                reference._path = PathText::normalizePath( token ).str();
                if ( AssetPaths::startsWithDomain( reference._path, _listDomain ) == false )
                    continue;
            }
            reference._line   = AssetReferenceFieldsInternal::getLineOf( listLineStart, tokenStart );
            reference._field  = string( field );
            reference._offset = tokenStart;
            reference._length = token.size();
            outListReference.push_back( std::move( reference ) );
        }
    }

    void AssetReferenceFields::extractXML( string_view text, const vector<size_t>& listLineStart, vector<AssetReference>& outListReference ) const
    {
        vector<string> listOpenField; // 열린 경로 요소(안의 글이 값이다). `<item>` 은 부모 칸 이름으로 쌓는다
        size_t         cursor = 0;
        while ( cursor < text.size() )
        {
            const size_t tagStart = text.find( '<', cursor );
            const size_t textEnd  = tagStart == string_view::npos ? text.size() : tagStart;
            if ( listOpenField.empty() == false && textEnd > cursor )
                appendTokens( text, cursor, textEnd, listOpenField.back(), listLineStart, outListReference );
            if ( tagStart == string_view::npos )
                break;
            const string_view rest = text.substr( tagStart );
            if ( StringUtil::startsWith( rest, "<!--" ) )
            {
                const size_t commentEnd = text.find( "-->", tagStart + 4 );
                cursor                  = commentEnd == string_view::npos ? text.size() : commentEnd + 3;
                continue;
            }
            if ( StringUtil::startsWith( rest, "<?" ) || StringUtil::startsWith( rest, "<!" ) )
            {
                const size_t declarationEnd = text.find( '>', tagStart );
                cursor                      = declarationEnd == string_view::npos ? text.size() : declarationEnd + 1;
                continue;
            }
            const size_t tagEnd   = AssetReferenceFieldsInternal::findTagEnd( text, tagStart );
            const bool   bClosing = tagStart + 1 < text.size() && text[tagStart + 1] == '/';
            size_t       position = tagStart + ( bClosing ? 2 : 1 );
            while ( position < tagEnd && CharUtil::isSpace( text[position] ) )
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
                if ( listOpenField.empty() == false && listOpenField.back() == name )
                    listOpenField.pop_back();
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
                while ( equals < tagEnd && CharUtil::isSpace( text[equals] ) )
                {
                    ++equals;
                }
                if ( equals >= tagEnd || text[equals] != '=' )
                    continue;
                size_t quote = equals + 1;
                while ( quote < tagEnd && CharUtil::isSpace( text[quote] ) )
                {
                    ++quote;
                }
                if ( quote >= tagEnd || ( text[quote] != '"' && text[quote] != '\'' ) )
                {
                    position = quote;
                    continue;
                }
                const size_t valueEnd = text.find( text[quote], quote + 1 );
                if ( valueEnd == string_view::npos || valueEnd >= tagEnd )
                    break;
                if ( isTagAttribute( name, attribute ) )
                    appendTokens( text, quote + 1, valueEnd, attribute, listLineStart, outListReference, isField( attribute ) == false );
                position = valueEnd + 1;
            }

            size_t last = tagEnd - 1; // `>` 자리
            while ( last > tagStart && ( text[last] == '>' || CharUtil::isSpace( text[last] ) ) )
            {
                --last;
            }
            const bool bSelfClosing = text[last] == '/';
            if ( bSelfClosing == false )
            {
                if ( isField( name ) )
                    listOpenField.emplace_back( name );
                else if ( listOpenField.empty() == false && name == AssetReferenceFieldsInternal::kItemElement )
                    listOpenField.push_back( listOpenField.back() );
            }
            cursor = tagEnd;
        }
    }

    void AssetReferenceFields::extractJSON( string_view text, const vector<size_t>& listLineStart, vector<AssetReference>& outListReference ) const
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
            while ( keyEnd < text.size() && ( CharUtil::isXMLNameByte( text[keyEnd] ) && text[keyEnd] != ':' ) )
            {
                ++keyEnd;
            }
            size_t colon = keyEnd + 1;
            while ( colon < text.size() && CharUtil::isSpace( text[colon] ) )
            {
                ++colon;
            }
            if ( keyEnd >= text.size() || text[keyEnd] != '"' || colon >= text.size() || text[colon] != ':' )
            {
                ++cursor;
                continue;
            }
            size_t valueStart = colon + 1;
            while ( valueStart < text.size() && CharUtil::isSpace( text[valueStart] ) )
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
                const size_t arrayEnd = std::min( text.find( ']', valueStart ), text.size() );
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

    void AssetReferenceFields::extractCMake( string_view text, const vector<size_t>& listLineStart, vector<AssetReference>& outListReference ) const
    {
        for ( const string& argument : _listCMakeArgument )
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

    void AssetReferenceFields::extract( string_view text, AssetReferenceSyntax syntax, vector<AssetReference>& outListReference ) const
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

    bool AssetReferenceFields::canResolve( string_view assetID, const AssetIDSet& assets ) const
    {
        return assets.contains( assetID );
    }

    vector<AssetReferenceRewriteRule> AssetReferenceFields::makeRewriteRules( string_view oldID, string_view newID, bool bFolder ) const
    {
        const string                      oldPath = PathText::normalizePath( oldID ).str();
        const string                      newPath = PathText::normalizePath( newID ).str();
        vector<AssetReferenceRewriteRule> listRule{
            AssetReferenceRewriteRule{ oldPath, newPath, bFolder }
        };
        // 원본을 옮기면 그 산출물 자리도 옮긴다. 산출물은 원본과 같은 콘텐츠 경로의 파생 뿌리(`imported/…`)에 있다 — 원본 도메인 줄은 `raw/` 를 뗀 자리,
        // 팩 포함 줄(음성)은 사람이 적는 뿌리의 원본 자리 그대로다.
        const string          oldContentID = AssetIdentityRules::findImportSourceContentID( oldPath );
        const string          newContentID = AssetIdentityRules::findImportSourceContentID( newPath );
        const ContentRootKind oldRoot      = AssetPaths::findRootKind( oldPath );
        const ContentRootKind newRoot      = AssetPaths::findRootKind( newPath );
        for ( const AssetImportedFolder& imported : _identityRules._listImportedFolder )
        {
            const bool  bAuthored = oldRoot == ContentRootKind::Authored && newRoot == ContentRootKind::Authored;
            string_view oldBody   = imported._bPackedSource ? ( bAuthored ? string_view{ oldPath } : string_view{} ) : string_view{ oldContentID };
            string_view newBody   = imported._bPackedSource ? ( bAuthored ? string_view{ newPath } : string_view{} ) : string_view{ newContentID };
            if ( oldBody.empty() || newBody.empty() )
                continue;
            if ( bFolder == false )
            {
                const auto findSourceExtension = [&imported]( string_view path )
                {
                    const auto found = std::find_if( imported._listSourceExtension.begin(), imported._listSourceExtension.end(), [path]( const string& extension )
                    { return StringUtil::endsWith( path, extension ); } );
                    return found == imported._listSourceExtension.end() ? size_t{ 0 } : found->size();
                };
                const size_t oldExtension = findSourceExtension( oldBody );
                const size_t newExtension = findSourceExtension( newBody );
                if ( oldExtension == 0 || newExtension == 0 )
                    continue;
                oldBody.remove_suffix( oldExtension );
                newBody.remove_suffix( newExtension );
            }
            // 산출물은 `<이름>.mesh` · `<이름>/…` 라 접두로 바꾼다. 두 줄이 같은 원본을 내면(`.vrm`) 같은 규칙이라 한 번만 둔다.
            AssetReferenceRewriteRule rule{ AssetIdentityRules::makeImportedID( oldBody ), AssetIdentityRules::makeImportedID( newBody ), true };
            if ( rule._oldPath.empty() == false && rule._newPath.empty() == false && VectorUtil::containsIf( listRule, [&rule]( const AssetReferenceRewriteRule& existing )
            { return existing._oldPath == rule._oldPath && existing._newPath == rule._newPath; } ) == false )
                listRule.push_back( std::move( rule ) );
        }
        return listRule;
    }

    uint32 AssetReferenceFields::rewrite( string& inoutText, AssetReferenceSyntax syntax, const vector<AssetReferenceRewriteRule>& listRule ) const
    {
        vector<AssetReference> listReference;
        extract( inoutText, syntax, listReference );
        // 뒤에서부터 바꿔 앞 참조의 자리가 밀리지 않게 한다. CMake 는 인자마다 따로 뽑아 글 순서가 아니므로 자리로 정렬한다.
        VectorUtil::sort( listReference, []( const AssetReference& left, const AssetReference& right )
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
            const AssetReferenceRewriteRule& rule      = listRule[ruleIndex];
            string                           rewritten = rule._newPath;
            rewritten += path.substr( rule._oldPath.size() );
            inoutText.replace( itReference->_offset, itReference->_length, rewritten );
            ++rewriteCount;
        }
        return rewriteCount;
    }
} // namespace sw
