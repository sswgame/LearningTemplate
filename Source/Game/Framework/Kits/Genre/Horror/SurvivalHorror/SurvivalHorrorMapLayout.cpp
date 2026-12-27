#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorMapLayout.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

namespace sw
{
    namespace
    {
        /** @brief 자리의 id 가 카탈로그에 있으면 true 입니다(타자기 · 상자는 id 가 없다). */
        bool hasSurvivalHorrorSpotID( const SurvivalHorrorCatalog& catalog, const ItemCatalog& items, const SurvivalHorrorInteractionPoint& spot )
        {
            switch ( spot._type )
            {
                case SurvivalHorrorInteractionPointType::Pickup:
                {
                    return items.find( spot._item ) != nullptr;
                }
                case SurvivalHorrorInteractionPointType::Document:
                {
                    return catalog.findDocument( spot._id ) != nullptr;
                }
                case SurvivalHorrorInteractionPointType::SequenceStep:
                {
                    // 걸음 `_answer` 는 걸음 회로의 버튼 노드 id 다 — 없으면 누를 때마다 Unknown 이라 풀 수 없는 퍼즐이 된다.
                    const SurvivalHorrorSequenceDef* pSequence = catalog.findSequence( spot._id );
                    return pSequence != nullptr && pSequence->_circuit.findNode( spot._answer ) != nullptr;
                }
                case SurvivalHorrorInteractionPointType::DialLock:
                {
                    const LockDef* pLock = catalog.findLock( spot._id );
                    return pLock != nullptr && pLock->isDial();
                }
                case SurvivalHorrorInteractionPointType::Deduction:
                {
                    return catalog.findDeduction( spot._id ) != nullptr;
                }
                case SurvivalHorrorInteractionPointType::Monster:
                {
                    return catalog.findMonster( spot._id ) != nullptr;
                }
                case SurvivalHorrorInteractionPointType::SavePoint:
                case SurvivalHorrorInteractionPointType::ItemBox:
                {
                    return true;
                }
                case SurvivalHorrorInteractionPointType::Count:
                {
                    return false;
                }
            }
            return false; // 열거자는 여덟뿐이다(covered-switch) — 닿지 않는다
        }
    } // namespace

    bool SurvivalHorrorMapLayout::validate( const SurvivalHorrorCatalog& catalog, const ItemCatalog& items, const AreaGraph& graph ) const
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
            if ( graph.findArea( spot._area ) != nullptr && hasSurvivalHorrorSpotID( catalog, items, spot ) )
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
