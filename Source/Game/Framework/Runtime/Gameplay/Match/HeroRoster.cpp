#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/HeroRoster.h"

namespace sw
{
    const HeroDef* HeroRosterRules::findHero( const hashed_string& id ) const
    {
        for ( const HeroDef& hero : _listHero )
        {
            if ( hero._id == id )
                return &hero;
        }
        return nullptr;
    }

    int32 HeroRoster::addSeat( int32 team )
    {
        HeroSeat seat;
        seat._team = team;
        _listSeat.push_back( seat );
        return getSeatCount() - 1;
    }

    HeroPickResult HeroRoster::pick( const HeroRosterRules& rules, int32 seatIndex, const hashed_string& hero, bool bInSpawn )
    {
        if ( isValidSeat( seatIndex ) == false )
            return HeroPickResult::UnknownSeat;
        const HeroDef* pHero = rules.findHero( hero );
        if ( pHero == nullptr )
            return HeroPickResult::UnknownHero;
        HeroSeat& seat = _listSeat[static_cast<size_t>( seatIndex )];
        if ( seat._hero == hero )
            return HeroPickResult::Ok;
        const bool bSwap = seat._hero.empty() == false;
        if ( bSwap && bInSpawn == false )
            return HeroPickResult::NotInSpawn;

        int32 sameRole = 0;
        for ( int32 otherIndex = 0; otherIndex < getSeatCount(); ++otherIndex )
        {
            const HeroSeat& other = _listSeat[static_cast<size_t>( otherIndex )];
            if ( otherIndex == seatIndex || other._team != seat._team )
                continue;
            if ( rules._bUniqueHero && other._hero == hero )
                return HeroPickResult::HeroTaken;
            const HeroDef* pOtherHero = rules.findHero( other._hero );
            if ( pOtherHero != nullptr && pOtherHero->_role == pHero->_role )
                ++sameRole;
        }
        for ( const HeroRoleLimit& limit : rules._listRoleLimit )
        {
            if ( limit._role == pHero->_role && sameRole >= limit._max )
                return HeroPickResult::RoleFull;
        }

        if ( bSwap )
            seat._ultimate.keepRatio( rules._ultimateKeptOnSwap );
        seat._hero = hero;
        return HeroPickResult::Ok;
    }

    void HeroRoster::update( const HeroRosterRules& rules, GameSeconds frameTime )
    {
        for ( HeroSeat& seat : _listSeat )
        {
            const HeroDef* pHero = rules.findHero( seat._hero );
            if ( pHero == nullptr )
                continue;
            seat._ultimate.addElapsed( pHero->_ultimate, frameTime );
            seat._ultimate.update( frameTime );
        }
    }

    void HeroRoster::addHits( const HeroRosterRules& rules, int32 seatIndex, int32 hitCount )
    {
        const HeroSeat* pSeat = findSeat( seatIndex );
        const HeroDef*  pHero = pSeat != nullptr ? rules.findHero( pSeat->_hero ) : nullptr;
        if ( pHero != nullptr )
            _listSeat[static_cast<size_t>( seatIndex )]._ultimate.addHits( pHero->_ultimate, hitCount );
    }

    bool HeroRoster::tryUseUltimate( const HeroRosterRules& rules, int32 seatIndex )
    {
        const HeroSeat* pSeat = findSeat( seatIndex );
        const HeroDef*  pHero = pSeat != nullptr ? rules.findHero( pSeat->_hero ) : nullptr;
        return pHero != nullptr && _listSeat[static_cast<size_t>( seatIndex )]._ultimate.tryActivate( pHero->_ultimate );
    }

    const HeroSeat* HeroRoster::findSeat( int32 seatIndex ) const
    {
        return isValidSeat( seatIndex ) ? &_listSeat[static_cast<size_t>( seatIndex )] : nullptr;
    }

    float32 HeroRoster::getUltimateFill( const HeroRosterRules& rules, int32 seatIndex ) const
    {
        const HeroSeat* pSeat = findSeat( seatIndex );
        const HeroDef*  pHero = pSeat != nullptr ? rules.findHero( pSeat->_hero ) : nullptr;
        return pHero != nullptr ? pSeat->_ultimate.getFill( pHero->_ultimate ) : 0.0f;
    }

    optional<float32> HeroRoster::findDamageScale( const HeroRosterRules& rules, int32 attackerSeat, int32 targetSeat ) const
    {
        const HeroSeat* const pAttackerSeat = findSeat( attackerSeat );
        const HeroSeat* const pTargetSeat   = findSeat( targetSeat );
        const bool            bSeated       = pAttackerSeat != nullptr && pTargetSeat != nullptr;
        if ( bSeated == false || pAttackerSeat->_team == pTargetSeat->_team )
            return nullopt;
        const HeroDef* const pAttacker = rules.findHero( pAttackerSeat->_hero );
        const HeroDef* const pTarget   = rules.findHero( pTargetSeat->_hero );
        if ( pAttacker == nullptr || pTarget == nullptr )
            return nullopt;
        for ( const HeroRoleDamage& roleDamage : rules._listRoleDamage )
        {
            if ( roleDamage._role == pAttacker->_role && roleDamage._targetRole == pTarget->_role )
                return roleDamage._damageScale;
        }
        return 1.0f;
    }
} // namespace sw
