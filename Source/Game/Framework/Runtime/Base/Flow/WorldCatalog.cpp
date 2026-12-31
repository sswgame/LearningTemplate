#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/WorldCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    WorldCatalog::WorldCatalog()
        : _catalog{}
    {
    }

    expected<void> WorldCatalog::validateDistinctFrom( const WorldCatalog& other ) const
    {
        for ( const WorldDef& world : getWorlds() )
        {
            if ( other.findWorld( world._id ) != nullptr )
                return unexpected( Error{ Error::Type::AlreadyExists, "two packs define the same world", world._id.view() } );
            const WorldDef* const pOwner = world.isPrimaryScene() ? other.findSceneOwner( world._map.get() ) : nullptr;
            if ( pOwner == nullptr )
                continue;
            Error error{ Error::Type::AlreadyExists, "worlds of two packs open the same scene - give one of them its own map", pOwner->_id.view() };
            error.appendDetail( ", " ).appendDetail( world._id.view() );
            return unexpected( error );
        }
        return {};
    }

    expected<vector<SharedAssetRef<WorldCatalog>>> WorldCatalog::loadCatalogs( string_view packRoot )
    {
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( packRoot );
        if ( packs.has_value() == false )
            return unexpected( packs.error() );
        const expected<vector<string>> listAssetID = ( *packs )->resolveTypeInEveryPack( WorldCatalog::kDataType );
        if ( listAssetID.has_value() == false )
            return unexpected( listAssetID.error() );
        vector<SharedAssetRef<WorldCatalog>> listCatalog;
        for ( const string& assetID : *listAssetID )
        {
            SharedAssetRef<WorldCatalog> pCatalog = SharedAssetCache<WorldCatalog>::loadRetained( assetID ); // 받는 쪽이 바로 놓아도 다시 읽지 않는다(`MinigameCatalog::loadCatalogs`)
            if ( pCatalog == nullptr )
                return unexpected( Error{ Error::Type::InvalidArgument, "a world file could not be read (see the messages above)", assetID } );
            for ( const SharedAssetRef<WorldCatalog>& pEarlier : listCatalog )
            {
                const expected<void> distinct = pCatalog->validateDistinctFrom( *pEarlier );
                if ( distinct.has_value() == false )
                    return unexpected( distinct.error() );
            }
            listCatalog.push_back( std::move( pCatalog ) );
        }
        return listCatalog;
    }

    const WorldDef* WorldCatalog::findWorld( const vector<SharedAssetRef<WorldCatalog>>& listCatalog, const hashed_string& id )
    {
        for ( const SharedAssetRef<WorldCatalog>& pCatalog : listCatalog )
        {
            const WorldDef* const pWorld = pCatalog->findWorld( id );
            if ( pWorld != nullptr )
                return pWorld;
        }
        return nullptr;
    }

    const WorldDef* WorldCatalog::findWorldOfScene( const vector<SharedAssetRef<WorldCatalog>>& listCatalog, string_view sceneID )
    {
        for ( const SharedAssetRef<WorldCatalog>& pCatalog : listCatalog )
        {
            const WorldDef* const pWorld = pCatalog->findSceneOwner( sceneID );
            if ( pWorld != nullptr )
                return pWorld;
        }
        return nullptr;
    }

    const WorldDef* WorldCatalog::findSceneOwner( string_view sceneID ) const
    {
        return VectorUtil::findIf( getWorlds(), [sceneID]( const WorldDef& world )
        { return world.isPrimaryScene() && world._map.isSet() && PathUtil::isSameAssetID( world._map.get(), sceneID ); } );
    }

    XMLElementReadResult WorldCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<WorldCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&WorldCatalog::loadWorld>( "World" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool WorldCatalog::loadWorld( const XMLNode& node, ValidationContext& context )
    {
        auto [world, bValid] = GameDataXML::readLeafDef<WorldDef>( node, context );
        if ( bValid == false )
            return false;
        bValid = ConditionExpr::compile( world._when, context.getSourceLabel(), world._condition, GameFlags::makeNameResolver() );
        bValid = world.validateProperties( context ) && bValid;
        // 활성 씬의 경로로 지금 월드를 찾으므로 한 씬을 두 월드가 바꿔 열 수 없다. 한 씬의 여러 자리는 입구로 나눈다.
        const WorldDef* const pOwner = world.isPrimaryScene() ? findSceneOwner( world._map.get() ) : nullptr;
        if ( pOwner != nullptr )
        {
            context.addError( "WorldCatalog.SceneTaken", "world '%#' opens the scene of world '%#' - use one world with several <Entrance> lines", world._id.c_str(), pOwner->_id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( world, context, _catalog );
    }

    /** @brief `WorldCatalog` 의 데이터 파일 종류입니다. 파일이 바뀌면 다시 읽기가 새 판을 넣습니다. */
    SW_MODULE_SHARED_ASSET_CACHE( WorldCatalog, WorldCatalog, SW_GAME_API, WorldCatalog::kAssetType.withLoader( AssetTypeLoader::of<WorldCatalog>( MemoryTag::Game ) ) );
} // namespace sw
