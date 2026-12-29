#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorMapLayout.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

namespace sw
{
    bool SurvivalHorrorMapLayout::validate( const SurvivalHorrorCatalog& catalog, const ItemCatalog& items, const AreaGraph& graph, SpotCheckFunction pHasSpotID ) const
    {
        bool bValid = true;
        for ( const hashed_string* pArea : { &_startArea, &_goalArea } )
        {
            if ( graph.findArea( *pArea ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "SurvivalHorrorMapLayout.UnknownArea", "SurvivalHorrorMapLayout: start or goal area '%#' is not on the area graph", pArea->c_str() );
            bValid = false;
        }
        for ( const SurvivalHorrorInteractionPoint& spot : _listSpot )
        {
            if ( graph.findArea( spot._area ) != nullptr && pHasSpotID( catalog, items, spot ) )
                continue;
            SW_LOG_ERROR_ID( "SurvivalHorrorMapLayout.UnknownSpot", "SurvivalHorrorMapLayout: spot '%#' in area '%#' - the area is not on the graph or the id is not in the catalog",
                             spot._type == SurvivalHorrorInteractionPointType::Pickup ? spot._item.c_str() : spot._id.c_str(), spot._area.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool SurvivalHorrorMapLayout::isDarkArea( const AreaDef& area ) const
    {
        return _darkRegion.empty() == false && area._region == _darkRegion;
    }
} // namespace sw
