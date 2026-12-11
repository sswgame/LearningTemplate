#include "pch.h"

#include "Engine/Content/AssetCookPath.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistry.h"

namespace sw
{
    namespace
    {
        struct AssetFormatInternal
        {
            /** @brief @p type 의 첫 저작 소스 접미사(원본 이름 `.scene.xml`)입니다. 쿠킹하지 않는 종류면 빈 글입니다. */
            static string_view findCanonicalSource( const AssetTypeDef& type )
            {
                for ( uint32 index = 0; index < type._suffixCount; ++index )
                {
                    if ( type._pSuffix[index]._role == AssetSuffixRole::CookSource )
                        return type._pSuffix[index]._text;
                }
                return {};
            }

            /** @brief 맞은 접미사가 @p role 이면 true 입니다. */
            static bool hasRole( const AssetSuffixMatch& match, AssetSuffixRole role ) { return match.isMatched() && match._pSuffix->_role == role; }
        };
    } // namespace

    string AssetCookPath::toCookedPath( string_view path )
    {
        const AssetSuffixMatch match     = AssetTypeRegistry::findSuffix( path );
        const bool             bCookName = match.isMatched() && match._pSuffix->_role != AssetSuffixRole::Plain && match._pType->_cookedSuffix.empty() == false;
        if ( bCookName == false )
            return {};
        string cooked( path.substr( 0, path.size() - match._pSuffix->_text.size() ) );
        cooked += match._pType->_cookedSuffix;
        return cooked;
    }

    bool AssetCookPath::isCookableSource( string_view path )
    {
        return AssetFormatInternal::hasRole( AssetTypeRegistry::findSuffix( path ), AssetSuffixRole::CookSource );
    }

    bool AssetCookPath::isCookedOutput( string_view path )
    {
        return AssetFormatInternal::hasRole( AssetTypeRegistry::findSuffix( path ), AssetSuffixRole::Cooked );
    }

    bool AssetCookPath::isCookableSource( string_view path, const AssetTypeDef& type )
    {
        const AssetSuffixMatch match = AssetTypeRegistry::findSuffix( path );
        return AssetFormatInternal::hasRole( match, AssetSuffixRole::CookSource ) && match._pType->_name == type._name;
    }

    void AssetCookPath::appendSourceSuffixes( const AssetTypeDef& type, vector<string_view>& outListSuffix )
    {
        for ( uint32 index = 0; index < type._suffixCount; ++index )
        {
            if ( type._pSuffix[index]._role == AssetSuffixRole::CookSource )
                outListSuffix.push_back( type._pSuffix[index]._text );
        }
    }

    bool AssetCookPath::collectFilesToCook( const AbsolutePath& contentRoot, const vector<string>& listActivePackRoot, const vector<string_view>& listSuffix,
                                            vector<CookSourceFile>& outListSource )
    {
        outListSource.clear();
        // 접미사가 모두 같은 확장자(`.xml`)로 끝나면 나열에서 거른다. 콘텐츠 트리의 텍스처 · 메시까지 목록에 담지 않으려는 것이다.
        const auto getLastExtension = []( string_view suffix )
        {
            const size_t dot = suffix.rfind( '.' );
            return dot == string_view::npos ? string_view{} : suffix.substr( dot );
        };
        string_view extension = listSuffix.size() > 0 ? getLastExtension( *listSuffix.begin() ) : string_view{};
        for ( const string_view suffix : listSuffix )
        {
            extension = getLastExtension( suffix ) == extension ? extension : string_view{};
        }
        vector<AbsolutePath> listFile;
        if ( AssetPaths::collectAuthoredAndDerivedFiles( contentRoot, extension, listFile ) == false ) // 파생 뿌리 산출물(모델 프리팹 · 머티리얼)도 굽는다
            return false;
        VectorUtil::sort( listFile ); // 같은 쿠킹본을 쓰는 두 소스 가운데 어느 것이 먼저인지 · 출력 순서가 실행마다 같다

        vector<PathKey> listActiveKey;
        for ( const string& activePackRoot : listActivePackRoot )
        {
            listActiveKey.push_back( PathText::normalizePath( PathText::trimTrailingSlashes( activePackRoot ) ) );
        }
        for ( AbsolutePath& filePath : listFile )
        {
            bool bSuffix = false;
            for ( const string_view suffix : listSuffix )
            {
                bSuffix = bSuffix || StringUtil::endsWith( filePath.str(), suffix, TextCase::IgnoreCase );
            }
            if ( bSuffix == false )
                continue;
            // 루트 밖 파일(링크를 따라간 자리)을 루트 길이로 잘라 id 를 지으면 다른 에셋의 id 가 쿠킹 입력이 된다. 파생 뿌리 파일은 `imported/…` id 다.
            string assetID = AssetPaths::normalizeAssetID( AssetPaths::toContentAssetID( contentRoot, filePath.str() ) ); // 팩 쿠커의 id(`AssetPaths::makeAssetID`)와 같은 정규화
            if ( assetID.empty() )
            {
                SW_LOG_ERROR_ID( "AssetCookPath.ScannedFileNotAssetID", "Cook scan listed '%#', which is not an asset id under the content root '%#'", filePath.str(), contentRoot.str() );
                return false;
            }
            // 팩 뿌리(`game/<팩>`)는 늘 소문자라 접은 키로 구간을 견준다. 산출물은 원본이 속한 팩을 따른다(`imported/` 를 뗀 자리로 견준다).
            const string_view underImported = AssetPaths::findUnderDomain( assetID, AssetPaths::kImportedDomain );
            const PathKey     key           = PathText::normalizePath( underImported.empty() ? string_view{ assetID } : underImported );
            const bool        bInactivePack = listActiveKey.empty() == false && key.isAtOrUnderComponent( constant::path::kGamePack ) &&
                                       VectorUtil::containsIf( listActiveKey, [&key]( const PathKey& activeKey )
            { return key.isAtOrUnderComponent( activeKey.str() ); } ) == false;
            if ( bInactivePack )
                continue;
            outListSource.push_back( CookSourceFile{ std::move( assetID ), std::move( filePath ) } );
        }
        return true;
    }

    string AssetCookPath::toSourcePath( string_view path, const AssetTypeDef& type )
    {
        if ( path.empty() || isCookableSource( path, type ) )
            return string( path );

        const string_view canonical = AssetFormatInternal::findCanonicalSource( type );
        if ( canonical.empty() )
            return string( path );

        // 같은 종류의 쿠킹하지 않는 이름(쿠킹본 · 확장자 없는 이름)은 그 접미사를 원본으로 바꾼다.
        const AssetSuffixMatch match       = AssetTypeRegistry::findSuffix( path );
        const bool             bSameType   = match.isMatched() && match._pType->_name == type._name;
        const bool             bCookedName = bSameType && ( match._pSuffix->_role == AssetSuffixRole::Cooked || match._pSuffix->_role == AssetSuffixRole::CookedAlias );
        // 등록이 점 없는 접미사를 받지 않는다(`AssetTypeRegistry::registerType`). 끝의 확장자가 원본의 마지막 확장자(`.xml`)와 같으면 그 자리에 넣는다(`level.xml` → `level.scene.xml`).
        const size_t lastDot = canonical.rfind( '.' );
        SW_ASSERT( lastDot != string_view::npos );
        const string_view lastExtension = canonical.substr( lastDot );
        size_t            stemLength    = path.size();
        if ( bCookedName )
            stemLength -= match._pSuffix->_text.size();
        else if ( StringUtil::endsWith( path, lastExtension, TextCase::IgnoreCase ) )
            stemLength -= lastExtension.size();
        string sourcePath( path.substr( 0, stemLength ) );
        sourcePath += canonical;
        return sourcePath;
    }
} // namespace sw
