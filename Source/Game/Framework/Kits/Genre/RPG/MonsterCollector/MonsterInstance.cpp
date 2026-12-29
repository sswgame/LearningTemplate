#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterInstance.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        constexpr int32 kStatLevelBase   = 100; ///< 능력치 식의 기준 레벨 — 이 레벨에서 종족값 · 개체값 · 노력값이 그대로 실린다
        constexpr int32 kHealthStatBonus = 10;  ///< 체력 식에만 더하는 값

        /** @brief 레벨 @p level 의 기술을 배웁니다. 슬롯이 차면 막힘 알림을 냅니다. */
        void learnLevelMoves( const MonsterCollectorCatalog& catalog, const MonsterSpeciesDef& species, MonsterInstance& inoutMonster, int32 level,
                              vector<MonsterGrowthEvent>& outListEvent )
        {
            for ( const MonsterLearnEntry& learn : species._listLearn )
            {
                if ( learn._level != level || inoutMonster.findMoveSlot( learn._moveID ).has_value() )
                    continue;
                MonsterGrowthEvent event;
                event._id    = learn._moveID;
                event._level = level;
                if ( MonsterInstance::learnMove( catalog, inoutMonster, learn._moveID ) )
                    event._type = MonsterGrowthEvent::Type::LearnedMove;
                else
                    event._type = MonsterGrowthEvent::Type::MoveLearnBlocked;
                outListEvent.push_back( event );
            }
        }

        /** @brief 진화를 막는 물건(`BlockEvolution`)을 지녔는지입니다. */
        bool isEvolutionBlocked( const MonsterCollectorCatalog& catalog, const MonsterInstance& monster )
        {
            const MonsterTraitDef* const pHeld = catalog.findTrait( monster._heldItemID );
            return pHeld != nullptr && pHeld->_effect == MonsterTraitEffect::BlockEvolution;
        }
    } // namespace

    int32 MonsterInstance::countMoves() const
    {
        int32 count = 0;
        for ( const MonsterMoveSlot& slot : _arrMove )
        {
            count += slot.isEmpty() ? 0 : 1;
        }
        return count;
    }

    bool MonsterInstance::hasUsableMove() const
    {
        for ( const MonsterMoveSlot& slot : _arrMove )
        {
            if ( slot.isEmpty() == false && slot._pp > 0 )
                return true;
        }
        return false;
    }

    optional<int32> MonsterInstance::findMoveSlot( const hashed_string& moveID ) const
    {
        if ( moveID.empty() )
            return nullopt;
        for ( int32 slot = 0; slot < kMoveSlotCount; ++slot )
        {
            if ( _arrMove[slot]._moveID == moveID )
                return slot;
        }
        return nullopt;
    }

    void MonsterInstance::validateRead( ValidationContext& context ) const
    {
        if ( isStateConsistent() == false )
            context.addError( "monster PP exceeds its max PP, effort values exceed the total cap, or HP exceeds max HP" );
    }

    bool MonsterInstance::isStateConsistent() const
    {
        for ( const MonsterMoveSlot& slot : _arrMove )
        {
            if ( slot._pp > slot._ppMax )
                return false;
        }
        const bool bEggAlive = isEgg() && _hp > 0;
        return getEvTotal() <= kMaxEvTotal && _hp <= getMaxHP() && bEggAlive == false;
    }

    bool MonsterInstance::isAlternateColor( const MonsterCollectorCatalog& catalog ) const
    {
        const int32 odds = catalog.getBattleRules()._alternateColorOdds;
        if ( odds <= 0 )
            return false;
        Hasher hasher;
        for ( const int32 iv : _arrIv )
        {
            hasher.add( iv );
        }
        return hasher.add( _natureID ).finish() % static_cast<uint64>( odds ) == 0;
    }

    int32 MonsterInstance::getEvTotal() const
    {
        int32 total = 0;
        for ( const int32 ev : _arrEv )
        {
            total += ev;
        }
        return total;
    }

    bool MonsterInstance::isKnownTo( const MonsterCollectorCatalog& catalog ) const
    {
        const bool       bUnknownNature     = _natureID.empty() == false && catalog.findNature( _natureID ) == nullptr;
        const BondRules& friendshipRules    = catalog.getFriendshipRules();
        const bool       bFriendshipOutside = _friendship._value < friendshipRules._minValue || friendshipRules._maxValue < _friendship._value;
        const bool       bUnknown           = catalog.findSpecies( _speciesID ) == nullptr || bUnknownNature;
        if ( bUnknown || bFriendshipOutside )
            return false;
        const MonsterTraitDef* const pHeld        = catalog.findTrait( _heldItemID );
        const bool                   bUnknownItem = _heldItemID.empty() == false && ( pHeld == nullptr || pHeld->_bItem == false );
        if ( bUnknownItem )
            return false;
        for ( const MonsterMoveSlot& slot : _arrMove )
        {
            if ( slot.isEmpty() == false && catalog.findMove( slot._moveID ) == nullptr )
                return false;
        }
        return true;
    }

    int32 MonsterInstance::computeStat( MonsterStat stat, int32 baseStat, int32 iv, int32 ev, int32 level, int32 naturePercent )
    {
        const int32 clampedLevel = MathUtil::clamp( level, 1, MonsterCollectorCatalog::kMaxLevel );
        const int32 core         = ( 2 * baseStat + MathUtil::clamp( iv, 0, kMaxIv ) + MathUtil::clamp( ev, 0, kMaxEvPerStat ) / 4 ) * clampedLevel / kStatLevelBase;
        if ( stat == MonsterStat::HP )
            return core + clampedLevel + kHealthStatBonus;
        return ( core + 5 ) * naturePercent / constant::ratio::kPercent<int32>;
    }

    void MonsterInstance::computeStats( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster )
    {
        const MonsterSpeciesDef* pSpecies = catalog.findSpecies( inoutMonster._speciesID );
        if ( pSpecies == nullptr )
            return;
        const MonsterNatureDef* pNature  = catalog.findNature( inoutMonster._natureID );
        const int32             oldMaxHP = inoutMonster.getMaxHP();
        for ( int32 index = 0; index < kMonsterStatCount; ++index )
        {
            const MonsterStat stat          = static_cast<MonsterStat>( index );
            const int32       naturePercent = pNature != nullptr ? pNature->computePercent( stat ) : constant::ratio::kPercent<int32>;
            inoutMonster._arrStat[index]    = computeStat( stat, pSpecies->_arrBaseStat[index], inoutMonster._arrIv[index], inoutMonster._arrEv[index],
                                                           inoutMonster._level, naturePercent );
        }
        if ( inoutMonster._hp > 0 )
            inoutMonster._hp = MathUtil::clamp( inoutMonster._hp + inoutMonster.getMaxHP() - oldMaxHP, 1, inoutMonster.getMaxHP() );
    }

    MonsterInstance MonsterInstance::createMonster( const MonsterCollectorCatalog& catalog, const hashed_string& speciesID, int32 level, DeterministicRandom32& random )
    {
        MonsterInstance          monster;
        const MonsterSpeciesDef* pSpecies = catalog.findSpecies( speciesID );
        if ( pSpecies == nullptr )
            return monster;
        // 범위 밖 레벨은 맞추지 않고 종이 없을 때와 같이 빈 개체로 거절한다.
        if ( level < 1 || level > MonsterCollectorCatalog::kMaxLevel )
        {
            SW_LOG_ERROR_ID( "MonsterInstance.MonsterRulesRefusedLevelMust", "MonsterRules: refused level %# for %# - it must be within [1, %#]", level, speciesID.c_str(), MonsterCollectorCatalog::kMaxLevel );
            return monster;
        }

        monster._speciesID = speciesID;
        monster._nickname  = pSpecies->_name;
        monster._level     = level;

        monster._friendship._value = catalog.getFriendshipRules()._startValue;
        monster._exp               = catalog.getXPCurve( pSpecies->_expGroup ).computeTotalXP( monster._level );
        for ( int32& iv : monster._arrIv )
        {
            iv = random.nextInt( 0, kMaxIv );
        }
        const vector<MonsterNatureDef>& listNature = catalog.getNatures();
        if ( listNature.empty() == false )
            monster._natureID = listNature[static_cast<size_t>( random.nextInt( 0, static_cast<int32>( listNature.size() ) - 1 ) )]._id;

        // 그 레벨까지 배운 것 중 마지막 네 개를 앞에서부터 채우고, 슬롯이 차면 가장 오래된 슬롯부터 밀어낸다.
        for ( const MonsterLearnEntry& learn : pSpecies->_listLearn )
        {
            if ( learn._level > monster._level )
                break;
            if ( monster.findMoveSlot( learn._moveID ).has_value() )
                continue;
            const MonsterMoveDef* pMove = catalog.findMove( learn._moveID );
            if ( pMove == nullptr )
                continue;
            int32 targetSlot = monster.countMoves();
            if ( targetSlot >= MonsterInstance::kMoveSlotCount )
            {
                // 가장 오래된 슬롯을 빼고 앞으로 당긴다. 그러면 슬롯 순서가 배운 순서를 유지한다.
                for ( int32 slot = 0; slot + 1 < MonsterInstance::kMoveSlotCount; ++slot )
                {
                    monster._arrMove[slot] = monster._arrMove[slot + 1];
                }
                targetSlot = MonsterInstance::kMoveSlotCount - 1;
            }
            monster._arrMove[targetSlot] = MonsterMoveSlot{ learn._moveID, pMove->_pp, pMove->_pp };
        }

        monster._hp = 1;
        computeStats( catalog, monster );
        monster._hp = monster.getMaxHP();
        return monster;
    }

    void MonsterInstance::addEffortValues( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, const MonsterSpeciesDef& defeated )
    {
        int32 total = inoutMonster.getEvTotal();
        for ( int32 index = 0; index < kMonsterStatCount; ++index )
        {
            const int32 room = MathUtil::min( kMaxEvPerStat - inoutMonster._arrEv[index], kMaxEvTotal - total );
            const int32 gain = MathUtil::clamp( defeated._arrEvYield[index], 0, MathUtil::max( 0, room ) );
            inoutMonster._arrEv[index] += gain;
            total += gain;
        }
        computeStats( catalog, inoutMonster );
    }

    int64 MonsterInstance::computeXPYield( const MonsterSpeciesDef& defeated, int32 defeatedLevel, bool bTrainer )
    {
        const int64 base = static_cast<int64>( defeated._baseExp ) * MathUtil::max( 1, defeatedLevel ) / 7;
        return bTrainer ? base * 3 / 2 : base;
    }

    int32 MonsterInstance::addXP( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, int64 amount, vector<MonsterGrowthEvent>& outListEvent )
    {
        const MonsterSpeciesDef* pSpecies       = catalog.findSpecies( inoutMonster._speciesID );
        const bool               bCannotGainExp = pSpecies == nullptr || amount <= 0 || inoutMonster._level >= MonsterCollectorCatalog::kMaxLevel;
        if ( bCannotGainExp )
            return 0;

        // 레벨마다 능력치 · 기술 · 알림이 따로 나므로 `LevelProgress::addXP` 대신 곡선의 역으로 목표 레벨만 구해 한 단계씩 오른다.
        const ExperienceCurve& curve           = catalog.getXPCurve( pSpecies->_expGroup );
        inoutMonster._exp                      = MathUtil::min( curve.computeTotalXP( MonsterCollectorCatalog::kMaxLevel ), inoutMonster._exp + amount );
        const int32            target          = curve.computeLevel( inoutMonster._exp );
        int32                  gained          = 0;
        const BondRules&       friendshipRules = catalog.getFriendshipRules();
        const BondActivityDef* pLevelUp        = friendshipRules.findActivity( hashed_string( MonsterCollectorCatalog::kLevelUpActivity ) );
        while ( inoutMonster._level < target )
        {
            ++inoutMonster._level;
            ++gained;
            if ( pLevelUp != nullptr )
                (void)inoutMonster._friendship.add( pLevelUp->_points, friendshipRules._minValue, friendshipRules._maxValue ); // 바뀐 양은 쓰지 않는다
            computeStats( catalog, inoutMonster );
            outListEvent.push_back( MonsterGrowthEvent{ hashed_string{}, inoutMonster._level, MonsterGrowthEvent::Type::LevelUp } );
            learnLevelMoves( catalog, *pSpecies, inoutMonster, inoutMonster._level, outListEvent );
        }
        if ( gained > 0 )
        {
            const hashed_string evolution = findEvolution( catalog, inoutMonster, EvolutionContext{} );
            if ( evolution.empty() == false )
                outListEvent.push_back( MonsterGrowthEvent{ evolution, inoutMonster._level, MonsterGrowthEvent::Type::CanEvolve } );
        }
        return gained;
    }

    bool MonsterInstance::learnMove( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, const hashed_string& moveID, int32 replaceSlot )
    {
        const MonsterMoveDef* pMove = catalog.findMove( moveID );
        if ( pMove == nullptr || inoutMonster.findMoveSlot( moveID ).has_value() )
            return false;
        int32 targetSlot = constant::invalid_index::kInt32;
        for ( int32 slot = 0; slot < MonsterInstance::kMoveSlotCount; ++slot )
        {
            if ( inoutMonster._arrMove[slot].isEmpty() )
            {
                targetSlot = slot;
                break;
            }
        }
        if ( targetSlot < 0 )
        {
            if ( replaceSlot < 0 || replaceSlot >= MonsterInstance::kMoveSlotCount )
                return false;
            targetSlot = replaceSlot;
        }
        inoutMonster._arrMove[targetSlot] = MonsterMoveSlot{ moveID, pMove->_pp, pMove->_pp };
        return true;
    }

    hashed_string MonsterInstance::findEvolution( const MonsterCollectorCatalog& catalog, const MonsterInstance& monster, EvolutionContext context )
    {
        const MonsterSpeciesDef* pSpecies = catalog.findSpecies( monster._speciesID );
        // 진화의 돌처럼 아이템을 쓰는 진화는 지닌 물건이 막지 않는다.
        const bool bBlocked = context._itemID.empty() && isEvolutionBlocked( catalog, monster );
        if ( pSpecies == nullptr || bBlocked )
            return hashed_string{};
        context._level      = monster._level;
        context._friendship = monster._friendship._value;
        for ( const EvolutionDef& evolution : pSpecies->_listEvolution )
        {
            if ( evolution.isMet( context ) && catalog.findSpecies( evolution._targetID ) != nullptr )
                return evolution._targetID;
        }
        return hashed_string{};
    }

    bool MonsterInstance::evolve( const MonsterCollectorCatalog& catalog, MonsterInstance& inoutMonster, const hashed_string& targetSpeciesID, vector<MonsterGrowthEvent>& outListEvent )
    {
        const MonsterSpeciesDef* pFrom = catalog.findSpecies( inoutMonster._speciesID );
        const MonsterSpeciesDef* pTo   = catalog.findSpecies( targetSpeciesID );
        if ( pFrom == nullptr || pTo == nullptr )
            return false;
        // 이름을 따로 붙이지 않았으면 새 종 이름을 따른다.
        if ( inoutMonster._nickname == pFrom->_name )
            inoutMonster._nickname = pTo->_name;
        inoutMonster._speciesID = targetSpeciesID;
        computeStats( catalog, inoutMonster );
        learnLevelMoves( catalog, *pTo, inoutMonster, inoutMonster._level, outListEvent );
        return true;
    }

    void MonsterInstance::restore( MonsterInstance& inoutMonster )
    {
        if ( inoutMonster.isEgg() )
            return;
        inoutMonster._hp          = inoutMonster.getMaxHP();
        inoutMonster._status      = MonsterStatus::None;
        inoutMonster._statusTurns = 0;
        for ( MonsterMoveSlot& slot : inoutMonster._arrMove )
        {
            slot._pp = slot._ppMax;
        }
    }

    optional<MonsterInstance> MonsterInstance::breed( const MonsterCollectorCatalog& catalog, const MonsterInstance& first, const MonsterInstance& second,
                                                      DeterministicRandom32& random )
    {
        const MonsterSpeciesDef* pFirst   = catalog.findSpecies( first._speciesID );
        const MonsterSpeciesDef* pSecond  = catalog.findSpecies( second._speciesID );
        const bool               bUnknown = pFirst == nullptr || pSecond == nullptr;
        const bool               bEgg     = first.isEgg() || second.isEgg();
        if ( bUnknown || bEgg )
            return nullopt;
        bool bSharedGroup = false;
        for ( const hashed_string& group : pFirst->_listEggGroup )
        {
            bSharedGroup = bSharedGroup || VectorUtil::contains( pSecond->_listEggGroup, group );
        }
        if ( bSharedGroup == false )
            return nullopt;

        // 진화 전 형태를 거슬러 간다. 여러 종이 같은 종으로 진화하면 카탈로그에서 먼저 적은 종이 조상이다. 종 수만큼만 돌아 순환 데이터에서도 멈춘다.
        hashed_string baseID = first._speciesID;
        for ( size_t step = 0; step < catalog.getSpecies().size(); ++step )
        {
            const hashed_string previous = baseID;
            for ( const MonsterSpeciesDef& species : catalog.getSpecies() )
            {
                if ( VectorUtil::findBy<&EvolutionDef::_targetID>( species._listEvolution, previous ) != nullptr )
                {
                    baseID = species._id;
                    break;
                }
            }
            if ( baseID == previous )
                break;
        }

        MonsterInstance child = createMonster( catalog, baseID, 1, random );
        if ( child._speciesID.empty() )
            return nullopt;
        int32 arrStatIndex[kMonsterStatCount];
        for ( int32 index = 0; index < kMonsterStatCount; ++index )
        {
            arrStatIndex[index] = index;
        }
        for ( int32 pick = 0; pick < kInheritedIvCount; ++pick )
        {
            const int32 swapWith          = random.nextInt( pick, kMonsterStatCount - 1 );
            const int32 stat              = arrStatIndex[swapWith];
            arrStatIndex[swapWith]        = arrStatIndex[pick];
            const MonsterInstance& parent = random.nextInt( 0, 1 ) == 0 ? first : second;
            child._arrIv[stat]            = parent._arrIv[stat];
        }
        // 한쪽만 진화 막이 물건을 지녔으면 그 부모의 성격이고, 아니면 부모 하나를 굴린다.
        const bool bFirstKeeps  = isEvolutionBlocked( catalog, first );
        const bool bSecondKeeps = isEvolutionBlocked( catalog, second );
        const bool bFromFirst   = bFirstKeeps != bSecondKeeps ? bFirstKeeps : random.nextInt( 0, 1 ) == 0;
        child._natureID         = bFromFirst ? first._natureID : second._natureID;
        child._hp               = 1;
        computeStats( catalog, child );
        const MonsterSpeciesDef* const pBase = catalog.findSpecies( baseID ); // createMonster 가 빈 값이 아니면 있다
        child._hatchStepsLeft                = pBase->_hatchSteps;
        child._hp                            = child.isEgg() ? 0 : child.getMaxHP();
        return child;
    }

    MonsterStorage::MonsterStorage( const MonsterCollectorCatalog& catalog, int32 boxCapacity )
        : _pCatalog{ &catalog }
        , _boxCapacity{ boxCapacity }
    {
    }

    optional<MonsterStorage> MonsterStorage::make( const MonsterCollectorCatalog& catalog, int32 boxCapacity )
    {
        if ( boxCapacity < 0 )
        {
            SW_LOG_ERROR_ID( "MonsterInstance.MonsterStorageRefusedBoxCapacity", "MonsterStorage: refused box capacity %# - it must not be negative", boxCapacity );
            return nullopt;
        }
        return optional<MonsterStorage>{
            MonsterStorage{ catalog, boxCapacity }
        };
    }

    MonsterStoragePlace MonsterStorage::add( const MonsterInstance& monster )
    {
        if ( monster.isKnownTo( *_pCatalog ) == false )
            return MonsterStoragePlace::Refused;
        MonsterStoragePlace place = MonsterStoragePlace::Full;
        if ( static_cast<int32>( _listParty.size() ) < kPartySize )
        {
            _listParty.push_back( monster );
            place = MonsterStoragePlace::Party;
        }
        else if ( static_cast<int32>( _listBox.size() ) < _boxCapacity )
        {
            _listBox.push_back( monster );
            place = MonsterStoragePlace::Box;
        }
        // 알의 종은 태어날 때(`stepEggs`) 도감에 적는다.
        if ( place != MonsterStoragePlace::Full && monster.isEgg() == false )
            markCaught( monster._speciesID );
        return place;
    }

    void MonsterStorage::markSeen( const hashed_string& speciesID )
    {
        (void)VectorUtil::addUnique( _listSeen, speciesID ); // 이미 있으면 그대로다
    }

    void MonsterStorage::markCaught( const hashed_string& speciesID )
    {
        markSeen( speciesID );
        (void)VectorUtil::addUnique( _listCaught, speciesID );
    }

    bool MonsterStorage::hasCaught( const hashed_string& speciesID ) const
    {
        return VectorUtil::contains( _listCaught, speciesID );
    }

    bool MonsterStorage::depositToBox( int32 partyIndex )
    {
        const bool bCannotDeposit = VectorUtil::isValidIndex( _listParty, partyIndex ) == false || static_cast<int32>( _listBox.size() ) >= _boxCapacity;
        if ( bCannotDeposit )
            return false;
        int32 usableOthers = 0;
        for ( int32 index = 0; index < static_cast<int32>( _listParty.size() ); ++index )
        {
            usableOthers += ( index != partyIndex && _listParty[static_cast<size_t>( index )].isFainted() == false ) ? 1 : 0;
        }
        // 맨 앞(걷는 개체)은 알이 아니다.
        const bool bEggWouldLead = partyIndex == 0 && _listParty.size() > 1 && _listParty[1].isEgg();
        if ( usableOthers == 0 || bEggWouldLead )
            return false;
        _listBox.push_back( _listParty[static_cast<size_t>( partyIndex )] );
        VectorUtil::removeAt( _listParty, static_cast<size_t>( partyIndex ) );
        return true;
    }

    bool MonsterStorage::withdrawFromBox( int32 boxIndex )
    {
        const MonsterInstance* const pStored         = VectorUtil::findAt( _listBox, boxIndex );
        const bool                   bCannotWithdraw = pStored == nullptr || static_cast<int32>( _listParty.size() ) >= kPartySize;
        if ( bCannotWithdraw )
            return false;
        _listParty.push_back( *pStored );
        VectorUtil::removeAt( _listBox, static_cast<size_t>( boxIndex ) );
        return true;
    }

    bool MonsterStorage::swapPartyOrder( int32 firstIndex, int32 secondIndex )
    {
        const int32 count             = static_cast<int32>( _listParty.size() );
        const bool  bInvalidSwapIndex = firstIndex < 0 || secondIndex < 0 || firstIndex >= count || secondIndex >= count;
        if ( bInvalidSwapIndex )
            return false;
        const bool bEggWouldLead = ( firstIndex == 0 && _listParty[static_cast<size_t>( secondIndex )].isEgg() ) ||
                                   ( secondIndex == 0 && _listParty[static_cast<size_t>( firstIndex )].isEgg() );
        if ( bEggWouldLead )
            return false;
        std::swap( _listParty[static_cast<size_t>( firstIndex )], _listParty[static_cast<size_t>( secondIndex )] );
        return true;
    }

    void MonsterStorage::restoreParty()
    {
        for ( MonsterInstance& monster : _listParty )
        {
            MonsterInstance::restore( monster );
        }
    }

    int32 MonsterStorage::stepEggs()
    {
        int32 hatchCount = 0;
        for ( MonsterInstance& monster : _listParty )
        {
            if ( monster.isEgg() == false )
                continue;
            if ( --monster._hatchStepsLeft > 0 )
                continue;
            MonsterInstance::restore( monster );
            markCaught( monster._speciesID );
            ++hatchCount;
        }
        return hatchCount;
    }

    bool MonsterStorage::hasUsableMonster() const
    {
        return ContainerUtil::containsIf( _listParty, [&]( const MonsterInstance& monster )
        { return monster.isFainted() == false; } );
    }

    void MonsterStorage::serializeState( StateIO& io )
    {
        io.reflected( *this );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 개체의 칸 사이 검사는 읽기 검사(`MonsterInstance::validateRead`)가 원소마다 했다. 카탈로그 검사만 여기서 한다. 박스 정원은 설정이다.
        io.validate( _listParty.size() <= static_cast<size_t>( kPartySize ) && _listBox.size() <= static_cast<size_t>( _boxCapacity ) );
        for ( const MonsterInstance& monster : _listParty )
        {
            io.validate( monster.isKnownTo( *_pCatalog ) );
        }
        for ( const MonsterInstance& monster : _listBox )
        {
            io.validate( monster.isKnownTo( *_pCatalog ) );
        }
        for ( const hashed_string& speciesID : _listSeen )
        {
            io.validate( _pCatalog->findSpecies( speciesID ) != nullptr );
        }
        for ( const hashed_string& speciesID : _listCaught )
        {
            io.validate( VectorUtil::contains( _listSeen, speciesID ) );
        }
    }

} // namespace sw
