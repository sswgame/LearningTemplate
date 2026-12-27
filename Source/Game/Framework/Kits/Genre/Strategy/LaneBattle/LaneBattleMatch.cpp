#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/KillStreak.h"
#include "Game/Framework/Runtime/Gameplay/Match/ReplayUtil.h"

namespace sw
{
    namespace
    {
        struct LaneBattleMatchInternal
        {
            static constexpr int32    kMonsterTeam       = 2;
            static constexpr int32    kLastSkillSlot     = 3; ///< R(궁극기)
            static constexpr int32    kArrRUnlockLevel[] = { 6, 11, 16 };
            static constexpr int32    kArrLearnOrder[]   = { 3, 0, 1, 2 }; ///< 봇은 궁극기부터 배운다
            static constexpr int32    kSellNumerator     = 7;              ///< 되팔면 값의 7 할
            static constexpr int32    kSellDenominator   = 10;
            static constexpr uint32   kVisionSteps       = 5;
            static constexpr float32  kBotThink          = 0.5f;
            static constexpr float32  kAssistWindow      = 10.0f;
            static constexpr float32  kAggroWindow       = 2.0f;
            static constexpr float32  kShopRadius        = 8.0f;
            static constexpr float32  kLeash             = 12.0f;
            static constexpr float32  kShareRadius       = 16.0f;
            static constexpr float32  kSpawnHealRate     = 0.15f; ///< 초마다 최대 체력의 비율
            static constexpr float32  kArriveDistance    = 0.01f;
            static constexpr float32  kAimMinLength      = MathUtil::kCoarseEpsilon;
            static constexpr float32  kAimReachMaps      = 4.0f;   ///< 겨눔 좌표가 닿을 수 있는 거리(판 크기의 배수)
            static constexpr float32  kClampInside       = 0.999f; ///< 당긴 지점이 반올림으로 사거리를 넘지 않게 두는 안쪽 비율
            static constexpr float32  kCampRespawn       = 30.0f;
            static constexpr float32  kBotLowHealth      = 0.3f;
            static constexpr float32  kBotDangerRange    = 10.0f;
            static constexpr float32  kBotEngageRange    = 12.0f;
            static constexpr float32  kWaypointReach     = 0.5f;
            static constexpr Duration kStepDuration      = Duration::fromSeconds( LaneBattleMatch::kStep );

            static int32 computeRankCap( int32 slot, int32 level )
            {
                if ( slot < kLastSkillSlot )
                    return MathUtil::min( LaneBattleMatch::kMaxSkill, ( level + 1 ) / 2 );
                int32 cap = 0;
                for ( const int32 unlock : kArrRUnlockLevel )
                {
                    cap += level >= unlock ? 1 : 0;
                }
                return cap;
            }

            static Duration updateCountdown( Duration remaining ) { return remaining > kStepDuration ? remaining - kStepDuration : Duration::zero(); }

            static bool isBodyCommand( LaneCommandKind kind )
            {
                switch ( kind )
                {
                    case LaneCommandKind::Move:
                    case LaneCommandKind::Attack:
                    case LaneCommandKind::Cast:
                    case LaneCommandKind::Recall:
                    case LaneCommandKind::Guard:
                    {
                        return true;
                    }
                    case LaneCommandKind::Draft:
                    case LaneCommandKind::DraftSwap:
                    case LaneCommandKind::LearnSkill:
                    case LaneCommandKind::Buy:
                    case LaneCommandKind::Sell:
                    case LaneCommandKind::SetBot:
                    {
                        return false;
                    }
                }
                return false;
            }

            static bool isBuilding( LaneUnitKind kind ) { return kind == LaneUnitKind::Turret || kind == LaneUnitKind::Nexus; }
        };
        using Internal = LaneBattleMatchInternal;
    } // namespace

    bool LaneBattleMatch::initialize( const LaneBattleCatalog& catalog, uint32 seed )
    {
        const LaneRulesDef& rules = catalog.getRules();
        DraftRules          draft;
        draft._teamCount    = kTeamCount;
        draft._seatsPerTeam = rules._teamSize;
        draft._turnDuration = Duration::fromSeconds( rules._draftTime );
        draft._bBlind       = rules._bBlind != 0;
        draft._swapDuration = Duration::fromSeconds( rules._swapTime );
        if ( draft._bBlind == false && draft.parseTurns( string_view( rules._draft.c_str(), rules._draft.size() ) ) == false )
            return false;
        vector<hashed_string> listPool;
        for ( const LaneChampionDef& champion : catalog.getChampions().getAll() )
        {
            listPool.push_back( champion._id );
        }
        DraftState opened;
        if ( opened.start( draft, listPool, seed ) == false )
            return false;
        // 레벨 L → L+1 은 `_experiencePerLevel` × L 이다(공식의 linear 항만)
        ExperienceCurveParams curve;
        curve._linear   = static_cast<float32>( rules._experiencePerLevel );
        curve._maxLevel = rules._maxLevel;
        ExperienceCurve experienceCurve;
        if ( experienceCurve.setFormula( curve ) == false )
            return false;

        *this            = LaneBattleMatch{};
        _experienceCurve = experienceCurve;
        _pCatalog        = &catalog;
        _draft           = opened;
        _seed            = seed;
        _random          = DeterministicRandom32( seed );
        for ( const LanePlacementDef& place : catalog.getPlacements() )
        {
            if ( place._kind != LanePlacementKind::LanePoint )
                continue;
            Lane* pLane = VectorUtil::findBy<&Lane::_id>( _listLane, place._lane );
            if ( pLane == nullptr )
            {
                _listLane.emplace_back();
                pLane      = &_listLane.back();
                pLane->_id = place._lane;
            }
            pLane->_listPoint.push_back( float2{ place._x, place._y } );
        }
        _listChampion.resize( MathUtil::multiplySize( rules._teamSize, kTeamCount ) );
        for ( int32 index = 0; index < static_cast<int32>( _listChampion.size() ); ++index )
        {
            _listChampion[static_cast<size_t>( index )]._team = index < rules._teamSize ? 0 : 1;
        }
        const int32 cells = static_cast<int32>( rules._mapSize / kCellSize ) + 1;
        _vision.reset( cells, cells );
        _vision.ensureTeamCount( kTeamCount );
        return true;
    }

    bool LaneBattleMatch::replay( const LaneBattleCatalog& catalog, uint32 seed, const vector<LaneCommand>& listCommand, uint32 stepCount )
    {
        return initialize( catalog, seed ) && ReplayUtil::run( *this, listCommand, stepCount );
    }

    void LaneBattleMatch::startBattle()
    {
        const LaneRulesDef& rules = _pCatalog->getRules();
        _phase                    = LanePhase::Battle;
        _waveTimer                = rules._firstWave;
        for ( int32 index = 0; index < static_cast<int32>( _listChampion.size() ); ++index )
        {
            LaneChampion& champion = _listChampion[static_cast<size_t>( index )];
            champion._pDef         = _pCatalog->getChampions().find( _draft.findPick( champion._team, champion._team, index % rules._teamSize ) );
            LaneUnit unit;
            unit._kind            = LaneUnitKind::Champion;
            unit._team            = champion._team;
            unit._champion        = index;
            unit._position        = findSpawn( champion._team );
            unit._maxHealth       = computeMaxHealth( champion );
            unit._health          = unit._maxHealth;
            champion._gold        = static_cast<float32>( rules._startGold );
            champion._unit        = addUnit( unit );
            champion._destination = unit._position;
        }
        const vector<LanePlacementDef>& listPlace = _pCatalog->getPlacements();
        _listCampTimer.assign( listPlace.size(), 0.0f );
        _listCampAlive.assign( listPlace.size(), SW_FALSE );
        for ( int32 place = 0; place < static_cast<int32>( listPlace.size() ); ++place )
        {
            const LanePlacementDef& def = listPlace[static_cast<size_t>( place )];
            if ( def._kind != LanePlacementKind::Turret && def._kind != LanePlacementKind::Nexus )
                continue;
            const bool          bTurret = def._kind == LanePlacementKind::Turret;
            const LaneUnitKind  kind    = bTurret ? LaneUnitKind::Turret : LaneUnitKind::Nexus;
            const hashed_string name( bTurret ? LaneBattleCatalog::kTurretUnit : LaneBattleCatalog::kNexusUnit );
            const int32         unit                      = spawnUnit( kind, name, def._team, float2{ def._x, def._y } );
            _listUnit[static_cast<size_t>( unit )]._place = place;
        }
        rebuildVision();
    }

    int32 LaneBattleMatch::addUnit( const LaneUnit& unit )
    {
        // 죽은 챔피언 아닌 칸을 다시 쓴다. 칸 번호를 쥔 대상은 죽을 때 `kill` 이 푼다.
        for ( int32 index = 0; index < static_cast<int32>( _listUnit.size() ); ++index )
        {
            const LaneUnit& slot      = _listUnit[static_cast<size_t>( index )];
            const bool      bReusable = slot._kind != LaneUnitKind::Champion && Internal::isBuilding( slot._kind ) == false;
            if ( slot.isAlive() == false && bReusable )
            {
                _listUnit[static_cast<size_t>( index )] = unit;
                return index;
            }
        }
        _listUnit.push_back( unit );
        return static_cast<int32>( _listUnit.size() ) - 1;
    }

    int32 LaneBattleMatch::spawnUnit( LaneUnitKind kind, const hashed_string& def, int32 team, const float2& position )
    {
        const LaneUnitDef* pDef = _pCatalog->getUnits().find( def );
        if ( pDef == nullptr )
            pDef = _pCatalog->getUnits().find( hashed_string( LaneBattleCatalog::kMinionUnit ) ); // 카탈로그 읽기가 필수 유닛을 확인했다
        LaneUnit unit;
        unit._kind      = kind;
        unit._team      = team;
        unit._position  = position;
        unit._home      = position;
        unit._maxHealth = pDef->_health;
        unit._health    = unit._maxHealth;
        unit._pDef      = pDef;
        return addUnit( unit );
    }

    float2 LaneBattleMatch::findSpawn( int32 team ) const
    {
        for ( const LanePlacementDef& place : _pCatalog->getPlacements() )
        {
            if ( place._kind == LanePlacementKind::Spawn && place._team == team )
                return float2{ place._x, place._y };
        }
        return float2{};
    }

    float32 LaneBattleMatch::computeAttack( const LaneUnit& unit ) const
    {
        if ( unit._kind != LaneUnitKind::Champion )
            return unit._pDef->_attack;
        const LaneChampion& champion = _listChampion[static_cast<size_t>( unit._champion )];
        float32             attack   = champion._pDef->_attack + champion._pDef->_growthAttack * static_cast<float32>( champion._progress.getLevel() - 1 );
        for ( const ItemStack& item : champion._items.getItems() )
        {
            const LaneItemDef* pItem = _pCatalog->getItems().find( item._itemID );
            if ( pItem != nullptr )
                attack += pItem->_attack * static_cast<float32>( item._count );
        }
        return attack;
    }

    float32 LaneBattleMatch::computeMaxHealth( const LaneChampion& champion ) const
    {
        float32 health = champion._pDef->_health + champion._pDef->_growthHealth * static_cast<float32>( champion._progress.getLevel() - 1 );
        for ( const ItemStack& item : champion._items.getItems() )
        {
            const LaneItemDef* pItem = _pCatalog->getItems().find( item._itemID );
            if ( pItem != nullptr )
                health += pItem->_health * static_cast<float32>( item._count );
        }
        return health;
    }

    const LaneAbilityDef* LaneBattleMatch::findAbility( int32 champion, int32 slot ) const
    {
        if ( champion < 0 || champion >= static_cast<int32>( _listChampion.size() ) )
            return nullptr;
        if ( slot == kCastSpell )
            return _pCatalog->getAbilities().find( _pCatalog->getRules()._spell );
        if ( slot == kCastWard )
            return _pCatalog->getAbilities().find( _pCatalog->getRules()._trinket );
        const LaneChampionDef* pDef   = _listChampion[static_cast<size_t>( champion )]._pDef;
        const bool             bSkill = 0 <= slot && slot < LaneChampion::kSkillSlots;
        if ( pDef == nullptr || bSkill == false )
            return nullptr;
        const hashed_string* arrSkill[LaneChampion::kSkillSlots] = { &pDef->_q, &pDef->_w, &pDef->_e, &pDef->_r };
        return _pCatalog->getAbilities().find( *arrSkill[slot] );
    }

    LaneAreaFootprint LaneBattleMatch::makeFootprint( const LaneAbilityDef& ability, const float2& origin, const float2& point )
    {
        LaneAreaFootprint footprint;
        const bool        bAtPoint = ability._aim == LaneAimKind::Point;
        footprint._center          = bAtPoint ? point : origin;
        const float32 length       = float2::getDistance( origin, point );
        if ( length > Internal::kAimMinLength && bAtPoint == false )
            footprint._forward = float2{ ( point._x - origin._x ) / length, ( point._y - origin._y ) / length };
        footprint._shape._kind   = ability._shape;
        footprint._shape._radius = ability._shape == AreaShapeKind::Line ? ability._range : ability._radius;
        footprint._shape._width  = ability._width;
        return footprint;
    }

    float2 LaneBattleMatch::clampCastPoint( const LaneAbilityDef& ability, const float2& origin, const float2& point )
    {
        const float32 length = float2::getDistance( origin, point );
        if ( ability._aim != LaneAimKind::Point || length <= ability._range )
            return point;
        const float32 ratio = ability._range * Internal::kClampInside / length;
        return float2{ origin._x + ( point._x - origin._x ) * ratio, origin._y + ( point._y - origin._y ) * ratio };
    }

    int32 LaneBattleMatch::computePrice( int32 champion, const hashed_string& item ) const
    {
        const LaneItemDef* pItem     = _pCatalog->getItems().find( item );
        const bool         bChampion = 0 <= champion && champion < static_cast<int32>( _listChampion.size() );
        if ( pItem == nullptr || bChampion == false )
            return kNoLaneIndex;
        ItemStackList left  = _listChampion[static_cast<size_t>( champion )]._items;
        int32         price = pItem->_cost;
        for ( const hashed_string& part : { pItem->_from, pItem->_from2 } )
        {
            const LaneItemDef* pPart = part.empty() ? nullptr : _pCatalog->getItems().find( part );
            if ( pPart != nullptr && left.removeItem( part, 1 ) )
                price -= pPart->_cost;
        }
        return MathUtil::max( 0, price );
    }

    bool LaneBattleMatch::submit( const LaneCommand& command )
    {
        if ( apply( command ) == false )
            return false;
        ReplayUtil::record( _listLog, command, _stepCount );
        return true;
    }

    bool LaneBattleMatch::apply( const LaneCommand& command )
    {
        const bool bChampion = 0 <= command._champion && command._champion < static_cast<int32>( _listChampion.size() );
        if ( bChampion == false || _phase == LanePhase::Ended )
            return false;
        LaneChampion& champion = _listChampion[static_cast<size_t>( command._champion )];
        if ( command._kind == LaneCommandKind::SetBot )
        {
            champion._bBot = command._value != 0;
            return true;
        }
        if ( _phase == LanePhase::Draft )
        {
            const int32 seat = command._champion % _pCatalog->getRules()._teamSize;
            // 자리 바꾸기는 자기 자리에서만 시작한다(남의 두 자리를 바꿀 수 없다).
            if ( command._kind == LaneCommandKind::DraftSwap )
                return command._slot == seat && _draft.swapSeats( champion._team, command._slot, command._value );
            // 차례는 팀 안 한 자리의 것이다. 블라인드(차례 없음)는 누구나 고른다.
            const bool bMySeat  = _draft.findTurn() == nullptr || _draft.findTurnSeat() == seat;
            const bool bAllowed = command._kind == LaneCommandKind::Draft && bMySeat;
            return bAllowed && _draft.submit( champion._team, command._id ) == DraftResult::Ok;
        }

        LaneUnit&  unit     = _listUnit[static_cast<size_t>( champion._unit )];
        const bool bAlive   = unit.isAlive();
        const bool bStunned = champion._stun > 0.0f;
        if ( bStunned && Internal::isBodyCommand( command._kind ) )
            return false; // 패리당해 굳은 동안에는 몸을 쓰는 명령을 받지 않는다
        const bool bAtShop = bAlive == false || float2::getDistance( unit._position, findSpawn( champion._team ) ) <= Internal::kShopRadius;
        const bool bUnitID = 0 <= command._value && command._value < static_cast<int32>( _listUnit.size() );
        switch ( command._kind )
        {
            case LaneCommandKind::Move:
            {
                if ( bAlive == false )
                    return false;
                const float32 mapSize = _pCatalog->getRules()._mapSize; // 판 밖 목적지는 가장자리까지다
                champion._destination = float2{ MathUtil::clamp( command._point._x, 0.0f, mapSize ), MathUtil::clamp( command._point._y, 0.0f, mapSize ) };
                champion._bMoving     = true;
                champion._recall      = 0.0f;
                unit._target          = kNoLaneIndex;
                return true;
            }
            case LaneCommandKind::Attack:
            {
                if ( bAlive == false || bUnitID == false )
                    return false;
                if ( canDamage( champion._team, command._value ) == false || isVisible( champion._team, command._value ) == false )
                    return false;
                unit._target      = command._value;
                champion._bMoving = false;
                champion._recall  = 0.0f;
                return true;
            }
            case LaneCommandKind::Cast:
            {
                return bAlive && applyCast( champion, command );
            }
            case LaneCommandKind::LearnSkill:
            {
                const bool bSkill = 0 <= command._slot && command._slot < LaneChampion::kSkillSlots;
                if ( bSkill == false )
                    return false;
                int32 spent = 0;
                for ( const int32 rank : champion._rank )
                {
                    spent += rank;
                }
                const int32 level = champion._progress.getLevel();
                if ( spent >= level || champion._rank[command._slot] >= Internal::computeRankCap( command._slot, level ) )
                    return false;
                ++champion._rank[command._slot];
                return true;
            }
            case LaneCommandKind::Buy:
            {
                const int32 price = computePrice( command._champion, command._id );
                if ( bAtShop == false || price == kNoLaneIndex )
                    return false;
                if ( champion._gold < static_cast<float32>( price ) )
                    return false;
                const LaneItemDef* pItem = _pCatalog->getItems().find( command._id );
                ItemStackList      next  = champion._items;
                for ( const hashed_string& part : { pItem->_from, pItem->_from2 } )
                {
                    if ( part.empty() == false )
                        (void)next.removeItem( part, 1 ); // 없는 재료는 값에 이미 들어 있다
                }
                if ( next.getTotalCount() >= kMaxItems || next.addItem( command._id, 1 ) == false )
                    return false;
                champion._items = std::move( next );
                champion._gold -= static_cast<float32>( price );
                break;
            }
            case LaneCommandKind::Sell:
            {
                const LaneItemDef* pItem = _pCatalog->getItems().find( command._id );
                if ( bAtShop == false || pItem == nullptr )
                    return false;
                if ( champion._items.removeItem( command._id, 1 ) == false )
                    return false;
                const int32 refund = pItem->_cost * Internal::kSellNumerator / Internal::kSellDenominator; // 온 금화로 돌려준다
                champion._gold += static_cast<float32>( refund );
                break;
            }
            case LaneCommandKind::Recall:
            {
                if ( bAlive == false )
                    return false;
                champion._recall  = _pCatalog->getRules()._recallTime;
                champion._bMoving = false;
                unit._target      = kNoLaneIndex;
                return true;
            }
            case LaneCommandKind::Guard:
            {
                const LaneRulesDef& rules    = _pCatalog->getRules();
                const bool          bNoGuard = bAlive == false || rules._guardTime <= Duration::zero();
                if ( bNoGuard || champion._guardCooldown > Duration::zero() )
                    return false;
                // shortcut: 서버가 명령을 받은 걸음에 누른 것으로 본다(지연 보정 없음), 핑이 큰 판에서 패리가 어려우면 되감기 판정을 더한다.
                champion._defense.setStance( DefenseStance::Standing );
                champion._defense.pressGuard( _pCatalog->getDefenseRules() );
                champion._guard         = rules._guardTime.toSecondsFloat32();
                champion._guardCooldown = rules._guardCooldown;
                champion._bMoving       = false;
                champion._recall        = 0.0f;
                unit._target            = kNoLaneIndex;
                return true;
            }
            default:
            {
                return false;
            }
        }
        const float32 maxHealth = computeMaxHealth( champion );
        unit._health            = bAlive ? MathUtil::min( maxHealth, unit._health + MathUtil::max( 0.0f, maxHealth - unit._maxHealth ) ) : unit._health;
        unit._maxHealth         = maxHealth;
        return true;
    }

    bool LaneBattleMatch::applyCast( LaneChampion& champion, const LaneCommand& command )
    {
        const int32           slot     = command._slot;
        const LaneAbilityDef* pAbility = findAbility( command._champion, slot );
        const bool            bSlot    = 0 <= slot && slot <= kCastWard;
        if ( pAbility == nullptr || bSlot == false )
            return false;
        const bool bSkill  = slot < LaneChampion::kSkillSlots;
        const bool bNoRank = bSkill && champion._rank[slot] == 0;
        if ( champion._cooldown[slot] > Duration::zero() || bNoRank )
            return false;
        const float32 amount = pAbility->_amount + pAbility->_amountPerRank * static_cast<float32>( bSkill ? champion._rank[slot] - 1 : 0 );
        const int32   self   = champion._unit;
        const float2  origin = _listUnit[static_cast<size_t>( self )]._position;
        const float32 length = float2::getDistance( origin, command._point );

        if ( pAbility->_aim == LaneAimKind::Unit )
        {
            const int32 target  = command._value;
            const bool  bUnitID = 0 <= target && target < static_cast<int32>( _listUnit.size() );
            if ( bUnitID == false || canDamage( champion._team, target ) == false )
                return false;
            const float32 distance = float2::getDistance( origin, _listUnit[static_cast<size_t>( target )]._position );
            if ( isVisible( champion._team, target ) == false || distance > pAbility->_range )
                return false;
            damage( target, amount, self );
        }
        else
        {
            // 지점 겨눔은 사거리 밖이면 거절한다. 방향 겨눔은 방향만 쓴다.
            if ( pAbility->_aim == LaneAimKind::Point && length > pAbility->_range )
                return false;
            if ( pAbility->_aim == LaneAimKind::Direction && length <= Internal::kAimMinLength )
                return false;
            // 겨눔은 화면에서 판 밖을 가리킬 수 있지만 판의 몇 배를 넘는 좌표는 거절한다 — 거리가 무한대가 되면 방향이 0 이 되어 모두가 맞는다.
            const float32 mapSize = _pCatalog->getRules()._mapSize;
            const float32 reach   = mapSize * Internal::kAimReachMaps;
            if ( MathUtil::abs( command._point._x ) > reach || MathUtil::abs( command._point._y ) > reach )
                return false;
            const float2 landing{ MathUtil::clamp( command._point._x, 0.0f, mapSize ), MathUtil::clamp( command._point._y, 0.0f, mapSize ) }; // 서는 자리는 판 안이다
            if ( pAbility->_effect == LaneAbilityEffect::Blink )
            {
                _listUnit[static_cast<size_t>( self )]._position = landing;
                champion._destination                            = landing;
                champion._bMoving                                = false;
            }
            else if ( pAbility->_effect == LaneAbilityEffect::Heal )
            {
                LaneUnit& unit = _listUnit[static_cast<size_t>( self )];
                unit._health   = MathUtil::min( unit._maxHealth, unit._health + amount );
            }
            else if ( pAbility->_effect == LaneAbilityEffect::Ward )
            {
                const int32 ward                                 = spawnUnit( LaneUnitKind::Ward, hashed_string( LaneBattleCatalog::kWardUnit ), champion._team, landing );
                _listUnit[static_cast<size_t>( ward )]._lifetime = _pCatalog->getRules()._wardTime;
            }
            else
            {
                // 범위 판정은 바닥 범위 표시와 같은 모양(`makeFootprint`, 앞 +Z)이다.
                const LaneAreaFootprint footprint = makeFootprint( *pAbility, origin, command._point );
                const int32             count     = static_cast<int32>( _listUnit.size() );
                for ( int32 target = 0; target < count; ++target )
                {
                    if ( canDamage( champion._team, target ) == false )
                        continue;
                    const float2& position = _listUnit[static_cast<size_t>( target )]._position;
                    if ( footprint._shape.containsAt( footprint._center, footprint._forward, position ) )
                        damage( target, amount, self );
                }
            }
        }
        champion._cooldown[slot] = pAbility->_cooldown;
        champion._recall         = 0.0f;
        return true;
    }

    bool LaneBattleMatch::canDamage( int32 attackerTeam, int32 target ) const
    {
        const LaneUnit& unit = _listUnit[static_cast<size_t>( target )];
        if ( unit.isAlive() == false || unit._team == attackerTeam )
            return false;
        if ( unit._kind != LaneUnitKind::Nexus )
            return unit._kind != LaneUnitKind::Ward;
        // 본진은 자기 팀 포탑이 모두 무너져야 맞는다.
        for ( const LaneUnit& other : _listUnit )
        {
            const bool bGuard = other._kind == LaneUnitKind::Turret && other._team == unit._team;
            if ( bGuard && other.isAlive() )
                return false;
        }
        return true;
    }

    void LaneBattleMatch::damage( int32 target, float32 amount, int32 attacker )
    {
        LaneUnit& unit = _listUnit[static_cast<size_t>( target )];
        if ( unit.isAlive() == false || amount <= 0.0f )
            return;
        if ( unit._kind == LaneUnitKind::Champion )
        {
            amount = resolveGuard( _listChampion[static_cast<size_t>( unit._champion )], attacker, amount );
            if ( amount <= 0.0f )
                return;
        }
        const bool      bDepleted = DepletionUtil::take( unit._health, amount )._bDepleted == SW_TRUE;
        const LaneUnit& source    = _listUnit[static_cast<size_t>( attacker )];
        if ( unit._kind == LaneUnitKind::Champion )
        {
            LaneChampion& victim = _listChampion[static_cast<size_t>( unit._champion )];
            victim._recall       = 0.0f;
            if ( source._kind == LaneUnitKind::Champion )
            {
                victim._lastDamaged[source._champion]                         = getTime();
                _listChampion[static_cast<size_t>( source._champion )]._aggro = getTime();
            }
        }
        else if ( unit._kind == LaneUnitKind::Monster )
        {
            unit._target = attacker;
        }
        if ( bDepleted )
            kill( target, attacker );
    }

    float32 LaneBattleMatch::resolveGuard( LaneChampion& victim, int32 attacker, float32 amount )
    {
        if ( victim._guard <= 0.0f )
            return amount;
        DefenseAttack attack;
        attack._damage             = amount;
        const DefenseResult result = victim._defense.resolve( _pCatalog->getDefenseRules(), attack, nullptr );
        if ( result._kind != DefenseKind::Parried )
            return amount * result._damageScale; // 맞음이면 1, 가드면 칩 피해 비율
        ++victim._parryCount;
        // 패리당한 쪽은 굳는다(LoL 피오라의 응수). 챔피언은 명령을 못 내고, 그 밖의 유닛은 다음 공격이 늦어진다.
        LaneUnit&      source  = _listUnit[static_cast<size_t>( attacker )];
        const Duration stagger = _pCatalog->getDefenseRules()._parryStagger;
        source._attackCooldown = stagger > source._attackCooldown ? stagger : source._attackCooldown;
        if ( source._kind == LaneUnitKind::Champion )
        {
            LaneChampion& other = _listChampion[static_cast<size_t>( source._champion )];
            other._stun         = stagger.toSecondsFloat32();
            other._bMoving      = false;
        }
        return 0.0f;
    }

    void LaneBattleMatch::addExperience( LaneChampion& champion, int32 amount )
    {
        if ( champion._progress.addXP( _experienceCurve, amount ) == 0 )
            return;
        LaneUnit&     unit      = _listUnit[static_cast<size_t>( champion._unit )];
        const float32 maxHealth = computeMaxHealth( champion );
        if ( unit.isAlive() )
            unit._health += maxHealth - unit._maxHealth;
        unit._maxHealth = maxHealth;
    }

    void LaneBattleMatch::kill( int32 target, int32 attacker )
    {
        const LaneRulesDef& rules   = _pCatalog->getRules();
        LaneUnit&           unit    = _listUnit[static_cast<size_t>( target )];
        const LaneUnit      source  = _listUnit[static_cast<size_t>( attacker )];
        LaneChampion*       pKiller = source._kind == LaneUnitKind::Champion ? &_listChampion[static_cast<size_t>( source._champion )] : nullptr;
        unit._health                = 0.0f;
        unit._target                = kNoLaneIndex;
        for ( LaneUnit& other : _listUnit )
        {
            if ( other._target == target )
                other._target = kNoLaneIndex;
        }
        if ( unit._kind == LaneUnitKind::Champion )
        {
            LaneChampion& victim = _listChampion[static_cast<size_t>( unit._champion )];
            ++victim._deaths;
            victim._respawn         = rules._respawnBase + rules._respawnPerLevel * static_cast<float32>( victim._progress.getLevel() );
            victim._recall          = 0.0f;
            victim._bMoving         = false;
            victim._guard           = 0.0f;
            victim._stun            = 0.0f;
            victim._defense         = DefenseState{};
            const int32 endedStreak = KillStreak::endStreak( victim._streak );
            if ( pKiller != nullptr )
            {
                const int32 bounty      = KillStreak::computeBounty( endedStreak, rules._bountyGold, rules._bountyCap );
                int32       killsBefore = 0;
                for ( const LaneChampion& other : _listChampion )
                {
                    killsBefore += other._kills;
                }
                const int32 firstBonus = killsBefore == 0 ? rules._firstKillGold : 0;
                ++pKiller->_kills;
                (void)KillStreak::addKill( pKiller->_streak );
                pKiller->_gold += static_cast<float32>( rules._killGold + bounty + firstBonus );
                addExperience( *pKiller, rules._killExperience );
            }
            for ( int32 index = 0; index < static_cast<int32>( _listChampion.size() ); ++index )
            {
                LaneChampion& helper       = _listChampion[static_cast<size_t>( index )];
                const bool    bAlly        = &helper != pKiller && helper._team != victim._team;
                const bool    bHit         = victim._lastDamaged[index] > 0.0f;
                const bool    bRecent      = getTime() - victim._lastDamaged[index] <= Internal::kAssistWindow;
                victim._lastDamaged[index] = 0.0f;
                if ( bAlly == false || bHit == false )
                    continue;
                if ( bRecent )
                {
                    ++helper._assists;
                    helper._gold += static_cast<float32>( rules._assistGold );
                    addExperience( helper, rules._killExperience / 2 );
                }
            }
            return;
        }
        const LaneUnitDef& def = *unit._pDef;
        if ( pKiller != nullptr )
        {
            ++pKiller->_lastHits;
            pKiller->_gold += static_cast<float32>( def._gold );
        }
        for ( LaneChampion& champion : _listChampion )
        {
            if ( champion._team == unit._team )
                continue;
            const LaneUnit& body = _listUnit[static_cast<size_t>( champion._unit )];
            if ( body.isAlive() && float2::getDistance( body._position, unit._position ) <= Internal::kShareRadius )
                addExperience( champion, def._experience );
            if ( unit._kind == LaneUnitKind::Turret )
                champion._gold += static_cast<float32>( rules._turretGold );
        }
        if ( unit._kind == LaneUnitKind::Monster && unit._place != kNoLaneIndex )
        {
            _listCampTimer[static_cast<size_t>( unit._place )] = Internal::kCampRespawn;
            _listCampAlive[static_cast<size_t>( unit._place )] = SW_FALSE;
        }
        if ( unit._kind == LaneUnitKind::Nexus )
        {
            _winner = unit._team == 0 ? 1 : 0;
            _phase  = LanePhase::Ended;
        }
    }

    int2 LaneBattleMatch::computeCell( const float2& position ) const
    {
        return int2{ static_cast<int32>( position._x / kCellSize ), static_cast<int32>( position._y / kCellSize ) };
    }

    int32 LaneBattleMatch::findBrush( const float2& position ) const
    {
        const vector<LanePlacementDef>& listPlace = _pCatalog->getPlacements();
        for ( int32 place = 0; place < static_cast<int32>( listPlace.size() ); ++place )
        {
            const LanePlacementDef& def = listPlace[static_cast<size_t>( place )];
            if ( def._kind == LanePlacementKind::Brush && float2::getDistance( position, float2{ def._x, def._y } ) <= def._radius )
                return place;
        }
        return kNoLaneIndex;
    }

    void LaneBattleMatch::rebuildVision()
    {
        _vision.beginRepaint();
        for ( const LaneUnit& unit : _listUnit )
        {
            if ( unit.isAlive() == false || unit._team >= Internal::kMonsterTeam )
                continue;
            const float32 sight = unit._kind == LaneUnitKind::Champion ? _listChampion[static_cast<size_t>( unit._champion )]._pDef->_sight : unit._pDef->_sight;
            _vision.reveal( unit._team, computeCell( unit._position ), sight / kCellSize );
        }
    }

    bool LaneBattleMatch::isVisible( int32 team, int32 unit ) const
    {
        const bool bUnitID = 0 <= unit && unit < static_cast<int32>( _listUnit.size() );
        if ( bUnitID == false )
            return false;
        const LaneUnit& target = _listUnit[static_cast<size_t>( unit )];
        if ( target._team == team || Internal::isBuilding( target._kind ) )
            return true;
        if ( _vision.get( team, computeCell( target._position ) ) != FogVisibility::Visible )
            return false;
        const int32 brush = findBrush( target._position );
        if ( brush == kNoLaneIndex )
            return true;
        // 수풀 안은 같은 수풀에 든 아군이 있어야 보인다.
        for ( const LaneUnit& other : _listUnit )
        {
            const bool bAlly = other.isAlive() && other._team == team;
            if ( bAlly && findBrush( other._position ) == brush )
                return true;
        }
        return false;
    }

    int32 LaneBattleMatch::findNearestEnemy( int32 unit, float32 range, bool bNeedSight ) const
    {
        const LaneUnit& self = _listUnit[static_cast<size_t>( unit )];
        int32           best = kNoLaneIndex;
        float32         bestDistance{ range };
        for ( int32 index = 0; index < static_cast<int32>( _listUnit.size() ); ++index )
        {
            const LaneUnit& other = _listUnit[static_cast<size_t>( index )];
            if ( other._team == Internal::kMonsterTeam || canDamage( self._team, index ) == false )
                continue;
            const float32 distance = float2::getDistance( self._position, other._position );
            if ( distance > bestDistance )
                continue;
            if ( bNeedSight && isVisible( self._team, index ) == false )
                continue; // 수풀 검사는 아군을 훑어 비싸다 — 거리 안의 후보만 본다
            best         = index;
            bestDistance = distance;
        }
        return best;
    }

    void LaneBattleMatch::moveToward( LaneUnit& unit, const float2& goal, float32 speed )
    {
        unit._position = float2::moveToward( unit._position, goal, speed * kStep );
    }

    void LaneBattleMatch::attackOrChase( int32 attacker, int32 target, bool bChase )
    {
        LaneUnit&     unit      = _listUnit[static_cast<size_t>( attacker )];
        const bool    bChampion = unit._kind == LaneUnitKind::Champion;
        const float32 range     = bChampion ? _listChampion[static_cast<size_t>( unit._champion )]._pDef->_range : unit._pDef->_range;
        const float2  goal      = _listUnit[static_cast<size_t>( target )]._position;
        if ( float2::getDistance( unit._position, goal ) > range )
        {
            if ( bChase )
            {
                const float32 speed = bChampion ? _listChampion[static_cast<size_t>( unit._champion )]._pDef->_speed : unit._pDef->_speed;
                moveToward( unit, goal, speed );
            }
            return;
        }
        if ( unit._attackCooldown > Duration::zero() )
            return;
        const float32 interval = bChampion ? _listChampion[static_cast<size_t>( unit._champion )]._pDef->_attackTime : unit._pDef->_attackTime;
        unit._attackCooldown   = Duration::fromSeconds( interval );
        damage( target, computeAttack( unit ), attacker );
    }

    void LaneBattleMatch::stepChampion( int32 index )
    {
        LaneChampion& champion = _listChampion[static_cast<size_t>( index )];
        LaneUnit&     unit     = _listUnit[static_cast<size_t>( champion._unit )];
        champion._gold += _pCatalog->getRules()._goldPerSecond * kStep;
        for ( Duration& cooldown : champion._cooldown )
        {
            cooldown = Internal::updateCountdown( cooldown );
        }
        champion._guardCooldown = Internal::updateCountdown( champion._guardCooldown );
        if ( unit.isAlive() == false )
        {
            champion._respawn -= kStep;
            if ( champion._respawn <= 0.0f )
            {
                unit._position        = findSpawn( champion._team );
                unit._health          = unit._maxHealth;
                champion._destination = unit._position;
            }
            return;
        }
        champion._defense.update( _pCatalog->getDefenseRules(), GameSeconds{ kStep } );
        if ( champion._stun > 0.0f )
        {
            champion._stun -= kStep;
            return;
        }
        if ( champion._guard > 0.0f )
        {
            champion._guard -= kStep;
            if ( champion._guard <= 0.0f )
                champion._defense.setStance( DefenseStance::None );
            return; // 가드 중에는 걷지도 치지도 않는다
        }
        if ( champion._bBot && ( _stepCount + static_cast<uint32>( index ) ) % static_cast<uint32>( Internal::kBotThink / kStep ) == 0 )
            stepBot( index );
        if ( champion._recall > 0.0f )
        {
            champion._recall -= kStep;
            if ( champion._recall <= 0.0f )
            {
                unit._position        = findSpawn( champion._team );
                champion._destination = unit._position;
                champion._recall      = 0.0f;
            }
            return;
        }
        // 부활 자리에서는 체력이 찬다.
        if ( float2::getDistance( unit._position, findSpawn( champion._team ) ) <= Internal::kShopRadius )
            unit._health = MathUtil::min( unit._maxHealth, unit._health + unit._maxHealth * Internal::kSpawnHealRate * kStep );
        if ( champion._bMoving )
        {
            moveToward( unit, champion._destination, champion._pDef->_speed );
            champion._bMoving = float2::getDistance( unit._position, champion._destination ) > Internal::kArriveDistance;
            return;
        }
        if ( unit._target != kNoLaneIndex && isVisible( champion._team, unit._target ) == false )
            unit._target = kNoLaneIndex; // 안개 · 수풀로 놓친 적은 쫓지 않는다. 다시 보이면 새로 명령한다
        if ( unit._target == kNoLaneIndex )
        {
            const int32 near = findNearestEnemy( champion._unit, champion._pDef->_range, true );
            if ( near != kNoLaneIndex )
                attackOrChase( champion._unit, near, false );
            return;
        }
        attackOrChase( champion._unit, unit._target, true );
    }

    void LaneBattleMatch::stepBot( int32 index )
    {
        LaneChampion&  champion = _listChampion[static_cast<size_t>( index )];
        const LaneUnit unit     = _listUnit[static_cast<size_t>( champion._unit )];
        // 봇의 명령은 판 안에서 나므로 기록하지 않는다(다시 흘리면 같은 명령이 난다).
        const auto command = [this, index]( LaneCommandKind kind, int32 slot, int32 value, const float2& point, const hashed_string& id )
        {
            LaneCommand order;
            order._kind     = kind;
            order._champion = index;
            order._slot     = slot;
            order._value    = value;
            order._point    = point;
            order._id       = id;
            return apply( order );
        };
        for ( const int32 slot : Internal::kArrLearnOrder )
        {
            (void)command( LaneCommandKind::LearnSkill, slot, 0, float2{}, hashed_string{} );
        }
        const float2 home = findSpawn( champion._team );
        if ( float2::getDistance( unit._position, home ) <= Internal::kShopRadius )
        {
            for ( const LaneItemDef& item : _pCatalog->getItems().getAll() )
            {
                if ( champion._items.hasItem( item._id ) == false && command( LaneCommandKind::Buy, 0, 0, float2{}, item._id ) )
                    break;
            }
        }
        if ( unit._health < unit._maxHealth * Internal::kBotLowHealth )
        {
            if ( champion._recall <= 0.0f )
            {
                if ( findNearestEnemy( champion._unit, Internal::kBotDangerRange, true ) == kNoLaneIndex )
                    (void)command( LaneCommandKind::Recall, 0, 0, float2{}, hashed_string{} );
                else
                    (void)command( LaneCommandKind::Move, 0, 0, home, hashed_string{} );
            }
            return;
        }
        if ( champion._recall > 0.0f )
            return;
        // 나를 노리는 적 챔피언의 다음 공격이 곧이면 가드한다(사람과 같은 입구).
        for ( const LaneChampion& other : _listChampion )
        {
            const LaneUnit& body   = _listUnit[static_cast<size_t>( other._unit )];
            const bool      bEnemy = other._team != champion._team && body.isAlive();
            if ( bEnemy == false || body._target != champion._unit )
                continue;
            const bool bSoon  = body._attackCooldown <= Duration::fromSeconds( Internal::kBotThink );
            const bool bReach = float2::getDistance( body._position, unit._position ) <= other._pDef->_range;
            const bool bDue   = bSoon && bReach;
            if ( bDue && command( LaneCommandKind::Guard, 0, 0, float2{}, hashed_string{} ) )
                return;
        }
        const int32 enemy = findNearestEnemy( champion._unit, Internal::kBotEngageRange, true );
        if ( enemy != kNoLaneIndex )
        {
            const float2 target = _listUnit[static_cast<size_t>( enemy )]._position;
            if ( _listUnit[static_cast<size_t>( enemy )]._kind == LaneUnitKind::Champion )
            {
                for ( int32 slot = 0; slot <= kCastSpell; ++slot )
                {
                    const LaneAbilityDef* pAbility = findAbility( index, slot );
                    if ( pAbility != nullptr && pAbility->_effect == LaneAbilityEffect::Damage )
                        (void)command( LaneCommandKind::Cast, slot, enemy, target, hashed_string{} );
                }
            }
            (void)command( LaneCommandKind::Attack, 0, enemy, float2{}, hashed_string{} );
            return;
        }
        // 적이 없으면 상대 본진 쪽 건물로 간다.
        for ( int32 other = 0; other < static_cast<int32>( _listUnit.size() ); ++other )
        {
            const LaneUnit& goal = _listUnit[static_cast<size_t>( other )];
            if ( Internal::isBuilding( goal._kind ) && canDamage( champion._team, other ) )
            {
                (void)command( LaneCommandKind::Move, 0, 0, goal._position, hashed_string{} );
                return;
            }
        }
    }

    void LaneBattleMatch::stepUnit( int32 index )
    {
        LaneUnit& unit = _listUnit[static_cast<size_t>( index )];
        if ( unit._kind == LaneUnitKind::Ward )
        {
            unit._lifetime -= kStep;
            if ( unit._lifetime <= 0.0f )
                unit._health = 0.0f;
            return;
        }
        if ( unit._kind == LaneUnitKind::Nexus )
            return;
        const LaneUnitDef& def = *unit._pDef;
        if ( unit._kind == LaneUnitKind::Monster )
        {
            // 자리에서 너무 멀어지면 돌아가며 체력을 채운다.
            const bool bNearHome = float2::getDistance( unit._position, unit._home ) <= Internal::kLeash;
            if ( unit._target != kNoLaneIndex && bNearHome )
            {
                attackOrChase( index, unit._target, true );
                return;
            }
            unit._target = kNoLaneIndex;
            unit._health = unit._maxHealth;
            moveToward( unit, unit._home, def._speed );
            return;
        }
        if ( unit._kind == LaneUnitKind::Turret )
        {
            // 포탑 어그로: 사거리 안에서 아군 챔피언을 방금 친 적 챔피언 > 지금 대상 > 가장 가까운 미니언 > 챔피언.
            for ( const LaneChampion& champion : _listChampion )
            {
                const LaneUnit& body     = _listUnit[static_cast<size_t>( champion._unit )];
                const bool      bEnemy   = champion._team != unit._team && body.isAlive();
                const bool      bRecent  = getTime() - champion._aggro <= Internal::kAggroWindow;
                const bool      bInRange = float2::getDistance( body._position, unit._position ) <= def._range;
                if ( bEnemy == false || bRecent == false )
                    continue;
                if ( bInRange )
                    unit._target = champion._unit;
            }
            if ( unit._target != kNoLaneIndex && float2::getDistance( _listUnit[static_cast<size_t>( unit._target )]._position, unit._position ) > def._range )
                unit._target = kNoLaneIndex;
            if ( unit._target == kNoLaneIndex )
            {
                float32 best = def._range;
                for ( int32 other = 0; other < static_cast<int32>( _listUnit.size() ); ++other )
                {
                    const LaneUnit& minion = _listUnit[static_cast<size_t>( other )];
                    if ( minion._kind != LaneUnitKind::Minion || canDamage( unit._team, other ) == false )
                        continue;
                    const float32 distance = float2::getDistance( minion._position, unit._position );
                    if ( distance <= best )
                    {
                        best         = distance;
                        unit._target = other;
                    }
                }
            }
            if ( unit._target == kNoLaneIndex )
                unit._target = findNearestEnemy( index, def._range, false );
            if ( unit._target != kNoLaneIndex )
                attackOrChase( index, unit._target, false );
            return;
        }
        // 미니언: 가까운 적을 치고, 없으면 공격로의 다음 점으로 간다.
        const int32 enemy = findNearestEnemy( index, def._sight, false );
        if ( enemy != kNoLaneIndex )
        {
            attackOrChase( index, enemy, true );
            return;
        }
        const vector<float2>& listPoint = _listLane[static_cast<size_t>( unit._lane )]._listPoint;
        const int32           count     = static_cast<int32>( listPoint.size() );
        if ( unit._pathIndex >= count )
            return;
        const float2 goal = listPoint[static_cast<size_t>( unit._team == 0 ? unit._pathIndex : count - 1 - unit._pathIndex )];
        moveToward( unit, goal, def._speed );
        if ( float2::getDistance( unit._position, goal ) < Internal::kWaypointReach )
            ++unit._pathIndex;
    }

    void LaneBattleMatch::stepWaves()
    {
        const LaneRulesDef&             rules     = _pCatalog->getRules();
        const vector<LanePlacementDef>& listPlace = _pCatalog->getPlacements();
        for ( int32 place = 0; place < static_cast<int32>( listPlace.size() ); ++place )
        {
            const LanePlacementDef& camp = listPlace[static_cast<size_t>( place )];
            if ( camp._kind != LanePlacementKind::Camp )
                continue;
            uint8&   bAlive = _listCampAlive[static_cast<size_t>( place )];
            float32& timer  = _listCampTimer[static_cast<size_t>( place )];
            timer -= kStep;
            if ( bAlive == SW_TRUE || timer > 0.0f )
                continue;
            bAlive                                           = SW_TRUE;
            const int32 spawned                              = spawnUnit( LaneUnitKind::Monster, camp._unit, Internal::kMonsterTeam, float2{ camp._x, camp._y } );
            _listUnit[static_cast<size_t>( spawned )]._place = place;
        }

        if ( _bWaveHeld == false )
            _waveTimer -= kStep;
        if ( _waveTimer > 0.0f )
            return;
        _waveTimer += rules._waveTime;
        for ( int32 lane = 0; lane < static_cast<int32>( _listLane.size() ); ++lane )
        {
            for ( int32 team = 0; team < kTeamCount; ++team )
            {
                const float2 start = findSpawn( team );
                for ( int32 member = 0; member < rules._waveSize; ++member )
                {
                    const float2 position{ start._x + static_cast<float32>( member ), start._y };
                    const int32  spawned                            = spawnUnit( LaneUnitKind::Minion, hashed_string( LaneBattleCatalog::kMinionUnit ), team, position );
                    _listUnit[static_cast<size_t>( spawned )]._lane = lane;
                }
            }
        }
    }

    void LaneBattleMatch::stepDraft()
    {
        // 봇 차례는 1 초 기다린 뒤 고른다. 블라인드는 봇이 매초 한 자리씩 채운다.
        if ( _stepCount % static_cast<uint32>( 1.0f / kStep ) == 0 && _draft.isPicked() == false )
        {
            const DraftTurn* pTurn    = _draft.findTurn();
            const int32      turnSeat = _draft.findTurnSeat();
            const int32      teamSize = _pCatalog->getRules()._teamSize;
            for ( int32 index = 0; index < static_cast<int32>( _listChampion.size() ); ++index )
            {
                const LaneChampion& champion   = _listChampion[static_cast<size_t>( index )];
                const bool          bOtherSeat = pTurn != nullptr && ( champion._team != pTurn->_team || index % teamSize != turnSeat );
                if ( champion._bBot == false || bOtherSeat )
                    continue;
                const vector<LaneChampionDef>& listDef = _pCatalog->getChampions().getAll();
                const int32                    count   = static_cast<int32>( listDef.size() );
                const int32                    first   = _random.nextInt( 0, count - 1 );
                for ( int32 offset = 0; offset < count; ++offset )
                {
                    if ( _draft.submit( champion._team, listDef[static_cast<size_t>( ( first + offset ) % count )]._id ) == DraftResult::Ok )
                        break;
                }
                if ( pTurn != nullptr )
                    break;
            }
        }
        _draft.update( kStep );
        if ( _draft.isFinished() )
            startBattle();
    }

    void LaneBattleMatch::step()
    {
        if ( _pCatalog == nullptr || _phase == LanePhase::Ended )
            return;
        ++_stepCount;
        if ( _phase == LanePhase::Draft )
        {
            stepDraft();
            return;
        }
        stepWaves();
        for ( int32 index = 0; index < static_cast<int32>( _listChampion.size() ); ++index )
        {
            stepChampion( index );
        }
        for ( int32 index = 0; index < static_cast<int32>( _listUnit.size() ) && _phase == LanePhase::Battle; ++index )
        {
            LaneUnit& unit       = _listUnit[static_cast<size_t>( index )];
            unit._attackCooldown = Internal::updateCountdown( unit._attackCooldown );
            if ( unit.isAlive() && unit._kind != LaneUnitKind::Champion )
                stepUnit( index );
        }
        if ( _stepCount % Internal::kVisionSteps == 0 )
            rebuildVision();
    }

    bool LaneBattleMatch::holdBots()
    {
        if ( _phase != LanePhase::Battle )
            return false;
        for ( LaneChampion& champion : _listChampion )
        {
            champion._bBot                                           = false;
            champion._bMoving                                        = false;
            champion._recall                                         = 0.0f;
            _listUnit[static_cast<size_t>( champion._unit )]._target = kNoLaneIndex;
        }
        _bWaveHeld = true;
        return true;
    }

    bool LaneBattleMatch::spawnWave()
    {
        if ( _phase != LanePhase::Battle )
            return false;
        _waveTimer = 0.0f;
        return true;
    }

    bool LaneBattleMatch::placeUnit( int32 unit, const float2& position )
    {
        const float32 mapSize = _phase == LanePhase::Battle ? _pCatalog->getRules()._mapSize : 0.0f;
        const bool    bInside = 0.0f <= position._x && position._x < mapSize && 0.0f <= position._y && position._y < mapSize;
        if ( bInside == false || isUnitID( unit ) == false )
            return false;
        LaneUnit& body = _listUnit[static_cast<size_t>( unit )];
        if ( body.isAlive() == false || Internal::isBuilding( body._kind ) )
            return false;
        body._position = position;
        body._target   = kNoLaneIndex;
        if ( body._kind == LaneUnitKind::Champion )
        {
            LaneChampion& champion = _listChampion[static_cast<size_t>( body._champion )];
            champion._destination  = position;
            champion._bMoving      = false;
            champion._recall       = 0.0f;
        }
        rebuildVision();
        return true;
    }

    bool LaneBattleMatch::applyDamage( int32 target, float32 amount, int32 attacker )
    {
        const bool bUnits = isUnitID( target ) && isUnitID( attacker );
        if ( _phase != LanePhase::Battle || bUnits == false )
            return false;
        if ( amount <= 0.0f || canDamage( _listUnit[static_cast<size_t>( attacker )]._team, target ) == false )
            return false;
        damage( target, amount, attacker );
        return true;
    }

    bool LaneBattleMatch::setGold( int32 champion, int32 gold )
    {
        const bool bChampion = 0 <= champion && champion < static_cast<int32>( _listChampion.size() );
        if ( bChampion == false || gold < 0 )
            return false;
        _listChampion[static_cast<size_t>( champion )]._gold = static_cast<float32>( gold );
        return true;
    }

    uint64 LaneBattleMatch::computeStateHash() const
    {
        Hasher hasher;
        hasher.add( _stepCount ).add( _winner );
        for ( const LaneUnit& unit : _listUnit )
        {
            hasher.add( unit._position._x ).add( unit._position._y ).add( unit._health );
        }
        for ( const LaneChampion& champion : _listChampion )
        {
            hasher.add( champion._gold ).add( champion._progress.getLevel() ).add( champion._kills ).add( champion._deaths );
            hasher.add( champion._parryCount ).add( champion._stun );
        }
        return hasher.finish();
    }
} // namespace sw
