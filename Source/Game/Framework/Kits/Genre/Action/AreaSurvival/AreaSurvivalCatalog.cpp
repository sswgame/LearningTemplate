#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    AreaSurvivalCatalog::AreaSurvivalCatalog()
        : _rules{}
        , _areaCatalog{}
        , _wildCatalog{}
        , _gearCatalog{}
        , _restrictCatalog{}
    {
    }

    XMLElementReadResult AreaSurvivalCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rules, bRulesRead] = root.readProperties<SurvivalRulesDef>( context );
        if ( bRulesRead == false )
            return XMLElementReadResult::makeFailed();
        _rules = rules;

        using Element                          = XMLCatalogElement<AreaSurvivalCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&AreaSurvivalCatalog::_areaCatalog>( "Area" ),
            Element::of<&AreaSurvivalCatalog::_wildCatalog>( "Wild" ),
            Element::of<&AreaSurvivalCatalog::_gearCatalog>( "Gear" ),
            Element::of<&AreaSurvivalCatalog::_restrictCatalog>( "Restrict" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        if ( _areaCatalog.getAll().empty() )
            context.addError( "AreaSurvivalCatalog.NoArea", "at least one <Area> is required" );
        for ( const SurvivalWildDef& wild : _wildCatalog.getAll() )
        {
            if ( _areaCatalog.find( wild._area ) == nullptr )
                context.addError( "AreaSurvivalCatalog.UnknownWildArea", "wild '%#' names an unknown area '%#'", wild._id.c_str(), wild._area.c_str() );
        }
        for ( const SurvivalRestrictDef& restriction : _restrictCatalog.getAll() )
        {
            if ( _areaCatalog.find( restriction._id ) == nullptr )
                context.addError( "AreaSurvivalCatalog.UnknownRestrictArea", "<Restrict> names an unknown area '%#'", restriction._id.c_str() );
        }
        return result;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AreaSurvivalCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( AreaSurvivalCatalog, AreaSurvivalCatalog, SW_KIT_API, AreaSurvivalCatalog::kAssetType.withLoader( AssetTypeLoader::of<AreaSurvivalCatalog>( MemoryTag::Game ) ) );
} // namespace sw
