#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Component/MonsterCollectorGameModeComponent.h"

#include "Core/Math/AABB2D.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    namespace
    {
        struct MonsterCollectorGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "MCGM", 3 };
        };
    } // namespace

    MonsterCollectorGameModeComponent::MonsterCollectorGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pChart{}
        , _run{}
        , _listBattleEvent{}
        , _commandMove{ 0.0f, 0.0f }
    {
    }

    MonsterCollectorGameModeComponent::~MonsterCollectorGameModeComponent() = default;

    optional<MonsterStorage> MonsterCollectorGameModeComponent::makeStorage()
    {
        optional<MonsterStorage> storage = MonsterStorage::make( *_pCatalog, _boxCapacity );
        if ( storage.has_value() == false )
            return nullopt; // 까닭은 보관함이 남겼다
        for ( const CatalogKey<MonsterSpeciesDef>& starter : _listStarter )
        {
            if ( storage->add( MonsterInstance::createMonster( *_pCatalog, starter.key(), _starterLevel, _random ) ) == MonsterStoragePlace::Party )
                continue;
            SW_LOG_ERROR_ID( "MonsterCollector.StarterNotAdded", "Monster collector game mode: starter '%#' cannot join - unknown species or more than %# starters; the outing does not open", starter.c_str(),
                             MonsterStorage::kPartySize );
            return nullopt;
        }
        return storage;
    }

    bool MonsterCollectorGameModeComponent::startGame()
    {
        _run.reset(); // 열지 못하면 열리지 않은 판으로 남는다
        if ( acquireBoundCatalog( _pCatalog ) == false || acquireRequired( _elementChart.path(), _pChart ) == false )
            return false;
        _random.setSeed( _seed );
        hashed_string         speciesID;
        int32                 level       = 0;
        DeterministicRandom32 probeRandom = _random; // 조우 표에 이 지역 · 시간대의 줄이 있는지만 본다 — 판의 난수는 쓰지 않는다
        if ( _listStarter.empty() || _pCatalog->rollEncounter( _area, _timeOfDay, probeRandom, speciesID, level ) == false )
        {
            SW_LOG_ERROR_ID( "MonsterCollector.SetupIncomplete", "Monster collector game mode: starters (%#) and an encounter table of area '%#' at time '%#' are required - the outing does not open",
                             _listStarter.size(), _area.c_str(), _timeOfDay.c_str() );
            return false;
        }
        const bool bStoneItemSet = _stoneCount == 0 || _stoneItem.empty() == false;
        if ( bStoneItemSet == false )
        {
            SW_LOG_ERROR_ID( "MonsterCollector.StoneItemMissing", "Monster collector game mode: Stones is %# but Stone Item is empty - the outing does not open", _stoneCount );
            return false;
        }
        for ( const CatalogKey<MonsterSpeciesDef>& foe : _listTrainerFoe )
        {
            if ( _pCatalog->findSpecies( foe.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "MonsterCollector.TrainerSpeciesUnknown", "Monster collector game mode: trainer species '%#' is not in the catalog - the outing does not open", foe.c_str() );
            return false;
        }
        const bool bNoTrade      = _tradeWant.empty() && _tradeGive.empty();
        const bool bTradeSpecies = _pCatalog->findSpecies( _tradeWant.key() ) != nullptr && _pCatalog->findSpecies( _tradeGive.key() ) != nullptr;
        if ( bNoTrade == false && bTradeSpecies == false )
        {
            SW_LOG_ERROR_ID( "MonsterCollector.TradeSpeciesUnknown", "Monster collector game mode: trade '%#' for '%#' needs two species of the catalog - the outing does not open", _tradeWant.c_str(),
                             _tradeGive.c_str() );
            return false;
        }
        optional<MonsterStorage> storage = makeStorage();
        if ( storage.has_value() == false )
            return false;
        _run.emplace( std::move( *storage ), MonsterBattle{ *_pCatalog, *_pChart, _seed } );
        _encounterCounter.reset();
        _encounterCounter.markEncounter(); // 유예를 걸어 첫 걸음에 조우하지 않는다
        _playerPosition      = _startPosition;
        _commandMove         = float2{ 0.0f, 0.0f };
        _remainingBallCount  = _ballCount;
        _remainingStoneCount = _stoneCount;
        _trainerWinCount     = 0;
        _tradeCount          = 0;
        _pendingMove         = hashed_string{};
        _pendingEvolution.cancel();
        _evolutionMember = 0;
        return true;
    }

    void MonsterCollectorGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "MonsterCollector.Started", "[MonsterCollector] %# in the party, %# balls, catch %# - the input arrives as commands (move, attack, ball, switch, run, rest)", getPartySize(), _remainingBallCount,
                        _captureGoal );
    }

    const MonsterInstance* MonsterCollectorGameModeComponent::findLead() const
    {
        if ( isStarted() == false )
            return nullptr;
        const MonsterCollectorRun& run = requireRun();
        return _phase == MonsterCollectorPhase::Battle ? &run._battle.getActive( MonsterBattle::kPlayerTeam ) : &run._storage.getParty().front(); // 열린 판의 파티는 비지 않는다
    }

    int32 MonsterCollectorGameModeComponent::getFoeHP() const
    {
        return _phase == MonsterCollectorPhase::Battle ? getBattle().getActive( MonsterBattle::kFoeTeam )._hp : 0;
    }

    int32 MonsterCollectorGameModeComponent::getLeaderXP() const
    {
        return static_cast<int32>( getStorage().getParty().front()._exp ); // 열린 판의 파티는 비지 않는다
    }

    bool MonsterCollectorGameModeComponent::isNear( const float2& target ) const
    {
        return float2::getDistanceSquared( _playerPosition, target ) <= _useRadius * _useRadius;
    }

    bool MonsterCollectorGameModeComponent::isNearRest() const
    {
        return isNear( _restPosition );
    }

    bool MonsterCollectorGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return answerCameraFocus( getPlayerPosition()._value, outFocusObject, outFocusPosition );
    }

    bool MonsterCollectorGameModeComponent::submitMove( float2 move )
    {
        if ( isMatchInProgress() == false || _phase != MonsterCollectorPhase::Explore )
            return false;
        _commandMove = move;
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitAttack( int32 moveSlot )
    {
        return playRound( MonsterAction::makeMove( moveSlot ) );
    }

    bool MonsterCollectorGameModeComponent::submitBall()
    {
        if ( _remainingBallCount <= 0 || playRound( MonsterAction::makeBall( _ballMultiplier ) ) == false )
            return false;
        --_remainingBallCount;
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitSwitch( int32 partyIndex )
    {
        if ( isAwaitingSwitch() )
            return requireRun()._battle.switchFainted( MonsterBattle::kPlayerTeam, partyIndex );
        return playRound( MonsterAction::makeSwitch( partyIndex ) );
    }

    bool MonsterCollectorGameModeComponent::submitRun()
    {
        return playRound( MonsterAction::makeRun() );
    }

    bool MonsterCollectorGameModeComponent::submitRest()
    {
        if ( isCampUsable() == false )
            return false;
        requireRun()._storage.restoreParty();
        _remainingBallCount  = MathUtil::max( _remainingBallCount, _ballCount );
        _remainingStoneCount = MathUtil::max( _remainingStoneCount, _stoneCount );
        _encounterCounter.markEncounter();
        getSoundQueue().queueEvent( _restSound );
        SW_LOG_INFO_ID( "MonsterCollector.Rested", "[MonsterCollector] the party rested, %# balls", _remainingBallCount );
        return true;
    }

    bool MonsterCollectorGameModeComponent::canWalk() const
    {
        return isMatchInProgress() && _phase == MonsterCollectorPhase::Explore && _pendingEvolution.isActive() == false;
    }

    bool MonsterCollectorGameModeComponent::isCampUsable() const
    {
        return canWalk() && isNearRest();
    }

    bool MonsterCollectorGameModeComponent::submitDeposit()
    {
        if ( isCampUsable() == false )
            return false;
        MonsterStorage& storage    = requireRun()._storage;
        const bool      bDeposited = storage.depositToBox( static_cast<int32>( storage.getParty().size() ) - 1 );
        if ( bDeposited )
            _pendingMove = hashed_string{}; // 파티 순서가 바뀌면 기다리던 개체 순서가 다른 개체를 가리킨다
        SW_LOG_INFO_ID( "MonsterCollector.Deposited", "[MonsterCollector] deposit %#: %# in the party, %# in the box", bDeposited ? "done" : "refused", storage.getParty().size(), storage.getBox().size() );
        return bDeposited;
    }

    bool MonsterCollectorGameModeComponent::submitWithdraw()
    {
        if ( isCampUsable() == false )
            return false;
        MonsterStorage& storage    = requireRun()._storage;
        const bool      bWithdrawn = storage.withdrawFromBox( 0 );
        SW_LOG_INFO_ID( "MonsterCollector.Withdrawn", "[MonsterCollector] withdraw %#: %# in the party, %# in the box", bWithdrawn ? "done" : "refused", storage.getParty().size(), storage.getBox().size() );
        return bWithdrawn;
    }

    bool MonsterCollectorGameModeComponent::submitSwapLead()
    {
        if ( isCampUsable() == false )
            return false;
        MonsterStorage& storage  = requireRun()._storage;
        const bool      bSwapped = storage.swapPartyOrder( 0, 1 );
        if ( bSwapped )
            _pendingMove = hashed_string{};
        SW_LOG_INFO_ID( "MonsterCollector.SwappedLead", "[MonsterCollector] swap lead %#: '%#' leads", bSwapped ? "done" : "refused", storage.getParty().front()._speciesID.c_str() );
        return bSwapped;
    }

    bool MonsterCollectorGameModeComponent::submitChallenge()
    {
        const bool bCanChallenge = canWalk() && _listTrainerFoe.empty() == false && _trainerWinCount == 0 && isNear( _trainerPosition );
        if ( bCanChallenge == false || requireRun()._storage.hasUsableMonster() == false )
            return false;
        vector<MonsterInstance> listFoe;
        for ( const CatalogKey<MonsterSpeciesDef>& foe : _listTrainerFoe )
        {
            listFoe.push_back( MonsterInstance::createMonster( *_pCatalog, foe.key(), _trainerLevel, _random ) );
        }
        startBattle( listFoe, false );
        SW_LOG_INFO_ID( "MonsterCollector.TrainerBattleStarted", "[MonsterCollector] battle %# - the trainer sends %# monsters of level %#", _battleCount, listFoe.size(), _trainerLevel );
        settleBattle();
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitUseStone()
    {
        if ( canWalk() == false || _remainingStoneCount <= 0 )
            return false;
        const MonsterInstance& lead = requireRun()._storage.getParty().front(); // 열린 판의 파티는 비지 않는다
        if ( startEvolution( 0, makeEvolutionContext( lead, _stoneItem.key(), false ) ) == false )
        {
            SW_LOG_INFO_ID( "MonsterCollector.StoneRefused", "[MonsterCollector] the stone '%#' does nothing to '%#'", _stoneItem.c_str(), lead._speciesID.c_str() );
            return false;
        }
        // 분기가 하나면 바로 진화하고, 여럿이면 고를 때까지 기다린다(돌은 확인할 때 뺀다).
        return getPendingBranchCount() > 1 || completeEvolution( _pendingEvolution._listTarget.front() );
    }

    bool MonsterCollectorGameModeComponent::submitEvolve( int32 branch )
    {
        const bool bInRange     = 0 <= branch && branch < getPendingBranchCount();
        const bool bExploreOpen = isMatchInProgress() && _phase == MonsterCollectorPhase::Explore;
        if ( bExploreOpen == false || bInRange == false )
            return false;
        return completeEvolution( _pendingEvolution._listTarget[static_cast<size_t>( branch )] );
    }

    bool MonsterCollectorGameModeComponent::submitCancelEvolution()
    {
        if ( isMatchInProgress() == false || _pendingEvolution.isActive() == false )
            return false;
        MonsterInstance& monster = requireRun()._storage.getParty()[static_cast<size_t>( _evolutionMember )];
        const bool       bGrowth = _pendingEvolution._itemID.empty() && _pendingEvolution._bTrade == false;
        _pendingEvolution.cancel();
        SW_LOG_INFO_ID( "MonsterCollector.EvolutionCancelled", "[MonsterCollector] '%#' did not evolve", monster._speciesID.c_str() );
        if ( bGrowth )
        {
            monster._evolution._declinedLevel = monster._level;
            evolveParty(); // 다음 개체
        }
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitDevolve()
    {
        if ( isCampUsable() == false )
            return false;
        MonsterInstance&              lead   = requireRun()._storage.getParty().front();
        const optional<hashed_string> formID = lead._evolution.revert();
        if ( formID.has_value() == false || MonsterInstance::evolve( *_pCatalog, lead, *formID ) == false )
            return false;
        lead._evolution._declinedLevel = lead._level;
        SW_LOG_INFO_ID( "MonsterCollector.Devolved", "[MonsterCollector] the lead went back to '%#'", formID->c_str() );
        return true;
    }

    bool MonsterCollectorGameModeComponent::startEvolution( int32 member, const EvolutionContext& context )
    {
        const MonsterInstance&         monster  = requireRun()._storage.getParty()[static_cast<size_t>( member )];
        const MonsterSpeciesDef* const pSpecies = _pCatalog->findSpecies( monster._speciesID );
        if ( pSpecies == nullptr || _pendingEvolution.start( pSpecies->_listEvolution, context, nullptr ) == false )
            return false;
        _evolutionMember = member;
        SW_LOG_INFO_ID( "MonsterCollector.EvolutionStarted", "[MonsterCollector] '%#' is evolving (%# branches)", monster._speciesID.c_str(), getPendingBranchCount() );
        return true;
    }

    bool MonsterCollectorGameModeComponent::completeEvolution( const hashed_string& targetID )
    {
        MonsterInstance&               monster  = requireRun()._storage.getParty()[static_cast<size_t>( _evolutionMember )];
        const MonsterSpeciesDef* const pSpecies = _pCatalog->findSpecies( monster._speciesID );
        const hashed_string            itemID   = _pendingEvolution._itemID;
        const bool                     bTrade   = _pendingEvolution._bTrade;
        const EvolutionDef*            pChoice  = nullptr;
        if ( pSpecies != nullptr && _pCatalog->findSpecies( targetID ) != nullptr )
            pChoice = EvolutionDef::findChoice( pSpecies->_listEvolution, makeEvolutionContext( monster, itemID, bTrade ), targetID, nullptr );
        _pendingEvolution.cancel();
        if ( pChoice == nullptr || monster._evolution.commit( *pChoice, monster._speciesID, nullptr, false ) == false )
            return false;
        if ( MonsterInstance::evolve( *_pCatalog, monster, targetID ) == false )
            return false;
        monster._evolution._declinedLevel = monster._level; // 같은 레벨에서 잇따라 진화하지 않는다
        requireRun()._storage.markCaught( targetID );
        getSoundQueue().queueEvent( _evolvedSound );
        if ( itemID.empty() == false )
        {
            --_remainingStoneCount;
            SW_LOG_INFO_ID( "MonsterCollector.StoneEvolved", "[MonsterCollector] the lead evolved into '%#' with the stone '%#' (%# stones left)", targetID.c_str(), itemID.c_str(), _remainingStoneCount );
        }
        else if ( bTrade )
        {
            SW_LOG_INFO_ID( "MonsterCollector.TradeEvolved", "[MonsterCollector] the traded monster evolved into '%#'", targetID.c_str() );
        }
        else
        {
            SW_LOG_INFO_ID( "MonsterCollector.Evolved", "[MonsterCollector] a party monster evolved into '%#'", targetID.c_str() );
            evolveParty(); // 다음 개체
        }
        return true;
    }

    bool MonsterCollectorGameModeComponent::isTradeReady() const
    {
        const bool bCanTrade = canWalk() && _tradeGive.empty() == false && _tradeCount == 0 && isNear( _tradePosition );
        return bCanTrade && getStorage().getParty().front()._speciesID == _tradeWant.key();
    }

    bool MonsterCollectorGameModeComponent::submitTrade()
    {
        if ( isTradeReady() == false )
            return false;
        MonsterStorage&  storage = requireRun()._storage;
        MonsterInstance& lead    = storage.getParty().front(); // 열린 판의 파티는 비지 않는다
        lead                     = MonsterInstance::createMonster( *_pCatalog, _tradeGive.key(), lead._level, _random );
        storage.markCaught( lead._speciesID );
        _pendingMove = hashed_string{}; // 기다리던 개체가 파티를 떠났다
        ++_tradeCount;
        SW_LOG_INFO_ID( "MonsterCollector.Traded", "[MonsterCollector] traded '%#' for '%#'", _tradeWant.c_str(), _tradeGive.c_str() );

        // 교환으로 받은 개체만 교환 진화 조건을 본다. 분기가 하나면 바로 진화한다.
        if ( startEvolution( 0, makeEvolutionContext( lead, hashed_string{}, true ) ) && getPendingBranchCount() == 1 )
            (void)completeEvolution( _pendingEvolution._listTarget.front() );
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitReplaceMove( int32 moveSlot )
    {
        const bool bCanReplace = isMatchInProgress() && _phase == MonsterCollectorPhase::Explore && hasPendingMove();
        if ( bCanReplace == false )
            return false;
        vector<MonsterInstance>& listParty = requireRun()._storage.getParty();
        if ( _pendingMonster >= static_cast<int32>( listParty.size() ) || MonsterInstance::learnMove( *_pCatalog, listParty[static_cast<size_t>( _pendingMonster )], _pendingMove, moveSlot ) == false )
            return false;
        SW_LOG_INFO_ID( "MonsterCollector.MoveReplaced", "[MonsterCollector] '%#' forgot slot %# and learned '%#'", listParty[static_cast<size_t>( _pendingMonster )]._speciesID.c_str(), moveSlot, _pendingMove.c_str() );
        _pendingMove = hashed_string{};
        return true;
    }

    void MonsterCollectorGameModeComponent::updateExplore( float32 deltaTime )
    {
        if ( _pendingEvolution.isActive() ) // 진화 연출 동안은 걷지 않는다
        {
            const optional<hashed_string> targetID = _pendingEvolution.advance( deltaTime, _evolutionShow );
            if ( targetID.has_value() )
                (void)completeEvolution( *targetID );
            return;
        }
        const StepEncounterRule rule{ StepEncounterMode::Chance, _encounterRate, _graceSteps };
        const int32             stepCount = _walkSettings.walkSteps( findManager(), _playerPosition, _commandMove, deltaTime, _stepLength, _stride );
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            _encounterCounter.advance();
            if ( _encounterCounter.roll( rule, &_random ) == false )
                continue;
            _encounterCounter.markEncounter();
            startWildBattle();
            return;
        }
    }

    void MonsterCollectorGameModeComponent::startWildBattle()
    {
        hashed_string speciesID;
        int32         level = 0;
        if ( _pCatalog->rollEncounter( _area, _timeOfDay, _random, speciesID, level ) == false )
            return; // 다시 읽은 카탈로그가 조우 표를 지웠다
        vector<MonsterInstance> listFoe;
        listFoe.push_back( MonsterInstance::createMonster( *_pCatalog, speciesID, level, _random ) );
        startBattle( listFoe, true );
        SW_LOG_INFO_ID( "MonsterCollector.BattleStarted", "[MonsterCollector] battle %# - a wild '%#' of level %#", _battleCount, speciesID.c_str(), level );
        settleBattle(); // 모두 쓰러진 파티로 열린 전투는 바로 끝난다
    }

    void MonsterCollectorGameModeComponent::startBattle( const vector<MonsterInstance>& listFoe, bool bWild )
    {
        _commandMove = float2{ 0.0f, 0.0f };
        _stride.reset();
        ++_battleCount;
        MonsterCollectorRun& run = requireRun();
        run._battle              = MonsterBattle{ *_pCatalog, *_pChart, DeterministicRandom32::deriveSeed( _seed, static_cast<uint32>( _battleCount ) ) };
        run._battle.start( run._storage.getParty(), listFoe, bWild );
        for ( const MonsterInstance& foe : listFoe )
        {
            run._storage.markSeen( foe._speciesID );
        }
        _phase = MonsterCollectorPhase::Battle;
        getSoundQueue().queueEvent( _encounterSound );
    }

    optional<int32> MonsterCollectorGameModeComponent::findFoeMoveSlot() const
    {
        const MonsterBattle&   battle = getBattle();
        const MonsterInstance& foe    = battle.getActive( MonsterBattle::kFoeTeam );
        const MonsterInstance& player = battle.getActive( MonsterBattle::kPlayerTeam );
        optional<int32>        bestSlot;
        float32                bestDamage = 0.0f;
        for ( int32 slot = 0; slot < MonsterInstance::kMoveSlotCount; ++slot )
        {
            const MonsterMoveSlot& move = foe._arrMove[slot];
            if ( move.isEmpty() || move._pp <= 0 )
                continue;
            const float32 damage = battle.computeExpectedDamage( MonsterBattle::kFoeTeam, foe, move._moveID, MonsterBattle::kPlayerTeam, player );
            if ( bestSlot.has_value() && damage <= bestDamage )
                continue;
            bestSlot   = slot;
            bestDamage = damage;
        }
        return bestSlot;
    }

    bool MonsterCollectorGameModeComponent::playRound( const MonsterAction& action )
    {
        const bool bNoCommand = isMatchInProgress() == false || _phase != MonsterCollectorPhase::Battle || isAwaitingSwitch();
        if ( bNoCommand )
            return false;
        MonsterBattle& battle = requireRun()._battle;
        if ( battle.setAction( MonsterBattle::kPlayerTeam, action ) == false )
            return false;
        const optional<int32> foeSlot = findFoeMoveSlot();
        if ( foeSlot.has_value() )
            (void)battle.setAction( MonsterBattle::kFoeTeam, MonsterAction::makeMove( *foeSlot ) ); // 빈 슬롯이 아닌 것을 골랐다
        battle.resolveRound();
        settleBattle();
        return true;
    }

    void MonsterCollectorGameModeComponent::queueBattleSound( const MonsterBattleEvent& event )
    {
        getSoundQueue().queueEvent( _arrEventSound[event._kind] );
        const MonsterMoveDef* const pMove = event._kind == MonsterBattleEvent::Kind::MoveUsed ? _pCatalog->findMove( event._id ) : nullptr;
        if ( pMove != nullptr )
            getSoundQueue().queueEvent( pMove->_useSound );
    }

    void MonsterCollectorGameModeComponent::settleBattle()
    {
        MonsterCollectorRun& run = requireRun();
        _listBattleEvent.clear();
        run._battle.pollEvents( _listBattleEvent );
        for ( const MonsterBattleEvent& event : _listBattleEvent )
        {
            queueBattleSound( event );
            if ( event._kind == MonsterBattleEvent::Kind::Fainted )
            {
                SW_LOG_INFO_ID( "MonsterCollector.Fainted", "[MonsterCollector] '%#' of team %# fainted", event._id.c_str(), event._team );
            }
            else if ( event._kind == MonsterBattleEvent::Kind::LevelUp )
            {
                SW_LOG_INFO_ID( "MonsterCollector.LevelUp", "[MonsterCollector] the lead reached level %#", event._value );
            }
            else if ( event._kind == MonsterBattleEvent::Kind::BrokeFree )
            {
                SW_LOG_INFO_ID( "MonsterCollector.BrokeFree", "[MonsterCollector] '%#' broke free after %# shakes", event._id.c_str(), event._value );
            }
            else if ( event._kind == MonsterBattleEvent::Kind::MoveLearnBlocked )
            {
                _pendingMove    = event._id; // 경험치를 받은 개체는 지금 나선 개체다
                _pendingMonster = run._battle.getActiveIndex( MonsterBattle::kPlayerTeam );
                SW_LOG_INFO_ID( "MonsterCollector.MoveLearnBlocked", "[MonsterCollector] the moves are full - '%#' waits for a slot to forget", event._id.c_str() );
            }
        }
        const MatchResult result = run._battle.getResult();
        if ( result == MatchResult::Ongoing )
            return;
        run._storage.getParty() = run._battle.getParty( MonsterBattle::kPlayerTeam ); // 전투는 사본으로 싸운다 — HP · PP · 경험치를 돌려받는다
        evolveParty();
        if ( result == MatchResult::Lose )
        {
            finishGame( MatchResult::Lose );
            return;
        }
        _phase = MonsterCollectorPhase::Explore;
        if ( run._battle.isWild() == false )
        {
            ++_trainerWinCount; // 트레이너전은 포획이 없다
            SW_LOG_INFO_ID( "MonsterCollector.TrainerBeaten", "[MonsterCollector] the trainer is beaten (%# wins)", _trainerWinCount );
            return;
        }
        if ( run._battle.isCaptured() == false )
            return;
        ++_captureCount;
        if ( run._storage.add( run._battle.getCaptured() ) == MonsterStoragePlace::Full )
            SW_LOG_WARNING_ID( "MonsterCollector.StorageFull", "[MonsterCollector] the party and the box are full - '%#' goes free", run._battle.getCaptured()._speciesID.c_str() );
        SW_LOG_INFO_ID( "MonsterCollector.Captured", "[MonsterCollector] caught '%#' (%# of %#)", run._battle.getCaptured()._speciesID.c_str(), _captureCount, _captureGoal );
        if ( _captureGoal <= _captureCount )
            finishGame( MatchResult::Win );
    }

    EvolutionContext MonsterCollectorGameModeComponent::makeEvolutionContext( const MonsterInstance& monster, const hashed_string& itemID, bool bTrade ) const
    {
        EvolutionContext context{};
        context._itemID     = itemID;
        context._timeOfDay  = _timeOfDay;
        context._place      = _area;
        context._level      = monster._level;
        context._friendship = monster._friendship._value;
        context._bTrade     = bTrade;
        return context;
    }

    void MonsterCollectorGameModeComponent::evolveParty()
    {
        const vector<MonsterInstance>& listParty = requireRun()._storage.getParty();
        for ( size_t member = 0; member < listParty.size() && _pendingEvolution.isActive() == false; ++member )
        {
            const MonsterInstance& monster = listParty[member];
            if ( monster._level > monster._evolution._declinedLevel )
                (void)startEvolution( static_cast<int32>( member ), makeEvolutionContext( monster, hashed_string{}, false ) ); // 맞는 분기가 없으면 다음 개체
        }
    }

    void MonsterCollectorGameModeComponent::finishGame( MatchResult result )
    {
        // 판이 끝나면 기다릴 곳이 없다 — 고를 것이 없는 진화는 마저 한다.
        while ( getPendingBranchCount() == 1 && completeEvolution( _pendingEvolution._listTarget.front() ) )
        {
        }
        finishMatch( result );
        if ( result == MatchResult::Win )
            SW_LOG_INFO_ID( "MonsterCollector.Victory", "[MonsterCollector] %# monsters caught in %# battles", _captureCount, _battleCount );
        else
            SW_LOG_INFO_ID( "MonsterCollector.Defeat", "[MonsterCollector] the party fell" );
    }

    void MonsterCollectorGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( _phase == MonsterCollectorPhase::Explore )
            updateExplore( deltaTime ); // 전투는 명령이 진행한다
    }

    void MonsterCollectorGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        if ( getMatchResult() != MatchResult::Lose )
            MinigameResultValue::addMoney( outListValue, static_cast<int64>( _captureCount ) * _captureReward + static_cast<int64>( _trainerWinCount ) * _trainerReward );
    }

    void MonsterCollectorGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( MonsterCollectorGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 자리 · 볼 · 잡은 수 · 단계 · 난수는 상태 칸이다(`GameModeComponent::serializeState`). 규칙 객체는 같은 카탈로그로 연 뒤에 읽는다(키트 계약).
        // 전투는 전투 중일 때만 싣는다 — 다음 전투는 시작할 때 새로 열고 시드는 연 전투 수가 정한다.
        // 열린 판(`_run`)만 쓰고 읽는다. 열리지 않은 판은 규칙 상태도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( _run.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MonsterCollector.StateNeedsRun", "Monster collector game mode: state read or written before the outing is open - refused" );
            io.fail();
            return;
        }
        const bool bInBattle = _phase == MonsterCollectorPhase::Battle;
        if ( io.isWriting() )
        {
            io.value( _run->_storage );
            if ( bInBattle )
                io.value( _run->_battle );
        }
        else
        {
            // 규칙 상태는 같은 카탈로그로 새로 만들어 읽고 끝까지 맞을 때만 갈아 끼운다(`StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다).
            optional<MonsterStorage> storage = MonsterStorage::make( *_pCatalog, _boxCapacity );
            if ( io.check( storage.has_value() ) == false )
                return;
            optional<MonsterCollectorRun> made;
            made.emplace( std::move( *storage ), MonsterBattle{ *_pCatalog, *_pChart, _seed } );
            io.value( made->_storage );
            if ( bInBattle )
                io.value( made->_battle );
            if ( io.isOk() == false )
                return;
            _run.emplace( std::move( *made ) );
        }
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        const MonsterCollectorRun& run         = *_run;
        const bool                 bBattleOpen = run._battle.getResult() == MatchResult::Ongoing && run._battle.getParty( MonsterBattle::kPlayerTeam ).empty() == false &&
                                 run._battle.getParty( MonsterBattle::kFoeTeam ).empty() == false;
        // 자리는 상태 칸이라 앞에서 읽혔다. 들판 밖 · NaN 은 들판 자르기를 망치니 고쳐 받지 않고 거절한다(걸음 몫은 그 칸의 코덱이 거절한다).
        const bool bInField        = AABB2D{ _walkSettings._min, _walkSettings._max }.contains( _playerPosition );
        const bool bPendingKnown   = _pendingMove.empty() || _pendingMonster < static_cast<int32>( run._storage.getParty().size() );
        const bool bEvolutionKnown = _pendingEvolution.isActive() == false || _evolutionMember < static_cast<int32>( run._storage.getParty().size() );
        io.check( run._storage.getParty().empty() == false && ( bInBattle == false || bBattleOpen ) && bInField && bPendingKnown && bEvolutionKnown );
    }
} // namespace sw
