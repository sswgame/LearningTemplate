#include "pch.h"

#include "GameFramework/Kits/Genre/Action/Metroidvania/MetroidvaniaTrinketLoadout.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "GameFramework/Runtime/Foundation/GameData/StatBlock.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw
{
    MetroidvaniaTrinketLoadout::MetroidvaniaTrinketLoadout()
        : _pCatalog{ nullptr }
        , _pItemCatalog{ nullptr }
        , _listOwned{}
        , _listEquipped{}
        , _notchCount{ 0 }
    {
    }

    bool MetroidvaniaTrinketLoadout::initialize( const MetroidvaniaCatalog& catalog, const ItemCatalog& items )
    {
        _pCatalog     = &catalog;
        _pItemCatalog = &items;
        _listOwned.clear();
        _listEquipped.clear();
        _notchCount = catalog.getRules()._charmNotches;
        // 줍는 것과 아이템은 다른 파일이라 여기서 대조한다. 조각 없는 부적을 주는 판은 주워도 끼지 못하므로 열지 않는다.
        bool bComplete = true;
        for ( const MetroidvaniaPickupDef& pickup : catalog.getPickups() )
        {
            if ( pickup._charm.empty() == false && findTrinket( pickup._charm.key() ) == nullptr )
            {
                SW_LOG_ERROR_ID( "MetroidvaniaTrinketLoadout.PickupCharmNotTrinket", "Metroidvania pickup '%#' gives charm '%#' that has no <MetroidvaniaTrinket> fragment in the item catalog", pickup._id.c_str(),
                                 pickup._charm.c_str() );
                bComplete = false;
            }
        }
        return bComplete;
    }

    const MetroidvaniaTrinketFragment* MetroidvaniaTrinketLoadout::findTrinket( const hashed_string& charmID ) const
    {
        return _pItemCatalog != nullptr && charmID.empty() == false ? _pItemCatalog->findFragment<MetroidvaniaTrinketFragment>( charmID ) : nullptr;
    }

    bool MetroidvaniaTrinketLoadout::grantCharm( const hashed_string& charmID )
    {
        if ( _pCatalog == nullptr || isOwned( charmID ) || findTrinket( charmID ) == nullptr )
            return false;
        _listOwned.push_back( charmID );
        return true;
    }

    MetroidvaniaTrinketResult MetroidvaniaTrinketLoadout::equip( const hashed_string& charmID )
    {
        if ( _pCatalog == nullptr )
            return MetroidvaniaTrinketResult::UnknownCharm;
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
        for ( size_t index = 0; index < _listEquipped.size(); ++index )
        {
            if ( _listEquipped[index] == charmID )
            {
                _listEquipped.erase( _listEquipped.begin() + static_cast<ptrdiff_t>( index ) );
                return MetroidvaniaTrinketResult::Unequipped;
            }
        }
        return MetroidvaniaTrinketResult::NotEquipped;
    }

    void MetroidvaniaTrinketLoadout::mergeStats( StatBlock& outStats ) const
    {
        if ( _pItemCatalog == nullptr )
            return;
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
        if ( _pCatalog == nullptr || isOvercharmed() == false )
            return 1.0f;
        return _pCatalog->getRules()._overcharmDamageTakenScale;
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
        if ( io.check( _pCatalog != nullptr && _pItemCatalog != nullptr ) == false )
            return;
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
