#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Estate/EstateCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    XMLElementReadResult EstateCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootRead] = root.readProperties<EstateRootDef>( context );
        if ( bRootRead == false )
            return XMLElementReadResult::makeFailed();
        _rootDef                               = rootDef;
        using Element                          = XMLCatalogElement<EstateCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&EstateCatalog::_nodeCatalog>( "Node" ),
            Element::of<&EstateCatalog::_listLink>( "Link" ),
            Element::of<&EstateCatalog::_workerCatalog>( "Worker" ),
            Element::of<&EstateCatalog::_listFood>( "Food" ),
            Element::of<&EstateCatalog::_listGood>( "Good" ),
            Element::of<&EstateCatalog::loadJob>( "Job" ),
            Element::of<&EstateCatalog::_topicCatalog>( "Topic" ),
            Element::of<&EstateCatalog::_personCatalog>( "Person" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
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

    bool EstateCatalog::loadJob( const XMLNode& node, ValidationContext& context )
    {
        auto [params, bParams] = XMLFields::readProperties<EstateJobParams>( node, context );
        EstateJobDef job;
        job._params         = params;
        const bool bInputs  = job._inputs.readLines( node, "In", context );
        const bool bOutputs = job._outputs.readLines( node, "Out", context );
        const bool bLines   = bInputs && bOutputs;
        if ( bParams == false || bLines == false )
            return false;
        if ( findJob( params._id ) != nullptr )
        {
            context.addError( "EstateCatalog.DuplicateJob", "작업 '%#' 이 두 번 적혔다", params._id.c_str() );
            return false;
        }
        _listJob.push_back( job );
        return true;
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

    const EstateJobDef* EstateCatalog::findJob( const hashed_string& id ) const
    {
        for ( const EstateJobDef& job : _listJob )
        {
            if ( job._params._id == id )
                return &job;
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
} // namespace sw

namespace sw
{
    /** @brief `EstateCatalog` 의 데이터 파일 종류입니다. */
    SW_MODULE_SHARED_ASSET_CACHE( Estate, EstateCatalog, SW_KIT_API, EstateCatalog::kAssetType.withLoader( AssetTypeLoader::of<EstateCatalog>( MemoryTag::Game ) ) );
} // namespace sw
