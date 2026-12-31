#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameCatalog.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    namespace
    {
        /** @brief 게임이 싣는 팩 전체의 미니게임이 `inputMap` 으로 적은 맵을 정의 차례로 더합니다(`InputMapSourceCollectFunction`). */
        [[nodiscard]] bool collectMinigameInputMaps( string_view packRoot, vector<AssetID>& outListAsset )
        {
            const expected<vector<SharedAssetRef<MinigameCatalog>>> listCatalog = MinigameCatalog::loadCatalogs( packRoot );
            if ( listCatalog.has_value() == false )
            {
                SW_LOG_ERROR_ID( "MinigameCatalog.InputMapsUnread", "팩 '%#' 의 미니게임 정의를 읽지 못해 입력 맵을 모으지 못했습니다: %#", packRoot, listCatalog.error() );
                return false;
            }
            for ( const SharedAssetRef<MinigameCatalog>& pCatalog : *listCatalog )
            {
                for ( const MinigameDef& definition : pCatalog->getMinigames() )
                {
                    if ( definition._inputMap.isSet() )
                        outListAsset.push_back( AssetID{ definition._inputMap.get() } );
                }
            }
            return true;
        }
    } // namespace

    SW_STATIC_REGISTRATION( InputMapSourceRegistration, Minigame, "Minigame", &collectMinigameInputMaps );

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

    expected<vector<SharedAssetRef<MinigameCatalog>>> MinigameCatalog::loadCatalogs( string_view packRoot )
    {
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( packRoot ); // 부를 때마다 목록을 다시 읽지 않는다
        if ( packs.has_value() == false )
            return unexpected( packs.error() );
        const expected<vector<string>> listAssetID = ( *packs )->resolveTypeInEveryPack( MinigameCatalog::kDataType );
        if ( listAssetID.has_value() == false )
            return unexpected( listAssetID.error() );
        vector<SharedAssetRef<MinigameCatalog>> listCatalog;
        for ( const string& assetID : *listAssetID )
        {
            // 캐시가 쥐어 둔다 — 이 목록은 받는 쪽이 바로 놓아(지역 값) 약한 입구로는 부를 때마다(씬이 설 때 · 입구 나열 · 들어갈 때) 정의 파일을 다시 읽었다.
            SharedAssetRef<MinigameCatalog> pCatalog = SharedAssetCache<MinigameCatalog>::loadRetained( assetID );
            if ( pCatalog == nullptr )
                return unexpected( Error{ Error::Type::InvalidArgument, "a minigame file could not be read (see the messages above)", assetID } );
            for ( const SharedAssetRef<MinigameCatalog>& pEarlier : listCatalog )
            {
                const expected<void> distinct = pCatalog->validateDistinctFrom( *pEarlier );
                if ( distinct.has_value() == false )
                    return unexpected( distinct.error() );
            }
            listCatalog.push_back( std::move( pCatalog ) );
        }
        return listCatalog;
    }

    const MinigameDef* MinigameCatalog::findMinigame( const vector<SharedAssetRef<MinigameCatalog>>& listCatalog, const hashed_string& name )
    {
        for ( const SharedAssetRef<MinigameCatalog>& pCatalog : listCatalog )
        {
            const MinigameDef* const pDefinition = pCatalog->findMinigame( name );
            if ( pDefinition != nullptr )
                return pDefinition;
        }
        return nullptr;
    }

    void MinigameCatalog::collectOwnersOfMap( const vector<SharedAssetRef<MinigameCatalog>>& listCatalog, string_view sceneID, bool ( *pAccept )( const MinigameDef& ), vector<string>& outListName )
    {
        for ( const SharedAssetRef<MinigameCatalog>& pCatalog : listCatalog )
        {
            for ( const MinigameDef& definition : pCatalog->getMinigames() )
            {
                const bool bMap = definition._map.isSet() && definition._map.get() == sceneID && ( pAccept == nullptr || pAccept( definition ) );
                if ( bMap == false )
                    continue;
                outListName.push_back( string( definition._name.view() ) );
                if ( outListName.size() == 2 )
                    return;
            }
        }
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
        const bool                            bNoChild = node.reportUnknownChildren( {}, context ); // 자식 원소는 없다 — 적힌 것은 모두 오타로 알린다
        // 미니게임은 씬 하나를 통째로 켜고 끈다 — 스트리밍 씬과 데이터 레이어는 월드 표가 연다.
        const bool bSceneEntry = read._value._entry == SceneEntryMode::SceneSwitch || read._value._entry == SceneEntryMode::SubLevel;
        if ( read._bValid && bSceneEntry == false )
        {
            context.addError( "MinigameCatalog.EntryNotAllowed", "minigame '%#' can only use entry=\"SceneSwitch\" or entry=\"SubLevel\" - open a streaming scene or a data layer with a *.worlds.xml line", read._value._name.c_str() );
            return false;
        }
        return bNoChild && read._bValid && GameDataXML::addUnique( read._value, context, _catalog );
    }

    /** @brief `MinigameCatalog` 의 데이터 파일 종류입니다(언리얼 `UPrimaryDataAsset` 을 에셋 매니저가 한 번 올려 두는 자리). 파일이 바뀌면 다시 읽기가 새 판을 넣습니다. */
    SW_MODULE_SHARED_ASSET_CACHE( MinigameCatalog, MinigameCatalog, SW_GAME_API, MinigameCatalog::kAssetType.withLoader( AssetTypeLoader::of<MinigameCatalog>( MemoryTag::Game ) ) );
} // namespace sw
