#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct AIDirectorInternal
        {
            static constexpr const utf8* kArrBlockName[] = { "weight", "pacing", "cooldown", "maxCount", "cycle", "minTime", "intensity", "area", "condition", "cost" };
            /** @brief 스폰 감독의 씨앗을 감독 씨앗에서 떼어 낼 때 섞는 값입니다(같은 씨앗이 두 수열에서 같은 수를 내지 않게). */
            static constexpr uint32 kSpawnSeedSalt = 0x5bd1e995u;

            static float32 identityWeight( float32 weight ) { return weight; }

            static void finishRead( void* pValuePointer ) { static_cast<AIDirector*>( pValuePointer )->finishStateRead(); }
        };
    } // namespace

    // 감독을 칸으로 든 형식(키트 · 샘플)의 상태 읽기도 쌓인 알림 · 추적을 버리게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::AIDirector, AIDirector, &AIDirectorInternal::finishRead );
} // namespace sw

namespace sw
{
    void AIDirectorContext::fillFromClock( const WorldClock& clock )
    {
        _condition._day         = clock.getDay();
        _condition._dayOfSeason = clock.getDayOfSeason();
        _condition._season      = clock.getSeasonName();
        _condition._phase       = clock.getDayPhase();
    }

    const utf8* AIDirectorBlock::getName( uint32 bitIndex )
    {
        return bitIndex < kCount ? AIDirectorInternal::kArrBlockName[bitIndex] : "?";
    }

    AIDirector::AIDirector()
        : _context{}
        , _eventBuffer{}
        , _listTrace{}
        , _listScratchWeight{}
        , _pProfile{ nullptr }
        , _pSpawnTable{ nullptr }
        , _pCustomModel{ nullptr }
        , _seed{ GameRandom::kDefaultSeed }
    {
    }

    void AIDirector::initialize( const AIDirectorProfile* pProfile, const SpawnTable* pSpawnTable, uint32 seed )
    {
        _pProfile          = pProfile;
        _pSpawnTable       = pSpawnTable;
        _seed              = seed;
        _profilePhaseCount = pProfile != nullptr ? static_cast<int32>( pProfile->getPhases().size() ) : 0;
        _builtinModel.initialize( pProfile != nullptr ? &pProfile->getIntensity() : nullptr );
        restart();
    }

    void AIDirector::restart()
    {
        _random.setSeed( _seed );
        _builtinModel.reset();
        const uint32 spawnSeed = _seed ^ AIDirectorInternal::kSpawnSeedSalt;
        _spawnDirector.initialize( _pSpawnTable, spawnSeed != 0 ? spawnSeed : GameRandom::kDefaultSeed ); // 시드가 소금값이면 0(난수의 고정점)이 된다. 나온 스폰 수열을 지키려고 deriveSeed 로 바꾸지 않는다
        _eventBuffer.clear();
        _listTrace.clear();
        _time       = 0.0f;
        _phaseTime  = 0.0f;
        _intensity  = 0.0f;
        _pickSerial = 0;
        _phaseIndex = constant::invalid_index::kInt32;
        _cycle      = 0;
        _listPoolState.clear();
        if ( _pProfile == nullptr || _pProfile->getPhases().empty() )
            return;
        for ( const AIDirectorPoolDef& pool : _pProfile->getPools() )
        {
            PoolState state;
            state._listEncounter.resize( pool._listEncounter.size() );
            state._interval.start( pool._intervalSeconds ); // 첫 뽑기도 한 간격 뒤다(예산 풀은 쓰지 않는다)
            _listPoolState.push_back( state );
        }
        enterPhase( _pProfile->getStartPhaseIndex().value(), -1 ); // 읽은 프로필은 시작 단계가 늘 있다
    }

    IAIDirectorIntensityModel& AIDirector::getModel()
    {
        if ( _pCustomModel != nullptr )
            return *_pCustomModel;
        return _builtinModel;
    }

    const IAIDirectorIntensityModel& AIDirector::getIntensityModel() const
    {
        if ( _pCustomModel != nullptr )
            return *_pCustomModel;
        return _builtinModel;
    }

    hashed_string AIDirector::getPhase() const
    {
        return _pProfile != nullptr && _phaseIndex >= 0 ? _pProfile->getPhases()[static_cast<size_t>( _phaseIndex )]._id : hashed_string{};
    }

    float32 AIDirector::getPoolBudget( int32 poolIndex ) const
    {
        return 0 <= poolIndex && poolIndex < static_cast<int32>( _listPoolState.size() ) ? _listPoolState[static_cast<size_t>( poolIndex )]._budget : 0.0f;
    }

    optional<int32> AIDirector::findPoolIndex( const hashed_string& poolID ) const
    {
        if ( _pProfile == nullptr )
            return nullopt;
        const vector<AIDirectorPoolDef>& listPool = _pProfile->getPools();
        return VectorUtil::findIndexBy<&AIDirectorPoolDef::_id, int32>( listPool, poolID );
    }

    void AIDirector::update( float32 deltaTime )
    {
        // NaN 은 `< 0` 을 빠져 시계 · 긴장도 · 예산을 NaN 으로 만든다(그 뒤 단계 조건이 모두 거짓이 된다)
        const bool bCannotUpdate = _pProfile == nullptr || _phaseIndex < 0 || MathUtil::isFinite( deltaTime ) == false || deltaTime < 0.0f;
        if ( bCannotUpdate )
            return;
        IAIDirectorIntensityModel& model = getModel();
        model.update( deltaTime );
        _time += deltaTime;
        _phaseTime += deltaTime;
        _intensity = model.getIntensity();

        for ( int32 transition = 0; transition < kMaxTransitionsPerUpdate; ++transition )
        {
            const optional<int32> exitIndex = findSatisfiedExit();
            if ( exitIndex.has_value() == false )
                break;
            const AIDirectorPhaseDef& phase = _pProfile->getPhases()[static_cast<size_t>( _phaseIndex )];
            enterPhase( *phase._listExit[static_cast<size_t>( *exitIndex )]._toIndex, *exitIndex ); // 만족한 길은 대상이 있다(`bTarget`)
        }
        updateSpawns( deltaTime );
        updatePools( deltaTime );
    }

    optional<int32> AIDirector::findSatisfiedExit() const
    {
        const AIDirectorPhaseDef&        phase       = _pProfile->getPhases()[static_cast<size_t>( _phaseIndex )];
        const optional<float32>          calmSeconds = getIntensityModel().getCalmSeconds();
        const vector<AIDirectorExitDef>& listExit    = phase._listExit;
        for ( size_t exitIndex = 0; exitIndex < listExit.size(); ++exitIndex )
        {
            const AIDirectorExitDef& exit               = listExit[exitIndex];
            const bool               bTime              = exit._minTimeSeconds.toSecondsFloat32() <= _phaseTime;
            const bool               bAbove             = exit._intensityAbove.has_value() == false || _intensity >= *exit._intensityAbove;
            const bool               bBelow             = exit._intensityBelow.has_value() == false || _intensity <= *exit._intensityBelow;
            const bool               bCalm              = calmSeconds.has_value() == false || exit._calmForSeconds.toSecondsFloat32() <= *calmSeconds;
            const bool               bTarget            = exit._toIndex.has_value();
            const bool               bExitConditionsMet = bTime && bAbove && bBelow && bCalm && bTarget;
            if ( bExitConditionsMet )
                return static_cast<int32>( exitIndex );
        }
        return nullopt;
    }

    bool AIDirector::forcePhase( const hashed_string& phaseID )
    {
        const optional<int32> phaseIndex = _pProfile != nullptr ? _pProfile->findPhaseIndex( phaseID ) : optional<int32>{};
        if ( phaseIndex.has_value() == false )
            return false;
        enterPhase( *phaseIndex, constant::invalid_index::kInt32 );
        return true;
    }

    void AIDirector::enterPhase( int32 phaseIndex, int32 exitIndex )
    {
        const vector<AIDirectorPhaseDef>& listPhase     = _pProfile->getPhases();
        const hashed_string               previousPhase = _phaseIndex >= 0 ? listPhase[static_cast<size_t>( _phaseIndex )]._id : hashed_string{};
        const bool                        bLoopedBack   = _phaseIndex >= 0 && _pProfile->getStartPhaseIndex() == phaseIndex;
        _phaseIndex                                     = phaseIndex;
        _phaseTime                                      = 0.0f;
        // 바퀴 수 · 고른 수는 상한(`_minCycle` · 발동 상한)과 견주기만 하므로 int32 끝에서 멈춘다(세이브에서 읽은 값에 더해 넘치지 않게).
        if ( bLoopedBack && _cycle < MathUtil::kMaxInt32 )
            ++_cycle;
        const AIDirectorPhaseDef& phase = listPhase[static_cast<size_t>( phaseIndex )];
        _spawnDirector.setAllowedTags( phase._listSpawnTag );

        AIDirectorEvent event;
        event._kind      = AIDirectorEventKind::PhaseChanged;
        event._id        = phase._id;
        event._source    = previousPhase;
        event._time      = _time;
        event._intensity = _intensity;
        event._detail    = exitIndex;
        event._count     = _cycle;
        pushEvent( event );

        // 들어선 단계를 기다리는 풀(호드 · 보급)은 이 자리에서 고른다.
        const vector<AIDirectorPoolDef>& listPool = _pProfile->getPools();
        for ( size_t poolIndex = 0; poolIndex < listPool.size(); ++poolIndex )
        {
            const AIDirectorPoolDef& pool               = listPool[poolIndex];
            const bool               bNotPhaseEnterPool = pool._trigger != AIDirectorPoolTrigger::PhaseEnter || pool._phaseIndex != phaseIndex || isPoolActive( pool ) == false;
            if ( bNotPhaseEnterPool )
                continue;
            for ( int32 pick = 0; pick < pool._picks; ++pick )
            {
                if ( isPoolCooledDown( pool, _listPoolState[poolIndex] ) == false )
                    break;
                const optional<int32> encounterIndex = pickEncounter( static_cast<int32>( poolIndex ) );
                if ( encounterIndex.has_value() == false )
                    break;
                emitPick( static_cast<int32>( poolIndex ), *encounterIndex );
            }
        }
    }

    void AIDirector::updateSpawns( float32 deltaTime )
    {
        if ( _pSpawnTable == nullptr )
            return;
        const AIDirectorPhaseDef& phase = _pProfile->getPhases()[static_cast<size_t>( _phaseIndex )];
        // 단계 곡선이 없으면 단계의 배율만 쓴다(`AIDirectorPhaseDef::_spawnCurve` 의 계약 — 곡선은 배율에 곱하는 선택 항이다).
        const auto curveScale = phase._spawnCurve.evaluate( _phaseTime );
        _spawnDirector.setBudgetScale( curveScale.has_value() ? phase._spawnScale * *curveScale : phase._spawnScale );
        (void)_spawnDirector.update( deltaTime );
        pollSpawnEvents();
    }

    bool AIDirector::notifyDespawned( uint32 spawnID )
    {
        const bool bKnown = _spawnDirector.notifyDespawned( spawnID );
        pollSpawnEvents();
        return bKnown;
    }

    void AIDirector::pollSpawnEvents()
    {
        for ( const SpawnEvent& spawn : _spawnDirector.takeEvents() )
        {
            AIDirectorEvent event;
            event._kind      = spawn._kind == SpawnEvent::Kind::Spawned ? AIDirectorEventKind::Spawned : AIDirectorEventKind::Despawned;
            event._id        = spawn._entryID;
            event._source    = getPhase();
            event._time      = _time;
            event._intensity = _intensity;
            event._cost      = spawn._cost;
            event._spawnID   = spawn._spawnID;
            event._count     = 1;
            pushEvent( event );
        }
    }

    bool AIDirector::isPoolActive( const AIDirectorPoolDef& pool ) const
    {
        return pool._listPacing.empty() || VectorUtil::contains( pool._listPacing, getPhase() );
    }

    bool AIDirector::isPoolCooledDown( const AIDirectorPoolDef& pool, const PoolState& state ) const
    {
        return state._lastPickTime.has_value() == false || _time - *state._lastPickTime >= pool._cooldownSeconds.toSecondsFloat32();
    }

    void AIDirector::updatePools( float32 deltaTime )
    {
        const vector<AIDirectorPoolDef>& listPool = _pProfile->getPools();
        for ( size_t poolIndex = 0; poolIndex < listPool.size(); ++poolIndex )
        {
            const AIDirectorPoolDef& pool = listPool[poolIndex];
            // 단계 밖의 풀은 시계 · 예산이 멈춘다 — 쉬는 동안 쌓인 것이 다음 쌓기 단계 첫 프레임에 몰려 나오지 않게.
            if ( isPoolActive( pool ) == false )
                continue;
            if ( pool._trigger == AIDirectorPoolTrigger::Budget )
            {
                updateBudgetPool( static_cast<int32>( poolIndex ), deltaTime );
                continue;
            }
            if ( pool._trigger != AIDirectorPoolTrigger::Interval )
                continue;
            PoolState&  state     = _listPoolState[poolIndex];
            const int32 tickCount = state._interval.updateRepeatCount( GameSeconds{ deltaTime }, pool._intervalSeconds, kMaxPicksPerUpdate );
            for ( int32 tick = 0; tick < tickCount; ++tick )
            {
                if ( isPoolCooledDown( pool, state ) == false || _random.nextChance( pool._chance ) == false )
                    continue;
                const optional<int32> encounterIndex = pickEncounter( static_cast<int32>( poolIndex ) );
                if ( encounterIndex.has_value() )
                    emitPick( static_cast<int32>( poolIndex ), *encounterIndex );
            }
        }
    }

    void AIDirector::updateBudgetPool( int32 poolIndex, float32 deltaTime )
    {
        const AIDirectorPoolDef&  pool       = _pProfile->getPools()[static_cast<size_t>( poolIndex )];
        const AIDirectorPhaseDef& phase      = _pProfile->getPhases()[static_cast<size_t>( _phaseIndex )];
        PoolState&                state      = _listPoolState[static_cast<size_t>( poolIndex )];
        const float32             phaseScale = pool._kind == AIDirectorPoolKind::Reward ? phase._rewardScale : phase._spawnScale;
        const float32             need       = pool._needSignal.empty() ? 0.0f : getIntensityModel().getSignal( pool._needSignal );
        const float32             needScale  = MathUtil::max( 0.0f, 1.0f + pool._needScale * need );
        state._budget                        = MathUtil::min( pool._maxBudget, state._budget + pool._perMinute / static_cast<float32>( constant::time::kSecondsPerMinute ) * phaseScale * needScale * deltaTime );

        for ( int32 pick = 0; pick < kMaxPicksPerUpdate; ++pick )
        {
            if ( isPoolCooledDown( pool, state ) == false )
                break;
            // 다음 것을 미리 골라 두고 예산이 닿으면 낸다 — 싼 것만 계속 나와 비싼 것이 영영 못 나오는 일이 없다(`SpawnDirector` 와 같은 규칙).
            if ( state._pendingIndex >= 0 && computeBlockMask( poolIndex, state._pendingIndex ) != 0 )
                state._pendingIndex = constant::invalid_index::kInt32;
            if ( state._pendingIndex < 0 )
                state._pendingIndex = pickEncounter( poolIndex ).value_or( PoolState::kNoPending );
            if ( state._pendingIndex < 0 )
                break;
            const AIDirectorEncounterDef& encounter = pool._listEncounter[static_cast<size_t>( state._pendingIndex )];
            if ( state._budget < encounter._cost )
                break;
            state._budget -= encounter._cost;
            const int32 encounterIndex = state._pendingIndex;
            state._pendingIndex        = constant::invalid_index::kInt32;
            emitPick( poolIndex, encounterIndex );
        }
    }

    uint32 AIDirector::computeChanceKey( int32 poolIndex, int32 encounterIndex ) const
    {
        const uint32 poolKey = RandomMix::mix32( _seed ^ static_cast<uint32>( poolIndex ) * 0x9e3779b1u );
        return RandomMix::mix32( poolKey ^ static_cast<uint32>( encounterIndex ) * 0x85ebca77u ^ _pickSerial * 0xc2b2ae35u );
    }

    uint32 AIDirector::computeBlockMask( int32 poolIndex, int32 encounterIndex ) const
    {
        const bool bInvalidPoolIndex = _pProfile == nullptr || poolIndex < 0 || poolIndex >= static_cast<int32>( _listPoolState.size() );
        if ( bInvalidPoolIndex )
            return AIDirectorBlock::kWeight;
        const AIDirectorPoolDef& pool = _pProfile->getPools()[static_cast<size_t>( poolIndex )];
        if ( encounterIndex < 0 || encounterIndex >= static_cast<int32>( pool._listEncounter.size() ) )
            return AIDirectorBlock::kWeight;
        const AIDirectorEncounterDef& encounter = pool._listEncounter[static_cast<size_t>( encounterIndex )];
        const EncounterState&         state     = _listPoolState[static_cast<size_t>( poolIndex )]._listEncounter[static_cast<size_t>( encounterIndex )];

        uint32 mask = 0;
        if ( encounter._weight <= 0.0f )
            mask |= AIDirectorBlock::kWeight;
        if ( encounter._listPacing.empty() == false && VectorUtil::contains( encounter._listPacing, getPhase() ) == false )
            mask |= AIDirectorBlock::kPacing;
        if ( state._lastTime.has_value() && _time - *state._lastTime < encounter._cooldownSeconds.toSecondsFloat32() )
            mask |= AIDirectorBlock::kCooldown;
        if ( encounter.canTriggerAgain( state._count ) == false )
            mask |= AIDirectorBlock::kMaxCount;
        if ( _cycle < encounter._minCycle )
            mask |= AIDirectorBlock::kCycle;
        if ( _time < encounter._minTimeSeconds.toSecondsFloat32() )
            mask |= AIDirectorBlock::kTime;
        const bool bBelowMin = _intensity < encounter._minIntensity;
        const bool bAboveMax = encounter.isAboveMaxIntensity( _intensity );
        if ( bBelowMin || bAboveMax )
            mask |= AIDirectorBlock::kIntensity;
        if ( encounter._listArea.empty() == false && VectorUtil::containsIf( encounter._listArea, [this]( const hashed_string& area )
        { return VectorUtil::contains( _context._listAreaTag, area ); } ) == false )
            mask |= AIDirectorBlock::kArea;
        if ( encounter._condition.isEmpty() == false )
        {
            ScheduleConditionContext conditionContext = _context._condition;
            conditionContext._chanceKey               = computeChanceKey( poolIndex, encounterIndex );
            if ( encounter._condition.matches( conditionContext ) == false )
                mask |= AIDirectorBlock::kCondition;
        }
        if ( pool._trigger == AIDirectorPoolTrigger::Budget && encounter._cost > pool._maxBudget )
            mask |= AIDirectorBlock::kCost;
        return mask;
    }

    optional<int32> AIDirector::pickEncounter( int32 poolIndex )
    {
        const AIDirectorPoolDef& pool = _pProfile->getPools()[static_cast<size_t>( poolIndex )];
        _listScratchWeight.clear();
        for ( size_t encounterIndex = 0; encounterIndex < pool._listEncounter.size(); ++encounterIndex )
        {
            const bool bEligible = computeBlockMask( poolIndex, static_cast<int32>( encounterIndex ) ) == 0;
            _listScratchWeight.push_back( bEligible ? pool._listEncounter[encounterIndex]._weight : 0.0f );
        }
        return _random.pickWeightedIndex( _listScratchWeight, &AIDirectorInternal::identityWeight );
    }

    void AIDirector::emitPick( int32 poolIndex, int32 encounterIndex )
    {
        const AIDirectorPoolDef&      pool      = _pProfile->getPools()[static_cast<size_t>( poolIndex )];
        const AIDirectorEncounterDef& encounter = pool._listEncounter[static_cast<size_t>( encounterIndex )];
        PoolState&                    poolState = _listPoolState[static_cast<size_t>( poolIndex )];
        EncounterState&               state     = poolState._listEncounter[static_cast<size_t>( encounterIndex )];
        state._lastTime                         = _time;
        if ( state._count < MathUtil::kMaxInt32 )
            ++state._count;
        poolState._lastPickTime = _time;
        ++_pickSerial;

        AIDirectorEvent event;
        event._kind      = pool._kind == AIDirectorPoolKind::Reward ? AIDirectorEventKind::Reward : AIDirectorEventKind::Encounter;
        event._id        = encounter._id;
        event._effect    = encounter._effect;
        event._source    = pool._id;
        event._time      = _time;
        event._intensity = _intensity;
        event._scale     = encounter._scale;
        event._cost      = pool._trigger == AIDirectorPoolTrigger::Budget ? encounter._cost : 0.0f;
        event._count     = encounter._count;
        pushEvent( event );
    }

    void AIDirector::pushEvent( const AIDirectorEvent& event )
    {
        _eventBuffer.push( event );
        if constexpr ( kTraceEnabled )
        {
            if ( _listTrace.size() >= kMaxTraceEvent )
                _listTrace.pop_front();    // 가득 차면 가장 오래된 것을 버린다
            _listTrace.push_back( event ); // 최근 사건은 개발 모듈의 `AIDirectorDebugText::describeTrace` 가 보여 준다
        }
    }

    void AIDirector::pollEvents( vector<AIDirectorEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    uint64 AIDirector::computeStateHash() const
    {
        Hasher builder;
        builder.add( _time );
        builder.add( _phaseTime );
        builder.add( _intensity );
        builder.add( _phaseIndex );
        builder.add( _cycle );
        builder.add( _pickSerial );
        builder.add( _random.getState() );
        builder.add( _spawnDirector.getBudget() );
        builder.add( _spawnDirector.getTotalAliveCount() );
        builder.add( _spawnDirector.getPendingEntry() );
        for ( const PoolState& state : _listPoolState )
        {
            builder.add( state._interval._remaining );
            builder.add( state._budget );
            builder.add( state._lastPickTime.value_or( -1.0f ) ); // 빈 값은 -1 로 넣는다
            builder.add( state._pendingIndex );
            for ( const EncounterState& encounter : state._listEncounter )
            {
                builder.add( encounter._lastTime.value_or( -1.0f ) );
                builder.add( encounter._count );
            }
        }
        return builder.finish();
    }

    void AIDirector::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 시계 · 단계 · 풀 · 항목 칸의 하한은 칸의 `PROPERTY( Min )` 이 지킨다. 스폰 감독의 허용 태그도 그 칸으로 실린다
    }

    void AIDirector::validateRead( ValidationContext& context ) const
    {
        if ( _pProfile == nullptr )
        {
            context.addError( "AI director has no profile - initialize it before loading a state" );
            return;
        }
        // 칸 사이 검사 — 단계 · 풀 · 항목 수와 예산 상한은 프로필이 정한다
        const int32 phaseCount = static_cast<int32>( _pProfile->getPhases().size() );
        bool        bShape     = _profilePhaseCount == phaseCount && _phaseIndex < phaseCount && _listPoolState.size() == _pProfile->getPools().size();
        for ( size_t poolIndex = 0; bShape && poolIndex < _listPoolState.size(); ++poolIndex )
        {
            const PoolState&         state = _listPoolState[poolIndex];
            const AIDirectorPoolDef& pool  = _pProfile->getPools()[poolIndex];
            bShape                         = state._listEncounter.size() == pool._listEncounter.size() && state._budget <= pool._maxBudget && state._pendingIndex < static_cast<int32>( state._listEncounter.size() );
        }
        if ( bShape == false )
            context.addError( "AI director state does not match the phases, pools or encounters of its profile" );
    }

    void AIDirector::finishStateRead()
    {
        _eventBuffer.clear();
        _listTrace.clear();
    }

    bool AIDirector::rebindProfile( const AIDirectorProfile* pProfile )
    {
        if ( pProfile == nullptr || _pProfile == nullptr )
            return false;
        Archive saved;
        writeState( saved );
        const AIDirectorProfile* pOldProfile = _pProfile;
        initialize( pProfile, _pSpawnTable, _seed );
        Archive reading( saved.getData(), saved.getSize() );
        if ( readState( reading ) )
            return true;
        // 구조가 달라 번호를 이을 수 없다 — 옛 프로필로 되돌린다. 같은 프로필이 쓴 바이트라 다시 읽힌다.
        initialize( pOldProfile, _pSpawnTable, _seed );
        Archive    restoring( saved.getData(), saved.getSize() );
        const bool bRestored = readState( restoring );
        SW_ASSERT( bRestored );
        (void)bRestored;
        return false;
    }

} // namespace sw
