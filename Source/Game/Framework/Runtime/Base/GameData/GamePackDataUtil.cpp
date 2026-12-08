#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Content/IAssetKindSource.h"
#include "Engine/Serialization/Pack/ContentPackManifest.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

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
        // 같은 팩 · 같은 소유의 다른 종류다 — 어느 팩이 이 파일을 선언했는지는 매니페스트가 답한다(경로에서 접미를 떼지 않는다).
        const IAssetKindSource& kinds = game::getSubsystem<IAssetKindSource>();
        AssetKindDeclaration    declaration;
        if ( kinds.tryFindDeclaration( assetID, declaration ) == false || StringUtil::equals( declaration._kind, fromKind, TextCase::IgnoreCase ) == false )
        {
            Error error{ ErrorKind::NotFound, "no pack manifest declares the asset as its data kind (id, kind)", assetID };
            error.appendDetail( ", " ).appendDetail( fromKind );
            return unexpected( error );
        }
        expected<string> path = kinds.resolveKind( declaration._packRoot, toKind, declaration._owner );
        if ( path.has_value() == false )
            return unexpected( path.error() );
        outPath = std::move( *path );
        return {};
    }
} // namespace sw
