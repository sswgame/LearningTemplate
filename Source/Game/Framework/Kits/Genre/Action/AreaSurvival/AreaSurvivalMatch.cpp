#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/ReplayUtil.h"

namespace sw
{
    namespace
    {
        struct AreaSurvivalMatchInternal
        {
            static constexpr uint32   kThinkSteps     = 5;
            static constexpr float32  kBotSight       = 10.0f;
            static constexpr float32  kBotLowHealth   = 0.5f;
            static constexpr float32  kAreaFill       = 0.7f; ///< 상자를 놓는 반지름 비율
            static constexpr Duration kStepDuration   = Duration::fromSeconds( AreaSurvivalMatch::kStep );
            static constexpr Duration kGatherInterval = Duration::fromSeconds( 3 );

            static Duration updateCountdown( Duration remaining ) { return remaining > kStepDuration ? remaining - kStepDuration : Duration::zero(); }

            static float2 computeCenter( const SurvivalAreaDef& area ) { return float2{ area._x, area._y }; }

            /** @brief 지역 · 야생 @p ownerID 가 적은 전리품 표 @p table 이 있으면 true 입니다. 없으면 오류를 남깁니다. */
            static bool validateLootTable( const LootCatalog& loot, const hashed_string& ownerID, const hashed_string& table )
            {
                if ( loot.find( table ) != nullptr )
                    return true;
                SW_LOG_ERROR_ID( "AreaSurvival.UnknownLoot", "[AreaSurvival] '%#' 이 적은 전리품 표 '%#' 이 없습니다", ownerID.c_str(), table.c_str() );
                return false;
            }
        };
        using Internal = AreaSurvivalMatchInternal;
    } // namespace

    bool AreaSurvivalMatch::initialize( const AreaSurvivalCatalog& catalog, const RecipeCatalog& recipes, const LootCatalog& loot, uint32 seed )
    {
        for ( const SurvivalAreaDef& area : catalog.getAreas().getAll() )
        {
            if ( Internal::validateLootTable( loot, area._id, area._lootTable ) == false )
                return false;
        }
        for ( const SurvivalWildlifeDef& wild : catalog.getWildlife().getAll() )
        {
            if ( Internal::validateLootTable( loot, wild._id, wild._lootTable ) == false )
                return false;
        }
        for ( const RecipeDef& recipe : recipes.getAll() )
        {
            if ( recipe._listTagInput.empty() )
                continue;
            // 판의 가방은 수만 담아 태그 · 품질을 모른다. 넘기면 그 재료 없이 만들어진다
            SW_LOG_ERROR_ID( "AreaSurvival.TagInputUnsupported", "[AreaSurvival] 레시피 '%#' 은 태그 재료를 쓸 수 없습니다", recipe._id.c_str() );
            return false;
        }

        *this     = AreaSurvivalMatch{};
        _pCatalog = &catalog;
        _pRecipes = &recipes;
        _pLoot    = &loot;
        _seed     = seed;
        _random   = DeterministicRandom32( seed );

        const SurvivalRulesDef&        rules    = catalog.getRules();
        const vector<SurvivalAreaDef>& listArea = catalog.getAreas().getAll();
        _listTeamRank.assign( static_cast<size_t>( rules._teamCount ), 0 );
        for ( int32 index = 0; index < rules._teamCount * rules._teamSize; ++index )
        {
            Survivor survivor;
            survivor._team               = index / rules._teamSize;
            const SurvivalAreaDef& start = listArea[static_cast<size_t>( survivor._team ) % listArea.size()];
            survivor._position           = float2{ start._x + static_cast<float32>( index % rules._teamSize ), start._y };
            survivor._destination        = survivor._position;
            survivor._maxHealth          = rules._health;
            survivor._health             = rules._health;
            survivor._restrictedLeft     = rules._restrictedGrace;
            _listSurvivor.push_back( survivor );
        }
        for ( int32 area = 0; area < static_cast<int32>( listArea.size() ); ++area )
        {
            const SurvivalAreaDef& def    = listArea[static_cast<size_t>( area )];
            const float32          spread = def._radius * Internal::kAreaFill;
            for ( int32 count = 0; count < def._chestCount; ++count )
            {
                SurvivalChest chest;
                chest._area        = area;
                chest._position._x = def._x + _random.nextRange( -spread, spread );
                chest._position._y = def._y + _random.nextRange( -spread, spread );
                _listChest.push_back( chest );
            }
        }
        for ( const SurvivalWildlifeDef& def : catalog.getWildlife().getAll() )
        {
            SurvivalWildlife wild;
            wild._pDef        = &def;
            wild._position    = Internal::computeCenter( *catalog.getAreas().find( def._area ) );
            wild._health      = def._appear > Duration::zero() ? 0.0f : def._health;
            wild._respawnLeft = def._appear;
            _listWild.push_back( wild );
        }
        return true;
    }

    bool AreaSurvivalMatch::replay( const AreaSurvivalCatalog& catalog, const RecipeCatalog& recipes, const LootCatalog& loot, uint32 seed, const vector<SurvivalCommand>& listCommand,
                                    uint32 stepCount )
    {
        return initialize( catalog, recipes, loot, seed ) && ReplayUtil::run( *this, listCommand, stepCount );
    }

    bool AreaSurvivalMatch::submit( const SurvivalCommand& command )
    {
        if ( apply( command ) == false )
            return false;
        ReplayUtil::record( _listLog, command, _stepCount );
        return true;
    }

    Survivor* AreaSurvivalMatch::findLiving( int32 survivor )
    {
        Survivor* pSurvivor = _bEnded ? nullptr : VectorUtil::findAt( _listSurvivor, survivor );
        return pSurvivor != nullptr && pSurvivor->isAlive() ? pSurvivor : nullptr;
    }

    bool AreaSurvivalMatch::giveItem( int32 survivor, const hashed_string& itemID, int32 count )
    {
        Survivor* pSurvivor = findLiving( survivor );
        return pSurvivor != nullptr && pSurvivor->_bag.addItem( itemID, count );
    }

    bool AreaSurvivalMatch::placeSurvivor( int32 survivor, const float2& position )
    {
        Survivor* pSurvivor = findLiving( survivor );
        if ( pSurvivor == nullptr )
            return false;
        pSurvivor->_position    = position;
        pSurvivor->_destination = position;
        pSurvivor->_bMoving     = false;
        pSurvivor->_target      = kNoSurvivalIndex;
        pSurvivor->_wildTarget  = kNoSurvivalIndex;
        return true;
    }

    bool AreaSurvivalMatch::hurtSurvivor( int32 survivor, float32 damage )
    {
        if ( findLiving( survivor ) == nullptr || damage <= 0.0f )
            return false;
        hitSurvivor( survivor, damage );
        return true;
    }

    bool AreaSurvivalMatch::apply( const SurvivalCommand& command )
    {
        const bool bSurvivor = 0 <= command._survivor && command._survivor < static_cast<int32>( _listSurvivor.size() );
        if ( bSurvivor == false || _bEnded )
            return false;
        Survivor& survivor = _listSurvivor[static_cast<size_t>( command._survivor )];
        if ( command._kind == SurvivalCommandKind::SetBot )
        {
            survivor._bBot = command._value != 0;
            return true;
        }
        if ( survivor.isAlive() == false )
            return false;

        switch ( command._kind )
        {
            case SurvivalCommandKind::Move:
            {
                survivor._destination = command._point;
                survivor._bMoving     = true;
                survivor._target      = kNoSurvivalIndex;
                survivor._wildTarget  = kNoSurvivalIndex;
                return true;
            }
            case SurvivalCommandKind::Attack:
            {
                const bool bTarget = 0 <= command._value && command._value < static_cast<int32>( _listSurvivor.size() );
                if ( bTarget == false )
                    return false;
                const Survivor& target = _listSurvivor[static_cast<size_t>( command._value )];
                if ( target.isAlive() == false || target._team == survivor._team )
                    return false;
                survivor._target     = command._value;
                survivor._wildTarget = kNoSurvivalIndex;
                survivor._bMoving    = false;
                return true;
            }
            case SurvivalCommandKind::Hunt:
            {
                const bool bWild = 0 <= command._value && command._value < static_cast<int32>( _listWild.size() );
                if ( bWild == false || _listWild[static_cast<size_t>( command._value )].isAlive() == false )
                    return false;
                survivor._wildTarget = command._value;
                survivor._target     = kNoSurvivalIndex;
                survivor._bMoving    = false;
                return true;
            }
            case SurvivalCommandKind::Open:
            {
                const bool bChest = 0 <= command._value && command._value < static_cast<int32>( _listChest.size() );
                if ( bChest == false )
                    return false;
                SurvivalChest& chest = _listChest[static_cast<size_t>( command._value )];
                if ( chest._bOpened || float2::getDistance( survivor._position, chest._position ) > kReach )
                    return false;
                chest._bOpened = true;
                (void)_pLoot->roll( _pCatalog->getAreas().getAll()[static_cast<size_t>( chest._area )]._lootTable, _random, survivor._bag );
                return true;
            }
            case SurvivalCommandKind::Gather:
            {
                const int32 area = findArea( survivor._position );
                if ( area == kNoSurvivalIndex || survivor._gatherCooldown > Duration::zero() )
                    return false;
                survivor._gatherCooldown = Internal::kGatherInterval;
                return survivor._bag.addItem( _pCatalog->getAreas().getAll()[static_cast<size_t>( area )]._gatherItem, 1 );
            }
            case SurvivalCommandKind::Craft:
            {
                return tryCraft( survivor._bag, command._id );
            }
            case SurvivalCommandKind::Equip:
            {
                const SurvivalGearDef* pGear = _pCatalog->getGear().find( command._id );
                if ( pGear == nullptr || survivor._bag.hasItem( command._id ) == false )
                    return false;
                if ( pGear->_slot == SurvivalGearSlot::Weapon )
                {
                    survivor._weapon = command._id;
                    return true;
                }
                if ( pGear->_slot != SurvivalGearSlot::Armor || survivor._armor == command._id )
                    return false;
                const SurvivalGearDef* pOld = survivor._armor.empty() ? nullptr : _pCatalog->getGear().find( survivor._armor );
                const float32          gain = pGear->_health - ( pOld != nullptr ? pOld->_health : 0.0f );
                survivor._armor             = command._id;
                survivor._maxHealth += gain;
                survivor._health = MathUtil::min( survivor._maxHealth, survivor._health + MathUtil::max( 0.0f, gain ) );
                return true;
            }
            case SurvivalCommandKind::Use:
            {
                const SurvivalGearDef* pGear = _pCatalog->getGear().find( command._id );
                if ( pGear == nullptr || pGear->_slot != SurvivalGearSlot::Food )
                    return false;
                if ( survivor._bag.removeItem( command._id, 1 ) == false )
                    return false;
                survivor._health = MathUtil::min( survivor._maxHealth, survivor._health + pGear->_heal );
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    bool AreaSurvivalMatch::tryCraft( ItemStackList& inoutBag, const hashed_string& recipe ) const
    {
        const RecipeDef* pRecipe = _pRecipes->find( recipe );
        if ( pRecipe == nullptr )
            return false;
        ItemStackList bag = inoutBag;
        for ( const ItemStack& input : pRecipe->_inputs.getItems() )
        {
            if ( bag.removeItem( input._itemID, input._count ) == false )
                return false;
        }
        for ( const ItemStack& output : pRecipe->_outputs.getItems() )
        {
            if ( bag.addItem( output._itemID, output._count ) == false )
                return false;
        }
        inoutBag = std::move( bag );
        return true;
    }

    Duration AreaSurvivalMatch::computeTime() const
    {
        return Duration::fromSeconds( static_cast<float32>( _stepCount ) * kStep );
    }

    bool AreaSurvivalMatch::isAreaRestricted( int32 area ) const
    {
        const SurvivalRestrictionDef* pRestriction = _pCatalog->getRestrictions().find( _pCatalog->getAreas().getAll()[static_cast<size_t>( area )]._id );
        return pRestriction != nullptr && computeTime() >= pRestriction->_at;
    }

    int32 AreaSurvivalMatch::countRestricted() const
    {
        if ( _pCatalog == nullptr )
            return 0;
        int32 count = 0;
        for ( int32 area = 0; area < static_cast<int32>( _pCatalog->getAreas().getAll().size() ); ++area )
        {
            count += isAreaRestricted( area ) ? 1 : 0;
        }
        return count;
    }

    int32 AreaSurvivalMatch::findArea( const float2& position ) const
    {
        const vector<SurvivalAreaDef>& listArea = _pCatalog->getAreas().getAll();
        for ( int32 area = 0; area < static_cast<int32>( listArea.size() ); ++area )
        {
            const SurvivalAreaDef& def = listArea[static_cast<size_t>( area )];
            if ( float2::getDistance( position, Internal::computeCenter( def ) ) <= def._radius )
                return area;
        }
        return kNoSurvivalIndex;
    }

    bool AreaSurvivalMatch::isRestricted( const float2& position ) const
    {
        if ( countRestricted() == static_cast<int32>( _pCatalog->getAreas().getAll().size() ) )
            return true;
        const int32 area = findArea( position );
        return area != kNoSurvivalIndex && isAreaRestricted( area );
    }

    SurvivalWeaponKind AreaSurvivalMatch::findWeaponKind( const Survivor& survivor ) const
    {
        const SurvivalGearDef* pWeapon = survivor._weapon.empty() ? nullptr : _pCatalog->getGear().find( survivor._weapon );
        return pWeapon != nullptr ? pWeapon->_weapon : SurvivalWeaponKind::Fist;
    }

    float32 AreaSurvivalMatch::computeAttack( int32 survivor ) const
    {
        const Survivor&         self    = _listSurvivor[static_cast<size_t>( survivor )];
        const SurvivalRulesDef& rules   = _pCatalog->getRules();
        const SurvivalGearDef*  pWeapon = self._weapon.empty() ? nullptr : _pCatalog->getGear().find( self._weapon );
        const float32           base    = rules._attack + ( pWeapon != nullptr ? pWeapon->_attack : 0.0f );
        const int32             level   = self._experience[static_cast<int32>( findWeaponKind( self ) )] / rules._experiencePerLevel;
        return base * ( 1.0f + rules._masteryBonus * static_cast<float32>( level ) );
    }

    float32 AreaSurvivalMatch::computeRange( const Survivor& survivor ) const
    {
        const SurvivalGearDef* pWeapon = survivor._weapon.empty() ? nullptr : _pCatalog->getGear().find( survivor._weapon );
        const bool             bRanged = pWeapon != nullptr && pWeapon->_range > 0.0f;
        return bRanged ? pWeapon->_range : _pCatalog->getRules()._range;
    }

    int32 AreaSurvivalMatch::getTeamRank( int32 team ) const
    {
        const bool bTeam = 0 <= team && team < static_cast<int32>( _listTeamRank.size() );
        return bTeam ? _listTeamRank[static_cast<size_t>( team )] : 0;
    }

    int32 AreaSurvivalMatch::countLiving() const
    {
        int32 count = 0;
        for ( const Survivor& survivor : _listSurvivor )
        {
            count += survivor.isAlive() ? 1 : 0;
        }
        return count;
    }

    void AreaSurvivalMatch::eliminate( int32 survivor )
    {
        Survivor& self   = _listSurvivor[static_cast<size_t>( survivor )];
        self._health     = 0.0f;
        self._bMoving    = false;
        self._target     = kNoSurvivalIndex;
        self._wildTarget = kNoSurvivalIndex;
        for ( const Survivor& mate : _listSurvivor )
        {
            if ( mate._team == self._team && mate.isAlive() )
                return;
        }
        // 남은(순위 없는) 팀 수가 이번에 탈락한 팀의 순위다. 한 팀만 남으면 그 팀이 1 위다.
        int32 unranked = 0;
        for ( const int32 rank : _listTeamRank )
        {
            unranked += rank == 0 ? 1 : 0;
        }
        _listTeamRank[static_cast<size_t>( self._team )] = unranked;
        if ( unranked > 2 )
            return;
        for ( int32& rank : _listTeamRank )
        {
            if ( rank == 0 )
                rank = 1;
        }
        _bEnded = true;
    }

    void AreaSurvivalMatch::hitSurvivor( int32 target, float32 amount )
    {
        Survivor& self = _listSurvivor[static_cast<size_t>( target )];
        if ( self.isAlive() == false || amount <= 0.0f )
            return;
        if ( DepletionUtil::take( self._health, amount )._bDepleted == SW_TRUE )
            eliminate( target );
    }

    void AreaSurvivalMatch::hitWildlife( int32 attacker, int32 target )
    {
        Survivor&         self       = _listSurvivor[static_cast<size_t>( attacker )];
        SurvivalWildlife& wild       = _listWild[static_cast<size_t>( target )];
        int32&            experience = self._experience[static_cast<int32>( findWeaponKind( self ) )];
        wild._target                 = attacker;
        const bool bDepleted         = DepletionUtil::take( wild._health, computeAttack( attacker ) )._bDepleted == SW_TRUE;
        ++experience;
        if ( bDepleted == false )
            return;
        experience += wild._pDef->_experience;
        (void)_pLoot->roll( wild._pDef->_lootTable, _random, self._bag );
        wild._respawnLeft = wild._pDef->_respawn;
        wild._target      = kNoSurvivalIndex;
        self._wildTarget  = kNoSurvivalIndex;
    }

    void AreaSurvivalMatch::moveToward( float2& inoutPosition, const float2& goal ) const
    {
        inoutPosition = float2::moveToward( inoutPosition, goal, _pCatalog->getRules()._speed * kStep );
    }

    void AreaSurvivalMatch::stepSurvivor( int32 index )
    {
        Survivor& self = _listSurvivor[static_cast<size_t>( index )];
        if ( self.isAlive() == false )
            return;
        self._attackCooldown = Internal::updateCountdown( self._attackCooldown );
        self._gatherCooldown = Internal::updateCountdown( self._gatherCooldown );
        if ( isRestricted( self._position ) )
        {
            self._restrictedLeft = Internal::updateCountdown( self._restrictedLeft );
            if ( self._restrictedLeft <= Duration::zero() )
            {
                eliminate( index );
                return;
            }
        }
        if ( self._bBot && ( _stepCount + static_cast<uint32>( index ) ) % Internal::kThinkSteps == 0 )
            stepBot( index );

        if ( self._bMoving )
        {
            moveToward( self._position, self._destination );
            self._bMoving = float2::getDistance( self._position, self._destination ) > 0.0f;
            return;
        }
        const bool bHunting = self._wildTarget != kNoSurvivalIndex;
        if ( bHunting == false && self._target == kNoSurvivalIndex )
            return;
        const SurvivalWildlife* pWild  = bHunting ? &_listWild[static_cast<size_t>( self._wildTarget )] : nullptr;
        const Survivor*         pEnemy = bHunting ? nullptr : &_listSurvivor[static_cast<size_t>( self._target )];
        const bool              bAlive = bHunting ? pWild->isAlive() : pEnemy->isAlive();
        if ( bAlive == false )
        {
            self._wildTarget = kNoSurvivalIndex;
            self._target     = kNoSurvivalIndex;
            return;
        }
        const float2 goal = bHunting ? pWild->_position : pEnemy->_position;
        if ( float2::getDistance( self._position, goal ) > computeRange( self ) )
        {
            moveToward( self._position, goal );
            return;
        }
        if ( self._attackCooldown > Duration::zero() )
            return;
        self._attackCooldown = _pCatalog->getRules()._attackInterval;
        if ( bHunting )
        {
            hitWildlife( index, self._wildTarget );
            return;
        }
        ++self._experience[static_cast<int32>( findWeaponKind( self ) )];
        hitSurvivor( self._target, computeAttack( index ) );
    }

    void AreaSurvivalMatch::stepWild( int32 index )
    {
        SurvivalWildlife& wild = _listWild[static_cast<size_t>( index )];
        if ( wild.isAlive() == false )
        {
            wild._respawnLeft = Internal::updateCountdown( wild._respawnLeft );
            if ( wild._respawnLeft <= Duration::zero() )
                wild._health = wild._pDef->_health;
            return;
        }
        wild._attackCooldown = Internal::updateCountdown( wild._attackCooldown );
        if ( wild._target == kNoSurvivalIndex )
            return;
        const Survivor& target   = _listSurvivor[static_cast<size_t>( wild._target )];
        const bool      bInRange = float2::getDistance( target._position, wild._position ) <= wild._pDef->_range;
        if ( target.isAlive() == false || bInRange == false )
        {
            // 물러나면 쫓지 않고 체력을 되찾는다.
            wild._target = kNoSurvivalIndex;
            wild._health = wild._pDef->_health;
            return;
        }
        if ( wild._attackCooldown > Duration::zero() )
            return;
        wild._attackCooldown = wild._pDef->_attackInterval;
        hitSurvivor( wild._target, wild._pDef->_attack );
    }

    void AreaSurvivalMatch::stepBot( int32 index )
    {
        const Survivor& self = _listSurvivor[static_cast<size_t>( index )];
        // 봇의 명령은 판 안에서 나므로 기록하지 않는다(다시 흘리면 같은 명령이 난다).
        const auto command = [this, index]( SurvivalCommandKind kind, int32 value, const float2& point, const hashed_string& id )
        {
            SurvivalCommand order;
            order._kind     = kind;
            order._survivor = index;
            order._value    = value;
            order._point    = point;
            order._id       = id;
            return apply( order );
        };

        const bool bLow = self._health < self._maxHealth * Internal::kBotLowHealth;
        for ( const SurvivalGearDef& gear : _pCatalog->getGear().getAll() )
        {
            if ( gear._slot == SurvivalGearSlot::Food )
            {
                if ( bLow )
                    (void)command( SurvivalCommandKind::Use, 0, float2{}, gear._id );
                continue;
            }
            const bool bEmptySlot = gear._slot == SurvivalGearSlot::Weapon ? self._weapon.empty() : self._armor.empty();
            if ( bEmptySlot == false )
                continue;
            (void)command( SurvivalCommandKind::Craft, 0, float2{}, gear._id );
            (void)command( SurvivalCommandKind::Equip, 0, float2{}, gear._id );
        }

        const vector<SurvivalAreaDef>& listArea = _pCatalog->getAreas().getAll();
        int32                          safeArea = kNoSurvivalIndex;
        float32                        safeDistance{ 0.0f };
        for ( int32 area = 0; area < static_cast<int32>( listArea.size() ); ++area )
        {
            const float32 distance = float2::getDistance( self._position, Internal::computeCenter( listArea[static_cast<size_t>( area )] ) );
            const bool    bCloser  = safeArea == kNoSurvivalIndex || distance < safeDistance;
            if ( isAreaRestricted( area ) || bCloser == false )
                continue;
            safeArea     = area;
            safeDistance = distance;
        }
        const float2 refuge = safeArea != kNoSurvivalIndex ? Internal::computeCenter( listArea[static_cast<size_t>( safeArea )] ) : self._position;
        if ( isRestricted( self._position ) && safeArea != kNoSurvivalIndex )
        {
            (void)command( SurvivalCommandKind::Move, 0, refuge, hashed_string{} );
            return;
        }

        for ( int32 other = 0; other < static_cast<int32>( _listSurvivor.size() ); ++other )
        {
            const bool bNear = float2::getDistance( self._position, _listSurvivor[static_cast<size_t>( other )]._position ) <= Internal::kBotSight;
            if ( bNear && command( SurvivalCommandKind::Attack, other, float2{}, hashed_string{} ) )
                return;
        }
        const bool bArmed = self._weapon.empty() == false;
        for ( int32 wild = 0; wild < static_cast<int32>( _listWild.size() ) && bArmed; ++wild )
        {
            const bool bNear = float2::getDistance( self._position, _listWild[static_cast<size_t>( wild )]._position ) <= Internal::kBotSight;
            if ( bNear && command( SurvivalCommandKind::Hunt, wild, float2{}, hashed_string{} ) )
                return;
        }

        int32   chest = kNoSurvivalIndex;
        float32 best{ 0.0f };
        for ( int32 other = 0; other < static_cast<int32>( _listChest.size() ); ++other )
        {
            const SurvivalChest& candidate = _listChest[static_cast<size_t>( other )];
            const float32        distance  = float2::getDistance( self._position, candidate._position );
            const bool           bCloser   = chest == kNoSurvivalIndex || distance < best;
            const bool           bSkipped  = candidate._bOpened || isAreaRestricted( candidate._area );
            if ( bSkipped || bCloser == false )
                continue;
            chest = other;
            best  = distance;
        }
        if ( chest != kNoSurvivalIndex )
        {
            if ( command( SurvivalCommandKind::Open, chest, float2{}, hashed_string{} ) == false )
                (void)command( SurvivalCommandKind::Move, 0, _listChest[static_cast<size_t>( chest )]._position, hashed_string{} );
            return;
        }
        if ( command( SurvivalCommandKind::Gather, 0, float2{}, hashed_string{} ) == false )
            (void)command( SurvivalCommandKind::Move, 0, refuge, hashed_string{} );
    }

    void AreaSurvivalMatch::step()
    {
        if ( _pCatalog == nullptr || _bEnded )
            return;
        ++_stepCount;
        for ( int32 index = 0; index < static_cast<int32>( _listWild.size() ) && _bEnded == false; ++index )
        {
            stepWild( index );
        }
        for ( int32 index = 0; index < static_cast<int32>( _listSurvivor.size() ) && _bEnded == false; ++index )
        {
            stepSurvivor( index );
        }
    }

    uint64 AreaSurvivalMatch::computeStateHash() const
    {
        Hasher hasher;
        hasher.add( _stepCount ).add( _bEnded );
        for ( const Survivor& survivor : _listSurvivor )
        {
            hasher.add( survivor._position._x ).add( survivor._position._y ).add( survivor._health ).add( survivor._bag.getTotalCount() );
        }
        for ( const SurvivalWildlife& wild : _listWild )
        {
            hasher.add( wild._health );
        }
        for ( const SurvivalChest& chest : _listChest )
        {
            hasher.add( chest._bOpened );
        }
        return hasher.finish();
    }
} // namespace sw
