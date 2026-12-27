#include "pch.h"

#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 외형 데이터는 폴더 한 벌로 읽고 서로 대조합니다 — 아이템은 같은 팩의 매니페스트가 적은 카탈로그입니다. 파일마다 폴더 전체를 읽습니다(작다). */
        [[nodiscard]] bool loadAppearanceData( const AssetID& id, AppearanceDatabase& outDatabase )
        {
            const string& assetID = id.str();
            const string  folder{ PathUtil::getFolderPart( assetID ) };
            string        itemsPath;

            const expected<void> resolved = GamePackDataUtil::tryMakeSiblingTypePath( assetID, AppearanceDatabase::kDataType, ItemCatalog::kDataType, itemsPath );
            if ( resolved.has_value() == false )
            {
                SW_LOG_ERROR_ID( "Appearance.ItemsUnresolved", "%#: 같은 팩의 아이템 카탈로그를 찾지 못했습니다 (%#)", assetID, resolved.error() );
                return false;
            }
            // 아이템은 공유 캐시의 한 벌이다 — 게임이 쥔 카탈로그와 같은 객체를 대조한다.
            const shared_ptr<const ItemCatalog> pItems = SharedAssetCache<ItemCatalog>::acquire( itemsPath ).snapshot();
            if ( pItems == nullptr )
                return false;
            if ( outDatabase.loadFromFolder( folder, *pItems ) )
                return true;
            (void)outDatabase.getLoadIssues().report();
            return false;
        }
    } // namespace

    /** @brief 외형 데이터(`definitions/appearance/` 아래 XML)의 종류입니다. */
    SW_ASSET_TYPE( Appearance, AssetTypeDesc::makePackData( AppearanceDatabase::kDataType, AssetTypeLoader::with<AppearanceDatabase, &loadAppearanceData>() ) );

    /** @brief 외형 폴더를 읽은 그대로(검사 전)를 쥐어 두는 캐시 종류입니다. 게임 인스턴스가 다시 설 때 폴더를 다시 읽지 않는다(`AppearanceDatabase::loadFromRetainedFolder`). */
    SW_MODULE_SHARED_ASSET_CACHE( AppearanceFolderRead, AppearanceFolderRead, SW_GAME_API, AppearanceFolderRead::kAssetType.withLoader( AssetTypeLoader::of<AppearanceFolderRead>( MemoryTag::Game ) ) );
} // namespace sw
