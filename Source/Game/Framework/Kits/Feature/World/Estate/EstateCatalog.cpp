#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Estate/EstateCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    EstateCatalog::EstateCatalog() = default;

    XMLElementReadResult EstateCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootRead] = root.readProperties<EstateRootDef>( context, &XMLFields::isChildReadByCaller );
        if ( bRootRead == false )
            return XMLElementReadResult::makeFailed();
        _rootDef                          = rootDef;
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
        bool                       bValid = true;
        for ( const EstateLinkDef& link : _listLink )
        {
            if ( findNode( link._from ) == nullptr || findNode( link._to ) == nullptr )
            {
                context.addError( "EstateCatalog.UnknownLinkNode", "길 '%#' - '%#' 의 거점이 없다", link._from.c_str(), link._to.c_str() );
                bValid = false;
            }
        }
        for ( const EstateNodeDef& node : getNodes() )
        {
            const EstateNodeDef* const pTown = findNode( node._town );
            if ( pTown == nullptr || pTown->_town != pTown->_id )
            {
                context.addError( "EstateCatalog.UnknownTown", "거점 '%#' 의 마을 '%#' 이 마을 거점(town 이 자기)이 아니다", node._id.c_str(), node._town.c_str() );
                bValid = false;
            }
        }
        return bValid ? result : XMLElementReadResult::makeFailed();
    }

    const EstateGoodDef* EstateCatalog::findGood( const hashed_string& itemID ) const
    {
        for ( const EstateGoodDef& good : _listGood )
        {
            if ( good._item.key() == itemID )
                return &good;
        }
        return nullptr;
    }

    float32 EstateCatalog::computeDistance( const hashed_string& from, const hashed_string& to ) const
    {
        const EstateNodeDef* const pFrom = findNode( from );
        const EstateNodeDef* const pTo   = findNode( to );
        if ( pFrom == nullptr || pTo == nullptr )
            return 0.0f;
        const float32 deltaX = pTo->_x - pFrom->_x;
        const float32 deltaY = pTo->_y - pFrom->_y;
        return MathUtil::sqrt( deltaX * deltaX + deltaY * deltaY );
    }

    /** @brief `EstateCatalog` 의 데이터 파일 종류입니다. */
    SW_MODULE_SHARED_ASSET_CACHE( Estate, EstateCatalog, SW_KIT_API, EstateCatalog::kAssetType.withLoader( AssetTypeLoader::of<EstateCatalog>( MemoryTag::Game ) ) );
} // namespace sw
