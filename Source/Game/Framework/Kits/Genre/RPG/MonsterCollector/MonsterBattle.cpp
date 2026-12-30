#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterBattle.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct MonsterBattleInternal
        {
            static bool isSpeciesStab( const MonsterCollectorCatalog& catalog, const MonsterInstance& monster, const hashed_string& moveType )
            {
                const MonsterSpeciesDef* pSpecies = catalog.findSpecies( monster._speciesID );
                return pSpecies != nullptr && moveType.empty() == false && pSpecies->hasType( moveType );
            }

            static const vector<hashed_string>& findTypes( const MonsterCollectorCatalog& catalog, const MonsterInstance& monster )
            {
                static const vector<hashed_string> s_listEmpty;
                const MonsterSpeciesDef*           pSpecies = catalog.findSpecies( monster._speciesID );
                return pSpecies != nullptr ? pSpecies->_listType : s_listEmpty;
            }

            static constexpr uint32 kTurnOrderStream = 0x5bd1e995u; ///< 턴 순서 난수를 전투 난수와 가른다
            static constexpr int32  kHalf            = 2;
        };
    } // namespace

    /** @brief 행동 종류마다의 사용 조건 · 실행입니다. 사용 조건은 나선 개체가 있는 자리에서(`None` 은 빈 자리도) 부릅니다. */
    struct MonsterBattle::ActionOps
    {
        struct Row
        {
            bool ( *_canUse )( const MonsterBattle& self, int32 position, int32 team, const MonsterAction& action );
            void ( *_execute )( MonsterBattle& self, int32 position, const MonsterAction& action );
        };

        static bool canPass( const MonsterBattle&, int32, int32, const MonsterAction& ) { return true; }

        static bool canUseMove( const MonsterBattle& self, int32 position, int32, const MonsterAction& action )
        {
            if ( action._index < 0 || action._index >= MonsterInstance::kMoveSlotCount )
                return false;
            if ( action._targetSlot < 0 || action._targetSlot >= self._slotCount )
                return false;
            // 쓸 기술이 하나도 없으면 어느 칸이든 발버둥이다. 막으면 볼 · 도망이 없는 트레이너전이 끝나지 않는다.
            return self.getActive( position )._arrMove[action._index].isEmpty() == false || self.getActive( position ).hasUsableMove() == false;
        }

        static bool canUseSwitch( const MonsterBattle& self, int32 position, int32 team, const MonsterAction& action )
        {
            if ( self.isSwitchTarget( team, action._index ) == false )
                return false;
            // 2:2 의 두 자리가 같은 개체를 부를 수 없다.
            for ( int32 slot = 0; slot < self._slotCount; ++slot )
            {
                const int32          other        = computePosition( team, slot );
                const MonsterAction& otherAction  = self._arrPosition[other]._action;
                const bool           bSameReserve = other != position && otherAction._type == MonsterActionType::Switch && otherAction._index == action._index;
                if ( bSameReserve )
                    return false;
            }
            return true;
        }

        static bool canUseRun( const MonsterBattle& self, int32 position, int32, const MonsterAction& )
        {
            const bool bSoloWild = self._bWild == SW_TRUE && self._slotCount == 1;
            return bSoloWild && position == kPlayerTeam;
        }

        static bool canUseBall( const MonsterBattle& self, int32 position, int32 team, const MonsterAction& action )
        {
            return canUseRun( self, position, team, action ) && action._ballMultiplier > 0.0f;
        }

        static void executeNone( MonsterBattle&, int32, const MonsterAction& ) {}

        static void executeMoveAction( MonsterBattle& self, int32 position, const MonsterAction& action ) { self.executeMove( position, action ); }

        static void executeSwitchAction( MonsterBattle& self, int32 position, const MonsterAction& action ) { self.switchTo( position, action._index ); }

        static void executeBallAction( MonsterBattle& self, int32, const MonsterAction& action ) { self.executeBall( action._ballMultiplier ); }

        static void executeRunAction( MonsterBattle& self, int32, const MonsterAction& ) { self.executeRun(); }

        static const Row& getRow( MonsterActionType type )
        {
            static constexpr EnumArray<MonsterActionType, Row> kArrRow = EnumArray<MonsterActionType, Row>::makeKeyed( {
                {  MonsterActionType::None,              { &ActionOps::canPass, &ActionOps::executeNone }},
                {  MonsterActionType::Move,     { &ActionOps::canUseMove, &ActionOps::executeMoveAction }},
                {MonsterActionType::Switch, { &ActionOps::canUseSwitch, &ActionOps::executeSwitchAction }},
                {  MonsterActionType::Ball,     { &ActionOps::canUseBall, &ActionOps::executeBallAction }},
                {   MonsterActionType::Run,       { &ActionOps::canUseRun, &ActionOps::executeRunAction }},
            } );
            return kArrRow[type];
        }
    };

    MonsterBattle::MonsterBattle( const MonsterCollectorCatalog& catalog, const ElementChart& chart, uint32 seed )
        : _eventBuffer{}
        , _pCatalog{ &catalog }
        , _pChart{ &chart }
        , _bWild{ SW_FALSE }
    {
        _random.setSeed( seed );
        _turnOrder.initialize( TurnOrderMode::Rounds, DeterministicRandom32::deriveSeed( seed, MonsterBattleInternal::kTurnOrderStream ) );
    }

    void MonsterBattle::start( const vector<MonsterInstance>& listPlayer, const vector<MonsterInstance>& listFoe, bool bWild, int32 slotCount )
    {
        _arrTeam[kPlayerTeam] = TeamState{};
        _arrTeam[kEnemyTeam]  = TeamState{};
        for ( PositionState& entry : _arrPosition )
        {
            entry = PositionState{};
        }
        _slotCount                         = MathUtil::clamp( slotCount, 1, kMaxSlotCount );
        _arrTeam[kPlayerTeam]._listMonster = listPlayer;
        _arrTeam[kEnemyTeam]._listMonster  = listFoe;
        _bWild                             = bWild ? SW_TRUE : SW_FALSE;
        _result                            = MatchResult::Ongoing;
        _escapeAttempts                    = 0;
        _captured                          = MonsterInstance{};
        _weatherID                         = hashed_string{};
        _weatherTurns                      = 0;
        _eventBuffer.clear();
        for ( int32 position = 0; position < kPositionCount; ++position )
        {
            _turnOrder.removeCombatant( position );
        }
        for ( int32 position = 0; position < kTeamCount * _slotCount; ++position )
        {
            _turnOrder.addCombatant( position, 1.0f );
        }
        for ( int32 team = 0; team < kTeamCount; ++team )
        {
            if ( findFirstUsable( team ).has_value() == false )
            {
                _result = team == kPlayerTeam ? MatchResult::Lose : MatchResult::Win;
                return;
            }
            for ( int32 slot = 0; slot < _slotCount; ++slot )
            {
                // 앞 자리가 이미 선 개체는 교체 대상이 아니라서 다음 개체가 잡힌다.
                PositionState& entry = _arrPosition[computePosition( team, slot )];
                for ( int32 index = 0; index < static_cast<int32>( _arrTeam[team]._listMonster.size() ); ++index )
                {
                    if ( isSwitchTarget( team, index ) )
                    {
                        entry._activeIndex = index;
                        break;
                    }
                }
            }
        }
        for ( int32 position = 0; position < kTeamCount * _slotCount; ++position )
        {
            if ( isStanding( position ) )
                applyEnterTrait( position );
        }
    }

    void MonsterBattle::setWeather( const hashed_string& weatherID, int32 turns )
    {
        if ( weatherID.empty() )
        {
            if ( _weatherID.empty() == false )
                pushEvent( MonsterBattleEvent::Type::WeatherEnded, kPlayerTeam, 0, _weatherID );
            _weatherID    = hashed_string{};
            _weatherTurns = 0;
            return;
        }
        if ( _pCatalog->findWeather( weatherID ) == nullptr )
        {
            // 없애면 오타 하나가 지금 날씨를 말없이 지운다.
            SW_LOG_ERROR_ID( "MonsterBattle.UnknownWeather", "MonsterBattle: refused unknown weather '%#'", weatherID.c_str() );
            return;
        }
        _weatherID    = weatherID;
        _weatherTurns = turns > 0 ? turns : kEndlessWeather;
        pushEvent( MonsterBattleEvent::Type::WeatherStarted, kPlayerTeam, _weatherTurns, weatherID );
    }

    const MonsterInstance& MonsterBattle::getActive( int32 position ) const
    {
        static const MonsterInstance   s_empty{};
        const vector<MonsterInstance>& listMonster = _arrTeam[computeTeam( position )]._listMonster;
        const int32                    activeIndex = _arrPosition[position]._activeIndex;
        if ( activeIndex < 0 || activeIndex >= static_cast<int32>( listMonster.size() ) )
            return s_empty;
        return listMonster[static_cast<size_t>( activeIndex )];
    }

    bool MonsterBattle::isStanding( int32 position ) const
    {
        // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound): `_slotCount` 는 `kMaxSlotCount` 이하다(`start` 가 자르고 상태 읽기는 PROPERTY 범위로 거절한다). `isPositionUsed` 가 참이면 배열 안이다
        const bool bOccupied = isPositionUsed( position ) && _arrPosition[position]._activeIndex >= 0;
        return bOccupied && getActive( position ).isFainted() == false;
    }

    int32 MonsterBattle::countStanding( int32 team ) const
    {
        int32 count = 0;
        for ( int32 slot = 0; slot < _slotCount; ++slot )
        {
            if ( isStanding( computePosition( team, slot ) ) )
                ++count;
        }
        return count;
    }

    optional<int32> MonsterBattle::findSwitchPosition( int32 team ) const
    {
        for ( int32 slot = 0; slot < _slotCount; ++slot )
        {
            if ( _arrPosition[computePosition( team, slot )]._bNeedsSwitch )
                return computePosition( team, slot );
        }
        return nullopt;
    }

    optional<int32> MonsterBattle::findCommandPosition( int32 team ) const
    {
        for ( int32 slot = 0; slot < _slotCount; ++slot )
        {
            const int32 position = computePosition( team, slot );
            if ( isStanding( position ) && _arrPosition[position]._action._type == MonsterActionType::None )
                return position;
        }
        return nullopt;
    }

    const MonsterBattleRules& MonsterBattle::getRules() const
    {
        return _pCatalog->getBattleRules();
    }

    bool MonsterBattle::isInProgress() const
    {
        return _result == MatchResult::Ongoing && _arrTeam[kPlayerTeam]._listMonster.empty() == false && _arrTeam[kEnemyTeam]._listMonster.empty() == false;
    }

    bool MonsterBattle::setAction( int32 position, const MonsterAction& action )
    {
        const bool bActionRejected = isPositionUsed( position ) == false || isInProgress() == false || _arrPosition[position]._bNeedsSwitch;
        if ( bActionRejected || canUseAction( position, action ) == false )
            return false;
        _arrPosition[position]._action = action;
        return true;
    }

    bool MonsterBattle::canUseAction( int32 position, const MonsterAction& action ) const
    {
        const PositionState& entry = _arrPosition[position];
        const int32          team  = computeTeam( position );
        if ( action._type != MonsterActionType::None && entry._activeIndex < 0 )
            return false;
        return action._type < MonsterActionType::Count && ActionOps::getRow( action._type )._canUse( *this, position, team, action );
    }

    bool MonsterBattle::isPositionStateValid( int32 position ) const
    {
        const PositionState& entry       = _arrPosition[position];
        const int32          team        = computeTeam( position );
        const int32          partySize   = static_cast<int32>( _arrTeam[team]._listMonster.size() );
        const bool           bNoCommand  = entry._action._type == MonsterActionType::None;
        const bool           bEmptyState = entry._activeIndex == constant::InvalidIndex::kInt32 && entry._bNeedsSwitch == false && bNoCommand;
        // 시작 전(개체 없음)과 안 쓰는 자리는 빈 값이다. 1:1 의 자리는 늘 채워져 있다.
        if ( partySize == 0 || isPositionUsed( position ) == false )
            return bEmptyState;
        if ( entry._activeIndex == constant::InvalidIndex::kInt32 )
            return bEmptyState && _slotCount > 1;
        const bool bActiveInRange = 0 <= entry._activeIndex && entry._activeIndex < partySize;
        if ( bActiveInRange == false || canUseAction( position, entry._action ) == false )
            return false;
        if ( position >= kTeamCount && _arrPosition[position - kTeamCount]._activeIndex == entry._activeIndex )
            return false;
        if ( _result != MatchResult::Ongoing )
            return true;
        // 진행 중에는 나선 개체가 살아 있거나, 쓰러졌으면 대신 나설 개체가 있어 교체를 기다린다.
        if ( entry._bNeedsSwitch == false )
            return getActive( position ).isFainted() == false;
        return getActive( position ).isFainted() && countSwitchTargets( team ) > 0;
    }

    void MonsterBattle::resolveRound()
    {
        if ( isInProgress() == false )
            return;
        if ( findSwitchPosition( kPlayerTeam ).has_value() || findSwitchPosition( kEnemyTeam ).has_value() )
            return;

        const int32 positionCount = kTeamCount * _slotCount;
        for ( int32 position = 0; position < positionCount; ++position )
        {
            const MonsterAction& action   = _arrPosition[position]._action;
            int32                priority = kNonMovePriority;
            if ( action._type == MonsterActionType::Move )
            {
                const MonsterMoveDef* pMove = _pCatalog->findMove( getActive( position )._arrMove[action._index]._moveID );
                priority                    = pMove != nullptr ? pMove->_priority : 0;
            }
            _turnOrder.setPriority( position, priority );
            _turnOrder.setSpeed( position, computeEffectiveSpeed( position ) );
        }
        _turnOrder.restartRound();

        for ( int32 turn = 0; turn < positionCount && _result == MatchResult::Ongoing; ++turn )
        {
            const optional<int32> position = _turnOrder.next();
            if ( position.has_value() == false || isPositionUsed( *position ) == false )
                break;
            executeAction( *position );
        }

        if ( _result == MatchResult::Ongoing )
            applyEndOfRound();
        for ( PositionState& entry : _arrPosition )
        {
            entry._action = MonsterAction{};
        }
    }

    void MonsterBattle::executeAction( int32 position )
    {
        const MonsterAction action     = _arrPosition[position]._action;
        _arrPosition[position]._action = MonsterAction{};
        ActionOps::getRow( action._type )._execute( *this, position, action );
    }

    bool MonsterBattle::resolveStatusBeforeAct( int32 position )
    {
        MonsterInstance& monster = getActiveMutable( position );
        switch ( monster._status )
        {
            case MonsterStatus::Sleep:
            {
                if ( monster._statusTurns <= 0 )
                {
                    monster._status = MonsterStatus::None;
                    pushEvent( MonsterBattleEvent::Type::Woke, position );
                    return true;
                }
                --monster._statusTurns;
                pushEvent( MonsterBattleEvent::Type::Asleep, position );
                return false;
            }
            case MonsterStatus::Freeze:
            {
                if ( _random.nextInt( 1, constant::ratio::kPercent<int32> ) <= getRules()._thawChance )
                {
                    monster._status = MonsterStatus::None;
                    pushEvent( MonsterBattleEvent::Type::Thawed, position );
                    return true;
                }
                pushEvent( MonsterBattleEvent::Type::Frozen, position );
                return false;
            }
            case MonsterStatus::Paralysis:
            {
                if ( _random.nextInt( 1, constant::ratio::kPercent<int32> ) <= getRules()._paralysisChance )
                {
                    pushEvent( MonsterBattleEvent::Type::FullyParalyzed, position );
                    return false;
                }
                return true;
            }
            default:
            {
                return true;
            }
        }
    }

    void MonsterBattle::executeMove( int32 position, const MonsterAction& action )
    {
        if ( isStanding( position ) == false || resolveStatusBeforeAct( position ) == false )
            return;
        const int32 foeTeam     = 1 - computeTeam( position );
        int32       foePosition = computePosition( foeTeam, action._targetSlot );
        // 노린 자리가 비었거나 쓰러졌으면 남은 상대에게 간다(3 세대 이후의 2:2).
        if ( _slotCount > 1 && isStanding( foePosition ) == false )
            foePosition = computePosition( foeTeam, _slotCount - 1 - action._targetSlot );
        MonsterInstance&      attacker  = getActiveMutable( position );
        MonsterMoveSlot&      moveSlot  = attacker._arrMove[action._index];
        const bool            bStruggle = attacker.hasUsableMove() == false;
        const MonsterMoveDef  struggle  = bStruggle ? getRules().makeStruggleMove() : MonsterMoveDef{};
        const MonsterMoveDef* pMove     = bStruggle ? &struggle : _pCatalog->findMove( moveSlot._moveID );
        const bool            bNoPp     = bStruggle == false && moveSlot._pp <= 0;
        if ( pMove == nullptr || bNoPp )
        {
            pushEvent( MonsterBattleEvent::Type::NoPp, position, 0, moveSlot._moveID );
            return;
        }
        if ( bStruggle == false )
            --moveSlot._pp;
        pushEvent( MonsterBattleEvent::Type::MoveUsed, position, action._index, pMove->_id );

        // 모르는 날씨는 카탈로그 읽기가 이미 오류로 알렸다.
        if ( const MonsterWeatherDef* pWeather = _pCatalog->findWeather( pMove->_weatherID ) )
            setWeather( pMove->_weatherID, pWeather->_turns );

        const bool bTargetsFoe = pMove->isDamaging() || pMove->_status != MonsterStatus::None ||
                                 ( pMove->_statStages != 0 && pMove->_statTarget == MonsterEffectTarget::Foe );
        if ( bTargetsFoe && isStanding( foePosition ) == false )
            return;
        const bool bMissedByAccuracy = bTargetsFoe && pMove->_accuracy > 0 && _random.nextInt( 1, constant::ratio::kPercent<int32> ) > pMove->_accuracy;
        if ( bMissedByAccuracy )
        {
            pushEvent( MonsterBattleEvent::Type::Missed, position, 0, pMove->_id );
            return;
        }

        const bool bSelfStat = pMove->_statStages != 0 && pMove->_statTarget == MonsterEffectTarget::Self;
        if ( pMove->isDamaging() )
        {
            const MonsterInstance& defender       = getActive( foePosition );
            const float32          typeMultiplier = computeTypeMultiplier( pMove->_type, defender );
            if ( typeMultiplier <= 0.0f )
            {
                pushEvent( MonsterBattleEvent::Type::Immune, foePosition, 0, pMove->_id, 0.0f );
                return;
            }
            const bool         bPhysical = pMove->_category == MonsterMoveCategory::Physical;
            MonsterDamageInput input;
            input._bCritical         = _random.nextInt( 1, computeCriticalDivisor( getRules(), pMove->_critStage ) ) == 1;
            input._randomPercent     = _random.nextInt( getRules()._rollMinPercent, constant::ratio::kPercent<int32> );
            input._level             = attacker._level;
            input._power             = computePower( attacker, *pMove );
            input._attack            = computeStatWithStage( position, attacker, bPhysical ? MonsterStat::Attack : MonsterStat::SpecialAttack, input._bCritical, true );
            input._defense           = computeStatWithStage( foePosition, defender, bPhysical ? MonsterStat::Defense : MonsterStat::SpecialDefense, input._bCritical, false );
            input._typeMultiplier    = typeMultiplier;
            input._weatherMultiplier = computeWeatherMultiplier( pMove->_type );
            input._bStab             = MonsterBattleInternal::isSpeciesStab( *_pCatalog, attacker, pMove->_type );
            input._bBurned           = bPhysical && attacker._status == MonsterStatus::Burn;
            if ( input._bCritical )
                pushEvent( MonsterBattleEvent::Type::Critical, position, 0, pMove->_id );
            applyDamage( foePosition, computeDamage( getRules(), input ), MonsterBattleEvent::Type::Damage, pMove->_id, typeMultiplier );
            const bool bFoeFainted = getActive( foePosition ).isFainted(); // 쓰러진 자리는 `handleFaint` 가 비울 수 있다
            if ( bFoeFainted )
            {
                // 쓰는 쪽 능력 변화(인파이트의 방어 하락)는 상대가 쓰러져도 건다(3 세대 이후). 상대 대상 효과만 건너뛴다.
                if ( bSelfStat && _random.nextInt( 1, constant::ratio::kPercent<int32> ) <= pMove->_statChance )
                    applyStatChange( position, pMove->_changedStat, pMove->_statStages );
                handleFaint( foePosition );
            }
            // 반동이 있어 서로 발버둥만 쳐도 전투가 끝난다. 상대를 쓰러뜨려 이긴 뒤에는 받지 않는다.
            if ( bStruggle && _result == MatchResult::Ongoing )
            {
                applyDamage( position, MathUtil::max( 1, attacker.getMaxHP() / getRules()._struggleRecoilDivisor ), MonsterBattleEvent::Type::Damage, pMove->_id );
                if ( attacker.isFainted() )
                    handleFaint( position );
            }
            if ( bStruggle || bFoeFainted )
                return;
        }

        const bool bStatusProcs = pMove->_status != MonsterStatus::None && pMove->_statusChance > 0 && _random.nextInt( 1, constant::ratio::kPercent<int32> ) <= pMove->_statusChance;
        if ( bStatusProcs )
            applyStatus( foePosition, pMove->_status );
        if ( pMove->_statStages != 0 && _random.nextInt( 1, constant::ratio::kPercent<int32> ) <= pMove->_statChance )
            applyStatChange( bSelfStat ? position : foePosition, pMove->_changedStat, pMove->_statStages );
    }

    void MonsterBattle::executeBall( float32 ballMultiplier )
    {
        MonsterInstance&         target   = getActiveMutable( kEnemyTeam );
        const MonsterSpeciesDef* pSpecies = _pCatalog->findSpecies( target._speciesID );
        const int32              rate     = pSpecies != nullptr ? pSpecies->_catchRate : 1;
        const CaptureResult      result   = computeCapture( getRules(), target.getMaxHP(), target._hp, rate, ballMultiplier, target._status, _random );
        for ( int32 shake = 1; shake <= result._shakes; ++shake )
        {
            pushEvent( MonsterBattleEvent::Type::CaptureShake, kEnemyTeam, shake, target._speciesID );
        }
        if ( result._bCaught == false )
        {
            pushEvent( MonsterBattleEvent::Type::BrokeFree, kEnemyTeam, result._shakes, target._speciesID );
            return;
        }
        _captured = target;
        pushEvent( MonsterBattleEvent::Type::Captured, kEnemyTeam, 0, target._speciesID );
        _result = MatchResult::Win;
    }

    void MonsterBattle::executeRun()
    {
        // 3세대 도망 공식이다. 내 스피드가 상대 이상이면 반드시 도망치고, 아니면 F = ⌊A × 128 / B⌋ + 30 × 시도 횟수 를 0..255 와 비교한다(수치는 `<Rules>`).
        const MonsterBattleRules& rules       = getRules();
        const int32               playerSpeed = MathUtil::max( 1, getActive( kPlayerTeam ).getStat( MonsterStat::Speed ) );
        const int32               foeSpeed    = MathUtil::max( 1, getActive( kEnemyTeam ).getStat( MonsterStat::Speed ) );
        ++_escapeAttempts;
        bool bEscaped = playerSpeed >= foeSpeed;
        if ( bEscaped == false )
        {
            const int32 odds = playerSpeed * rules._escapeSpeedFactor / foeSpeed + rules._escapePerAttempt * ( _escapeAttempts - 1 );
            bEscaped         = odds >= rules._escapeRollRange || _random.nextInt( 0, rules._escapeRollRange - 1 ) < odds;
        }
        if ( bEscaped == false )
        {
            pushEvent( MonsterBattleEvent::Type::EscapeFailed, kPlayerTeam, _escapeAttempts );
            return;
        }
        pushEvent( MonsterBattleEvent::Type::Escaped, kPlayerTeam, _escapeAttempts );
        _result = MatchResult::Fled;
    }

    void MonsterBattle::switchTo( int32 position, int32 partyIndex )
    {
        if ( isSwitchTarget( computeTeam( position ), partyIndex ) == false )
            return;
        PositionState& entry = _arrPosition[position];
        // 능력 변화는 나간 개체와 함께 사라지고, 맹독의 n 은 1로 돌아간다.
        MonsterInstance& leaving = getActiveMutable( position );
        if ( leaving._status == MonsterStatus::Toxic )
            leaving._statusTurns = 1;
        for ( int32& stage : entry._arrStage )
        {
            stage = 0;
        }
        entry._activeIndex  = partyIndex;
        entry._bNeedsSwitch = false;
        pushEvent( MonsterBattleEvent::Type::Switched, position, partyIndex, getActive( position )._speciesID );
        applyEnterTrait( position );
    }

    bool MonsterBattle::switchFainted( int32 position, int32 partyIndex )
    {
        const bool bInvalidSwitchRequest = isPositionUsed( position ) == false || _arrPosition[position]._bNeedsSwitch == false;
        if ( bInvalidSwitchRequest )
            return false;
        if ( isSwitchTarget( computeTeam( position ), partyIndex ) == false )
            return false;
        switchTo( position, partyIndex );
        return true;
    }

    void MonsterBattle::applyStatus( int32 targetPosition, MonsterStatus status )
    {
        MonsterInstance& target = getActiveMutable( targetPosition );
        if ( target.isFainted() || target._status != MonsterStatus::None )
            return;
        if ( _pCatalog->isStatusImmune( status, MonsterBattleInternal::findTypes( *_pCatalog, target ) ) )
            return;
        target._status      = status;
        target._statusTurns = 0;
        if ( status == MonsterStatus::Sleep )
            target._statusTurns = _random.nextInt( 1, getRules()._maxSleepTurns );
        else if ( status == MonsterStatus::Toxic )
            target._statusTurns = 1;
        pushEvent( MonsterBattleEvent::Type::StatusApplied, targetPosition, static_cast<int32>( status ), hashed_string( EnumNameCache::getEnumName( status ) ) );
    }

    void MonsterBattle::applyStatChange( int32 targetPosition, MonsterStat stat, int32 stages )
    {
        if ( getActive( targetPosition ).isFainted() )
            return;
        int32&      stage  = _arrPosition[targetPosition]._arrStage[static_cast<size_t>( stat )];
        const int32 before = stage;
        stage              = MathUtil::clamp( stage + stages, kMinStage, kMaxStage );
        pushEvent( MonsterBattleEvent::Type::StatChanged, targetPosition, stage - before,
                   hashed_string( EnumNameCache::getEnumName( stat ) ) );
    }

    void MonsterBattle::applyDamage( int32 position, int32 amount, MonsterBattleEvent::Type type, const hashed_string& id, float32 multiplier )
    {
        MonsterInstance& target = getActiveMutable( position );
        const int32      dealt  = DepletionUtil::take( target._hp, amount )._taken;
        pushEvent( type, position, dealt, id, multiplier );

        const MonsterTraitDef* const pHeld    = _pCatalog->findTrait( target._heldItemID );
        const bool                   bLowHeal = pHeld != nullptr && pHeld->_effect == MonsterTraitEffect::LowHPHeal;
        const bool                   bLowHP   = target.isFainted() == false && target._hp * MonsterBattleInternal::kHalf <= target.getMaxHP();
        if ( bLowHeal && bLowHP )
        {
            healByTrait( position, *pHeld );
            target._heldItemID = hashed_string{};
        }
    }

    const MonsterTraitDef* MonsterBattle::findActiveTrait( const MonsterInstance& monster, MonsterTraitEffect effect, const hashed_string& type ) const
    {
        const MonsterSpeciesDef* const pSpecies = _pCatalog->findSpecies( monster._speciesID );
        const hashed_string            arrTraitID[]{ pSpecies != nullptr ? pSpecies->_traitID : hashed_string{}, monster._heldItemID };
        for ( const hashed_string& traitID : arrTraitID )
        {
            const MonsterTraitDef* const pTrait = _pCatalog->findTrait( traitID );
            const bool                   bMatch = pTrait != nullptr && pTrait->_effect == effect && ( pTrait->_type.empty() || pTrait->_type == type );
            if ( bMatch )
                return pTrait;
        }
        return nullptr;
    }

    int32 MonsterBattle::computePower( const MonsterInstance& attacker, const MonsterMoveDef& move ) const
    {
        const MonsterTraitDef* const pBoost = findActiveTrait( attacker, MonsterTraitEffect::PowerBoost, move._type );
        return pBoost != nullptr ? move._power * pBoost->_value / constant::ratio::kPercent<int32> : move._power;
    }

    void MonsterBattle::applyEnterTrait( int32 position )
    {
        const MonsterTraitDef* const pTrait = findActiveTrait( getActive( position ), MonsterTraitEffect::EnterStatChange, hashed_string{} );
        if ( pTrait == nullptr )
            return;
        pushEvent( MonsterBattleEvent::Type::TraitTriggered, position, 0, pTrait->_id );
        const int32 foeTeam = 1 - computeTeam( position );
        for ( int32 slot = 0; slot < _slotCount; ++slot )
        {
            if ( isStanding( computePosition( foeTeam, slot ) ) )
                applyStatChange( computePosition( foeTeam, slot ), pTrait->_changedStat, pTrait->_stages );
        }
    }

    void MonsterBattle::healByTrait( int32 position, const MonsterTraitDef& trait )
    {
        MonsterInstance& monster = getActiveMutable( position );
        const int32      healed  = DepletionUtil::restore( monster._hp, MathUtil::max( 1, monster.getMaxHP() / trait._value ), monster.getMaxHP() );
        if ( healed <= 0 )
            return;
        pushEvent( MonsterBattleEvent::Type::TraitTriggered, position, healed, trait._id );
    }

    void MonsterBattle::handleFaint( int32 position )
    {
        const int32            team    = computeTeam( position );
        const MonsterInstance& fainted = getActive( position );
        pushEvent( MonsterBattleEvent::Type::Fainted, position, 0, fainted._speciesID );
        if ( team == kEnemyTeam )
        {
            // 서 있는 자리마다 온전한 몫을 준다(6 세대 이후의 경험치 분배).
            for ( int32 slot = 0; slot < _slotCount; ++slot )
            {
                if ( isStanding( computePosition( kPlayerTeam, slot ) ) )
                    awardXP( computePosition( kPlayerTeam, slot ), fainted );
            }
        }

        if ( findFirstUsable( team ).has_value() == false )
        {
            _result = team == kPlayerTeam ? MatchResult::Lose : MatchResult::Win;
            return;
        }
        PositionState& entry = _arrPosition[position];
        entry._action        = MonsterAction{};
        int32 awaitingCount  = 0;
        for ( int32 slot = 0; slot < _slotCount; ++slot )
        {
            if ( _arrPosition[computePosition( team, slot )]._bNeedsSwitch )
                ++awaitingCount;
        }
        if ( countSwitchTargets( team ) > awaitingCount )
            entry._bNeedsSwitch = true;
        else
            entry = PositionState{}; // 채울 개체가 없는 자리는 비운다(2:2 에서만 온다)
    }

    void MonsterBattle::awardXP( int32 position, const MonsterInstance& defeated )
    {
        const MonsterSpeciesDef* pDefeated = _pCatalog->findSpecies( defeated._speciesID );
        if ( pDefeated == nullptr )
            return;
        MonsterInstance& winner = getActiveMutable( position );
        const int64      amount = MonsterInstance::computeXPYield( *pDefeated, defeated._level, _bWild == SW_FALSE );
        pushEvent( MonsterBattleEvent::Type::ExpGained, position, static_cast<int32>( amount ), winner._speciesID );
        MonsterInstance::addEffortValues( *_pCatalog, winner, *pDefeated );

        vector<MonsterInstance::GrowthEvent> listGrowth;
        (void)MonsterInstance::addXP( *_pCatalog, winner, amount, listGrowth );
        for ( const MonsterInstance::GrowthEvent& growth : listGrowth )
        {
            MonsterBattleEvent::Type type = MonsterBattleEvent::Type::LevelUp;
            if ( growth._type == MonsterInstance::GrowthEvent::Type::LearnedMove )
                type = MonsterBattleEvent::Type::LearnedMove;
            else if ( growth._type == MonsterInstance::GrowthEvent::Type::MoveLearnBlocked )
                type = MonsterBattleEvent::Type::MoveLearnBlocked;
            else if ( growth._type == MonsterInstance::GrowthEvent::Type::CanEvolve )
                continue; // 진화는 전투 뒤에 게임이 조건을 다시 보고 한다(`MonsterInstance::findEvolution`)
            pushEvent( type, position, growth._level, growth._id );
            _eventBuffer.getLast()._partyIndex = _arrPosition[position]._activeIndex;
        }
    }

    void MonsterBattle::applyEndOfRound()
    {
        const MonsterBattleRules& rules    = getRules();
        const MonsterWeatherDef*  pWeather = _weatherID.empty() ? nullptr : _pCatalog->findWeather( _weatherID );
        for ( int32 position = 0; position < kTeamCount * _slotCount && _result == MatchResult::Ongoing; ++position )
        {
            if ( _arrPosition[position]._bNeedsSwitch || isStanding( position ) == false )
                continue;
            const bool bWeatherChips = pWeather != nullptr && pWeather->_chipDivisor > 0 &&
                                       MonsterCollectorCatalog::hasSharedType( MonsterBattleInternal::findTypes( *_pCatalog, getActive( position ) ), pWeather->_listChipImmuneType ) == false;
            if ( bWeatherChips )
                applyDamage( position, MathUtil::max( 1, getActive( position ).getMaxHP() / pWeather->_chipDivisor ), MonsterBattleEvent::Type::WeatherDamage, _weatherID );

            MonsterInstance& monster = getActiveMutable( position );
            const int32      maxHP   = monster.getMaxHP();
            if ( monster.isFainted() == false )
            {
                optional<int32> statusDamage;
                if ( monster._status == MonsterStatus::Poison )
                {
                    statusDamage = maxHP / rules._poisonDivisor;
                }
                else if ( monster._status == MonsterStatus::Burn )
                {
                    statusDamage = maxHP / rules._burnDivisor;
                }
                else if ( monster._status == MonsterStatus::Toxic )
                {
                    const int32 counter  = MathUtil::clamp( monster._statusTurns, 1, rules._toxicMaxTurns );
                    monster._statusTurns = counter + 1;
                    statusDamage         = maxHP * counter / rules._toxicDivisor;
                }
                if ( statusDamage.has_value() )
                    applyDamage( position, MathUtil::max( 1, *statusDamage ), MonsterBattleEvent::Type::StatusDamage, hashed_string( EnumNameCache::getEnumName( monster._status ) ) );
            }
            if ( getActive( position ).isFainted() )
            {
                handleFaint( position );
                continue;
            }
            const MonsterTraitDef* const pHeal = findActiveTrait( getActive( position ), MonsterTraitEffect::EndOfRoundHeal, hashed_string{} );
            if ( pHeal != nullptr )
                healByTrait( position, *pHeal );
        }

        if ( _weatherTurns <= 0 )
            return;
        --_weatherTurns;
        if ( _weatherTurns == 0 )
        {
            pushEvent( MonsterBattleEvent::Type::WeatherEnded, kPlayerTeam, 0, _weatherID );
            _weatherID = hashed_string{};
        }
    }

    int32 MonsterBattle::computeDamage( const MonsterBattleRules& rules, const MonsterDamageInput& input )
    {
        if ( input._power <= 0 || input._typeMultiplier <= 0.0f )
            return 0;
        const int64 attack  = MathUtil::max( 1, input._attack );
        const int64 defense = MathUtil::max( 1, input._defense );
        int64       damage  = ( ( rules._levelFactor * static_cast<int64>( input._level ) / rules._levelDivisor + rules._levelBase ) * input._power * attack / defense ) / rules._powerDivisor + rules._damageBase;
        damage              = static_cast<int64>( static_cast<float64>( damage ) * static_cast<float64>( input._weatherMultiplier ) );
        if ( input._bCritical )
            damage = damage * rules._critPercent / constant::ratio::kPercent<int32>;
        damage = damage * MathUtil::clamp( input._randomPercent, rules._rollMinPercent, constant::ratio::kPercent<int32> ) / constant::ratio::kPercent<int32>;
        if ( input._bStab )
            damage = damage * rules._stabPercent / constant::ratio::kPercent<int32>;
        damage = static_cast<int64>( static_cast<float64>( damage ) * static_cast<float64>( input._typeMultiplier ) );
        if ( input._bBurned )
            damage /= rules._burnAttackDivisor;
        return static_cast<int32>( MathUtil::clamp<int64>( damage, 1, MathUtil::kMaxInt32 ) );
    }

    MonsterBattle::CaptureResult MonsterBattle::computeCapture( const MonsterBattleRules& rules, int32 maxHP, int32 hp, int32 catchRate, float32 ballMultiplier, MonsterStatus status, DeterministicRandom32& random )
    {
        CaptureResult result;
        const int64   safeMaxHP   = MathUtil::max( 1, maxHP );
        const int64   safeHP      = MathUtil::clamp<int64>( hp, 1, safeMaxHP );
        const int64   scaledMaxHP = rules._captureMaxHPFactor * safeMaxHP;
        const int64   rate        = ( scaledMaxHP - rules._captureHPFactor * safeHP ) * MathUtil::clamp( catchRate, 1, rules._captureMaxRate );
        float64       catchValue  = MathUtil::floor( static_cast<float64>( rate ) * static_cast<float64>( ballMultiplier ) / static_cast<float64>( scaledMaxHP ) );
        if ( status == MonsterStatus::Sleep || status == MonsterStatus::Freeze )
            catchValue *= static_cast<float64>( rules._captureHelplessScale );
        else if ( status != MonsterStatus::None )
            catchValue *= static_cast<float64>( rules._captureStatusScale );
        result._catchValue      = static_cast<int32>( MathUtil::max( 1.0, MathUtil::floor( catchValue ) ) );
        const int32 shownShakes = rules._captureShakeCount - 1;
        if ( result._catchValue >= rules._captureMaxRate )
        {
            result._shakeChance = rules._captureRollRange;
            result._shakes      = shownShakes;
            result._bCaught     = true;
            return result;
        }
        const float64 range = static_cast<float64>( rules._captureRollRange );
        const float64 ratio = range * static_cast<float64>( rules._captureMaxRate ) / static_cast<float64>( result._catchValue );
        const float64 inner = MathUtil::floor( MathUtil::sqrt( MathUtil::floor( MathUtil::sqrt( MathUtil::floor( ratio ) ) ) ) );
        const float64 outer = ( range - 1.0 ) * MathUtil::sqrt( MathUtil::sqrt( range ) );
        result._shakeChance = MathUtil::roundToIntClamped<int32>( MathUtil::floor( outer / MathUtil::max( 1.0, inner ) ) );
        int32 passed        = 0;
        for ( int32 check = 0; check < rules._captureShakeCount; ++check )
        {
            if ( random.nextInt( 0, rules._captureRollRange - 1 ) >= result._shakeChance )
                break;
            ++passed;
        }
        result._bCaught = passed == rules._captureShakeCount;
        result._shakes  = MathUtil::min( passed, shownShakes );
        return result;
    }

    float32 MonsterBattle::computeStageMultiplier( const MonsterBattleRules& rules, int32 stage )
    {
        const int32   clamped = MathUtil::clamp( stage, kMinStage, kMaxStage );
        const float32 base    = static_cast<float32>( rules._stageBase );
        if ( clamped >= 0 )
            return ( base + static_cast<float32>( clamped ) ) / base;
        return base / ( base - static_cast<float32>( clamped ) );
    }

    int32 MonsterBattle::computeCriticalDivisor( const MonsterBattleRules& rules, int32 critStage )
    {
        const size_t stage = static_cast<size_t>( MathUtil::max( 0, critStage ) );
        return stage < rules._listCritDivisor.size() ? rules._listCritDivisor[stage] : 1;
    }

    float32 MonsterBattle::computeTypeMultiplier( const hashed_string& moveType, const MonsterInstance& defender ) const
    {
        if ( moveType.empty() )
            return 1.0f;
        if ( findActiveTrait( defender, MonsterTraitEffect::TypeImmunity, moveType ) != nullptr )
            return 0.0f;
        return _pChart->computeMultiplier( moveType, MonsterBattleInternal::findTypes( *_pCatalog, defender ) );
    }

    float32 MonsterBattle::computeExpectedDamage( int32 attackerPosition, const MonsterInstance& attacker, const hashed_string& moveID, int32 defenderPosition,
                                                  const MonsterInstance& defender ) const
    {
        const MonsterMoveDef* pMove = _pCatalog->findMove( moveID );
        if ( pMove == nullptr || pMove->isDamaging() == false )
            return 0.0f;
        const bool         bPhysical = pMove->_category == MonsterMoveCategory::Physical;
        MonsterDamageInput input;
        input._level                          = attacker._level;
        input._power                          = computePower( attacker, *pMove );
        input._attack                         = computeStatWithStage( attackerPosition, attacker, bPhysical ? MonsterStat::Attack : MonsterStat::SpecialAttack, false, true );
        input._defense                        = computeStatWithStage( defenderPosition, defender, bPhysical ? MonsterStat::Defense : MonsterStat::SpecialDefense, false, false );
        input._typeMultiplier                 = computeTypeMultiplier( pMove->_type, defender );
        input._weatherMultiplier              = computeWeatherMultiplier( pMove->_type );
        input._bStab                          = MonsterBattleInternal::isSpeciesStab( *_pCatalog, attacker, pMove->_type );
        input._bBurned                        = bPhysical && attacker._status == MonsterStatus::Burn;
        const MonsterBattleRules& rules       = getRules();
        const float32             averageRoll = static_cast<float32>( rules._rollMinPercent + constant::ratio::kPercent<int32> ) / static_cast<float32>( MonsterBattleInternal::kHalf * constant::ratio::kPercent<int32> );
        const float32             average     = static_cast<float32>( computeDamage( rules, input ) ) * averageRoll;
        const float32             accuracy    = pMove->_accuracy > 0 ? static_cast<float32>( pMove->_accuracy ) / static_cast<float32>( constant::ratio::kPercent<int32> ) : 1.0f;
        return average * accuracy;
    }

    float32 MonsterBattle::computeEffectiveSpeed( int32 position ) const
    {
        const MonsterInstance& monster = getActive( position );
        float32                speed   = static_cast<float32>( monster.getStat( MonsterStat::Speed ) ) * computeStageMultiplier( getRules(), getStage( position, MonsterStat::Speed ) );
        if ( monster._status == MonsterStatus::Paralysis )
            speed *= getRules()._paralysisSpeedScale;
        return speed;
    }

    int32 MonsterBattle::computeStatWithStage( int32 position, const MonsterInstance& monster, MonsterStat stat, bool bCritical, bool bAttacker ) const
    {
        int32 stage = 0 <= position && position < kPositionCount ? getStage( position, stat ) : 0;
        // 급소는 쓰는 쪽의 떨어진 공격과 받는 쪽의 오른 방어를 무시한다.
        const bool bLoweredAttack = bAttacker && stage < 0;
        const bool bRaisedDefense = bAttacker == false && stage > 0;
        const bool bIgnoredStage  = bLoweredAttack || bRaisedDefense;
        if ( bCritical && bIgnoredStage )
            stage = 0;
        return MathUtil::max( 1, static_cast<int32>( static_cast<float32>( monster.getStat( stat ) ) * computeStageMultiplier( getRules(), stage ) ) );
    }

    float32 MonsterBattle::computeWeatherMultiplier( const hashed_string& moveType ) const
    {
        const bool bNoWeatherMultiplier = _weatherID.empty() || moveType.empty();
        if ( bNoWeatherMultiplier )
            return 1.0f;
        const MonsterWeatherDef* pWeather = _pCatalog->findWeather( _weatherID );
        if ( pWeather == nullptr )
            return 1.0f;
        if ( pWeather->_boostedType == moveType )
            return getRules()._weatherBoostScale;
        if ( pWeather->_weakenedType == moveType )
            return getRules()._weatherPenaltyScale;
        return 1.0f;
    }

    optional<int32> MonsterBattle::findFirstUsable( int32 team ) const
    {
        const vector<MonsterInstance>& listMonster = _arrTeam[team]._listMonster;
        for ( int32 index = 0; index < static_cast<int32>( listMonster.size() ); ++index )
        {
            if ( listMonster[static_cast<size_t>( index )].isFainted() == false )
                return index;
        }
        return nullopt;
    }

    bool MonsterBattle::isSwitchTarget( int32 team, int32 partyIndex ) const
    {
        const MonsterInstance* const pMonster = VectorUtil::findAt( _arrTeam[team]._listMonster, partyIndex );
        if ( pMonster == nullptr || pMonster->isFainted() )
            return false;
        for ( int32 slot = 0; slot < _slotCount; ++slot )
        {
            if ( _arrPosition[computePosition( team, slot )]._activeIndex == partyIndex )
                return false;
        }
        return true;
    }

    int32 MonsterBattle::countSwitchTargets( int32 team ) const
    {
        int32 count = 0;
        for ( int32 index = 0; index < static_cast<int32>( _arrTeam[team]._listMonster.size() ); ++index )
        {
            if ( isSwitchTarget( team, index ) )
                ++count;
        }
        return count;
    }

    void MonsterBattle::pushEvent( MonsterBattleEvent::Type type, int32 position, int32 value, const hashed_string& id, float32 multiplier )
    {
        MonsterBattleEvent event;
        event._type       = type;
        event._position   = position;
        event._value      = value;
        event._id         = id;
        event._multiplier = multiplier;
        _eventBuffer.push( event );
    }

    void MonsterBattle::pollEvents( vector<MonsterBattleEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void MonsterBattle::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 양쪽 · 난수 · 잡은 개체 · 턴 순서도 반사 칸이다. 능력 변화 범위는 칸의 `PROPERTY( Min · Max )`, 행동 종류는 열거자 검사가 지킨다
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 개체의 칸 사이 검사는 읽기 검사(`MonsterInstance::validateRead`)가 원소마다 했다. 카탈로그 검사만 손으로 한다
        for ( const TeamState& team : _arrTeam )
        {
            for ( const MonsterInstance& monster : team._listMonster )
            {
                io.validate( monster.isKnownTo( *_pCatalog ) );
            }
        }
        // 날씨가 없으면 턴도 0 이고, 있으면 남은 턴이거나 끝없음(-1)이다.
        io.validate( _weatherID.empty() ? _weatherTurns == 0 : ( _pCatalog->findWeather( _weatherID ) != nullptr && ( _weatherTurns == kEndlessWeather || _weatherTurns > 0 ) ) );
        io.validate( isCaptured() == false || ( _result == MatchResult::Win && _captured.isKnownTo( *_pCatalog ) ) );
        for ( int32 position = 0; position < kPositionCount; ++position )
        {
            io.validate( isPositionStateValid( position ) );
        }
        // 진행 중인 편에는 서 있거나 채우기를 기다리는 자리가 있다.
        for ( int32 team = 0; team < kTeamCount && isInProgress(); ++team )
        {
            io.validate( countStanding( team ) > 0 || findSwitchPosition( team ).has_value() );
        }
        _eventBuffer.clear();
    }

} // namespace sw
