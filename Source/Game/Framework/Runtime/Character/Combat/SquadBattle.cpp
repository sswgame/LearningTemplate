#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/SquadBattle.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"

namespace sw
{
    bool SquadBattle::start( const SquadBattleDef& setup, const WeaponCatalog& weapons, const ProjectileCatalog& projectiles, const Modifiers& modifiers, uint32 seed )
    {
        _listMember.clear();
        _listPartHP.clear();
        _listPartAura.clear();
        if ( setup._listMember.empty() || setup._listPart.empty() )
            return false;
        for ( size_t index = 0; index < setup._listMember.size(); ++index )
        {
            const SquadMemberDef&      def         = setup._listMember[index];
            const WeaponDef* const     pWeapon     = weapons.find( def._weaponID );
            const ProjectileDef* const pProjectile = pWeapon != nullptr ? projectiles.find( pWeapon->_projectileID ) : nullptr;
            SquadMemberState           member;
            const bool                 bEquipped =
                pProjectile != nullptr && member._weapon.equip( *pWeapon, *pProjectile, pWeapon->_maxReserveAmmo, WorldSeed::makeFixed( seed + static_cast<uint32>( index ) ) );
            if ( bEquipped == false )
            {
                _listMember.clear();
                return false;
            }
            member._cover._coverHP  = MathUtil::roundToIntClamped<int32>( static_cast<float32>( def._coverHP ) * modifiers._coverScale );
            member._cover._memberHP = def._memberHP;
            _listMember.push_back( member );
        }
        for ( const SquadPartDef& part : setup._listPart )
        {
            _listPartHP.push_back( MathUtil::roundToIntClamped<int32>( static_cast<float32>( part._hp ) * modifiers._bossHPScale ) );
        }
        _listPartAura.resize( _listPartHP.size() );
        _reactionCount      = 0;
        _damageScale        = modifiers._damageScale;
        _burstDurationScale = modifiers._burstDurationScale;
        _burst              = SquadBurst{};
        _attack.start( setup._bossAttackInterval );
        _controlled  = 0;
        _aimPart     = 0;
        _nextTarget  = 0;
        _totalDamage = 0;
        _bManualAim  = false;
        _result      = MatchResult::Ongoing;
        return true;
    }

    void SquadBattle::update( const SquadBattleDef& setup, const ElementChart* pChart, bool bFire, GameSeconds frameTime )
    {
        if ( _result != MatchResult::Ongoing || _listMember.size() != setup._listMember.size() )
            return;
        _burst.update( frameTime );
        for ( int32 member = 0; member < getMemberCount() && _result == MatchResult::Ongoing; ++member )
        {
            updateMember( setup, pChart, member, member == _controlled ? bFire : true, frameTime );
        }
        if ( _result != MatchResult::Ongoing )
            return;
        if ( _attack.updateRepeat( frameTime, setup._bossAttackInterval, true ) )
            attackSquad( setup );
    }

    void SquadBattle::updateMember( const SquadBattleDef& setup, const ElementChart* pChart, int32 member, bool bFire, GameSeconds frameTime )
    {
        SquadMemberState&     state = _listMember[static_cast<size_t>( member )];
        const SquadMemberDef& def   = setup._listMember[static_cast<size_t>( member )];
        state._weapon.update( frameTime );
        if ( isMemberAlive( member ) == false )
        {
            state._cover._bFiring = false;
            return;
        }
        const bool bPressed = bFire && state._bTriggerHeld == false;
        state._bTriggerHeld = bFire;
        // 탄창이 비면 스스로 재장전하고 그동안은 숨는다
        if ( state._weapon.getMagazineAmmo() <= 0 )
            (void)state._weapon.startReload(); // 예비탄이 없으면 그대로 빈 총이다
        const bool bCanShoot  = state._weapon.isReloading() == false && state._weapon.getMagazineAmmo() > 0;
        state._cover._bFiring = bFire && bCanShoot;

        const bool bCharge     = def._chargeTime > Duration{};
        float32    chargeRatio = 1.0f;
        bool       bShoot      = state._cover._bFiring;
        bool       bNewPress   = bPressed;
        if ( bCharge )
        {
            const float32 length = def._chargeTime.toSecondsFloat32();
            if ( state._cover._bFiring )
                state._charge = MathUtil::min( length, state._charge + frameTime.count() );
            const bool bFull     = state._charge >= length;
            const bool bReleased = bFire == false && state._charge > 0.0f && bCanShoot;
            chargeRatio          = state._charge / length;
            bShoot               = bFull || bReleased;
            bNewPress            = true;
            if ( bReleased )
                state._cover._bFiring = true; // 떼는 순간의 한 발은 밖에서 나간다
        }
        else if ( state._weapon.getDef()._bAutomatic == SW_FALSE && member != _controlled )
        {
            bNewPress = true; // 스스로 쏘는 분대원은 반자동도 연사 간격마다 다시 당긴다
        }
        if ( bShoot == false )
            return;
        const Ray         aim;
        WeaponState::Shot shot;
        if ( state._weapon.pullTrigger( aim, bNewPress, shot ) != WeaponFireResult::Fired )
            return;
        float32 scale = 1.0f;
        if ( bCharge )
        {
            scale         = 1.0f + ( def._chargeScale - 1.0f ) * chargeRatio;
            state._charge = 0.0f;
        }
        applyShot( setup, pChart, member, static_cast<int32>( shot._listRay.size() ), scale );
    }

    void SquadBattle::applyShot( const SquadBattleDef& setup, const ElementChart* pChart, int32 member, int32 pelletCount, float32 scale )
    {
        const SquadMemberDef& def    = setup._listMember[static_cast<size_t>( member )];
        const float32         damage = _listMember[static_cast<size_t>( member )]._weapon.getShot().computeDamage( setup._distance, false ) * scale;
        for ( int32 pellet = 0; pellet < pelletCount; ++pellet )
        {
            const optional<int32> aimedPart = findAimedPart( setup );
            if ( aimedPart.has_value() == false )
                return;
            const int32 aimed = *aimedPart;
            damagePart( setup, pChart, member, aimed, damage, true );
            int32 pierced = 0;
            for ( int32 part = 0; part < static_cast<int32>( _listPartHP.size() ); ++part )
            {
                if ( part == aimed || getPartHP( part ) <= 0 )
                    continue;
                if ( pierced < def._pierceCount )
                {
                    ++pierced;
                    damagePart( setup, pChart, member, part, damage, true );
                }
                else if ( def._blastScale > 0.0f )
                {
                    damagePart( setup, pChart, member, part, damage * def._blastScale, true );
                }
            }
        }
    }

    void SquadBattle::damagePart( const SquadBattleDef& setup, const ElementChart* pChart, int32 member, int32 part, float32 damage, bool bAllowFollowUp )
    {
        int32& hp = _listPartHP[static_cast<size_t>( part )];
        if ( hp <= 0 || _result != MatchResult::Ongoing )
            return;
        const SquadMemberDef& def     = setup._listMember[static_cast<size_t>( member )];
        const SquadPartDef&   partDef = setup._listPart[static_cast<size_t>( part )];
        vector<hashed_string> listCompany;
        for ( const SquadMemberDef& other : setup._listMember )
        {
            listCompany.push_back( other._company );
        }
        float32 scale = _damageScale * partDef._damageScale * SquadBurst::computeFormationBonus( listCompany );
        scale *= 1.0f + setup._levelBonus * static_cast<float32>( computeSyncedLevel( setup, member ) - 1 );
        if ( _burst.isFullBurst() )
            scale *= setup._fullBurstScale;
        if ( pChart != nullptr )
        {
            const ElementChart::ReactionResult reaction = pChart->applyElement( _listPartAura[static_cast<size_t>( part )], def._element );
            scale *= pChart->getMultiplier( def._element, partDef._element ) * reaction._multiplier;
            _reactionCount += reaction._reaction.empty() ? 0 : 1;
        }
        const int32 amount = MathUtil::min( hp, MathUtil::max( 1, MathUtil::roundToIntClamped<int32>( damage * scale ) ) );
        DepletionUtil::take( hp, amount );
        _totalDamage += amount;
        if ( hp > 0 )
            return;
        if ( partDef._bCore )
        {
            _result = MatchResult::Win;
            return;
        }
        if ( bAllowFollowUp == false )
            return;
        for ( int32 other = 0; other < getMemberCount(); ++other )
        {
            const SquadMemberDef& otherDef = setup._listMember[static_cast<size_t>( other )];
            const optional<int32> target   = findAimedPart( setup );
            const bool            bFollows = otherDef._followUpScale > 0.0f && isMemberAlive( other );
            if ( bFollows == false || target.has_value() == false )
                continue;
            const float32 followUp = _listMember[static_cast<size_t>( other )]._weapon.getShot().computeDamage( setup._distance, false ) * otherDef._followUpScale;
            damagePart( setup, pChart, other, *target, followUp, false );
        }
    }

    void SquadBattle::attackSquad( const SquadBattleDef& setup )
    {
        const optional<int32> target = findAliveMember( _nextTarget );
        if ( target.has_value() == false )
            return;
        _listMember[static_cast<size_t>( *target )]._cover.takeDamage( computeBossAttack( setup ) );
        _nextTarget = ( *target + 1 ) % getMemberCount();
        if ( findAliveMember( 0 ).has_value() == false )
        {
            _result = MatchResult::Lose;
            return;
        }
        if ( isMemberAlive( _controlled ) == false )
            switchControlled();
    }

    optional<int32> SquadBattle::findAliveMember( int32 first ) const
    {
        const int32 count = getMemberCount();
        for ( int32 step = 0; step < count; ++step )
        {
            const int32 member = ( first + step ) % count;
            if ( isMemberAlive( member ) )
                return member;
        }
        return nullopt;
    }

    void SquadBattle::switchControlled()
    {
        if ( _listMember.empty() )
            return;
        const optional<int32> next = findAliveMember( ( _controlled + 1 ) % getMemberCount() );
        if ( next.has_value() == false )
            return;
        // 내려놓는 총은 모으던 것을 버리고, 새로 잡은 총은 누름을 새로 센다
        _listMember[static_cast<size_t>( _controlled )]._charge       = 0.0f;
        _listMember[static_cast<size_t>( _controlled )]._bTriggerHeld = false;
        _listMember[static_cast<size_t>( *next )]._bTriggerHeld       = false;
        _listMember[static_cast<size_t>( *next )]._charge             = 0.0f; // 스스로 모으던 몫은 버린다(안 눌렀는데 '뗌' 으로 나간다)
        _controlled                                                   = *next;
    }

    void SquadBattle::cycleAim( const SquadBattleDef& setup )
    {
        const int32 count = static_cast<int32>( _listPartHP.size() );
        for ( int32 step = 1; step <= count; ++step )
        {
            const int32 part = ( _aimPart + step ) % count;
            if ( getPartHP( part ) > 0 && part < static_cast<int32>( setup._listPart.size() ) )
            {
                _aimPart = part;
                return;
            }
        }
    }

    optional<int32> SquadBattle::findAimedPart( const SquadBattleDef& setup ) const
    {
        if ( _bManualAim && getPartHP( _aimPart ) > 0 )
            return _aimPart;
        // 자동 조준: 코어가 아닌 산 부위 가운데 체력이 가장 적은 것, 없으면 코어
        optional<int32> best{};
        for ( int32 part = 0; part < static_cast<int32>( _listPartHP.size() ) && part < static_cast<int32>( setup._listPart.size() ); ++part )
        {
            if ( getPartHP( part ) <= 0 )
                continue;
            if ( best.has_value() == false )
            {
                best = part;
                continue;
            }
            const bool bBestCore = setup._listPart[static_cast<size_t>( *best )]._bCore;
            const bool bCore     = setup._listPart[static_cast<size_t>( part )]._bCore;
            const bool bOverCore = bBestCore && bCore == false;
            const bool bLowerHP  = bBestCore == bCore && getPartHP( part ) < getPartHP( *best );
            if ( bOverCore || bLowerHP )
                best = part;
        }
        return best;
    }

    bool SquadBattle::burst( const SquadBattleDef& setup )
    {
        if ( _result != MatchResult::Ongoing || _listMember.size() != setup._listMember.size() )
            return false;
        const int32 nextStage = _burst.getStage() + 1;
        for ( int32 member = 0; member < getMemberCount(); ++member )
        {
            if ( isMemberAlive( member ) && setup._listMember[static_cast<size_t>( member )]._burstStage == nextStage )
                return _burst.tryBurst( nextStage, setup._fullBurstDuration.scaledBy( _burstDurationScale ) );
        }
        return false;
    }

    void SquadBattle::reload()
    {
        if ( _controlled >= getMemberCount() )
            return;
        SquadMemberState& state = _listMember[static_cast<size_t>( _controlled )];
        if ( state._weapon.startReload() ) // 가득이거나 예비탄이 없으면 그대로다
            state._charge = 0.0f;
    }

    int32 SquadBattle::getPartHP( int32 part ) const
    {
        return 0 <= part && part < static_cast<int32>( _listPartHP.size() ) ? _listPartHP[static_cast<size_t>( part )] : 0;
    }

    int32 SquadBattle::countBrokenParts() const
    {
        int32 count = 0;
        for ( const int32 hp : _listPartHP )
        {
            count += hp <= 0 ? 1 : 0;
        }
        return count;
    }

    int32 SquadBattle::computeBossAttack( const SquadBattleDef& setup ) const
    {
        float32 share = 1.0f;
        for ( int32 part = 0; part < static_cast<int32>( setup._listPart.size() ); ++part )
        {
            if ( getPartHP( part ) > 0 )
                share += setup._listPart[static_cast<size_t>( part )]._attackShare;
        }
        return MathUtil::roundToIntClamped<int32>( static_cast<float32>( setup._bossAttack ) * share );
    }

    const SquadMemberState* SquadBattle::findMember( int32 member ) const
    {
        return 0 <= member && member < getMemberCount() ? &_listMember[static_cast<size_t>( member )] : nullptr;
    }

    int32 SquadBattle::computeSyncedLevel( const SquadBattleDef& setup, int32 member ) const
    {
        vector<int32> listLevel;
        for ( const SquadMemberDef& def : setup._listMember )
        {
            listLevel.push_back( def._level );
        }
        return SquadBurst::computeSyncedLevel( listLevel, setup._listMember[static_cast<size_t>( member )]._level, setup._syncTopCount );
    }
} // namespace sw
