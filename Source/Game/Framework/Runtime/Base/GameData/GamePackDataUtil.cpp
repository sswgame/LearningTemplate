#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Content/IAssetTypeSource.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    expected<void> GamePackDataUtil::tryMakeTypePath( string_view packRoot, string_view typeLabel, string& outPath )
    {
        return tryMakeOwnedTypePath( packRoot, {}, typeLabel, outPath );
    }

    expected<void> GamePackDataUtil::tryMakeOwnedTypePath( string_view packRoot, string_view owner, string_view typeLabel, string& outPath )
    {
        outPath.clear();
        // 코드가 적은 종류 이름의 철자는 등록 줄이 확인한다. 매니페스트에만 있는 이름을 코드가 잘못 적으면 "적지 않은 종류" 로 보여 원인이 흐려진다.
        if ( AssetTypeRegistry::findType( typeLabel ) == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "the data type is not registered (SW_ASSET_TYPE)", typeLabel } );
        if ( PathRules::trimTrailingSlashes( packRoot ).empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the data type needs a pack root, but the game has none", typeLabel } );
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( packRoot );
        if ( packs.has_value() == false )
            return unexpected( packs.error() );
        const expected<ContentPackList::TypeMatch> match = ( *packs )->findType( typeLabel, owner, SW_DELEGATE_FUNCTION( ContentPackList::ResolveAssetDelegate, &AssetIndex::resolve ) );
        if ( match.has_value() == false )
            return unexpected( match.error() );
        // 쿠커는 공용 팩에서 게임 설정의 <RequiredData> 줄만 굽는다(PackDependencySet::addRequiredDataRoots). <Depends> 로 닿은 공용 팩의 종류를 여기서 풀면 에디터에서만 읽히고 배포본에는 그 파일이 없다.
        const string& matchedRoot = *match->_pPackRoot;
        if ( ContentPackList::isSharedPack( matchedRoot ) && StringUtil::equals( matchedRoot, PathRules::trimTrailingSlashes( packRoot ), TextCase::IgnoreCase ) == false )
        {
            Error error{ Error::Type::InvalidArgument, "the data type lives in a shared pack reached through <Depends> - name it in the game settings as <RequiredData type pack> so the cook bakes it (type, pack)", typeLabel };
            error.appendDetail( ", " ).appendDetail( matchedRoot );
            return unexpected( error );
        }
        expected<string> path = ( *packs )->resolveType( typeLabel, owner );
        if ( path.has_value() == false )
            return unexpected( path.error() );
        outPath = std::move( *path );
        return {};
    }

    expected<void> GamePackDataUtil::tryMakeSiblingTypePath( string_view assetID, string_view fromType, string_view toType, string& outPath )
    {
        outPath.clear();
        // 같은 팩 · 같은 소유의 다른 종류다 — 어느 팩이 이 파일을 선언했는지는 매니페스트가 답한다(경로에서 접미를 떼지 않는다).
        const IAssetTypeSource&       types = GameInstanceSubsystem::getSubsystem<IAssetTypeSource>();
        IAssetTypeSource::Declaration declaration;
        if ( types.tryGetDeclaration( assetID, declaration ) == false || StringUtil::equals( declaration._type, fromType, TextCase::IgnoreCase ) == false )
        {
            Error error{ Error::Type::NotFound, "no pack manifest declares the asset as its data type (id, type)", assetID };
            error.appendDetail( ", " ).appendDetail( fromType );
            return unexpected( error );
        }
        expected<string> path = types.resolveType( declaration._packRoot, toType, declaration._owner );
        if ( path.has_value() == false )
            return unexpected( path.error() );
        outPath = std::move( *path );
        return {};
    }
} // namespace sw
