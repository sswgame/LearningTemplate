#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Cook/Interface/CookDataValidator.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Game/Framework/Runtime/Base/Flow/WorldCatalog.h"

namespace sw
{
    namespace
    {
        /** @brief 월드 파일 @p assetID 의 줄마다 맵 씬을 읽어 봅니다(`WorldDef::validateScene`) — 없는 씬 · 입구 오브젝트 · 레이어와 열 수 없는 방식. 틀린 줄을 모두 알린다. */
        bool validateWorlds( string_view assetID )
        {
            const SharedAssetRef<WorldCatalog> pCatalog = SharedAssetCache<WorldCatalog>::load( assetID );
            if ( pCatalog == nullptr )
                return false; // 까닭은 읽기가 남겼다
            bool bValid = true;
            for ( const WorldDef& world : pCatalog->getWorlds() )
            {
                SceneDocument document{};
                const bool    bSceneRead = world.validateMap( assetID ) && document.load( AssetID{ world._map.get() } );
                bValid                   = bSceneRead && world.validateScene( document ) && bValid;
            }
            return bValid;
        }
    } // namespace

    SW_STATIC_REGISTRATION( CookDataValidator, Worlds, "Worlds", WorldCatalog::kAssetType._pathRule._suffix, &validateWorlds );
} // namespace sw
