#include "pch.h"

#include "Dev/Tools/Cook/CookSourceRules.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw
{
    bool CookSourceRules::isCookableSource( string_view path )
    {
        return AssetTypeRegistry::findSuffix( path ).hasRole( AssetSuffixRole::CookSource );
    }

    bool CookSourceRules::isCookedOutput( string_view path )
    {
        return AssetTypeRegistry::findSuffix( path ).hasRole( AssetSuffixRole::Cooked );
    }

    void CookSourceRules::appendSourceSuffixes( const AssetTypeDesc& type, vector<string_view>& outListSuffix )
    {
        for ( uint32 index = 0; index < type._suffixCount; ++index )
        {
            if ( type._pSuffix[index]._role == AssetSuffixRole::CookSource )
                outListSuffix.push_back( type._pSuffix[index]._text );
        }
    }

    bool CookSourceRules::collectFilesToCook( const AbsolutePath& contentRoot, const vector<string_view>& listSuffix, vector<CookSourceFile>& outListSource )
    {
        outListSource.clear();
        // 접미사가 모두 같은 확장자(`.xml`)로 끝나면 나열에서 거른다. 콘텐츠 트리의 텍스처 · 메시까지 목록에 담지 않으려는 것이다.
        const auto getLastExtension = []( string_view suffix )
        {
            const size_t dot = suffix.rfind( '.' );
            return dot == string_view::npos ? string_view{} : suffix.substr( dot );
        };
        string_view extension = listSuffix.empty() ? string_view{} : getLastExtension( listSuffix.front() );
        for ( const string_view suffix : listSuffix )
        {
            extension = getLastExtension( suffix ) == extension ? extension : string_view{};
        }
        vector<AbsolutePath> listFile;
        if ( AssetPaths::collectContentFiles( contentRoot, extension, listFile ) == false )
            return false;
        VectorUtil::sort( listFile ); // 같은 쿠킹본을 쓰는 두 소스 가운데 어느 것이 먼저인지 · 출력 순서가 실행마다 같다

        const string& platformID = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getTargetPlatform();
        for ( const AbsolutePath& filePath : listFile )
        {
            bool bSuffix = false;
            for ( const string_view suffix : listSuffix )
            {
                bSuffix = bSuffix || StringUtil::endsWith( filePath.str(), suffix, TextCase::IgnoreCase );
            }
            if ( bSuffix == false )
                continue;
            // 루트 밖 파일(링크를 따라간 자리)을 루트 길이로 잘라 id 를 지으면 다른 에셋의 id 가 쿠킹 입력이 된다.
            string assetID = AssetPaths::normalizeAssetID( AssetPaths::toContentAssetID( contentRoot, filePath.str() ) ); // 팩 쿠커의 id(`AssetPaths::makeAssetID`)와 같은 정규화
            if ( assetID.empty() )
            {
                SW_LOG_ERROR_ID( "CookSourceRules.ScannedFileNotAssetID", "Cook scan listed '%#', which is not an asset id under the content root '%#'", filePath.str(), contentRoot.str() );
                return false;
            }
            AbsolutePath sourcePath = AssetPaths::findPlatformContentPath( contentRoot, platformID, assetID );
            outListSource.push_back( CookSourceFile{ std::move( assetID ), std::move( sourcePath ) } );
        }
        return true;
    }
} // namespace sw
