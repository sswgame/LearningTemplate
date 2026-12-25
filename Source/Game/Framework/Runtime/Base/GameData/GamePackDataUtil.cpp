#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Content/IAssetTypeSource.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"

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
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( packRoot );
        if ( packs.has_value() == false )
            return unexpected( packs.error() );
        const expected<ContentPackKindMatch> match = ( *packs )->findKind( kindLabel, owner );
        if ( match.has_value() == false )
            return unexpected( match.error() );
        // 쿠커는 공용 팩에서 게임 설정의 <RequiredData> 줄만 굽는다(PackDependencySet::addRequiredDataRoots). <Depends> 로 닿은 공용 팩의 종류를 여기서 풀면 에디터에서만 읽히고 배포본에는 그 파일이 없다.
        const string& matchedRoot = *match->_pPackRoot;
        if ( ContentPackList::isSharedPack( matchedRoot ) && StringUtil::equals( matchedRoot, PathText::trimTrailingSlashes( packRoot ), TextCase::IgnoreCase ) == false )
        {
            Error error{ ErrorKind::InvalidArgument, "the data kind lives in a shared pack reached through <Depends> - name it in the game settings as <RequiredData kind pack> so the cook bakes it (kind, pack)", kindLabel };
            error.appendDetail( ", " ).appendDetail( matchedRoot );
            return unexpected( error );
        }
        expected<string> path = ( *packs )->resolveType( kindLabel, owner );
        if ( path.has_value() == false )
            return unexpected( path.error() );
        outPath = std::move( *path );
        return {};
    }

    expected<void> GamePackDataUtil::tryMakeSiblingKindPath( string_view assetID, string_view fromKind, string_view toKind, string& outPath )
    {
        outPath.clear();
        // 같은 팩 · 같은 소유의 다른 종류다 — 어느 팩이 이 파일을 선언했는지는 매니페스트가 답한다(경로에서 접미를 떼지 않는다).
        const IAssetTypeSource& kinds = game::getSubsystem<IAssetTypeSource>();
        AssetTypeDeclaration    declaration;
        if ( kinds.tryGetDeclaration( assetID, declaration ) == false || StringUtil::equals( declaration._kind, fromKind, TextCase::IgnoreCase ) == false )
        {
            Error error{ ErrorKind::NotFound, "no pack manifest declares the asset as its data kind (id, kind)", assetID };
            error.appendDetail( ", " ).appendDetail( fromKind );
            return unexpected( error );
        }
        expected<string> path = kinds.resolveType( declaration._packRoot, toKind, declaration._owner );
        if ( path.has_value() == false )
            return unexpected( path.error() );
        outPath = std::move( *path );
        return {};
    }
} // namespace sw
