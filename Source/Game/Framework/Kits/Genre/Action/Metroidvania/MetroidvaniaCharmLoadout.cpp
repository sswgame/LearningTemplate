#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCharmLoadout.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    MetroidvaniaCharmLoadout::MetroidvaniaCharmLoadout( const MetroidvaniaCatalog& catalog, const ItemCatalog& items )
        : _pCatalog{ &catalog }
        , _pItemCatalog{ &items }
        , _notchCount{ catalog.getRules()._charmNotches }
    {
    }

    optional<MetroidvaniaCharmLoadout> MetroidvaniaCharmLoadout::make( const MetroidvaniaCatalog& catalog, const ItemCatalog& items )
    {
        MetroidvaniaCharmLoadout loadout{ catalog, items };
        // 부적을 가리키는 줄과 아이템은 다른 파일이라 여기서 대조한다. 조각 없는 부적은 얻어도 끼지 못하므로 판을 열지 않는다.
        bool       bComplete = true;
        const auto check     = [&loadout, &bComplete]( const hashed_string& owner, const hashed_string& charmID )
        {
            if ( charmID.empty() || loadout.findCharm( charmID ) != nullptr )
                return;
            SW_LOG_ERROR_ID( "MetroidvaniaCharmLoadout.CharmNotTrinket", "Metroidvania '%#' names charm '%#' that has no <MetroidvaniaCharm> fragment in the item catalog", owner.c_str(), charmID.c_str() );
            bComplete = false;
        };
        for ( const MetroidvaniaPickupDef& pickup : catalog.getPickups() )
        {
            check( pickup._id, pickup._charm.key() );
        }
        for ( const MetroidvaniaQuestDef& quest : catalog.getQuests() )
        {
            check( quest._id, quest._charm.key() );
        }
        for ( const MetroidvaniaSynergyDef& synergy : catalog.getSynergies() )
        {
            check( synergy._id, synergy._first );
            check( synergy._id, synergy._second );
        }
        if ( bComplete == false )
            return nullopt;
        return optional<MetroidvaniaCharmLoadout>{ std::move( loadout ) };
    }

    const MetroidvaniaCharmFragment* MetroidvaniaCharmLoadout::findCharm( const hashed_string& charmID ) const
    {
        return charmID.empty() == false ? _pItemCatalog->findFragment<MetroidvaniaCharmFragment>( charmID ) : nullptr;
    }

    bool MetroidvaniaCharmLoadout::grantCharm( const hashed_string& charmID )
    {
        if ( isOwned( charmID ) || findCharm( charmID ) == nullptr )
            return false;
        _ownedList.push_back( charmID );
        return true;
    }

    MetroidvaniaCharmResult MetroidvaniaCharmLoadout::equip( const hashed_string& charmID )
    {
        const MetroidvaniaCharmFragment* pCharm = findCharm( charmID );
        if ( pCharm == nullptr )
            return MetroidvaniaCharmResult::UnknownCharm;
        if ( isOwned( charmID ) == false )
            return MetroidvaniaCharmResult::NotOwned;
        if ( isEquipped( charmID ) )
            return MetroidvaniaCharmResult::AlreadyEquipped;
        const int32 used = computeUsedNotches();
        if ( used + pCharm->_cost <= _notchCount )
        {
            _equippedList.push_back( charmID );
            return MetroidvaniaCharmResult::Equipped;
        }
        // 넘겨 끼기는 빈 슬롯이 하나라도 남아 있을 때 한 번만 가능하다(이미 넘겼으면 더는 못 낀다).
        if ( _pCatalog->getRules()._bAllowOvercharm && used < _notchCount )
        {
            _equippedList.push_back( charmID );
            return MetroidvaniaCharmResult::Overcharmed;
        }
        return MetroidvaniaCharmResult::NotEnoughNotches;
    }

    MetroidvaniaCharmResult MetroidvaniaCharmLoadout::unequip( const hashed_string& charmID )
    {
        return VectorUtil::removeSingle( _equippedList, charmID ) != 0 ? MetroidvaniaCharmResult::Unequipped : MetroidvaniaCharmResult::NotEquipped;
    }

    void MetroidvaniaCharmLoadout::mergeStats( StatBlock& outStats ) const
    {
        for ( const hashed_string& charmID : _equippedList )
        {
            const ItemDef* pItem = _pItemCatalog->find( charmID );
            if ( pItem != nullptr )
                outStats.merge( pItem->_stats );
        }
    }

    int32 MetroidvaniaCharmLoadout::computeUsedNotches() const
    {
        int32 used = 0;
        for ( const hashed_string& charmID : _equippedList )
        {
            const MetroidvaniaCharmFragment* pCharm = findCharm( charmID );
            used += pCharm != nullptr ? pCharm->_cost : 0;
        }
        return used;
    }

    float32 MetroidvaniaCharmLoadout::computeDamageTakenScale() const
    {
        if ( isOvercharmed() == false )
            return 1.0f;
        return _pCatalog->getRules()._overcharmDamageTakenScale;
    }

    float32 MetroidvaniaCharmLoadout::computeSynergyDamageScale() const
    {
        float32 scale = 1.0f;
        for ( const MetroidvaniaSynergyDef& synergy : _pCatalog->getSynergies() )
        {
            if ( isEquipped( synergy._first ) && isEquipped( synergy._second ) )
                scale *= synergy._damageScale;
        }
        return scale;
    }

    bool MetroidvaniaCharmLoadout::hasCompass() const
    {
        for ( const hashed_string& charmID : _equippedList )
        {
            const MetroidvaniaCharmFragment* pCharm = findCharm( charmID );
            if ( pCharm != nullptr && pCharm->_bCompass )
                return true;
        }
        return false;
    }

    bool MetroidvaniaCharmLoadout::isOwned( const hashed_string& charmID ) const
    {
        return VectorUtil::contains( _ownedList, charmID );
    }

    bool MetroidvaniaCharmLoadout::isEquipped( const hashed_string& charmID ) const
    {
        return VectorUtil::contains( _equippedList, charmID );
    }

    void MetroidvaniaCharmLoadout::serializeState( StateIO& io )
    {
        // 가진 것, 낀 것 순서로 놓는다. 둘 다 아이템 카탈로그의 부적이고 겹치지 않으며, 낀 것은 가진 것이어야 한다
        io.reflected( *this ); // 가진 것 · 낀 것 · 홈 수 — 홈 수 바닥은 칸의 `PROPERTY( Min )`
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const hashed_string& charmID : _ownedList )
        {
            io.validate( findCharm( charmID ) != nullptr );
        }
        for ( const hashed_string& charmID : _equippedList )
        {
            io.validate( VectorUtil::contains( _ownedList, charmID ) ); // 가진 것이면 카탈로그의 것이다
        }
        io.validate( VectorUtil::findDuplicate( _ownedList ) == nullptr && VectorUtil::findDuplicate( _equippedList ) == nullptr );
    }

} // namespace sw
