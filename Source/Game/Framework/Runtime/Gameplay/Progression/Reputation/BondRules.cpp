#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/BondRules.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    int64 BondValue::add( int64 delta, int32 minValue, int32 maxValue )
    {
        const int32 oldValue = _value;
        _value               = static_cast<int32>( MathUtil::clamp<int64>( static_cast<int64>( oldValue ) + delta, minValue, maxValue ) );
        return static_cast<int64>( _value ) - oldValue;
    }

    const BondActivityDef* BondRules::findActivity( const hashed_string& activityID ) const
    {
        return VectorUtil::findBy<&BondActivityDef::_id>( _listActivity, activityID );
    }

    const BondTasteDef* BondRules::findTaste( const ItemDef& gift, int32 giftQuality ) const
    {
        const BondTasteDef* pByItem = VectorUtil::findBy<&BondTasteDef::_itemID>( _listTaste, CatalogKey<ItemDef>{ gift._id } );
        if ( pByItem != nullptr )
            return pByItem;
        return VectorUtil::findIf( _listTaste, [&gift, giftQuality]( const BondTasteDef& taste )
        { return taste._tag.isValid() && gift.matchesTag( taste._tag, taste._minQuality, giftQuality ); } );
    }

    optional<int32> BondRules::computeTierIndex( int32 value ) const
    {
        if ( _listTier.empty() )
            return nullopt;
        int32 tierIndex = 0;
        for ( size_t index = 0; index < _listTier.size(); ++index )
        {
            if ( value >= _listTier[index]._minValue.value_or( _minValue ) )
                tierIndex = static_cast<int32>( index );
        }
        return tierIndex;
    }

    BondResult BondRules::canPerform( const BondValue& bond, const hashed_string& activityID, int32 day ) const
    {
        const BondActivityDef* pActivity = findActivity( activityID );
        if ( pActivity == nullptr )
            return BondResult::UnknownActivity;
        const BondActivityRecord* pUse = VectorUtil::findBy<&BondActivityRecord::_activityID>( bond._listUse, activityID );
        if ( pUse != nullptr )
        {
            const bool bUsedToday = pUse->_day == day && pUse->_dayCount >= pActivity->_perDay;
            if ( pActivity->_perDay > 0 && bUsedToday )
                return BondResult::DailyLimit;
            const bool bSameWeek = pUse->_day / kDaysPerWeek == day / kDaysPerWeek;
            const bool bUsedWeek = bSameWeek && pUse->_weekCount >= pActivity->_perWeek;
            if ( pActivity->_perWeek > 0 && bUsedWeek )
                return BondResult::WeeklyLimit;
        }
        // 상한은 오르는 활동만 막는다
        const bool bFullToday = bond._capDay == day && bond._gainedToday >= _dailyCap;
        const bool bRaises    = _dailyCap > 0 && pActivity->_points > 0;
        return bRaises && bFullToday ? BondResult::DailyCap : BondResult::Ok;
    }

    BondResult BondRules::consume( BondValue& bond, const hashed_string& activityID, int32 day, const ItemDef* pGift, int32 giftQuality, int32& outPoints ) const
    {
        outPoints                              = 0;
        const BondResult             result    = canPerform( bond, activityID, day );
        const BondActivityDef* const pActivity = findActivity( activityID );
        if ( result != BondResult::Ok || pActivity == nullptr ) // 모르는 활동은 `canPerform` 이 거절했다
            return result;

        BondActivityRecord* pUse   = VectorUtil::findBy<&BondActivityRecord::_activityID>( bond._listUse, activityID );
        const bool          bFirst = pUse == nullptr;
        if ( bFirst )
        {
            bond._listUse.push_back( BondActivityRecord{} );
            pUse              = &bond._listUse.back();
            pUse->_activityID = activityID;
            pUse->_day        = day;
        }
        if ( pUse->_day != day )
            pUse->_dayCount = 0;
        if ( pUse->_day / kDaysPerWeek != day / kDaysPerWeek )
            pUse->_weekCount = 0;
        pUse->_day = day;
        ++pUse->_dayCount;
        ++pUse->_weekCount;
        bond._bActive = true;

        const BondTasteDef* pTaste = pGift != nullptr ? findTaste( *pGift, giftQuality ) : nullptr;
        outPoints                  = pTaste != nullptr ? pTaste->_points : pActivity->_points;
        const bool bBirthdayGift   = pGift != nullptr && day % _yearDays == _birthday;
        if ( bBirthdayGift )
            outPoints *= _birthdayScale; // 싫어하는 선물도 생일에는 크게 깎는다
        if ( bFirst )
            outPoints += pActivity->_firstBonus;
        if ( _dailyCap > 0 && outPoints > 0 )
        {
            if ( bond._capDay != day )
            {
                bond._capDay      = day;
                bond._gainedToday = 0;
            }
            const int32 remaining = bond._gainedToday < _dailyCap ? _dailyCap - bond._gainedToday : 0;
            outPoints             = outPoints < remaining ? outPoints : remaining;
            bond._gainedToday += outPoints;
        }
        return BondResult::Ok;
    }
} // namespace sw
