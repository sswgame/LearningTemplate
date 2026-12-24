#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaTrinketLoadout.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    MetroidvaniaTrinketLoadout::MetroidvaniaTrinketLoadout( const MetroidvaniaCatalog& catalog, const ItemCatalog& items )
        : _pCatalog{ &catalog }
        , _pItemCatalog{ &items }
        , _notchCount{ catalog.getRules()._charmNotches }
    {
    }

    optional<MetroidvaniaTrinketLoadout> MetroidvaniaTrinketLoadout::make( const MetroidvaniaCatalog& catalog, const ItemCatalog& items )
    {
        MetroidvaniaTrinketLoadout loadout{ catalog, items };
        // 줍는 것과 아이템은 다른 파일이라 여기서 대조한다. 조각 없는 부적을 주는 판은 주워도 끼지 못하므로 만들지 않는다.
        bool bComplete = true;
        for ( const MetroidvaniaPickupDef& pickup : catalog.getPickups() )
        {
            if ( pickup._charm.empty() == false && loadout.findTrinket( pickup._charm.key() ) == nullptr )
            {
                SW_LOG_ERROR_ID( "MetroidvaniaTrinketLoadout.PickupCharmNotTrinket", "Metroidvania pickup '%#' gives charm '%#' that has no <MetroidvaniaTrinket> fragment in the item catalog", pickup._id.c_str(),
                                 pickup._charm.c_str() );
                bComplete = false;
            }
        }
        if ( bComplete == false )
            return nullopt;
        return optional<MetroidvaniaTrinketLoadout>{ std::move( loadout ) };
    }

    const MetroidvaniaTrinketFragment* MetroidvaniaTrinketLoadout::findTrinket( const hashed_string& charmID ) const
    {
        return charmID.empty() == false ? _pItemCatalog->findFragment<MetroidvaniaTrinketFragment>( charmID ) : nullptr;
    }

    bool MetroidvaniaTrinketLoadout::grantCharm( const hashed_string& charmID )
    {
        if ( isOwned( charmID ) || findTrinket( charmID ) == nullptr )
            return false;
        _listOwned.push_back( charmID );
        return true;
    }

    MetroidvaniaTrinketResult MetroidvaniaTrinketLoadout::equip( const hashed_string& charmID )
    {
        const MetroidvaniaTrinketFragment* pCharm = findTrinket( charmID );
        if ( pCharm == nullptr )
            return MetroidvaniaTrinketResult::UnknownCharm;
        if ( isOwned( charmID ) == false )
            return MetroidvaniaTrinketResult::NotOwned;
        if ( isEquipped( charmID ) )
            return MetroidvaniaTrinketResult::AlreadyEquipped;
        const int32 used = computeUsedNotches();
        if ( used + pCharm->_cost <= _notchCount )
        {
            _listEquipped.push_back( charmID );
            return MetroidvaniaTrinketResult::Equipped;
        }
        // 넘겨 끼기는 빈 슬롯이 하나라도 남아 있을 때 한 번만 가능하다(이미 넘겼으면 더는 못 낀다).
        if ( _pCatalog->getRules()._bAllowOvercharm && used < _notchCount )
        {
            _listEquipped.push_back( charmID );
            return MetroidvaniaTrinketResult::Overcharmed;
        }
        return MetroidvaniaTrinketResult::NotEnoughNotches;
    }

    MetroidvaniaTrinketResult MetroidvaniaTrinketLoadout::unequip( const hashed_string& charmID )
    {
        return VectorUtil::removeSingle( _listEquipped, charmID ) != 0 ? MetroidvaniaTrinketResult::Unequipped : MetroidvaniaTrinketResult::NotEquipped;
    }

    void MetroidvaniaTrinketLoadout::toggleAll()
    {
        if ( _listEquipped.empty() == false )
        {
            const vector<hashed_string> listEquipped = _listEquipped; // 벗으며 원본이 줄어든다
            for ( const hashed_string& charmID : listEquipped )
            {
                (void)unequip( charmID );
            }
            return;
        }
        for ( const hashed_string& charmID : _listOwned )
        {
            if ( equip( charmID ) != MetroidvaniaTrinketResult::Equipped )
                break;
        }
    }

    void MetroidvaniaTrinketLoadout::mergeStats( StatBlock& outStats ) const
    {
        for ( const hashed_string& charmID : _listEquipped )
        {
            const ItemDef* pItem = _pItemCatalog->find( charmID );
            if ( pItem != nullptr )
                outStats.merge( pItem->_stats );
        }
    }

    int32 MetroidvaniaTrinketLoadout::computeUsedNotches() const
    {
        int32 used = 0;
        for ( const hashed_string& charmID : _listEquipped )
        {
            const MetroidvaniaTrinketFragment* pCharm = findTrinket( charmID );
            used += pCharm != nullptr ? pCharm->_cost : 0;
        }
        return used;
    }

    float32 MetroidvaniaTrinketLoadout::computeDamageTakenScale() const
    {
        if ( isOvercharmed() == false )
            return 1.0f;
        return _pCatalog->getRules()._overcharmDamageTakenScale;
    }

    float32 MetroidvaniaTrinketLoadout::computeSynergyDamageScale() const
    {
        float32 scale = 1.0f;
        for ( const MetroidvaniaSynergyDef& synergy : _pCatalog->getSynergies() )
        {
            if ( isEquipped( synergy._first ) && isEquipped( synergy._second ) )
                scale *= synergy._damageScale;
        }
        return scale;
    }

    bool MetroidvaniaTrinketLoadout::hasCompass() const
    {
        for ( const hashed_string& charmID : _listEquipped )
        {
            const MetroidvaniaTrinketFragment* pCharm = findTrinket( charmID );
            if ( pCharm != nullptr && pCharm->_bCompass )
                return true;
        }
        return false;
    }

    bool MetroidvaniaTrinketLoadout::isOwned( const hashed_string& charmID ) const
    {
        return VectorUtil::contains( _listOwned, charmID );
    }

    bool MetroidvaniaTrinketLoadout::isEquipped( const hashed_string& charmID ) const
    {
        return VectorUtil::contains( _listEquipped, charmID );
    }

    void MetroidvaniaTrinketLoadout::serializeState( StateIO& io )
    {
        // 가진 것, 낀 것 순서로 놓는다. 둘 다 아이템 카탈로그의 부적이고 겹치지 않으며, 낀 것은 가진 것이어야 한다
        io.reflected( *this ); // 가진 것 · 낀 것 · 홈 수 — 홈 수 바닥은 칸의 `PROPERTY( Min )`
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const hashed_string& charmID : _listOwned )
        {
            io.check( findTrinket( charmID ) != nullptr );
        }
        for ( const hashed_string& charmID : _listEquipped )
        {
            io.check( VectorUtil::contains( _listOwned, charmID ) ); // 가진 것이면 카탈로그의 것이다
        }
        io.check( VectorUtil::findDuplicate( _listOwned ) == nullptr && VectorUtil::findDuplicate( _listEquipped ) == nullptr );
    }

} // namespace sw
