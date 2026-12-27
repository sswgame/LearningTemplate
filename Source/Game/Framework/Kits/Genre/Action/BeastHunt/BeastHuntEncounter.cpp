#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntEncounter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"

namespace sw
{
    namespace
    {
        struct BeastHuntEncounterInternal
        {
            static constexpr float32  kArenaRadius    = 18.0f;
            static constexpr float32  kQuarryRadius   = 1.5f;
            static constexpr float32  kLimpScale      = 0.7f; ///< 둥지로 달아나는 걸음
            static constexpr float32  kDodgeSpeed     = 2.0f;
            static constexpr float32  kBounceScale    = 0.5f;
            static constexpr float32  kBounceRecovery = 1.5f;
            static constexpr float32  kMaxGuard       = 0.9f;
            static constexpr float32  kArriveDistance = 0.3f;
            static constexpr float32  kStandMargin    = 1.0f; ///< 괴물 몸에서 이만큼 떨어져 선다
            static constexpr float32  kAllyStand      = 2.5f;
            static constexpr float32  kAllySpacing    = 1.5f;
            static constexpr float32  kNoTarget       = 1.0e9f;
            static constexpr Duration kReviveGuard    = Duration::fromSeconds( 2 );
            static constexpr float32  kPotionRatio    = 0.4f;
            static constexpr float32  kPatrolScale    = 0.5f; ///< 순찰 걸음

            static float32 computeSegmentDistance( const float2& point, const float2& start, const float2& end )
            {
                const float2  line   = end - start;
                const float32 length = line.dot( line );
                const float32 ratio  = length > 0.0f ? MathUtil::saturate( ( point - start ).dot( line ) / length ) : 0.0f;
                return float2::getDistance( point, start + line * ratio );
            }
            static constexpr float2 kStartFacing{ -1.0f, 0.0f };

            static float2 computeRight( const float2& forward ) { return float2{ forward._y, -forward._x }; }

            static float2 clampToArena( const float2& point ) { return point.clampedToLength( kArenaRadius ); }

            static int32 computeSharpnessTotal( const BeastHuntWeaponDef& weapon )
            {
                int32 total = 0;
                for ( const BeastHuntSharpnessDef& level : weapon._listSharpness )
                {
                    total += level._points;
                }
                return total;
            }
        };
    } // namespace

    bool BeastHuntEncounter::start( const BeastHuntCatalog& catalog, const LootCatalog& loot, const hashed_string& monsterID, const BeastHuntBuild& build, uint32 seed )
    {
        using Internal = BeastHuntEncounterInternal;

        const BeastHuntRules&            rules       = catalog.getRules();
        const BeastHuntMonsterDef* const pDef        = catalog.findMonster( monsterID );
        const bool                       bGear       = 0 <= build._weapon && build._weapon < static_cast<int32>( catalog.getWeapons().size() ) && 0 <= build._loadout &&
                                                       build._loadout < static_cast<int32>( catalog.getLoadouts().size() );
        const bool                       bParty      = 0 <= build._meal && build._meal < static_cast<int32>( catalog.getMeals().size() ) && 0 <= build._allies && build._allies <= rules._maxAllies;
        const int32                      seasonCount = MathUtil::max( 1, static_cast<int32>( catalog.getSeasons().size() ) );
        const bool                       bSeason     = 0 <= build._season && build._season < seasonCount;
        const bool                       bData       = pDef != nullptr && seed != 0;
        const bool                       bPick       = bGear && bParty && bSeason;
        if ( bData == false || bPick == false )
            return false;
        const optional<float32> healthScale = catalog.findHealthScale( build._allies + 1 );
        if ( healthScale.has_value() == false )
            return false;

        *this                       = BeastHuntEncounter{};
        _pCatalog                   = &catalog;
        _pLoot                      = &loot;
        _monster                    = monsterID;
        _weapon                     = build._weapon;
        _loadout                    = build._loadout;
        _meal                       = build._meal;
        _season                     = build._season;
        _quarryFacing               = Internal::kStartFacing;
        _random                     = DeterministicRandom32{ seed };
        _bMealActive                = true;
        const Duration mealDuration = catalog.getMeals()[static_cast<size_t>( _meal )]._duration;
        if ( mealDuration > Duration{} )
            _mealLeft.start( build._mealTime > Duration{} ? build._mealTime : mealDuration );
        computeEffects();

        HealthRules quarryRules = pDef->_health;
        quarryRules._maxHealth *= *healthScale;
        HealthRules hunterRules;
        hunterRules._maxHealth = rules._hunterHealth + _effects._health;
        if ( _quarry.initialize( quarryRules ) == false || _hunter.initialize( hunterRules ) == false )
            return false;
        _strike.reset( pDef->_strike );
        _quarryPosition = float2{ pDef->_startX, pDef->_startZ };

        const BeastHuntWeaponDef& weapon = *findWeapon();
        _sharpness                       = Internal::computeSharpnessTotal( weapon );
        _ammo                            = weapon._magazine;
        _reserve                         = weapon._reserve;
        _potions                         = rules._potions;
        _traps                           = rules._traps;
        _tranqBombs                      = rules._tranqBombs;
        _wires                           = rules._wires;
        _bAlerted                        = pDef->_listWaypoint.empty();
        for ( const BeastHuntElementDef& element : catalog.getElements() )
        {
            _listElementAmmo.push_back( element._ammo );
            _listGauge.push_back( 0.0f );
            _listElementProcCount.push_back( 0 );
        }

        HealthRules allyRules;
        allyRules._maxHealth = rules._allyHealth;
        for ( int32 index = 0; index < build._allies; ++index )
        {
            BeastHuntAlly ally;
            if ( ally._health.initialize( allyRules ) == false )
                return false;
            ally._position = float2{ -Internal::kAllySpacing, ( static_cast<float32>( index ) - 1.0f ) * Internal::kAllySpacing };
            _listAlly.push_back( std::move( ally ) );
        }
        const BeastHuntSeasonDef* const pSeason = findSeason();
        _rivalDelay.start( pDef->_rival._delay.scaledBy( pSeason != nullptr ? pSeason->_rivalDelayScale : 1.0f ) );
        if ( pDef->_listAttack.empty() == false )
            _interval.start( pDef->_listAttack.front()._interval );
        return true;
    }

    bool BeastHuntEncounter::bind( const BeastHuntCatalog& catalog, const LootCatalog& loot )
    {
        const BeastHuntMonsterDef* const pDef         = catalog.findMonster( _monster );
        const bool                       bShape       = pDef != nullptr && 0 <= _weapon && _weapon < static_cast<int32>( catalog.getWeapons().size() ) &&
                                                        static_cast<int32>( _listAlly.size() ) <= catalog.getRules()._maxAllies && _strike.getPartCount() == pDef->_strike._listPart.size();
        const size_t                     elementCount = catalog.getElements().size();
        const bool                       bGauge       = _listGauge.size() == elementCount && _listElementProcCount.size() == elementCount;
        const bool                       bElement     = _listElementAmmo.size() == elementCount && bGauge;
        const bool                       bChoice      = 0 <= _element && _element <= static_cast<int32>( elementCount );
        const bool                       bTool        = bElement && bChoice;
        const bool                       bGear        = 0 <= _loadout && _loadout < static_cast<int32>( catalog.getLoadouts().size() ) && 0 <= _meal && _meal < static_cast<int32>( catalog.getMeals().size() );
        const bool                       bChosen      = bShape && bGear;
        if ( bChosen == false || bTool == false )
            return false;
        if ( _bDiving && catalog.findWater( _water ) == nullptr )
            return false;
        // 떼어 낸 무기는 그 괴물에게 `<Heavy>` 가 있어야 들 수 있다
        const bool bHoldsHeavy = _heavyAmmo > 0 || _bSwingHeavy || _bHeavyDropped;
        if ( bHoldsHeavy && pDef->_heavy._part.empty() )
            return false;
        const optional<float32> healthScale = catalog.findHealthScale( getMembers() );
        if ( healthScale.has_value() == false )
            return false;
        _pCatalog = &catalog;
        _pLoot    = &loot;

        HealthRules quarryRules = pDef->_health;
        quarryRules._maxHealth *= *healthScale;
        HealthRules hunterRules;
        hunterRules._maxHealth = catalog.getRules()._hunterHealth + _effects._health;
        HealthRules allyRules;
        allyRules._maxHealth = catalog.getRules()._allyHealth;
        if ( _quarry.replaceSettings( quarryRules ) == false || _hunter.replaceSettings( hunterRules ) == false )
            return false;
        for ( BeastHuntAlly& ally : _listAlly )
        {
            if ( ally._health.replaceSettings( allyRules ) == false )
                return false;
        }
        return true;
    }

    void BeastHuntEncounter::updateMeal( GameSeconds frameTime )
    {
        if ( _mealLeft.isActive() == false )
            return;
        (void)_mealLeft.update( frameTime );
        if ( _mealLeft.isActive() )
            return;
        _bMealActive = false;
        computeEffects();
    }

    void BeastHuntEncounter::computeEffects()
    {
        const BeastHuntLoadoutDef& loadout = _pCatalog->getLoadouts()[static_cast<size_t>( _loadout )];
        StatBlock                  points;
        for ( const hashed_string& armorID : loadout._listArmor )
        {
            points.merge( _pCatalog->findArmor( armorID )->_points );
        }
        for ( const BeastHuntSetDef& set : _pCatalog->getSets() )
        {
            CountTierUtil::forEachReached( set._listBonus, _pCatalog->countSetPieces( loadout, set._id ), [&points]( const BeastHuntSetBonusDef& bonus )
            { points.merge( bonus._points ); } );
        }
        if ( _bMealActive )
            points.merge( _pCatalog->getMeals()[static_cast<size_t>( _meal )]._points );

        _effects = BeastHuntEffects{};
        for ( const BeastHuntSkillDef& skill : _pCatalog->getSkills() )
        {
            const int32   level = MathUtil::min( skill._maxLevel, static_cast<int32>( points.getValue( skill._id ) ) / skill._perLevel );
            const float32 value = static_cast<float32>( level ) * skill._value;
            switch ( skill._effect )
            {
                case BeastHuntSkillEffect::Attack:
                {
                    _effects._attack += value;
                    break;
                }
                case BeastHuntSkillEffect::Guard:
                {
                    _effects._guard += value;
                    break;
                }
                case BeastHuntSkillEffect::Sharpness:
                {
                    _effects._sharpness += value;
                    break;
                }
                case BeastHuntSkillEffect::Trapper:
                {
                    _effects._trapper += value;
                    break;
                }
                case BeastHuntSkillEffect::Health:
                {
                    _effects._health += value;
                    break;
                }
                case BeastHuntSkillEffect::Carve:
                {
                    _effects._carve += static_cast<int32>( value );
                    break;
                }
            }
        }
    }

    void BeastHuntEncounter::update( GameSeconds frameTime, const BeastHuntCommand& command )
    {
        if ( _pCatalog == nullptr )
            return;
        if ( _stage == BeastHuntPhase::Carve )
        {
            updateHunter( frameTime, command );
            (void)_carveTimer.update( frameTime );
            if ( _stage == BeastHuntPhase::Carve && _carveTimer.isActive() == false )
                _stage = BeastHuntPhase::Slain;
            return;
        }
        if ( _stage != BeastHuntPhase::Hunt )
            return;

        updateMeal( frameTime );
        _quarry.update( frameTime );
        _rage.update( frameTime );
        updateTools( frameTime, command );
        updateHunter( frameTime, command );
        if ( _stage != BeastHuntPhase::Hunt )
            return;
        updateBurn( frameTime );
        if ( _stage != BeastHuntPhase::Hunt )
            return;
        updateAllies( frameTime );
        if ( _stage != BeastHuntPhase::Hunt )
            return;
        if ( findMonster()->_rival._id.empty() == false )
            updateRival( frameTime );
        updateQuarry( frameTime );
    }

    void BeastHuntEncounter::updateHunter( GameSeconds frameTime, const BeastHuntCommand& command )
    {
        using Internal = BeastHuntEncounterInternal;

        const BeastHuntRules&     rules  = _pCatalog->getRules();
        const BeastHuntWeaponDef& weapon = *findWeapon();
        _hunter.update( frameTime );

        (void)_actionTimer.update( frameTime );
        if ( _action != BeastHuntAction::None && _actionTimer.isActive() == false )
        {
            switch ( _action )
            {
                case BeastHuntAction::Swing:
                {
                    if ( _bSwingLanded == false )
                    {
                        _bSwingLanded = true;
                        resolveSwing();
                        break;
                    }
                    _action = BeastHuntAction::None;
                    break;
                }
                case BeastHuntAction::Reload:
                {
                    const int32 taken = MathUtil::min( weapon._magazine - _ammo, _reserve );
                    _ammo += taken;
                    _reserve -= taken;
                    _reloadCount += taken > 0 ? 1 : 0;
                    _action = BeastHuntAction::None;
                    break;
                }
                case BeastHuntAction::Sharpen:
                {
                    _sharpness = Internal::computeSharpnessTotal( weapon );
                    ++_sharpenCount;
                    _action = BeastHuntAction::None;
                    break;
                }
                case BeastHuntAction::Dodge:
                case BeastHuntAction::None:
                {
                    _action = BeastHuntAction::None;
                    break;
                }
            }
        }

        const bool bMounted  = _mood == BeastHuntMonsterState::Mounted;
        _bFocusing           = command._bFocus && bMounted == false;
        const bool bCanDodge = _action == BeastHuntAction::None || _action == BeastHuntAction::Swing;
        (void)_glide.update( frameTime );
        if ( _bDiving )
        {
            (void)_breath.update( frameTime );
            _bDiving = _breath.isActive();
        }
        if ( command._bDodge && bCanDodge )
            evade();
        const bool bHurt = _potions > 0 && _hunter.getHealthRatio() < 1.0f;
        if ( command._bPotion && bHurt )
        {
            --_potions;
            (void)_hunter.heal( rules._potionHeal );
        }
        if ( bMounted )
        {
            _hunterPosition = _quarryPosition;
            updateMounted( command );
            return;
        }

        float32 moveScale = 1.0f;
        if ( _glide.isActive() )
            moveScale = rules._glideSpeed;
        else if ( _bDiving )
            moveScale = rules._diveSpeed;
        else if ( _action == BeastHuntAction::Sharpen )
            moveScale = 0.0f;
        else if ( _action == BeastHuntAction::Dodge )
            moveScale = Internal::kDodgeSpeed;
        else if ( _action != BeastHuntAction::None )
            moveScale = weapon._moveScale;
        if ( _bFocusing )
            moveScale *= rules._focusMoveScale;
        const float2 step = command._move.getLength() > 1.0f ? command._move.normalized() : command._move;
        _hunterPosition   = Internal::clampToArena( _hunterPosition + step * ( rules._hunterSpeed * moveScale * frameTime.count() ) );

        if ( _bDiving )
        {
            // 물속에서는 웅덩이를 벗어나지 않고 건지기만 한다
            const BeastHuntWaterDef& water  = *_pCatalog->findWater( _water );
            const float2             center = float2{ water._x, water._z };
            _hunterPosition                 = center + ( _hunterPosition - center ).clampedToLength( water._radius );
            if ( command._bCarve )
                lootWater();
            return;
        }
        if ( _glide.isActive() )
            return;
        if ( command._bCarve )
            carve();
        if ( _stage != BeastHuntPhase::Hunt )
            return;
        const bool bCanPlace = _traps > 0 && _bTrapPlaced == false;
        if ( command._bTrap && bCanPlace )
        {
            --_traps;
            _bTrapPlaced  = true;
            _trapPosition = _hunterPosition;
        }
        if ( command._bWire )
            placeWire();
        if ( command._bTranq )
            throwTranq();
        if ( _action != BeastHuntAction::None || _stage != BeastHuntPhase::Hunt )
            return;
        const bool bCanReload = weapon.isRanged() && _ammo < weapon._magazine;
        const bool bReload    = command._bReload && _reserve > 0;
        if ( bReload && bCanReload )
        {
            _action = BeastHuntAction::Reload;
            _combo  = 0;
            _actionTimer.start( weapon._reload );
        }
        else if ( command._bSharpen && weapon.isRanged() == false )
        {
            _action = BeastHuntAction::Sharpen;
            _combo  = 0;
            _actionTimer.start( rules._sharpenDuration );
        }
        else if ( command._bJump )
        {
            startSwing( BeastHuntMoveKind::Jump );
        }
        else if ( command._bAttack )
        {
            const bool bAimed = _bFocusing && findMove( BeastHuntMoveKind::Focus ) != nullptr &&
                                _strike.findWoundedPart( findMonster()->_strike, findZone( _hunterPosition ) ).has_value();
            startSwing( bAimed ? BeastHuntMoveKind::Focus : BeastHuntMoveKind::Combo );
        }
    }

    const BeastHuntMoveDef* BeastHuntEncounter::findMove( BeastHuntMoveKind kind ) const
    {
        const BeastHuntWeaponDef& weapon = *findWeapon();
        int32                     count  = 0;
        for ( const BeastHuntMoveDef& move : weapon._listMove )
        {
            count += move._kind == kind ? 1 : 0;
        }
        if ( count == 0 )
            return nullptr;
        int32 order = kind == BeastHuntMoveKind::Combo ? _combo % count : 0;
        for ( const BeastHuntMoveDef& move : weapon._listMove )
        {
            if ( move._kind != kind )
                continue;
            if ( order == 0 )
                return &move;
            --order;
        }
        return nullptr;
    }

    void BeastHuntEncounter::startSwing( BeastHuntMoveKind kind )
    {
        // 떼어 낸 무기를 들었으면 지상 공격은 그것이 낸다
        _bSwingHeavy = kind != BeastHuntMoveKind::Jump && _heavyAmmo > 0;
        if ( _bSwingHeavy )
        {
            _action       = BeastHuntAction::Swing;
            _swing        = BeastHuntMoveKind::Combo;
            _bSwingLanded = false;
            _actionTimer.start( findMonster()->_heavy._windup );
            return;
        }
        const BeastHuntMoveDef* const pMove = findMove( kind );
        if ( pMove == nullptr )
            return;
        if ( findWeapon()->isRanged() && _ammo <= 0 )
            return;
        _action       = BeastHuntAction::Swing;
        _swing        = kind;
        _bSwingLanded = false;
        _actionTimer.start( pMove->_windup );
    }

    void BeastHuntEncounter::resolveSwing()
    {
        using Internal = BeastHuntEncounterInternal;

        if ( _bSwingHeavy )
        {
            const BeastHuntHeavyDef& heavy = findMonster()->_heavy;
            _actionTimer.start( heavy._recovery );
            _heavyAmmo = MathUtil::max( 0, _heavyAmmo - 1 );
            ++_heavyShots;
            if ( _stage == BeastHuntPhase::Hunt && float2::getDistance( _hunterPosition, _quarryPosition ) <= heavy._reach + Internal::kQuarryRadius )
                strikeMonster( heavy._damage * ( 1.0f + _effects._attack ), heavy._poise, findZone( _hunterPosition ), heavy._kind, true, nullopt );
            return;
        }
        const BeastHuntWeaponDef&     weapon = *findWeapon();
        const BeastHuntMoveDef* const pMove  = findMove( _swing );
        if ( pMove == nullptr )
        {
            _action = BeastHuntAction::None; // 읽은 상태가 지금 무기에 없는 동작을 가리켰다
            return;
        }
        const BeastHuntMoveDef& move = *pMove;
        _actionTimer.start( move._recovery );
        if ( _swing == BeastHuntMoveKind::Combo )
            ++_combo;
        if ( weapon.isRanged() )
            --_ammo;
        if ( _stage != BeastHuntPhase::Hunt || float2::getDistance( _hunterPosition, _quarryPosition ) > weapon._reach + Internal::kQuarryRadius )
            return;

        const bool            bJump  = _swing == BeastHuntMoveKind::Jump;
        const HitZone         zone   = bJump ? HitZone::High : findZone( _hunterPosition );
        const optional<int32> aimed  = _swing == BeastHuntMoveKind::Focus ? _strike.findWoundedPart( findMonster()->_strike, zone ) : nullopt;
        float32               damage = move._damage * ( 1.0f + _effects._attack );
        if ( weapon._listSharpness.empty() == false )
        {
            const BeastHuntSharpnessDef& level = weapon._listSharpness[static_cast<size_t>( findSharpnessLevel() )];
            damage *= level._scale;
            bool               bBounce = false;
            const StrikeRules& strike  = findMonster()->_strike;
            for ( size_t index = 0; index < strike._listPart.size() && index < _strike.getPartCount(); ++index )
            {
                const BodyPartDef& part = strike._listPart[index];
                if ( part._zone != zone || _strike.getPart( index )._bSevered == SW_TRUE )
                    continue;
                bBounce = part._damageScale < level._minHitzone;
                break;
            }
            // 상처를 겨눈 타격은 튕기지 않는다
            bBounce = bBounce && aimed.has_value() == false;
            if ( bBounce )
            {
                damage *= Internal::kBounceScale;
                ++_bounces;
                _actionTimer.start( move._recovery.scaledBy( Internal::kBounceRecovery ) );
            }
            // 예리도 절약 스킬은 소수로 모아 두고 온전한 1 이 될 때마다 한 번 덜 깎는다
            const int32 cost = bBounce ? 2 : 1;
            _sharpnessSaved += static_cast<float32>( cost ) * _effects._sharpness;
            const int32 saved = static_cast<int32>( _sharpnessSaved );
            _sharpnessSaved -= static_cast<float32>( saved );
            _sharpness = MathUtil::max( 0, _sharpness - MathUtil::max( 0, cost - saved ) );
        }

        strikeMonster( damage, move._poise, zone, weapon._kind, move._bHeavy || aimed.has_value(), aimed );
        if ( weapon.isRanged() )
            chargeElement();
        const bool bMountable = bJump && _stage == BeastHuntPhase::Hunt && _mood == BeastHuntMonsterState::Fight && _quarry.isPoiseBroken() == false;
        if ( bMountable == false )
            return;
        _mountValue += move._mount;
        if ( _mountValue < findMonster()->_mountNeed )
            return;
        _mood          = BeastHuntMonsterState::Mounted;
        _mountProgress = 0;
        _mountValue    = 0.0f;
        _action        = BeastHuntAction::None;
        _actionTimer.clear();
        _windup.clear();
        _moodTimer.start( findMonster()->_shakeInterval );
    }

    void BeastHuntEncounter::strikeMonster( float32 damage, float32 poise, HitZone zone, StrikeKind kind, bool bHeavy, optional<int32> aimedPart )
    {
        using Internal = BeastHuntEncounterInternal;

        if ( _quarry.isAlive() == false )
            return;
        _bAlerted                      = true;
        const BeastHuntMonsterDef& def = *findMonster();
        if ( _mood == BeastHuntMonsterState::Sleep )
        {
            damage *= def._wakeDamageScale;
            _mood = BeastHuntMonsterState::Fight;
        }
        StrikeAttack attack;
        attack._damage      = damage;
        attack._poiseDamage = poise;
        attack._zone        = zone;
        attack._kind        = kind;
        attack._bBack       = zone == HitZone::Back ? SW_TRUE : SW_FALSE;
        attack._bHeavy      = bHeavy ? SW_TRUE : SW_FALSE;
        attack._aimedPart   = aimedPart;

        const StrikeResult       result  = _strike.plan( def._strike, _quarry, attack );
        const HealthDamageResult applied = _quarry.applyDamage( result._damage, result._poiseDamage );
        const StrikePartEvent    event   = _strike.record( def._strike, result, attack, applied._healthDamage );
        _woundBursts += result._bWoundBurst == SW_TRUE ? 1 : 0;
        if ( result._bWoundBurst == SW_TRUE && aimedPart.has_value() )
        {
            const hashed_string& woundTable = def._strike._listPart[static_cast<size_t>( *aimedPart )]._woundTable;
            if ( woundTable.empty() == false )
                rollHaul( woundTable );
        }
        if ( event._bSevered == SW_TRUE )
        {
            _tailPosition = Internal::clampToArena( _quarryPosition - _quarryFacing * ( Internal::kQuarryRadius + Internal::kStandMargin ) );
            if ( result._partIndex.has_value() && def._strike._listPart[static_cast<size_t>( *result._partIndex )]._name == def._heavy._part )
            {
                _bHeavyDropped = true;
                _heavyPosition = _tailPosition;
            }
        }

        _rage.addDamageTaken( def._rage, static_cast<int32>( applied._healthDamage ) );
        if ( _rage.tryActivate( def._rage ) )
            ++_rageCount;
        if ( applied._bPoiseBroken == SW_TRUE )
        {
            ++_topples;
            _windup.clear();
        }
        if ( applied._bDied == SW_TRUE )
            finishSlain();
    }

    void BeastHuntEncounter::updateMounted( const BeastHuntCommand& command )
    {
        using Internal = BeastHuntEncounterInternal;

        const BeastHuntMonsterDef& def = *findMonster();
        if ( command._bAttack && _action == BeastHuntAction::None )
        {
            const BeastHuntMoveDef* const pMove = findMove( BeastHuntMoveKind::Combo );
            if ( pMove != nullptr )
            {
                _action       = BeastHuntAction::Swing;
                _swing        = BeastHuntMoveKind::Combo;
                _bSwingLanded = true;
                _actionTimer.start( pMove->_recovery );
                ++_mountProgress;
                strikeMonster( pMove->_damage * ( 1.0f + _effects._attack ), 0.0f, HitZone::High, findWeapon()->_kind, false, nullopt );
            }
        }
        if ( _stage != BeastHuntPhase::Hunt || _mountProgress < def._mountAttacks )
            return;
        // 다 때리면 경직 게이지를 통째로 깎아 눕힌다
        _mood = BeastHuntMonsterState::Fight;
        if ( _quarry.applyDamage( 0.0f, def._health._poiseMax )._bPoiseBroken == SW_TRUE )
            ++_topples;
        _hunterPosition = Internal::clampToArena( _quarryPosition + Internal::computeRight( _quarryFacing ) * ( Internal::kQuarryRadius + Internal::kStandMargin ) );
    }

    void BeastHuntEncounter::throwTranq()
    {
        const BeastHuntRules&      rules = _pCatalog->getRules();
        const BeastHuntMonsterDef& def   = *findMonster();
        if ( _tranqBombs <= 0 || float2::getDistance( _hunterPosition, _quarryPosition ) > rules._tranqRange )
            return;
        --_tranqBombs;
        if ( _mood != BeastHuntMonsterState::Trapped || _quarry.getHealthRatio() >= def._captureBelow )
            return;
        if ( ++_tranqHits < rules._tranqNeeded )
            return;
        for ( int32 roll = 0; roll < def._captureRolls; ++roll )
        {
            rollHaul( def._captureTable );
        }
        _stage = BeastHuntPhase::Captured;
    }

    void BeastHuntEncounter::carve()
    {
        using Internal = BeastHuntEncounterInternal;

        const BeastHuntMonsterDef& def   = *findMonster();
        const float32              range = _pCatalog->getRules()._carveRange;
        const bool                 bDead = _stage == BeastHuntPhase::Carve;
        // 꼬리를 갈무리할 수 있으면 그것이 먼저다. 갈무리만 하려는 사람이 떼어 낸 무기를 억지로 들지 않는다
        const bool bTailLeft = countSeveredParts() > 0 && float2::getDistance( _hunterPosition, _tailPosition ) <= range && _strike.findCarvePart( def._strike, false ).has_value();
        const bool bDropped  = bDead == false && bTailLeft == false && _bHeavyDropped;
        if ( bDropped && float2::getDistance( _hunterPosition, _heavyPosition ) <= range )
        {
            _bHeavyDropped = false;
            _heavyAmmo     = def._heavy._ammo;
            return;
        }
        const bool bTail = countSeveredParts() > 0 && float2::getDistance( _hunterPosition, _tailPosition ) <= range;
        const bool bBody = bDead && float2::getDistance( _hunterPosition, _quarryPosition ) <= range + Internal::kQuarryRadius;
        if ( bTail == false && bBody == false )
            return;
        const optional<int32> part = _strike.findCarvePart( def._strike, bBody );
        if ( part.has_value() )
        {
            rollHaul( def._strike._listPart[static_cast<size_t>( *part )]._carveTable );
            _strike.consumeCarve( *part );
            ++_carveCount;
        }
        else if ( bBody && _corpseCarves > 0 )
        {
            rollHaul( def._carveTable );
            --_corpseCarves;
            ++_carveCount;
        }
        const bool bStripped = _corpseCarves <= 0 && _strike.findCarvePart( def._strike, true ).has_value() == false;
        if ( bDead && bStripped )
            _stage = BeastHuntPhase::Slain;
    }

    void BeastHuntEncounter::updateAllies( GameSeconds frameTime )
    {
        using Internal = BeastHuntEncounterInternal;

        const BeastHuntRules& rules      = _pCatalog->getRules();
        const float2          right      = Internal::computeRight( _quarryFacing );
        const float2          arrStand[] = {
            _quarryPosition + right * Internal::kAllyStand,
            _quarryPosition - right * Internal::kAllyStand,
            _quarryPosition - _quarryFacing * Internal::kAllyStand,
        };
        for ( size_t index = 0; index < _listAlly.size(); ++index )
        {
            BeastHuntAlly& ally = _listAlly[index];
            ally._health.update( frameTime );
            if ( ally._health.isAlive() == false )
            {
                (void)ally._return.update( frameTime );
                if ( ally._return.isActive() == false )
                    ally._health.respawn();
                continue;
            }
            const float2 move   = ( arrStand[index % SW_COUNT_OF( arrStand )] - ally._position ).normalizedOr( float2::Zero, Internal::kArriveDistance );
            ally._position      = Internal::clampToArena( ally._position + move * ( rules._hunterSpeed * frameTime.count() ) );
            const bool bHold    = _mood == BeastHuntMonsterState::Sleep || _mood == BeastHuntMonsterState::TurfWar;
            const bool bInReach = float2::getDistance( ally._position, _quarryPosition ) <= Internal::kAllyStand + Internal::kQuarryRadius;
            if ( ally._attack.updateRepeat( frameTime, rules._allyInterval, bHold == false && bInReach ) == false )
                continue;
            strikeMonster( rules._allyDamage, 0.0f, findZone( ally._position ), StrikeKind::Blunt, false, nullopt );
            if ( _stage != BeastHuntPhase::Hunt )
                return;
        }
    }

    void BeastHuntEncounter::updateRival( GameSeconds frameTime )
    {
        const BeastHuntRivalDef& rival = findMonster()->_rival;
        if ( _bRivalDone )
            return;
        if ( _bRivalPresent == false )
        {
            (void)_rivalDelay.update( frameTime );
            if ( _rivalDelay.isActive() )
                return;
            _bRivalPresent = true;
            _rivalPosition = float2{ rival._startX, rival._startZ };
        }
        if ( _mood == BeastHuntMonsterState::TurfWar )
        {
            (void)_moodTimer.update( frameTime );
            if ( _moodTimer.isActive() )
                return;
            // 영역 다툼은 큰 상처를 남기지만 쓰러뜨리지는 않는다
            (void)_quarry.applyDamage( MathUtil::min( rival._damage, _quarry.getHealth() - 1.0f ) );
            ++_turfWars;
            _mood          = BeastHuntMonsterState::Fight;
            _bRivalPresent = false;
            _bRivalDone    = true;
            return;
        }
        const float2 toQuarry = _quarryPosition - _rivalPosition;
        if ( toQuarry.getLength() > rival._range )
        {
            _rivalPosition = _rivalPosition + toQuarry.normalized() * ( rival._speed * frameTime.count() );
            return;
        }
        if ( _mood == BeastHuntMonsterState::Fight || _mood == BeastHuntMonsterState::Flee )
        {
            _mood = BeastHuntMonsterState::TurfWar;
            _windup.clear();
            _moodTimer.start( rival._fightDuration );
        }
    }

    void BeastHuntEncounter::updateQuarry( GameSeconds frameTime )
    {
        using Internal = BeastHuntEncounterInternal;

        const BeastHuntRules&      rules = _pCatalog->getRules();
        const BeastHuntMonsterDef& def   = *findMonster();
        if ( _quarry.isAlive() == false )
            return;
        if ( _stun.isActive() )
        {
            (void)_stun.update( frameTime );
            return;
        }
        if ( _mood == BeastHuntMonsterState::Mounted )
        {
            // 흔들기 — 그 순간 버티기(회피) 중이 아니면 떨어진다
            (void)_moodTimer.update( frameTime );
            if ( _moodTimer.isActive() )
                return;
            if ( _action == BeastHuntAction::Dodge )
            {
                _moodTimer.start( def._shakeInterval );
                return;
            }
            _mood           = BeastHuntMonsterState::Fight;
            _hunterPosition = Internal::clampToArena( _quarryPosition + Internal::computeRight( _quarryFacing ) * ( Internal::kQuarryRadius + Internal::kStandMargin ) );
            hurtHunter( def._shakeDamage );
            return;
        }
        if ( _mood == BeastHuntMonsterState::Trapped )
        {
            (void)_moodTimer.update( frameTime );
            if ( _moodTimer.isActive() == false )
                _mood = BeastHuntMonsterState::Fight;
            return;
        }
        if ( _mood == BeastHuntMonsterState::TurfWar )
            return;
        const bool bCatchable = _bTrapPlaced && ( _mood == BeastHuntMonsterState::Fight || _mood == BeastHuntMonsterState::Flee );
        if ( bCatchable && float2::getDistance( _quarryPosition, _trapPosition ) <= rules._trapRadius + Internal::kQuarryRadius )
        {
            _mood        = BeastHuntMonsterState::Trapped;
            _bTrapPlaced = false;
            _tranqHits   = 0;
            ++_trapCatches;
            _windup.clear();
            _moodTimer.start( def._trapDuration.scaledBy( 1.0f + _effects._trapper ) );
            return;
        }
        const bool bWireArmed = _tripwireState == BeastHuntTripwireState::Armed && ( _mood == BeastHuntMonsterState::Fight || _mood == BeastHuntMonsterState::Flee );
        if ( bWireArmed && Internal::computeSegmentDistance( _quarryPosition, _wireStart, _wireEnd ) <= Internal::kQuarryRadius )
        {
            _tripwireState = BeastHuntTripwireState::None;
            ++_wireTriggers;
            _windup.clear();
            const BeastHuntElementDef* const pElement = findElement();
            if ( pElement != nullptr )
                triggerElement( *pElement );
            strikeMonster( rules._wireDamage, rules._wirePoise, findZone( _wireStart ), StrikeKind::Blunt, false, nullopt );
            return;
        }
        if ( _mood == BeastHuntMonsterState::Sleep )
        {
            (void)_quarry.heal( def._nestRegen * frameTime.count() );
            if ( _quarry.getHealthRatio() >= def._nestWakeRatio )
                _mood = BeastHuntMonsterState::Fight;
            return;
        }
        if ( _quarry.isPoiseBroken() )
            return;
        const bool bFirstFlight = _mood == BeastHuntMonsterState::Fight && _bFled == false;
        if ( bFirstFlight && _quarry.getHealthRatio() < def._fleeBelow )
        {
            _mood  = BeastHuntMonsterState::Flee;
            _bFled = true;
            ++_flees;
            _windup.clear();
        }
        if ( _bPacified )
            return;
        const float32 slow = _slow.isActive() ? 1.0f - _slowScale : 1.0f;
        const float32 step = def._speed * slow * frameTime.count();
        if ( _mood == BeastHuntMonsterState::Flee )
        {
            const float2 toNest = float2{ def._nestX, def._nestZ } - _quarryPosition;
            if ( toNest.getLength() <= Internal::kArriveDistance )
            {
                _mood = BeastHuntMonsterState::Sleep;
                ++_sleeps;
                return;
            }
            _quarryFacing   = toNest.normalized();
            _quarryPosition = _quarryPosition + _quarryFacing * MathUtil::min( step * Internal::kLimpScale, toNest.getLength() );
            return;
        }
        if ( updatePatrol( frameTime ) || def._listAttack.empty() )
            return;
        const BeastHuntAttackDef& attack = def._listAttack[static_cast<size_t>( _attackCursor ) % def._listAttack.size()];
        if ( _windup.isActive() )
        {
            // 예고 동안에는 돌지 않는다
            if ( _windup.update( GameSeconds{ frameTime.count() * slow } ) )
            {
                attackTargets();
                ++_attackCursor;
                _interval.start( attack._interval );
            }
            return;
        }

        float2     target   = _hunterPosition;
        const bool bVisible = _hunter.isAlive() && _bDiving == false;
        float32    distance = bVisible ? float2::getDistance( _hunterPosition, _quarryPosition ) : Internal::kNoTarget;
        for ( const BeastHuntAlly& ally : _listAlly )
        {
            const float32 allyDistance = float2::getDistance( ally._position, _quarryPosition );
            if ( ally._health.isAlive() && allyDistance < distance )
            {
                distance = allyDistance;
                target   = ally._position;
            }
        }
        const float2 wanted = ( target - _quarryPosition ).normalizedOr( _quarryFacing, MathUtil::kLooseEpsilon );
        const float2 turned = _quarryFacing + ( wanted - _quarryFacing ) * MathUtil::min( 1.0f, def._turnRate * frameTime.count() );
        _quarryFacing       = turned.normalizedOr( wanted, MathUtil::kLooseEpsilon );
        if ( distance > attack._reach )
            _quarryPosition = Internal::clampToArena( _quarryPosition + wanted * MathUtil::min( step, distance - attack._reach ) );
        (void)_interval.update( frameTime );
        if ( _interval.isActive() == false && distance <= attack._reach + Internal::kQuarryRadius )
            _windup.start( attack._windup );
    }

    void BeastHuntEncounter::attackTargets()
    {
        using Internal = BeastHuntEncounterInternal;

        const BeastHuntMonsterDef& def    = *findMonster();
        const BeastHuntAttackDef&  attack = def._listAttack[static_cast<size_t>( _attackCursor ) % def._listAttack.size()];
        AreaShape                  shape;
        shape._kind                             = AreaShapeKind::Sector;
        shape._radius                           = attack._reach + Internal::kQuarryRadius;
        shape._halfAngle                        = attack._halfAngle;
        const BeastHuntSeasonDef* const pSeason = findSeason();
        const float32                   damage  = attack._damage * _rage.getDamageScale( def._rage ) * ( pSeason != nullptr ? pSeason->_damageScale : 1.0f );
        for ( BeastHuntAlly& ally : _listAlly )
        {
            if ( ally._health.isAlive() == false || shape.containsAt( _quarryPosition, _quarryFacing, ally._position ) == false )
                continue;
            if ( ally._health.applyDamage( damage )._bDied == SW_TRUE )
                ally._return.start( _pCatalog->getRules()._allyReturn );
        }
        const bool bHidden = _glide.isActive() || _bDiving;
        if ( bHidden == false && shape.containsAt( _quarryPosition, _quarryFacing, _hunterPosition ) )
            hurtHunter( damage );
    }

    void BeastHuntEncounter::hurtHunter( float32 damage )
    {
        using Internal = BeastHuntEncounterInternal;

        const float32 guard = 1.0f - MathUtil::min( _effects._guard, Internal::kMaxGuard );
        if ( _hunter.applyDamage( damage * guard )._bDied != SW_TRUE )
            return;
        _action = BeastHuntAction::None;
        _actionTimer.clear();
        _combo = 0;
        if ( ++_faints > _pCatalog->getRules()._faints )
        {
            _stage = BeastHuntPhase::Failed;
            return;
        }
        // 캠프(시작점)에서 되살아난다
        _hunter.respawn();
        _hunter.setInvulnerable( Internal::kReviveGuard );
        _hunterPosition = float2{ 0.0f, 0.0f };
        _glide.clear();
        _bDiving = false;
    }

    void BeastHuntEncounter::rollHaul( const hashed_string& table )
    {
        ItemStackList drops;
        if ( _pLoot == nullptr || _pLoot->roll( table, _random, drops ) == false )
            return;
        for ( const ItemStack& stack : drops.getItems() )
        {
            for ( int32 count = 0; count < stack._count; ++count )
            {
                _listHaul.push_back( stack._itemID );
            }
        }
    }

    void BeastHuntEncounter::finishSlain()
    {
        _stage         = BeastHuntPhase::Carve;
        _mood          = BeastHuntMonsterState::Fight;
        _bRivalPresent = false;
        _bRivalDone    = true;
        _windup.clear();
        _corpseCarves = findMonster()->_carveCount + _effects._carve;
        _carveTimer.start( _pCatalog->getRules()._carveTime );
    }

    BeastHuntCommand BeastHuntEncounter::makeBotCommand() const
    {
        using Internal = BeastHuntEncounterInternal;

        BeastHuntCommand                 command;
        const BeastHuntMonsterDef* const pMonster = findMonster();
        const BeastHuntWeaponDef* const  pWeapon  = findWeapon();
        if ( pMonster == nullptr || pWeapon == nullptr ) // 카탈로그가 없거나 판이 열리지 않았다
            return command;
        const BeastHuntWeaponDef& weapon = *pWeapon;
        const float32             reach  = _heavyAmmo > 0 ? pMonster->_heavy._reach : weapon._reach;
        const float2              goal   = _quarryPosition - _quarryFacing * ( Internal::kQuarryRadius + Internal::kStandMargin );
        if ( _stage == BeastHuntPhase::Carve )
        {
            const bool bTail = _strike.findCarvePart( pMonster->_strike, false ).has_value();
            command._move    = ( ( bTail ? _tailPosition : goal ) - _hunterPosition ).normalizedOr( float2::Zero, Internal::kArriveDistance );
            command._bCarve  = true;
            return command;
        }
        const float32 distance = float2::getDistance( _hunterPosition, _quarryPosition );
        const bool    bInReach = distance <= reach + Internal::kQuarryRadius;
        if ( distance > reach )
            command._move = ( goal - _hunterPosition ).normalizedOr( float2::Zero, Internal::kArriveDistance );
        command._bPotion = _hunter.getHealthRatio() < Internal::kPotionRatio;
        if ( weapon.isRanged() && _ammo <= 0 )
            command._bReload = true;
        else if ( weapon.isRanged() == false && _sharpness <= 0 )
            command._bSharpen = true;
        else
            command._bAttack = bInReach;
        command._bFocus = _strike.findWoundedPart( findMonster()->_strike, findZone( _hunterPosition ) ).has_value();
        return command;
    }

    void BeastHuntEncounter::updateTools( GameSeconds frameTime, const BeastHuntCommand& command )
    {
        const BeastHuntRules& rules = _pCatalog->getRules();
        (void)_scan.update( frameTime );
        (void)_scanCooldown.update( frameTime );
        (void)_slow.update( frameTime );
        if ( command._bScan && _scanCooldown.isActive() == false )
        {
            _scan.start( rules._scanDuration );
            _scanCooldown.start( rules._scanCooldown );
            ++_scanCount;
        }
        // 속성 탄은 원거리 무기에만 있다
        if ( command._bElement && findWeapon()->isRanged() )
            _element = ( _element + 1 ) % ( static_cast<int32>( _listElementAmmo.size() ) + 1 );
    }

    void BeastHuntEncounter::evade()
    {
        const BeastHuntRules& rules = _pCatalog->getRules();
        if ( _bDiving )
        {
            _bDiving = false;
            return;
        }
        if ( _glide.isActive() )
            return;
        // 점프 공격을 내고 난 뒤의 회피는 방패를 펴 활공한다
        const bool bAirborne = _action == BeastHuntAction::Swing && _swing == BeastHuntMoveKind::Jump && _bSwingLanded;
        _combo               = 0;
        if ( bAirborne )
        {
            _action = BeastHuntAction::None;
            _actionTimer.clear();
            _glide.start( rules._glideDuration );
            ++_glideCount;
            return;
        }
        const BeastHuntWaterDef* const pWater = findWaterAt( _hunterPosition );
        const bool                     bDive  = pWater != nullptr && _mood != BeastHuntMonsterState::Mounted;
        if ( bDive )
        {
            _action = BeastHuntAction::None;
            _actionTimer.clear();
            _bDiving = true;
            _water   = pWater->_id;
            _breath.start( rules._diveDuration );
            ++_diveCount;
            return;
        }
        _action = BeastHuntAction::Dodge;
        _actionTimer.start( rules._dodgeDuration );
        if ( _mood != BeastHuntMonsterState::Mounted )
            _hunter.setInvulnerable( rules._dodgeDuration );
    }

    const BeastHuntWaterDef* BeastHuntEncounter::findWaterAt( const float2& point ) const
    {
        for ( const BeastHuntWaterDef& water : _pCatalog->getWaterPools() )
        {
            if ( float2::getDistance( point, float2{ water._x, water._z } ) <= water._radius )
                return &water;
        }
        return nullptr;
    }

    void BeastHuntEncounter::lootWater()
    {
        const BeastHuntWaterDef& water = *_pCatalog->findWater( _water );
        if ( water._table.empty() || VectorUtil::contains( _listLootedWater, _water ) )
            return;
        _listLootedWater.push_back( _water );
        rollHaul( water._table );
    }

    void BeastHuntEncounter::updateBurn( GameSeconds frameTime )
    {
        if ( _burn.isActive() == false )
            return;
        (void)_burn.update( frameTime );
        if ( _quarry.applyDamage( _burnDamage * frameTime.count() )._bDied == SW_TRUE )
            finishSlain();
    }

    void BeastHuntEncounter::placeWire()
    {
        if ( _wires <= 0 || _tripwireState == BeastHuntTripwireState::Armed )
            return;
        const bool bSpans = _tripwireState == BeastHuntTripwireState::Anchored && float2::getDistance( _hunterPosition, _wireStart ) <= _pCatalog->getRules()._wireLength;
        if ( bSpans == false )
        {
            _tripwireState = BeastHuntTripwireState::Anchored;
            _wireStart     = _hunterPosition;
            return;
        }
        _tripwireState = BeastHuntTripwireState::Armed;
        _wireEnd       = _hunterPosition;
        --_wires;
    }

    void BeastHuntEncounter::chargeElement()
    {
        const BeastHuntElementDef* const pElement = findElement();
        const bool                       bLoaded  = pElement != nullptr && getElementAmmo() > 0;
        if ( bLoaded == false || _quarry.isAlive() == false )
            return;
        const size_t index = static_cast<size_t>( _element - 1 );
        --_listElementAmmo[index];
        float32 scale = 1.0f;
        for ( const BeastHuntWeaknessDef& weakness : findMonster()->_listWeakness )
        {
            if ( weakness._element == pElement->_id )
                scale = weakness._scale;
        }
        _listGauge[index] += pElement->_gaugePerHit * scale;
        if ( _listGauge[index] >= getElementThreshold() )
            triggerElement( *pElement );
    }

    void BeastHuntEncounter::triggerElement( const BeastHuntElementDef& element )
    {
        const size_t index = static_cast<size_t>( _element - 1 );
        _listGauge[index]  = 0.0f;
        ++_listElementProcCount[index];
        ++_elementProcs;
        const bool     bWet     = findWaterAt( _quarryPosition ) != nullptr;
        const Duration duration = bWet ? element._duration.scaledBy( element._wetScale ) : element._duration;
        switch ( element._effect )
        {
            case BeastHuntElementEffect::Burn:
            {
                _burn.start( duration );
                _burnDamage = element._strength;
                break;
            }
            case BeastHuntElementEffect::Slow:
            {
                _slow.start( duration );
                _slowScale = MathUtil::saturate( element._strength );
                break;
            }
            case BeastHuntElementEffect::Stun:
            {
                _stun.start( duration );
                _windup.clear();
                break;
            }
        }
    }

    bool BeastHuntEncounter::updatePatrol( GameSeconds frameTime )
    {
        using Internal = BeastHuntEncounterInternal;

        if ( _bAlerted )
            return false;
        const BeastHuntMonsterDef& def   = *findMonster();
        bool                       bSeen = float2::getDistance( _hunterPosition, _quarryPosition ) <= def._sightRange;
        for ( const BeastHuntAlly& ally : _listAlly )
        {
            bSeen = bSeen || float2::getDistance( ally._position, _quarryPosition ) <= def._sightRange;
        }
        if ( bSeen || def._listWaypoint.empty() )
        {
            _bAlerted = true;
            return false;
        }
        const size_t                index    = static_cast<size_t>( _patrolCursor ) % def._listWaypoint.size();
        const BeastHuntWaypointDef& waypoint = def._listWaypoint[index];
        const float2                toPoint  = float2{ waypoint._x, waypoint._z } - _quarryPosition;
        if ( toPoint.getLength() <= Internal::kArriveDistance )
        {
            _patrolCursor = static_cast<int32>( ( index + 1 ) % def._listWaypoint.size() );
            return true;
        }
        _quarryFacing   = toPoint.normalized();
        _quarryPosition = _quarryPosition + _quarryFacing * MathUtil::min( def._speed * Internal::kPatrolScale * frameTime.count(), toPoint.getLength() );
        return true;
    }

    int32 BeastHuntEncounter::getElementAmmo() const
    {
        const size_t index = static_cast<size_t>( _element - 1 );
        return _element > 0 && index < _listElementAmmo.size() ? _listElementAmmo[index] : 0;
    }

    float32 BeastHuntEncounter::getElementGauge() const
    {
        return findElement() != nullptr ? _listGauge[static_cast<size_t>( _element - 1 )] : 0.0f;
    }

    float32 BeastHuntEncounter::getElementThreshold() const
    {
        const BeastHuntElementDef* const pElement = findElement();
        if ( pElement == nullptr )
            return 0.0f;
        const int32 procs = _listElementProcCount[static_cast<size_t>( _element - 1 )];
        return pElement->_threshold + pElement->_thresholdGrowth * static_cast<float32>( procs );
    }

    const BeastHuntElementDef* BeastHuntEncounter::findElement() const
    {
        const bool bChosen = _pCatalog != nullptr && 0 < _element;
        const bool bValid  = bChosen && _element <= static_cast<int32>( _pCatalog->getElements().size() );
        return bValid ? &_pCatalog->getElements()[static_cast<size_t>( _element - 1 )] : nullptr;
    }

    void BeastHuntEncounter::placeHunter( HitZone zone )
    {
        using Internal = BeastHuntEncounterInternal;

        const float2 direction = zone == HitZone::Back ? _quarryFacing * -1.0f : _quarryFacing;
        _hunterPosition        = Internal::clampToArena( _quarryPosition + direction * ( Internal::kQuarryRadius + Internal::kStandMargin ) );
    }

    void BeastHuntEncounter::placeQuarry( const float2& point )
    {
        _quarryPosition = BeastHuntEncounterInternal::clampToArena( point );
    }

    void BeastHuntEncounter::weaken( float32 ratio )
    {
        const float32 current = _quarry.getHealthRatio();
        if ( current <= ratio )
            return;
        // 숨통은 사냥꾼이 끊는다 — 여기서 죽이면 갈무리 단계로 넘어가지 않는다
        const float32 cut = _quarry.getHealth() * ( 1.0f - MathUtil::saturate( ratio ) / current );
        (void)_quarry.applyDamage( MathUtil::min( cut, _quarry.getHealth() - 1.0f ) );
    }

    HitZone BeastHuntEncounter::findZone( const float2& point ) const
    {
        return ( point - _quarryPosition ).dot( _quarryFacing ) > 0.0f ? HitZone::Front : HitZone::Back;
    }

    int32 BeastHuntEncounter::findSharpnessLevel() const
    {
        const BeastHuntWeaponDef* const pWeapon = findWeapon();
        if ( pWeapon == nullptr || pWeapon->_listSharpness.empty() )
            return 0;
        const int32 used  = BeastHuntEncounterInternal::computeSharpnessTotal( *pWeapon ) - _sharpness;
        const int32 count = static_cast<int32>( pWeapon->_listSharpness.size() );
        int32       edge  = 0;
        for ( int32 index = 0; index < count; ++index )
        {
            edge += pWeapon->_listSharpness[static_cast<size_t>( index )]._points;
            if ( used < edge )
                return index;
        }
        return count - 1;
    }

    int32 BeastHuntEncounter::countBrokenParts() const
    {
        int32 count = 0;
        for ( size_t index = 0; index < _strike.getPartCount(); ++index )
        {
            count += _strike.getPart( index )._bBroken == SW_TRUE ? 1 : 0;
        }
        return count;
    }

    int32 BeastHuntEncounter::countSeveredParts() const
    {
        int32 count = 0;
        for ( size_t index = 0; index < _strike.getPartCount(); ++index )
        {
            count += _strike.getPart( index )._bSevered == SW_TRUE ? 1 : 0;
        }
        return count;
    }

    int32 BeastHuntEncounter::countOpenWound() const
    {
        int32 count = 0;
        for ( size_t index = 0; index < _strike.getPartCount(); ++index )
        {
            const BodyPartState& part = _strike.getPart( index );
            count += part._bWounded == SW_TRUE && part._bSevered == SW_FALSE ? 1 : 0;
        }
        return count;
    }

    const BeastHuntSeasonDef* BeastHuntEncounter::findSeason() const
    {
        const bool bValid = _pCatalog != nullptr && 0 <= _season && _season < static_cast<int32>( _pCatalog->getSeasons().size() );
        return bValid ? &_pCatalog->getSeasons()[static_cast<size_t>( _season )] : nullptr;
    }

    const BeastHuntMonsterDef* BeastHuntEncounter::findMonster() const
    {
        return _pCatalog != nullptr ? _pCatalog->findMonster( _monster ) : nullptr;
    }

    const BeastHuntWeaponDef* BeastHuntEncounter::findWeapon() const
    {
        const bool bValid = _pCatalog != nullptr && 0 <= _weapon && _weapon < static_cast<int32>( _pCatalog->getWeapons().size() );
        return bValid ? &_pCatalog->getWeapons()[static_cast<size_t>( _weapon )] : nullptr;
    }
} // namespace sw
