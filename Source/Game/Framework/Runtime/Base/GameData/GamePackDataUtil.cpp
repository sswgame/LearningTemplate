#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Pack/ContentPackManifest.h"

namespace sw
{
    expected<void> GamePackDataUtil::tryMakeKindPath( string_view packRoot, string_view kindLabel, string& outPath )
    {
        return tryMakeOwnedKindPath( packRoot, {}, kindLabel, outPath );
    }

    expected<void> GamePackDataUtil::tryMakeOwnedKindPath( string_view packRoot, string_view owner, string_view kindLabel, string& outPath )
    {
        outPath.clear();
        // 코드가 적은 종류 이름의 철자는 등록 줄이 확인한다. 매니페스트에만 있는 이름을 코드가 잘못 적으면 "적지 않은 종류" 로 보여 원인이 흐려진다.
        if ( AssetTypeRegistry::findType( kindLabel ) == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "the data kind is not registered (SW_ASSET_TYPE)", kindLabel } );
        if ( PathText::trimTrailingSlashes( packRoot ).empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the data kind needs a pack root, but the game has none", kindLabel } );
        expected<string> path = ContentPackManifest::resolveKind( packRoot, kindLabel, owner );
        if ( path.has_value() == false )
            return unexpected( path.error() );
        outPath = std::move( *path );
        return {};
    }

    string_view GamePackDataUtil::findOwnerFolder( string_view packRoot, string_view assetID )
    {
        const string root{ PathText::trimTrailingSlashes( packRoot ) };
        if ( root.empty() || assetID.size() <= root.size() + 1 || StringUtil::startsWith( assetID, root ) == false || assetID[root.size()] != '/' )
            return {};
        const string_view rest  = assetID.substr( root.size() + 1 );
        const size_t      slash = rest.find( '/' );
        return slash == string_view::npos ? string_view{} : rest.substr( 0, slash );
    }

    expected<void> GamePackDataUtil::tryMakeSiblingKindPath( string_view assetID, string_view fromKind, string_view toKind, string& outPath )
    {
        outPath.clear();
        const AssetTypeDef* pFrom = AssetTypeRegistry::findType( fromKind );
        const AssetTypeDef* pTo   = AssetTypeRegistry::findType( toKind );
        if ( pFrom == nullptr || pTo == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "the data kind is not registered (SW_ASSET_TYPE)", pFrom == nullptr ? fromKind : toKind } );
        const string_view fromSuffix = pFrom->_pathRule._suffix;
        const string_view toSuffix   = pTo->_pathRule._suffix;
        const bool        bFileKinds = fromSuffix.empty() == false && fromSuffix.front() == '/' && toSuffix.empty() == false && toSuffix.front() == '/';
        if ( bFileKinds == false )
        {
            Error error{ ErrorKind::Unsupported, "both data kinds must be in-pack files (a '/...' suffix)", fromKind };
            error.appendDetail( ", " ).appendDetail( toKind );
            return unexpected( error );
        }
        if ( StringUtil::equals( pFrom->_pathRule._prefix, pTo->_pathRule._prefix, TextCase::IgnoreCase ) == false )
        {
            Error error{ ErrorKind::InvalidArgument, "the data kinds have different prefixes - they do not share packs", fromKind };
            error.appendDetail( ", " ).appendDetail( toKind );
            return unexpected( error );
        }
        if ( StringUtil::endsWith( assetID, fromSuffix, TextCase::IgnoreCase ) == false || assetID.size() == fromSuffix.size() )
        {
            Error error{ ErrorKind::InvalidArgument, "the asset id does not end with the suffix of its data kind (id, suffix, kind)", assetID };
            error.appendDetail( ", " ).appendDetail( fromSuffix ).appendDetail( ", " ).appendDetail( fromKind );
            return unexpected( error );
        }
        StringBuilder<constant::buffer::kMax512> path;
        path.appendFormat( "%#%#", assetID.substr( 0, assetID.size() - fromSuffix.size() ), toSuffix );
        outPath = string( path.view() );
        return {};
    }
} // namespace sw
