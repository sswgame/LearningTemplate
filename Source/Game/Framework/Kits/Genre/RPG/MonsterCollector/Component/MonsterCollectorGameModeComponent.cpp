#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Component/MonsterCollectorGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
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
            static constexpr StateFormatDesc kStateFormat{ "MCGM" };
            static constexpr uint32          kFieldMonsterStream = 0x46494c44u; ///< 들판 야생의 난수를 걸음 조우의 수열과 가른다
        };
    } // namespace

    MonsterCollectorGameModeComponent::MonsterCollectorGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pChart{}
        , _run{}
        , _battleEvents{}
        , _commandMove{ 0.0f, 0.0f }
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    MonsterCollectorGameModeComponent::~MonsterCollectorGameModeComponent() = default;

    optional<MonsterStorage> MonsterCollectorGameModeComponent::makeStorage()
    {
        optional<MonsterStorage> storage = MonsterStorage::make( *_pCatalog, _boxCapacity );
        if ( storage.has_value() == false )
            return nullopt; // 까닭은 보관함이 남겼다
        for ( const CatalogKey<MonsterSpeciesDef>& starter : _starters )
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
        if ( followBoundCatalog( _pCatalog ) == false || loadRequired( _elementChart.path(), _pChart ) == false )
            return false;
        _random.setSeed( getSeed() );
        hashed_string         speciesID;
        int32                 level       = 0;
        DeterministicRandom32 probeRandom = _random; // 조우 표에 이 지역 · 시간대의 줄이 있는지만 본다 — 판의 난수는 쓰지 않는다
        if ( _starters.empty() || _pCatalog->rollEncounter( _area, _timeOfDay, probeRandom, speciesID, level ) == false )
        {
            SW_LOG_ERROR_ID( "MonsterCollector.SetupIncomplete", "Monster collector game mode: starters (%#) and an encounter table of area '%#' at time '%#' are required - the outing does not open",
                             _starters.size(), _area.c_str(), _timeOfDay.c_str() );
            return false;
        }
        const bool bStoneItemSet = _stoneCount == 0 || _stoneItem.empty() == false;
        if ( bStoneItemSet == false )
        {
            SW_LOG_ERROR_ID( "MonsterCollector.StoneItemMissing", "Monster collector game mode: Stones is %# but Stone Item is empty - the outing does not open", _stoneCount );
            return false;
        }
        for ( const CatalogKey<MonsterSpeciesDef>& foe : _trainerFoes )
        {
            if ( _pCatalog->findSpecies( foe.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "MonsterCollector.TrainerSpeciesUnknown", "Monster collector game mode: trainer species '%#' is not in the catalog - the outing does not open", foe.c_str() );
            return false;
        }
        for ( const CatalogKey<MonsterSpeciesDef>& foe : _twinFoes )
        {
            if ( _pCatalog->findSpecies( foe.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "MonsterCollector.TrainerSpeciesUnknown", "Monster collector game mode: trainer species '%#' is not in the catalog - the outing does not open", foe.c_str() );
            return false;
        }
        for ( const CatalogKey<MonsterTraitDef>& item : _heldItems )
        {
            const MonsterTraitDef* const pItem = _pCatalog->findTrait( item.key() );
            if ( pItem != nullptr && pItem->_bItem )
                continue;
            SW_LOG_ERROR_ID( "MonsterCollector.HeldItemUnknown", "Monster collector game mode: held item '%#' is not an item of the catalog - the outing does not open", item.c_str() );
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
        _run.emplace( std::move( *storage ), MonsterBattle{ *_pCatalog, *_pChart, getSeed() } );
        _encounterCounter.reset();
        _encounterCounter.markEncounter(); // 유예를 걸어 첫 걸음에 조우하지 않는다
        _playerPosition      = _startPosition;
        _commandMove         = float2{ 0.0f, 0.0f };
        _remainingBallCount  = _ballCount;
        _remainingStoneCount = _stoneCount;
        _trainerWinCount     = 0;
        _twinWinCount        = 0;
        _givenItemCount      = 0;
        _tradeCount          = 0;
        _eggCount            = 0;
        _pendingMoves.clear();
        _pendingEvolution.cancel();
        _evolutionMember = 0;
        spawnFieldMonster();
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
        const MonsterCollectorGameState& run = requireRun();
        return _phase == MonsterCollectorPhase::Battle ? &run._battle.getActive( getCommandPosition() ) : &run._storage.getParty().front(); // 열린 판의 파티는 비지 않는다
    }

    optional<int32> MonsterCollectorGameModeComponent::findLeadPP() const
    {
        const MonsterInstance* const pLead = findLead();
        if ( pLead == nullptr )
            return nullopt;
        return pLead->_moves[0]._pp;
    }

    optional<string> MonsterCollectorGameModeComponent::findLeadSpecies() const
    {
        const MonsterInstance* const pLead = findLead();
        if ( pLead == nullptr )
            return nullopt;
        return string( pLead->_speciesID.c_str() );
    }

    int32 MonsterCollectorGameModeComponent::getFoeHP() const
    {
        if ( _phase != MonsterCollectorPhase::Battle )
            return 0;
        // 2:2 에서 첫 자리가 비었으면 남은 상대의 HP 다.
        const MonsterBattle& battle   = getBattle();
        const int32          position = battle.isStanding( kEnemyTeam ) ? kEnemyTeam : MonsterBattle::computePosition( kEnemyTeam, battle.getSlotCount() - 1 );
        return battle.getActive( position )._hp;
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

    bool MonsterCollectorGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( getPlayerPosition()._value, outFocusObject, outFocusPosition );
    }

    bool MonsterCollectorGameModeComponent::submitMove( float2 move )
    {
        if ( isMatchInProgress() == false || _phase != MonsterCollectorPhase::Explore )
            return false;
        _commandMove = move;
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitAttack( int32 moveSlot, int32 targetSlot )
    {
        return playRound( MonsterAction::makeMove( moveSlot, targetSlot ) );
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
        {
            if ( requireRun()._battle.switchFainted( getCommandPosition(), partyIndex ) == false )
                return false;
            settleBattle(); // 교체 · 등장 특성의 알림을 다음 라운드로 미루지 않는다
            return true;
        }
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
        if ( _fieldMonster._speciesID.empty() )
            spawnFieldMonster();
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
        const int32     lastMember = static_cast<int32>( storage.getParty().size() ) - 1;
        const bool      bDeposited = storage.depositToBox( lastMember );
        if ( bDeposited )
            removePendingMoves( lastMember );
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
        for ( MonsterPendingMove& pending : _pendingMoves )
        {
            if ( bSwapped && pending._member <= 1 )
                pending._member = 1 - pending._member; // 기다리던 기술은 개체를 따라간다
        }
        SW_LOG_INFO_ID( "MonsterCollector.SwappedLead", "[MonsterCollector] swap lead %#: '%#' leads", bSwapped ? "done" : "refused", storage.getParty().front()._speciesID.c_str() );
        return bSwapped;
    }

    bool MonsterCollectorGameModeComponent::submitChallenge()
    {
        const bool bCanChallenge = canWalk();
        if ( bCanChallenge == false || requireRun()._storage.hasUsableMonster() == false )
            return false;
        const bool bTrainerWaiting = _trainerFoes.empty() == false && _trainerWinCount == 0;
        if ( bTrainerWaiting && isNear( _trainerPosition ) )
        {
            startTrainerBattle( _trainerFoes, 1 );
            return true;
        }
        int32 usableCount = 0;
        for ( const MonsterInstance& monster : requireRun()._storage.getParty() )
        {
            if ( monster.isFainted() == false )
                ++usableCount;
        }
        const bool bTwinReady = _twinFoes.empty() == false && _twinWinCount == 0 && isNear( _twinPosition ) && usableCount >= MonsterBattle::kMaxSlotCount;
        if ( bTwinReady == false )
            return false;
        startTrainerBattle( _twinFoes, MonsterBattle::kMaxSlotCount );
        return true;
    }

    void MonsterCollectorGameModeComponent::startTrainerBattle( const vector<CatalogKey<MonsterSpeciesDef>>& speciesList, int32 slotCount )
    {
        vector<MonsterInstance> foes;
        for ( const CatalogKey<MonsterSpeciesDef>& foe : speciesList )
        {
            foes.push_back( MonsterInstance::createMonster( *_pCatalog, foe.key(), _trainerLevel, _random ) );
        }
        startBattle( foes, false, slotCount );
        SW_LOG_INFO_ID( "MonsterCollector.TrainerBattleStarted", "[MonsterCollector] battle %# - the trainer sends %# monsters of level %#, %# at a time", _battleCount, foes.size(), _trainerLevel, slotCount );
        settleBattle();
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
        return getPendingBranchCount() > 1 || completeEvolution( _pendingEvolution._targets.front() );
    }

    bool MonsterCollectorGameModeComponent::submitEvolve( int32 branch )
    {
        const bool bInRange     = 0 <= branch && branch < getPendingBranchCount();
        const bool bExploreOpen = isMatchInProgress() && _phase == MonsterCollectorPhase::Explore;
        if ( bExploreOpen == false || bInRange == false )
            return false;
        return completeEvolution( _pendingEvolution._targets[static_cast<size_t>( branch )] );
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
            monster._evolution.decline( monster._level );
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
        if ( formID.has_value() == false || evolveMember( 0, *formID ) == false )
            return false;
        lead._evolution.decline( lead._level );
        SW_LOG_INFO_ID( "MonsterCollector.Devolved", "[MonsterCollector] the lead went back to '%#'", formID->c_str() );
        return true;
    }

    bool MonsterCollectorGameModeComponent::startEvolution( int32 member, const EvolutionContext& context )
    {
        const MonsterInstance&         monster  = requireRun()._storage.getParty()[static_cast<size_t>( member )];
        const MonsterSpeciesDef* const pSpecies = _pCatalog->findSpecies( monster._speciesID );
        if ( pSpecies == nullptr || _pendingEvolution.start( pSpecies->_evolutions, context, nullptr ) == false )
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
            pChoice = EvolutionDef::findChoice( pSpecies->_evolutions, makeEvolutionContext( monster, itemID, bTrade ), targetID, nullptr );
        _pendingEvolution.cancel();
        if ( pChoice == nullptr || monster._evolution.commit( *pChoice, monster._speciesID, nullptr, false ) == false )
            return false;
        if ( evolveMember( _evolutionMember, targetID ) == false )
            return false;
        monster._evolution.decline( monster._level ); // 같은 레벨에서 잇따라 진화하지 않는다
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

    bool MonsterCollectorGameModeComponent::submitGiveItem()
    {
        if ( isCampUsable() == false || _givenItemCount >= static_cast<int32>( _heldItems.size() ) )
            return false;
        MonsterInstance&                   lead = requireRun()._storage.getParty().front(); // 열린 판의 파티는 비지 않는다
        const CatalogKey<MonsterTraitDef>& item = _heldItems[static_cast<size_t>( _givenItemCount )];
        if ( lead._heldItemID.empty() == false )
            return false;
        lead._heldItemID = item.key();
        ++_givenItemCount;
        SW_LOG_INFO_ID( "MonsterCollector.ItemGiven", "[MonsterCollector] '%#' now holds '%#'", lead._speciesID.c_str(), item.c_str() );
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitBreed()
    {
        if ( isCampUsable() == false || _eggCount > 0 )
            return false;
        MonsterStorage& storage = requireRun()._storage;
        if ( storage.getParty().size() < 2 )
            return false;
        const optional<MonsterInstance> egg = MonsterInstance::breed( *_pCatalog, storage.getParty()[0], storage.getParty()[1], _random );
        if ( egg.has_value() == false )
        {
            SW_LOG_INFO_ID( "MonsterCollector.EggRefused", "[MonsterCollector] the first two party monsters cannot have an egg" );
            return false;
        }
        const MonsterStoragePlace place = storage.add( *egg );
        if ( place == MonsterStoragePlace::Full || place == MonsterStoragePlace::Refused )
            return false;
        ++_eggCount;
        SW_LOG_INFO_ID( "MonsterCollector.EggReceived", "[MonsterCollector] 알을 받았다(부화까지 %# 걸음)", egg->_hatchStepsLeft );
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
        MonsterStorage&  storage  = requireRun()._storage;
        MonsterInstance& lead     = storage.getParty().front(); // 열린 판의 파티는 비지 않는다
        MonsterInstance  received = MonsterInstance::createMonster( *_pCatalog, _tradeGive.key(), lead._level, _random );
        received._heldItemID      = lead._heldItemID; // 가방도 물건을 떼는 명령도 없어, 함께 보내면 되찾을 길이 없다
        lead                      = std::move( received );
        storage.markCaught( lead._speciesID );
        removePendingMoves( 0 ); // 기다리던 개체가 파티를 떠났다
        ++_tradeCount;
        SW_LOG_INFO_ID( "MonsterCollector.Traded", "[MonsterCollector] traded '%#' for '%#'", _tradeWant.c_str(), _tradeGive.c_str() );

        // 교환으로 받은 개체만 교환 진화 조건을 본다. 분기가 하나면 바로 진화한다.
        if ( startEvolution( 0, makeEvolutionContext( lead, hashed_string{}, true ) ) && getPendingBranchCount() == 1 )
            (void)completeEvolution( _pendingEvolution._targets.front() );
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitReplaceMove( int32 moveSlot )
    {
        const bool bCanReplace = isMatchInProgress() && _phase == MonsterCollectorPhase::Explore && hasPendingMove();
        if ( bCanReplace == false )
            return false;
        const MonsterPendingMove pending = _pendingMoves.front();
        MonsterInstance&         monster = requireRun()._storage.getParty()[static_cast<size_t>( pending._member )]; // 파티를 떠난 개체의 기다림은 지운다
        if ( MonsterInstance::learnMove( *_pCatalog, monster, pending._moveID, moveSlot ) == false )
            return false;
        SW_LOG_INFO_ID( "MonsterCollector.MoveReplaced", "[MonsterCollector] '%#' forgot slot %# and learned '%#'", monster._speciesID.c_str(), moveSlot, pending._moveID.c_str() );
        VectorUtil::removeAt( _pendingMoves, 0 );
        return true;
    }

    bool MonsterCollectorGameModeComponent::submitSkipMove()
    {
        const bool bCanSkip = isMatchInProgress() && _phase == MonsterCollectorPhase::Explore && hasPendingMove();
        if ( bCanSkip == false )
            return false;
        SW_LOG_INFO_ID( "MonsterCollector.MoveSkipped", "[MonsterCollector] 기술 '%#' 을(를) 배우지 않는다", _pendingMoves.front()._moveID.c_str() );
        VectorUtil::removeAt( _pendingMoves, 0 );
        return true;
    }

    void MonsterCollectorGameModeComponent::addPendingMove( int32 member, const hashed_string& moveID )
    {
        for ( const MonsterPendingMove& pending : _pendingMoves )
        {
            if ( pending._member == member && pending._moveID == moveID )
                return;
        }
        _pendingMoves.push_back( MonsterPendingMove{ moveID, member } );
        SW_LOG_INFO_ID( "MonsterCollector.MoveLearnBlocked", "[MonsterCollector] the moves are full - '%#' waits for a slot to forget", moveID.c_str() );
    }

    void MonsterCollectorGameModeComponent::removePendingMoves( int32 member )
    {
        (void)VectorUtil::removeIf( _pendingMoves, [member]( const MonsterPendingMove& pending )
        { return pending._member == member; } );
    }

    bool MonsterCollectorGameModeComponent::evolveMember( int32 member, const hashed_string& speciesID )
    {
        vector<MonsterGrowthEvent> growths;
        if ( MonsterInstance::evolve( *_pCatalog, requireRun()._storage.getParty()[static_cast<size_t>( member )], speciesID, growths ) == false )
            return false;
        for ( const MonsterGrowthEvent& growth : growths )
        {
            if ( growth._type == MonsterGrowthEvent::Type::MoveLearnBlocked )
                addPendingMove( member, growth._id );
        }
        return true;
    }

    void MonsterCollectorGameModeComponent::spawnFieldMonster()
    {
        _fieldMonster = MonsterInstance{};
        if ( _throwRange <= 0.0f )
            return;
        DeterministicRandom32 random;
        random.setSeed( DeterministicRandom32::deriveSeed( getSeed(), MonsterCollectorGameModeComponentInternal::kFieldMonsterStream + static_cast<uint32>( _battleCount ) ) );
        hashed_string speciesID;
        int32         level = 0;
        if ( _pCatalog->rollEncounter( _area, _timeOfDay, random, speciesID, level ) )
            _fieldMonster = MonsterInstance::createMonster( *_pCatalog, speciesID, level, random );
    }

    bool MonsterCollectorGameModeComponent::submitThrowBall()
    {
        const bool bHasTarget = _fieldMonster._speciesID.empty() == false && _remainingBallCount > 0;
        const bool bCanThrow  = canWalk() && bHasTarget;
        if ( bCanThrow == false || requireRun()._storage.hasUsableMonster() == false )
            return false;
        if ( float2::getDistanceSquared( _playerPosition, _fieldMonsterPosition ) > _throwRange * _throwRange )
            return false;
        --_remainingBallCount;
        const bool                     bBackHit   = ( _playerPosition - _fieldMonsterPosition ).dot( _fieldMonsterFacing ) < 0.0f;
        const float32                  multiplier = bBackHit ? _ballMultiplier * _backHitMultiplier : _ballMultiplier;
        const MonsterInstance          target     = _fieldMonster;
        const MonsterSpeciesDef* const pSpecies   = _pCatalog->findSpecies( target._speciesID );
        const int32                    catchRate  = pSpecies != nullptr ? pSpecies->_catchRate : 1;
        const MonsterCaptureResult     result     = MonsterBattle::computeCapture( _pCatalog->getBattleRules(), target.getMaxHP(), target._hp, catchRate, multiplier, target._status, _random );
        _fieldMonster                             = MonsterInstance{};
        requireRun()._storage.markSeen( target._speciesID );
        SW_LOG_INFO_ID( "MonsterCollector.Thrown", "[MonsterCollector] a ball at '%#' (from behind: %#, shakes %#)", target._speciesID.c_str(), bBackHit, result._shakes );
        if ( result._bCaught )
        {
            getSoundQueue().queueEvent( _eventSounds[MonsterBattleEventType::Captured] );
            acceptCapture( target );
            return true;
        }
        getSoundQueue().queueEvent( _eventSounds[MonsterBattleEventType::BrokeFree] );
        vector<MonsterInstance> foes;
        foes.push_back( target );
        startBattle( foes, true, 1 );
        settleBattle();
        return true;
    }

    void MonsterCollectorGameModeComponent::acceptCapture( const MonsterInstance& captured )
    {
        ++_captureCount;
        if ( requireRun()._storage.add( captured ) == MonsterStoragePlace::Full )
            SW_LOG_WARNING_ID( "MonsterCollector.StorageFull", "[MonsterCollector] the party and the box are full - '%#' goes free", captured._speciesID.c_str() );
        SW_LOG_INFO_ID( "MonsterCollector.Captured", "[MonsterCollector] caught '%#' (%# of %#)", captured._speciesID.c_str(), _captureCount, _captureGoal );
        if ( _captureGoal <= _captureCount )
            finishGame( MatchResult::Win );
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
            const int32 hatchCount = requireRun()._storage.stepEggs();
            if ( hatchCount > 0 )
            {
                getSoundQueue().queueEvent( _evolvedSound );
                SW_LOG_INFO_ID( "MonsterCollector.EggHatched", "[MonsterCollector] 알 %# 개가 부화했다", hatchCount );
            }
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
        vector<MonsterInstance> foes;
        foes.push_back( MonsterInstance::createMonster( *_pCatalog, speciesID, level, _random ) );
        startBattle( foes, true, 1 );
        SW_LOG_INFO_ID( "MonsterCollector.BattleStarted", "[MonsterCollector] battle %# - a wild '%#' of level %#", _battleCount, speciesID.c_str(), level );
        settleBattle(); // 모두 쓰러진 파티로 열린 전투는 바로 끝난다
    }

    void MonsterCollectorGameModeComponent::startBattle( const vector<MonsterInstance>& foes, bool bWild, int32 slotCount )
    {
        _commandMove = float2{ 0.0f, 0.0f };
        _stride.reset();
        ++_battleCount;
        MonsterCollectorGameState& run = requireRun();
        run._battle                    = MonsterBattle{ *_pCatalog, *_pChart, DeterministicRandom32::deriveSeed( getSeed(), static_cast<uint32>( _battleCount ) ) };
        run._battle.start( run._storage.getParty(), foes, bWild, slotCount );
        for ( const MonsterInstance& foe : foes )
        {
            run._storage.markSeen( foe._speciesID );
        }
        _phase = MonsterCollectorPhase::Battle;
        getSoundQueue().queueEvent( _encounterSound );
    }

    int32 MonsterCollectorGameModeComponent::getCommandPosition() const
    {
        const MonsterBattle&  battle         = getBattle();
        const optional<int32> switchPosition = battle.findSwitchPosition( kPlayerTeam );
        if ( switchPosition.has_value() )
            return *switchPosition;
        const optional<int32> commandPosition = battle.findCommandPosition( kPlayerTeam );
        return commandPosition.has_value() ? *commandPosition : kPlayerTeam;
    }

    optional<MonsterAction> MonsterCollectorGameModeComponent::findFoeAction( int32 position ) const
    {
        const MonsterBattle&    battle = getBattle();
        const MonsterInstance&  foe    = battle.getActive( position );
        optional<MonsterAction> best;
        float32                 bestDamage = 0.0f;
        for ( int32 targetSlot = 0; targetSlot < battle.getSlotCount(); ++targetSlot )
        {
            const int32 targetPosition = MonsterBattle::computePosition( kPlayerTeam, targetSlot );
            if ( battle.isStanding( targetPosition ) == false )
                continue;
            for ( int32 slot = 0; slot < MonsterInstance::kMoveSlotCount; ++slot )
            {
                const MonsterMoveSlot& move = foe._moves[slot];
                if ( move.isEmpty() || move._pp <= 0 )
                    continue;
                // position 은 치는 적의 자리, targetPosition 은 맞는 쪽의 자리다
                const float32 damage = battle.computeExpectedDamage( position, foe, move._moveID, targetPosition, battle.getActive( targetPosition ) );
                if ( best.has_value() && damage <= bestDamage )
                    continue;
                best       = MonsterAction::makeMove( slot, targetSlot );
                bestDamage = damage;
            }
            if ( best.has_value() == false )
                best = MonsterAction::makeMove( 0, targetSlot ); // 쓸 기술이 없으면 발버둥이다
        }
        return best;
    }

    bool MonsterCollectorGameModeComponent::playRound( const MonsterAction& action )
    {
        const bool bNoCommand = isMatchInProgress() == false || _phase != MonsterCollectorPhase::Battle || isAwaitingSwitch();
        if ( bNoCommand )
            return false;
        MonsterBattle& battle = requireRun()._battle;
        if ( battle.setAction( getCommandPosition(), action ) == false )
            return false;
        // 2:2 는 남은 자리의 명령을 마저 받은 뒤에 라운드를 돌린다.
        if ( battle.findCommandPosition( kPlayerTeam ).has_value() )
            return true;
        for ( int32 slot = 0; slot < battle.getSlotCount(); ++slot )
        {
            const int32 position = MonsterBattle::computePosition( kEnemyTeam, slot );
            if ( battle.isStanding( position ) == false )
                continue;
            const optional<MonsterAction> foeAction = findFoeAction( position );
            if ( foeAction.has_value() )
                (void)battle.setAction( position, *foeAction ); // 빈 슬롯이 아닌 것을 골랐다
        }
        battle.resolveRound();
        // 상대의 빈 자리는 다음 개체가 바로 채운다. 교체 대기는 남은 개체가 있을 때만 걸린다.
        for ( optional<int32> position = battle.findSwitchPosition( kEnemyTeam ); position.has_value(); position = battle.findSwitchPosition( kEnemyTeam ) )
        {
            const int32 partySize = static_cast<int32>( battle.getParty( kEnemyTeam ).size() );
            for ( int32 index = 0; index < partySize; ++index )
            {
                if ( battle.switchFainted( *position, index ) )
                    break;
            }
        }
        settleBattle();
        return true;
    }

    void MonsterCollectorGameModeComponent::queueBattleSound( const MonsterBattleEvent& event )
    {
        getSoundQueue().queueEvent( _eventSounds[event._type] );
        const MonsterMoveDef* const pMove = event._type == MonsterBattleEvent::Type::MoveUsed ? _pCatalog->findMove( event._id ) : nullptr;
        if ( pMove != nullptr )
            getSoundQueue().queueEvent( pMove->_useSound );
    }

    void MonsterCollectorGameModeComponent::settleBattle()
    {
        MonsterCollectorGameState& run = requireRun();
        _battleEvents.clear();
        run._battle.pollEvents( _battleEvents );
        for ( const MonsterBattleEvent& event : _battleEvents )
        {
            queueBattleSound( event );
            if ( event._type == MonsterBattleEvent::Type::Fainted )
                SW_LOG_INFO_ID( "MonsterCollector.Fainted", "[MonsterCollector] '%#' of team %# fainted", event._id.c_str(), MonsterBattle::computeTeam( event._position ) );
            else if ( event._type == MonsterBattleEvent::Type::TraitTriggered )
                SW_LOG_INFO_ID( "MonsterCollector.TraitTriggered", "[MonsterCollector] '%#' took effect at position %#", event._id.c_str(), event._position );
            else if ( event._type == MonsterBattleEvent::Type::LevelUp )
                SW_LOG_INFO_ID( "MonsterCollector.LevelUp", "[MonsterCollector] a party monster reached level %#", event._value );
            else if ( event._type == MonsterBattleEvent::Type::BrokeFree )
                SW_LOG_INFO_ID( "MonsterCollector.BrokeFree", "[MonsterCollector] '%#' broke free after %# shakes", event._id.c_str(), event._value );
            else if ( event._type == MonsterBattleEvent::Type::MoveLearnBlocked )
                addPendingMove( event._partyIndex, event._id );
        }
        const MatchResult result = run._battle.getResult();
        if ( result == MatchResult::Ongoing )
            return;
        run._storage.getParty() = run._battle.getParty( kPlayerTeam ); // 전투는 사본으로 싸운다 — HP · PP · 경험치를 돌려받는다
        evolveParty();
        if ( result == MatchResult::Lose )
        {
            finishGame( MatchResult::Lose );
            return;
        }
        _phase = MonsterCollectorPhase::Explore;
        if ( run._battle.isWild() == false )
        {
            // 트레이너전은 포획이 없다. 2:2 는 쌍둥이뿐이다.
            if ( run._battle.getSlotCount() > 1 )
                ++_twinWinCount;
            else
                ++_trainerWinCount;
            SW_LOG_INFO_ID( "MonsterCollector.TrainerBeaten", "[MonsterCollector] the trainer is beaten (%# wins)", _trainerWinCount + _twinWinCount );
            return;
        }
        if ( run._battle.isCaptured() )
            acceptCapture( run._battle.getCaptured() );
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
        const vector<MonsterInstance>& parties = requireRun()._storage.getParty();
        for ( size_t member = 0; member < parties.size() && _pendingEvolution.isActive() == false; ++member )
        {
            const MonsterInstance& monster = parties[member];
            if ( monster.isEgg() == false && monster._evolution.isDeclined( monster._level ) == false )
                (void)startEvolution( static_cast<int32>( member ), makeEvolutionContext( monster, hashed_string{}, false ) ); // 맞는 분기가 없으면 다음 개체
        }
    }

    void MonsterCollectorGameModeComponent::finishGame( MatchResult result )
    {
        // 판이 끝나면 기다릴 곳이 없다 — 고를 것이 없는 진화는 마저 한다.
        while ( getPendingBranchCount() == 1 && completeEvolution( _pendingEvolution._targets.front() ) )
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

    void MonsterCollectorGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outValues ) const
    {
        if ( getMatchResult() != MatchResult::Lose )
            MinigameResultValue::addMoney( outValues, static_cast<int64>( _captureCount ) * _captureReward + static_cast<int64>( _trainerWinCount + _twinWinCount ) * _trainerReward );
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
            if ( io.validate( storage.has_value() ) == false )
                return;
            optional<MonsterCollectorGameState> made;
            made.emplace( std::move( *storage ), MonsterBattle{ *_pCatalog, *_pChart, getSeed() } );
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
        const MonsterCollectorGameState& run         = *_run;
        const bool                       bBattleOpen = run._battle.getResult() == MatchResult::Ongoing && run._battle.getParty( kPlayerTeam ).empty() == false &&
                                                       run._battle.getParty( kEnemyTeam ).empty() == false;
        // 자리는 상태 칸이라 앞에서 읽혔다. 들판 밖 · NaN 은 들판 자르기를 망치니 고쳐 받지 않고 거절한다(걸음 몫은 그 칸의 코덱이 거절한다).
        const bool bInField        = AABB2D{ _walkSettings._min, _walkSettings._max }.contains( _playerPosition );
        const bool bPendingUnknown = ContainerUtil::containsIf( _pendingMoves, [&]( const MonsterPendingMove& pending )
        { return pending._member >= static_cast<int32>( run._storage.getParty().size() ) || _pCatalog->findMove( pending._moveID ) == nullptr; } );
        const bool bEvolutionKnown = _pendingEvolution.isActive() == false || _evolutionMember < static_cast<int32>( run._storage.getParty().size() );
        const bool bFieldKnown     = _fieldMonster._speciesID.empty() || _fieldMonster.isKnownTo( *_pCatalog );
        io.validate( run._storage.getParty().empty() == false && ( bInBattle == false || bBattleOpen ) );
        io.validate( bInField && bPendingUnknown == false && bEvolutionKnown && bFieldKnown );
    }
} // namespace sw
