#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameCatalog.h"

#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    MinigameCatalog::MinigameCatalog()
        : _catalog{}
    {
    }

    expected<void> MinigameCatalog::validateDistinctFrom( const MinigameCatalog& other ) const
    {
        for ( const MinigameDef& definition : getMinigames() )
        {
            if ( other.findMinigame( definition._name ) != nullptr )
                return unexpected( Error{ Error::Type::AlreadyExists, "two packs define the same minigame", definition._name.view() } );
            for ( const MinigameDef& taken : other.getMinigames() )
            {
                if ( definition.hasPortal() == false || taken._portalSlot != definition._portalSlot )
                    continue;
                Error error{ Error::Type::AlreadyExists, "minigames of two packs take the same portalSlot - pick a free slot", taken._name.view() };
                error.appendDetail( ", " ).appendDetail( definition._name.view() );
                return unexpected( error );
            }
        }
        return {};
    }

    XMLElementReadResult MinigameCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<MinigameCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MinigameCatalog::loadMinigame>( "Minigame" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool MinigameCatalog::loadMinigame( const XMLNode& node, ValidationContext& context )
    {
        // 표의 `GameCatalog` 칸 읽기는 키가 `_id` 인 정의만 받는다. 미니게임의 키는 `name` 이다.
        const PropertyReadResult<MinigameDef> read     = GameDataXML::readDef<MinigameDef>( node, context );
        const bool                            bNoChild = node.reportUnknownChildren( nullptr, 0, context ); // 자식 원소는 없다 — 적힌 것은 모두 오타로 알린다
        return bNoChild && read._bValid && GameDataXML::addUnique( read._value, context, _catalog );
    }

    /** @brief `MinigameCatalog` 의 데이터 파일 종류입니다(언리얼 `UPrimaryDataAsset` 을 에셋 매니저가 한 번 올려 두는 자리). 파일이 바뀌면 다시 읽기가 새 판을 넣습니다. */
    SW_MODULE_SHARED_ASSET_CACHE( MinigameCatalog, MinigameCatalog, SW_GAME_API, MinigameCatalog::kAssetType.withLoader( AssetTypeLoader::of<MinigameCatalog>( MemoryTag::Game ) ) );
} // namespace sw
