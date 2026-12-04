#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetTypeRegistry.h"

namespace sw
{
    expected<void> GamePackDataUtil::preferOwnedKindPath( string_view packRoot, string_view ownerFolder, string_view kindLabel, string& inoutPath )
    {
        if ( ownerFolder.empty() )
            return {};
        string       ownerPath;
        const string ownerRoot = PathText::joinPath( PathText::trimTrailingSlashes( packRoot ), ownerFolder );
        if ( tryMakeKindPath( ownerRoot, kindLabel, ownerPath ).has_value() == false || AssetIO::hasAsset( AssetID{ ownerPath } ) == false )
            return {}; // 소유 폴더에 없으면 팩 공용 데이터다
        if ( AssetIO::hasAsset( AssetID{ inoutPath } ) )
        {
            StringBuilder<constant::buffer::kMax512> both;
            both.appendFormat( "%# | %#", ownerPath, inoutPath );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the data kind is both in the owner folder and in the pack data - keep one", both.view() } );
        }
        inoutPath = std::move( ownerPath );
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

    expected<void> GamePackDataUtil::tryMakeKindPath( string_view packRoot, string_view kindLabel, string& outPath )
    {
        outPath.clear();
        const AssetTypeDef* pKind = AssetTypeRegistry::findType( kindLabel );
        if ( pKind == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "the data kind is not registered (SW_ASSET_TYPE)", kindLabel } );
        const string pack = PathText::trimTrailingSlashes( packRoot );
        if ( pack.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the data kind needs a pack root, but the game has none", kindLabel } );
        const AssetPathRule& rule = pKind->_pathRule;
        if ( rule._prefix.empty() == false && StringUtil::startsWith( pack, rule._prefix, TextCase::IgnoreCase ) == false )
        {
            Error error{ ErrorKind::InvalidArgument, "the pack is outside the prefix of the data kind (pack, prefix, kind)", pack };
            error.appendDetail( ", " ).appendDetail( rule._prefix ).appendDetail( ", " ).appendDetail( kindLabel );
            return unexpected( error );
        }
        const bool bFileKind = rule._suffix.empty() == false && rule._suffix.front() == '/';
        if ( bFileKind )
        {
            StringBuilder<constant::buffer::kMax512> path;
            path.appendFormat( "%#%#", pack, rule._suffix );
            outPath = string( path.view() );
            return {};
        }
        const bool bFolderKind = rule._contains.empty() == false && rule._contains.front() == '/';
        if ( bFolderKind )
        {
            StringBuilder<constant::buffer::kMax512> path;
            path.appendFormat( "%#%#", pack, PathText::trimTrailingSlashes( rule._contains ) );
            outPath = string( path.view() );
            return {};
        }
        return unexpected( Error{ ErrorKind::Unsupported, "the data kind has no in-pack path rule (a '/...' suffix or a '/.../' folder)", kindLabel } );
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
