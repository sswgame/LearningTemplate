#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleMatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <algorithm>
#include <utility>

namespace sw
{
    namespace
    {
        struct BattleRoyaleMatchInternal
        {
            static constexpr uint32 kZoneSeedSalt        = 0x5a4f4e45u; ///< 자기장 난수 갈래를 가르는 값('ZONE')
            static constexpr uint32 kMinPlayerStateBytes = 36;          ///< 사람마다 팀(4) + 부활 수(4) + 진행(4) + 위치(8) + 정수 4개(16)

            /** @brief @p instigator 가 이 판의 사람이고 @p victimTeam 의 적이면 그 사람의 처치 · 기절 수(@p pCounter)를 하나 올립니다. 자기편이나 환경(없는 번호)은 세지 않는다. */
            static void creditHostile( BattleRoyaleMatch& match, optional<int32> instigator, int32 victimTeam, int32 BattleRoyalePlayer::* pCounter )
            {
                BattleRoyalePlayer* pInstigator = instigator.has_value() ? match.findPlayerMutable( *instigator ) : nullptr;
                if ( pInstigator != nullptr && TeamAttitudeInfo::isHostileTeam( pInstigator->_team, victimTeam ) )
                    ++( pInstigator->*pCounter );
            }
        };
    } // namespace

    BattleRoyaleMatch::BattleRoyaleMatch( const BattleRoyaleCatalog& catalog, const ItemCatalog& itemCatalog, const LootCatalog* pLootCatalog )
        : _listPlayer{}
        , _eventBuffer{}
        , _pCatalog{ &catalog }
        , _pItemCatalog{ &itemCatalog }
        , _pLootCatalog{ pLootCatalog }
    {
    }

    BattleRoyalePlayer::BattleRoyalePlayer( const BattleRoyaleCatalog& catalog, const ItemCatalog& itemCatalog )
        : _loadout{ catalog, itemCatalog }
        , _inventory{ itemCatalog, catalog.getPlayerSettings()._slotCount, _loadout.computeCarryLimit() }
    {
    }

    optional<BattleRoyaleMatch> BattleRoyaleMatch::make( const BattleRoyaleCatalog& catalog, const ItemCatalog& itemCatalog, const LootCatalog* pLootCatalog, uint32 seed, const IBattleRoyaleZoneQuery& terrain )
    {
        const BattleRoyaleSupplyDropDef& supplyDrop = catalog.getSupplyDropSettings();
        const bool                       bNoTable   = pLootCatalog == nullptr || pLootCatalog->find( supplyDrop._tableID.key() ) == nullptr;
        if ( supplyDrop._listTime.empty() == false && bNoTable )
        {
            SW_LOG_ERROR_ID( "BattleRoyaleMatch.SupplyDropNoTable", "BattleRoyaleMatch: refused - the catalog has supply drops but the loot table '%#' is %#", supplyDrop._tableID.c_str(),
                             pLootCatalog == nullptr ? "not given (no loot catalog)" : "not in the loot catalog" );
            return nullopt;
        }
        BattleRoyaleMatch match{ catalog, itemCatalog, pLootCatalog };
        if ( match._zone.initialize( catalog.getZoneSettings(), catalog.getMapSize(), DeterministicRandom32::deriveSeed( seed, BattleRoyaleMatchInternal::kZoneSeedSalt ), terrain ) == false )
            return nullopt; // 까닭은 자기장이 남겼다
        match._random.setSeed( seed );

        MatchRules settings;
        settings._bRespawn              = SW_FALSE;
        settings._bLastTeamStandingWins = SW_TRUE;
        settings._scorePerKill          = 0;
        match._matchState.initialize( settings, StepSeconds{ kFixedStep } );
        return optional<BattleRoyaleMatch>{ std::move( match ) };
    }

    int32 BattleRoyaleMatch::addTeam( const hashed_string& name )
    {
        return _matchState.addTeam( name );
    }

    expected<int32> BattleRoyaleMatch::addPlayer( int32 team )
    {
        if ( _matchState.findTeam( team ) == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "the team does not exist" } );
        // 사람을 먼저 만들어 보고, 설정이 거절되면 판에 참가자를 더하지 않는다.
        BattleRoyalePlayer player{ *_pCatalog, *_pItemCatalog };
        const int32        participant = _matchState.getParticipantCount();
        if ( initializePlayer( player, team, participant ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the catalog player health settings are out of range" } );
        const int32 added = _matchState.addParticipant( team, hashed_string{} ).value(); // 팀은 위에서 확인했다
        SW_ASSERT( added == participant );
        _listPlayer.push_back( std::move( player ) );
        return added;
    }

    bool BattleRoyaleMatch::initializePlayer( BattleRoyalePlayer& outPlayer, int32 team, int32 participant ) const
    {
        const BattleRoyalePlayerDef& playerSettings = _pCatalog->getPlayerSettings();
        BattleRoyalePlayer&          player         = outPlayer;
        player._team                                = team;

        HealthRules healthMachine;
        healthMachine._maxHealth               = playerSettings._maxHealth;
        healthMachine._downedHealth            = playerSettings._downedHealth;
        healthMachine._bleedoutRate            = playerSettings._bleedoutRate;
        healthMachine._reviveTime              = playerSettings._reviveTime;
        healthMachine._reviveHealthRatio       = playerSettings._reviveHealthRatio;
        healthMachine._invulnerableAfterRevive = Duration::zero();
        healthMachine._bDownedEnabled          = SW_TRUE;
        healthMachine._bDamageInterruptsRevive = SW_FALSE; // 부활이 끊기는 조건은 이 키트가 정한다(자기장 피해는 부활을 끊지 않는다)
        if ( player._healthStateMachine.initialize( healthMachine ) == false )
            return false;

        InteractionRules revive;
        revive._duration          = playerSettings._reviveTime;
        revive._maxParticipants   = playerSettings._maxRevivers;
        revive._bResetOnInterrupt = SW_TRUE;
        return player._revive.initialize( revive, nullptr, static_cast<uint32>( participant + 1 ) );
    }

    void BattleRoyaleMatch::start()
    {
        _matchState.start();
        collectMatchEvents();
    }

    void BattleRoyaleMatch::update( GameSeconds frameTime )
    {
        for ( const StepSeconds stepTime : _stepTimer.consume( frameTime ) )
        {
            stepFixed( stepTime );
        }
    }

    void BattleRoyaleMatch::setPlayerPosition( int32 player, const float2& position )
    {
        if ( BattleRoyalePlayer* pPlayer = findPlayerMutable( player ) )
            pPlayer->_position = position;
    }

    float32 BattleRoyaleMatch::applyDamage( int32 victim, int32 attacker, float32 damage, BattleRoyaleHitZone hitZone )
    {
        const bool bDamageRejected = VectorUtil::isValidIndex( _listPlayer, victim ) == false || ( damage > 0.0f ) == false || _matchState.getPhase() != MatchPhase::InProgress;
        if ( bDamageRejected )
            return 0.0f;
        // 없는 사람은 환경이다. 그 번호가 `_downedBy` 에 남으면 세이브를 읽을 수 없다.
        const optional<int32> instigator = VectorUtil::isValidIndex( _listPlayer, attacker ) ? optional<int32>( attacker ) : nullopt;
        BattleRoyalePlayer&   target     = _listPlayer[static_cast<size_t>( victim )];
        if ( target.isDead() )
            return 0.0f;
        const bool bFriendlyFire = VectorUtil::isValidIndex( _listPlayer, attacker ) && attacker != victim && TeamAttitudeInfo::isFriendlyTeam( _listPlayer[static_cast<size_t>( attacker )]._team, target._team );
        if ( bFriendlyFire )
            return 0.0f;

        float32 bodyDamage = damage;
        if ( target.isAlive() )
        {
            const BattleRoyaleLoadout::ArmorResult armor = target._loadout.absorbDamage( damage, hitZone );
            bodyDamage                                   = armor._damage;
            if ( armor._bBroken == SW_TRUE )
                pushEvent( BattleRoyaleEvent::Type::ArmorBroken, victim, instigator, target._team, static_cast<int32>( hitZone ) );
        }
        else if ( target._revive.getParticipantCount() > 0 && VectorUtil::isValidIndex( _listPlayer, attacker ) )
        {
            interruptRevive( victim, true ); // 기절한 사람이 적에게 맞으면 부활이 처음부터 다시 시작된다
        }
        const HealthStateMachine::DamageResult result = target._healthStateMachine.applyDamage( bodyDamage, 0.0f, instigator );
        const float32                          dealt  = result._shieldAbsorbed + result._healthDamage;
        if ( VectorUtil::isValidIndex( _listPlayer, attacker ) && dealt > 0.0f )
            _matchState.reportDamage( attacker, victim, dealt );
        processHealthStateMachine( victim );
        return dealt;
    }

    bool BattleRoyaleMatch::beginRevive( int32 reviver, int32 target )
    {
        const bool bReviveRejected = VectorUtil::isValidIndex( _listPlayer, reviver ) == false || VectorUtil::isValidIndex( _listPlayer, target ) == false || reviver == target;
        if ( bReviveRejected )
            return false;
        BattleRoyalePlayer& helper = _listPlayer[static_cast<size_t>( reviver )];
        BattleRoyalePlayer& downed = _listPlayer[static_cast<size_t>( target )];
        const bool          bValid = TeamAttitudeInfo::isFriendlyTeam( helper._team, downed._team ) && helper.isAlive() && downed.isDowned() && helper._revivingTarget < 0;
        if ( bValid == false || downed._revive.join( static_cast<uint32>( reviver ) ) == false )
            return false;
        helper._revivingTarget = target;
        if ( downed._revive.getParticipantCount() == 1 )
        {
            // 살리는 동안 출혈을 멈춘다. 진행은 InteractionProgress 가 가지고 있고, HealthStateMachine 의 부활 시계는 배율 0으로 멈춰 둔다.
            (void)downed._healthStateMachine.startRevive( reviver, 0.0f );
            pushEvent( BattleRoyaleEvent::Type::ReviveStarted, target, reviver, downed._team, 0 );
        }
        return true;
    }

    void BattleRoyaleMatch::endRevive( int32 reviver )
    {
        if ( VectorUtil::isValidIndex( _listPlayer, reviver ) == false )
            return;
        BattleRoyalePlayer& helper = _listPlayer[static_cast<size_t>( reviver )];
        const int32         target = helper._revivingTarget;
        helper._revivingTarget     = constant::invalid_index::kInt32;
        if ( VectorUtil::isValidIndex( _listPlayer, target ) == false )
            return;
        BattleRoyalePlayer& downed = _listPlayer[static_cast<size_t>( target )];
        (void)downed._revive.leave( static_cast<uint32>( reviver ) );
        if ( downed._revive.getParticipantCount() == 0 )
            downed._healthStateMachine.stopRevive();
    }

    void BattleRoyaleMatch::pollEvents( vector<BattleRoyaleEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    const BattleRoyalePlayer* BattleRoyaleMatch::findPlayer( int32 player ) const
    {
        return VectorUtil::findAt( _listPlayer, player );
    }

    BattleRoyalePlayer* BattleRoyaleMatch::findPlayerMutable( int32 player )
    {
        return VectorUtil::findAt( _listPlayer, player );
    }

    int32 BattleRoyaleMatch::countRemainingPlayers() const
    {
        int32 count = 0;
        for ( const BattleRoyalePlayer& player : _listPlayer )
        {
            count += player.isDead() ? 0 : 1;
        }
        return count;
    }

    optional<int32> BattleRoyaleMatch::findSpectatorTarget( int32 viewer, int32 after ) const
    {
        const BattleRoyalePlayer* const pViewer = findPlayer( viewer );
        if ( pViewer == nullptr )
            return nullopt;
        const int32 count = getPlayerCount();
        for ( const bool bTeamOnly : { true, false } )
        {
            for ( int32 offset = 1; offset <= count; ++offset )
            {
                const int32               index       = ( after + offset ) % count;
                const BattleRoyalePlayer& candidate   = _listPlayer[static_cast<size_t>( index )];
                const bool                bTeamFits   = bTeamOnly == false || candidate._team == pViewer->_team;
                const bool                bOtherAlive = index != viewer && candidate.isDead() == false;
                if ( bOtherAlive && bTeamFits )
                    return index;
            }
        }
        return nullopt;
    }

    void BattleRoyaleMatch::stepFixed( StepSeconds step )
    {
        const float32 deltaTime = step.count();
        if ( _matchState.getPhase() != MatchPhase::InProgress )
            return;
        _stepCount.advance();
        _matchState.update();
        _zone.update( deltaTime );

        // 판이 끝난 틱에는 남은 사람을 더 깎지 않는다. 이긴 팀이 끝난 뒤에 죽는 킬 피드가 나오면 안 된다.
        // 한 틱에 함께 죽을 때 먼저 쓰러지는 사람이 지는 사람이다. 입장 순서가 아니라 체력이 적은 쪽부터 깎는다(같으면 입장 순서 - 결정적이다).
        // 자기장 밖에 있는 사람만 모은다(안쪽은 피해 0 이라 순서에 끼지 않고, 대부분의 틱에서 목록이 비어 할당이 없다).
        vector<int32> listZoneOrder;
        for ( size_t index = 0; index < _listPlayer.size(); ++index )
        {
            const BattleRoyalePlayer& player = _listPlayer[index];
            if ( player.isDead() == false && _zone.isInside( player._position ) == false )
                listZoneOrder.push_back( static_cast<int32>( index ) );
        }
        VectorUtil::sort<SortStability::Stable>( listZoneOrder, [this]( int32 left, int32 right )
        {
            const BattleRoyalePlayer& leftPlayer  = _listPlayer[static_cast<size_t>( left )];
            const BattleRoyalePlayer& rightPlayer = _listPlayer[static_cast<size_t>( right )];
            if ( leftPlayer.isDowned() != rightPlayer.isDowned() )
                return leftPlayer.isDowned();
            return leftPlayer.isDowned() ? leftPlayer._healthStateMachine.getDownedHealth() < rightPlayer._healthStateMachine.getDownedHealth() : leftPlayer._healthStateMachine.getHealth() < rightPlayer._healthStateMachine.getHealth();
        } );
        for ( size_t order = 0; order < listZoneOrder.size() && _matchState.getPhase() == MatchPhase::InProgress; ++order )
        {
            BattleRoyalePlayer& player = _listPlayer[static_cast<size_t>( listZoneOrder[order] )];
            if ( player.isDead() )
                continue;
            const float32 zoneDamage = _zone.computeDamagePerSecond( player._position ) * deltaTime;
            if ( zoneDamage > 0.0f )
            {
                (void)player._healthStateMachine.applyDamage( zoneDamage ); // 결과는 processHealthStateMachine 가 사건으로 읽는다
                processHealthStateMachine( listZoneOrder[order] );
            }
        }
        for ( size_t index = 0; index < _listPlayer.size() && _matchState.getPhase() == MatchPhase::InProgress; ++index )
        {
            BattleRoyalePlayer& player = _listPlayer[index];
            if ( player.isDead() )
                continue;
            player._healthStateMachine.update( step );
            processHealthStateMachine( static_cast<int32>( index ) );
            if ( player.isDowned() && player._revive.getParticipantCount() > 0 )
            {
                player._revive.update( step );
                if ( player._revive.isCompleted() )
                    finishRevive( static_cast<int32>( index ) );
            }
        }
        const vector<float32>& listTime = _pCatalog->getSupplyDropSettings()._listTime;
        const float32          elapsed  = _stepCount.getElapsed( step ).count();
        while ( _nextSupplyDrop < static_cast<int32>( listTime.size() ) && elapsed >= listTime[static_cast<size_t>( _nextSupplyDrop )] )
        {
            dropSupply();
            ++_nextSupplyDrop;
        }
        collectMatchEvents();
    }

    void BattleRoyaleMatch::processHealthStateMachine( int32 player )
    {
        BattleRoyalePlayer& target = _listPlayer[static_cast<size_t>( player )];
        // 지역 목록에 복사해 둔다. 처리 중에 다른 사람의 알림을 다시 꺼내기 때문이다(팀 전멸).
        vector<HealthEvent> listEvent;
        target._healthStateMachine.pollEvents( listEvent );
        for ( const HealthEvent& event : listEvent )
        {
            if ( event._type == HealthEventType::Downed )
                handleDowned( player, event._instigatorID );
            else if ( event._type == HealthEventType::Died )
                handleDeath( player, event._instigatorID );
        }
    }

    void BattleRoyaleMatch::handleDowned( int32 player, const optional<int32>& instigator )
    {
        BattleRoyalePlayer& target = _listPlayer[static_cast<size_t>( player )];
        target._downedBy           = instigator.value_or( constant::invalid_index::kInt32 ); // 상태 바이트 칸이라 없으면 -1
        target._revive.reset();
        endRevive( player ); // 살리던 사람이 기절하면 그만둔다
        // 처치(`handleDeath`)와 같은 규칙이다. 자기 자신을 기절시킨 것은 세지 않는다.
        BattleRoyaleMatchInternal::creditHostile( *this, instigator, target._team, &BattleRoyalePlayer::_knocks );
        pushEvent( BattleRoyaleEvent::Type::PlayerDowned, player, instigator, target._team, 0 );
        resolveTeamWipe( target._team );
    }

    void BattleRoyaleMatch::handleDeath( int32 player, optional<int32> instigator )
    {
        BattleRoyalePlayer& target = _listPlayer[static_cast<size_t>( player )];
        // 기절한 뒤의 죽음(출혈, 자기장, 전멸)은 기절시킨 사람의 처치로 센다.
        const optional<int32> killer = instigator.has_value() && VectorUtil::isValidIndex( _listPlayer, *instigator ) ? instigator : target.findDownedBy();
        endRevive( player );
        (void)releaseRevivers( player );
        target._revive.reset();
        BattleRoyaleMatchInternal::creditHostile( *this, killer, target._team, &BattleRoyalePlayer::_kills );
        _matchState.reportKill( player, killer );
        pushEvent( BattleRoyaleEvent::Type::PlayerKilled, player, killer, target._team, countRemainingPlayers() );
        collectMatchEvents();
        resolveTeamWipe( target._team );
    }

    void BattleRoyaleMatch::interruptRevive( int32 target, bool bNotify )
    {
        BattleRoyalePlayer& downed = _listPlayer[static_cast<size_t>( target )];
        (void)releaseRevivers( target );
        downed._revive.reset();
        downed._healthStateMachine.stopRevive();
        if ( bNotify )
            pushEvent( BattleRoyaleEvent::Type::ReviveInterrupted, target, nullopt, downed._team, 0 );
    }

    void BattleRoyaleMatch::finishRevive( int32 target )
    {
        BattleRoyalePlayer&   downed  = _listPlayer[static_cast<size_t>( target )];
        const optional<int32> reviver = releaseRevivers( target );
        // 진행이 다 찼다. 멈춰 둔 HealthStateMachine 의 부활 시계를 한 번에 끝까지 돌린다.
        (void)downed._healthStateMachine.startRevive( reviver.value_or( constant::invalid_index::kInt32 ), 1.0f ); // 살린 쪽은 체력 상태 바이트 칸이라 없으면 -1
        downed._healthStateMachine.update( GameSeconds{ downed._healthStateMachine.getSettings()._reviveTime.toSecondsFloat32() } );
        downed._healthStateMachine.discardEvents();
        downed._revive.reset();
        downed._downedBy = constant::invalid_index::kInt32;
        pushEvent( BattleRoyaleEvent::Type::PlayerRevived, target, reviver, downed._team, 0 );
    }

    optional<int32> BattleRoyaleMatch::releaseRevivers( int32 target )
    {
        optional<int32> first{};
        for ( size_t index = 0; index < _listPlayer.size(); ++index )
        {
            if ( _listPlayer[index]._revivingTarget != target )
                continue;
            if ( first.has_value() == false )
                first = static_cast<int32>( index );
            _listPlayer[index]._revivingTarget = constant::invalid_index::kInt32;
        }
        return first;
    }

    void BattleRoyaleMatch::resolveTeamWipe( int32 team )
    {
        for ( const BattleRoyalePlayer& player : _listPlayer )
        {
            if ( player._team == team && player.isAlive() )
                return;
        }
        // 서 있는 팀원이 없으면 기절한 팀원은 모두 죽는다.
        for ( size_t index = 0; index < _listPlayer.size(); ++index )
        {
            BattleRoyalePlayer& player = _listPlayer[index];
            if ( player._team != team || player.isDowned() == false )
                continue;
            player._healthStateMachine.kill( player.findDownedBy() );
            processHealthStateMachine( static_cast<int32>( index ) );
        }
    }

    void BattleRoyaleMatch::dropSupply()
    {
        float2 position{};
        (void)_zone.pickPointInside( _random, position );
        (void)callSupplyDrop( position ); // 시각을 적은 판은 `make` 가 전리품 카탈로그를 확인했다
    }

    float32 BattleRoyaleMatch::healPlayer( int32 player, float32 amount )
    {
        BattleRoyalePlayer* pPlayer = findPlayerMutable( player );
        return pPlayer != nullptr ? pPlayer->_healthStateMachine.heal( amount ) : 0.0f;
    }

    bool BattleRoyaleMatch::callSupplyDrop( const float2& position )
    {
        if ( _pLootCatalog == nullptr )
            return false;
        BattleRoyaleSupplyDrop drop;
        drop._position = position;
        (void)BattleRoyaleGroundItem::rollTableAt( *_pLootCatalog, _pCatalog->getSupplyDropSettings()._tableID.key(), drop._position, constant::invalid_index::kInt32, 1, _random, drop._listItem );
        _listSupplyDrop.push_back( drop );
        BattleRoyaleEvent event;
        event._type     = BattleRoyaleEvent::Type::SupplyDropLanded;
        event._value    = static_cast<int32>( _listSupplyDrop.size() ) - 1;
        event._position = drop._position;
        _eventBuffer.push( event );
        return true;
    }

    void BattleRoyaleMatch::collectMatchEvents()
    {
        for ( const MatchState::Event& event : _matchState.takeEvents() )
        {
            if ( event._type == MatchState::Event::Type::TeamEliminated )
                pushEvent( BattleRoyaleEvent::Type::TeamEliminated, nullopt, nullopt, event._team, event._value );
            else if ( event._type == MatchState::Event::Type::MatchEnded )
                pushEvent( BattleRoyaleEvent::Type::MatchEnded, nullopt, nullopt, event._team, 0 );
        }
    }

    void BattleRoyaleMatch::pushEvent( BattleRoyaleEvent::Type type, optional<int32> player, optional<int32> other, optional<int32> team, int32 value )
    {
        BattleRoyaleEvent event;
        event._type   = type;
        event._player = player;
        event._other  = other;
        event._team   = team;
        event._value  = value;
        if ( player.has_value() && VectorUtil::isValidIndex( _listPlayer, *player ) )
            event._position = _listPlayer[static_cast<size_t>( *player )]._position;
        _eventBuffer.push( event );
    }

    void BattleRoyaleMatch::serializeState( StateIO& io )
    {
        // 판 상태 · 자기장 · 난수 · 고정 걸음 타이머 · 보급 상자 · 판 시각 · 다음 보급 상자. 바닥은 칸의 `PROPERTY( Min )`. 사람 수 · 팀 검사가 판 상태를 보므로 먼저 읽는다
        io.reflected( *this );
        if ( io.isOk() == false )
            return;
        uint32 playerCount = static_cast<uint32>( _listPlayer.size() );
        // 사람마다 팀(4) + 부활 수(4) + 진행(4) + 위치(8) + 정수 4개(16) 바이트 이상
        io.serializeCount( BattleRoyaleMatchInternal::kMinPlayerStateBytes, playerCount );
        if ( io.validate( playerCount == static_cast<uint32>( _matchState.getParticipantCount() ) ) == false )
            return;
        if ( io.isReading() )
        {
            _listPlayer.clear();
            _listPlayer.reserve( playerCount );
            for ( uint32 index = 0; index < playerCount; ++index )
            {
                _listPlayer.emplace_back( *_pCatalog, *_pItemCatalog );
            }
            _eventBuffer.clear();
        }
        const int32 playerLimit = static_cast<int32>( playerCount );
        for ( size_t index = 0; index < _listPlayer.size(); ++index )
        {
            BattleRoyalePlayer& player = _listPlayer[index];
            int32               team   = player._team;
            io.value( team );
            if ( io.isReading() )
            {
                const bool bPlayerRestored = _matchState.findTeam( team ) != nullptr && initializePlayer( player, team, static_cast<int32>( index ) );
                if ( io.validate( bPlayerRestored ) == false )
                    return;
            }
            io.value( player._healthStateMachine );
            io.value( player._revive ); // 부활 진행(붙은 팀원과 붙은 순서, 진행량, 시계)
            if ( io.isOk() == false )
                return;
            if ( io.isReading() )
            {
                // 붙은 팀원은 모두 이 판의 사람 번호여야 한다.
                int32 knownReviverCount = 0;
                for ( uint32 reviver = 0; reviver < playerCount; ++reviver )
                {
                    knownReviverCount += player._revive.hasParticipant( reviver ) ? 1 : 0;
                }
                if ( io.validate( knownReviverCount == player._revive.getParticipantCount() ) == false )
                    return;
            }
            io.value( player._inventory );
            io.value( player._loadout );
            io.value( player._position );
            io.value( player._kills );
            io.value( player._knocks );
            io.value( player._downedBy );
            io.value( player._revivingTarget );
            const bool bCountsValid   = 0 <= player._kills && 0 <= player._knocks;
            const bool bDownedByValid = constant::invalid_index::kInt32 <= player._downedBy && player._downedBy < playerLimit;
            const bool bRevivingValid = constant::invalid_index::kInt32 <= player._revivingTarget && player._revivingTarget < playerLimit;
            const bool bPlayerValid   = bCountsValid && bDownedByValid && bRevivingValid;
            if ( io.validate( bPlayerValid ) == false )
                return;
        }
    }

} // namespace sw
