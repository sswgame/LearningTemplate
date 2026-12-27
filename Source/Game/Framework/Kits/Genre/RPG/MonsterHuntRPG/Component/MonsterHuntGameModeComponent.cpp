#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Component/MonsterHuntGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

namespace sw
{
    namespace
    {
        struct MonsterHuntGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "MHGM" };

            static constexpr float32     kPercent               = 100.0f;
            static constexpr const utf8* kFatigueAllowance      = "hunt_fatigue";
            static constexpr int64       kMillisecondsPerSecond = 1000;
        };
    } // namespace

    MonsterHuntGameModeComponent::MonsterHuntGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pChart{}
        , _pRecipes{}
        , _pItemCatalog{}
        , _pQuests{}
        , _questLog{}
        , _listQuestEvent{}
        , _pSkillTreeCatalog{}
        , _skills{}
        , _bWeaknessKnown{ SW_FALSE }
        , _reserved{ 0 }
        , _bag{}
        , _run{}
        , _listInvestigationEvent{}
        , _listBestiaryEvent{}
        , _commandMove{ 0.0f, 0.0f }
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    MonsterHuntGameModeComponent::~MonsterHuntGameModeComponent() = default;

    optional<MonsterHuntGameState> MonsterHuntGameModeComponent::makeRun()
    {
        optional<MonsterHuntHaggle>        haggle        = MonsterHuntHaggle::make( *_pCatalog, _contract.key() );
        optional<MonsterHuntInvestigation> investigation = MonsterHuntInvestigation::make( *_pCatalog, _contract.key(), *_questLog );
        optional<MonsterHuntCombat>        combat        = MonsterHuntCombat::make( *_pCatalog, getSeed() );
        const bool                         bRulesBuilt   = haggle.has_value() && investigation.has_value();
        if ( bRulesBuilt == false || combat.has_value() == false )
            return nullopt;
        return MonsterHuntGameState{
            *haggle,
            std::move( *investigation ),
            MonsterHuntBestiary{ *_pCatalog, *_pChart },
            *combat,
            MonsterHuntAlchemy{ *_pCatalog, *_pRecipes, *_pItemCatalog },
            MonsterHuntMutagens{ *_pCatalog, getHunterLevel() }
        };
    }

    bool MonsterHuntGameModeComponent::validateSetup() const
    {
        const bool bContractKnown = _pCatalog->findContract( _contract.key() ) != nullptr && _pCatalog->findMonster( _monster.key() ) != nullptr;
        const bool bGearKnown     = _pItemCatalog->findFragment<MonsterHuntAlchemyFragment>( _oil.key() ) != nullptr &&
                                    _pItemCatalog->findFragment<MonsterHuntAlchemyFragment>( _potion.key() ) != nullptr && _pCatalog->findSign( _sign.key() ) != nullptr;
        if ( bContractKnown == false || bGearKnown == false )
        {
            SW_LOG_ERROR_ID( "MonsterHunt.SetupIncomplete",
                             "Monster hunt game mode: contract '%#', monster '%#' and sign '%#' must be in the catalog and oil '%#', potion '%#' must be items with <MonsterHuntAlchemy> - the contract does not open",
                             _contract.c_str(), _monster.c_str(), _sign.c_str(), _oil.c_str(), _potion.c_str() );
            return false;
        }
        for ( const ElementStatusChance& entry : _pChart->getStatusChances() )
        {
            if ( _pCatalog->findStatus( entry._status ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "MonsterHunt.UnknownStatus", "Monster hunt game mode: the element chart gives status '%#' on '%#' but the catalog has no such <Status> - the contract does not open", entry._status.c_str(),
                             entry._element.c_str() );
            return false;
        }
        const int32 fatigue = _pCatalog->findContract( _contract.key() )->_fatigue;
        if ( fatigue > 0 )
        {
            const AllowanceDef* const pAllowance = _fatigueRules.findAllowance( hashed_string( MonsterHuntGameModeComponentInternal::kFatigueAllowance ) );
            if ( pAllowance == nullptr || pAllowance->_limit + pAllowance->_restCap < fatigue )
            {
                SW_LOG_ERROR_ID( "MonsterHunt.FatigueRulesMissing", "Monster hunt game mode: contract '%#' costs %# fatigue but the allowance '%#' is missing or too small - the contract does not open", _contract.c_str(),
                                 fatigue, MonsterHuntGameModeComponentInternal::kFatigueAllowance );
                return false;
            }
        }
        const bool bBombKnown = _bomb.empty() || _pItemCatalog->findFragment<MonsterHuntAlchemyFragment>( _bomb.key() ) != nullptr;
        if ( bBombKnown == false )
        {
            SW_LOG_ERROR_ID( "MonsterHunt.UnknownBomb", "Monster hunt game mode: bomb '%#' must be an item with <MonsterHuntAlchemy> - the contract does not open", _bomb.c_str() );
            return false;
        }
        return _pCatalog->validateItems( *_pItemCatalog );
    }

    bool MonsterHuntGameModeComponent::initializeBag()
    {
        _bag.emplace( *_pItemCatalog, _bagSlotCount ); // 슬롯 수의 범위는 `PROPERTY( Min )` 가 거른다
        const vector<hashed_string>& listAlcohol = _pCatalog->getAlchemy()._listAlcohol;
        const bool                   bPacked     = _bag->addItem( _oil.key(), 1 ) == 1 && _bag->addItem( _potion.key(), 1 ) == 1 && listAlcohol.empty() == false && _bag->addItem( listAlcohol.front(), 1 ) == 1;
        if ( _bomb.empty() == false && _bag->addItem( _bomb.key(), 1 ) != 1 )
        {
            SW_LOG_ERROR_ID( "MonsterHunt.BombNotPacked", "Monster hunt game mode: bomb '%#' does not fit %# slots - the contract does not open", _bomb.c_str(), _bagSlotCount );
            return false;
        }
        for ( const CatalogKey<ItemDef>& item : _listBrewItem )
        {
            if ( _bag->addItem( item.key(), 1 ) == 1 )
                continue;
            SW_LOG_ERROR_ID( "MonsterHunt.BrewItemNotPacked", "Monster hunt game mode: brew item '%#' does not fit %# slots - the contract does not open", item.c_str(), _bagSlotCount );
            return false;
        }
        if ( _brewRecipe.empty() == false && _pRecipes->find( _brewRecipe.key() ) == nullptr )
        {
            SW_LOG_ERROR_ID( "MonsterHunt.UnknownBrewRecipe", "Monster hunt game mode: the recipe catalog has no '%#' - the contract does not open", _brewRecipe.c_str() );
            return false;
        }
        if ( bPacked == false )
        {
            SW_LOG_ERROR_ID( "MonsterHunt.BagNotPacked", "Monster hunt game mode: oil '%#', potion '%#' and the first alcohol of the catalog do not fit %# slots - the contract does not open", _oil.c_str(),
                             _potion.c_str(), _bagSlotCount );
        }
        return bPacked;
    }

    bool MonsterHuntGameModeComponent::startQuest()
    {
        const hashed_string& questID = _pCatalog->findContract( _contract.key() )->_questID; // 계약은 validateSetup 이 보았다
        _questLog.reset();
        if ( questID.empty() )
        {
            _questLog.emplace( QuestCatalog::getEmpty() ); // 퀘스트를 적지 않은 계약도 조사가 빌릴 일지는 있다
            return true;
        }
        if ( acquireRequired( _quests.path(), _pQuests ) == false )
            return false;
        _questLog.emplace( *_pQuests );
        QuestLogComponent::bindActionContext( *_questLog, findManager(), findOnPlayerState<ReputationComponent>() );
        const QuestStartResult result = _questLog->start( questID, _hunterLevel );
        if ( result == QuestStartResult::Ok )
            return true;
        SW_LOG_ERROR_ID( "MonsterHunt.QuestNotStarted", "Monster hunt game mode: quest '%#' of contract '%#' does not start from '%#' (result %#) - the contract does not open", questID.c_str(), _contract.c_str(),
                         _quests.c_str(), static_cast<int32>( result ) );
        return false;
    }

    optional<int32> MonsterHuntGameModeComponent::findQuestDone() const
    {
        if ( _run.has_value() == false )
            return nullopt;
        const MonsterHuntContractDef* const pContract = _pCatalog->findContract( _contract.key() ); // 열린 판의 계약은 validateSetup 이 보았다
        return pContract->_questID.empty() == false && _questLog->getStatus( pContract->_questID ) == QuestStatus::Completed ? 1 : 0;
    }

    bool MonsterHuntGameModeComponent::initializeSkills()
    {
        _listLearnedSkill.clear();
        for ( const CatalogKey<MonsterHuntMutagenDef>& mutagen : _listMutagen )
        {
            if ( _pCatalog->findMutagen( mutagen.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "MonsterHunt.UnknownMutagen", "Monster hunt game mode: the catalog has no mutagen '%#' - the contract does not open", mutagen.c_str() );
            return false;
        }
        const utf8* const arrStatName[] = { _attackStat.c_str(), _pCatalog->getCombat()._intensityStat.c_str() }; // 판이 읽는 능력치 둘
        if ( _pCatalog->validateStatNames( arrStatName ) == false )
            return false;
        _skills.initialize( nullptr );
        if ( _skillTreeCatalog.empty() )
            return true;
        if ( acquireRequired( _skillTreeCatalog.path(), _pSkillTreeCatalog ) == false || _pSkillTreeCatalog->validateStatNames( arrStatName ) == false )
            return false;
        const SkillTreeDef* const pTree = _pSkillTreeCatalog->find( _skillTree.key() );
        if ( pTree == nullptr )
        {
            SW_LOG_ERROR_ID( "MonsterHunt.UnknownSkillTree", "Monster hunt game mode: '%#' has no skill tree '%#' - the contract does not open", _skillTreeCatalog.c_str(), _skillTree.c_str() );
            return false;
        }
        _skills.initialize( pTree );
        _skills.addPoints( _skillPoints );
        return true;
    }

    void MonsterHuntGameModeComponent::computeStats( StatBlock& outStats ) const
    {
        // 슬롯에 끼운(열린 그룹) 스킬만 능력치를 준다 — 배웠어도 빼면 빠진다. 변이원은 그 위에 더한다.
        outStats.clear();
        const SkillTreeDef* const pTree = _skills.getTree();
        vector<hashed_string>     listEquipped;
        getMutagens().collectEquippedSkills( listEquipped );
        for ( const hashed_string& skillID : listEquipped )
        {
            const SkillDef* const pSkill = pTree != nullptr ? pTree->findSkill( skillID ) : nullptr;
            if ( pSkill != nullptr )
                outStats.merge( pSkill->_statsPerRank, static_cast<float32>( _skills.getRank( skillID ) ) );
        }
        getMutagens().addStats( outStats );
        const MonsterHuntJobDef* const pJob = _pCatalog->findJob( _progress._job.getMainJob() );
        if ( pJob != nullptr && pJob->_statID.empty() == false )
            outStats.addValue( pJob->_statID, pJob->_valuePerLevel * static_cast<float32>( getJobLevel() ) );
    }

    bool MonsterHuntGameModeComponent::equipInFreeSlot( const hashed_string& skillID )
    {
        MonsterHuntMutagens& mutagens = requireRun()._mutagens;
        for ( int32 group = 0; group < mutagens.getGroupCount(); ++group )
        {
            const int32 slotCount = _pCatalog->getSlotGroups()[static_cast<size_t>( group )]._slotCount;
            for ( int32 slot = 0; slot < slotCount; ++slot )
            {
                if ( mutagens.getSkill( group, slot ).empty() && mutagens.equipSkill( group, slot, skillID ) == MonsterHuntSlotResult::Ok ) // 이미 끼운 스킬 · 닫힌 그룹이면 그대로다
                    return true;
            }
        }
        return false;
    }

    optional<int32> MonsterHuntGameModeComponent::findEquippedSkillCount() const
    {
        if ( _run.has_value() == false )
            return nullopt;
        vector<hashed_string> listEquipped;
        getMutagens().collectEquippedSkills( listEquipped );
        return static_cast<int32>( listEquipped.size() );
    }

    string MonsterHuntGameModeComponent::describeStep() const
    {
        const hashed_string stepID = _run.has_value() ? getInvestigation().getStepID() : hashed_string{};
        return stepID.empty() ? string( "none" ) : string( stepID.c_str() );
    }

    void MonsterHuntGameModeComponent::refreshSignIntensity()
    {
        StatBlock stats;
        computeStats( stats );
        _signIntensity = static_cast<int32>( stats.getValue( _pCatalog->getCombat()._intensityStat ) );
    }

    bool MonsterHuntGameModeComponent::submitLearnSkill()
    {
        const SkillTreeDef* const pTree         = _skills.getTree();
        const bool                bHunterActive = isStarted() && isAlive();
        if ( bHunterActive == false || pTree == nullptr )
            return false;
        vector<hashed_string> listEquipped;
        requireRun()._mutagens.collectEquippedSkills( listEquipped );
        for ( const hashed_string& learnedID : _listLearnedSkill )
        {
            // 배우고도 슬롯에서 빠진 스킬(`submitUnequip`)은 새 스킬보다 먼저 다시 끼운다
            if ( VectorUtil::contains( listEquipped, learnedID ) || equipInFreeSlot( learnedID ) == false )
                continue;
            getSoundQueue().queueEvent( _learnSound );
            SW_LOG_INFO_ID( "MonsterHunt.SkillEquipped", "[MonsterHunt] '%#' is back in a slot", learnedID.c_str() );
            refreshSignIntensity();
            return true;
        }
        for ( const SkillDef& skill : pTree->_listSkill )
        {
            if ( _skills.rankUp( skill._id, getHunterLevel() ) != SkillResult::Ok )
                continue;
            _listLearnedSkill.push_back( skill._id );
            (void)equipInFreeSlot( skill._id ); // 슬롯이 없으면 배우기만 한다
            getSoundQueue().queueEvent( _learnSound );
            SW_LOG_INFO_ID( "MonsterHunt.SkillLearned", "[MonsterHunt] learned '%#' (%# points left)", skill._id.c_str(), _skills.getPoints() );
            refreshSignIntensity();
            return true;
        }
        return false;
    }

    bool MonsterHuntGameModeComponent::submitMutagen()
    {
        if ( isStarted() == false || isAlive() == false )
            return false;
        MonsterHuntMutagens&  mutagens = requireRun()._mutagens;
        vector<hashed_string> listUsed;
        for ( int32 group = 0; group < mutagens.getGroupCount(); ++group )
        {
            listUsed.push_back( mutagens.getMutagen( group ) );
        }
        for ( int32 group = 0; group < mutagens.getGroupCount(); ++group )
        {
            if ( mutagens.getMutagen( group ).empty() == false )
                continue;
            for ( const CatalogKey<MonsterHuntMutagenDef>& mutagen : _listMutagen )
            {
                if ( VectorUtil::contains( listUsed, mutagen.key() ) || mutagens.equipMutagen( group, mutagen.key() ) != MonsterHuntSlotResult::Ok )
                    continue;
                getSoundQueue().queueEvent( _mutagenSound );
                SW_LOG_INFO_ID( "MonsterHunt.MutagenEquipped", "[MonsterHunt] mutagen '%#' in group %# matches %# skills", mutagen.c_str(), group, mutagens.countMatches( group ) );
                refreshSignIntensity();
                return true;
            }
        }
        return false;
    }

    bool MonsterHuntGameModeComponent::startGame()
    {
        _run.reset();                  // 열지 못하면 열리지 않은 판으로 남는다
        _bonusLevel               = 0; // 변이원 슬롯이 사냥꾼 레벨로 열리므로 `makeRun` 앞에서 비운다
        const bool bCatalogsBound = acquireBoundCatalog( _pCatalog ) && acquireBoundCatalog( _pRecipes ) && acquireBoundCatalog( _pItemCatalog );
        const bool bQuestStarted  = bCatalogsBound && acquireRequired( _elementChart.path(), _pChart ) && validateSetup() && startQuest();
        if ( bQuestStarted == false )
            return false;
        optional<MonsterHuntGameState> run       = makeRun();
        const bool                     bEquipped = run.has_value() && initializeBag();
        if ( bEquipped == false || initializeSkills() == false )
            return false;
        if ( PlayerStatsSubsystem::findProgressFileName( *this ).empty() )
            return false; // 피로도 · 직업 레벨을 남기는 판이라 진행 파일 이름 없이는 열지 않는다(까닭은 위 함수가 남겼다)
        _run.emplace( std::move( *run ) );
        openProgress();
        refreshSignIntensity();
        refreshWeaknessKnown();
        _attackCooldown.clear();
        _dodge.clear();
        _monsterAttack.clear();
        _enrage.reset();
        _statusRemaining.clear();
        _statusTick.clear();
        _monsterStatus   = hashed_string{};
        _playerPosition  = _startPosition;
        _monsterPosition = _spawnPosition;
        _commandMove     = float2{ 0.0f, 0.0f };
        _playerHP        = _playerMaxHP;
        return true;
    }

    void MonsterHuntGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "MonsterHunt.Started", "[MonsterHunt] contract '%#' offers %# - the input arrives as commands (raise, accept, move, investigate, attack, dodge, sign, oil, potion)", _contract.c_str(),
                        getHaggle().getOffer() );
    }

    float32 MonsterHuntGameModeComponent::computeMonsterDistance() const
    {
        return float2::getDistance( _playerPosition, _monsterPosition );
    }

    void MonsterHuntGameModeComponent::collectNearbyClues( vector<const MonsterHuntClueDef*>& outListClue ) const
    {
        getInvestigation().senseClues( getPlayerPosition()._value, _senseRadius, outListClue );
    }

    void MonsterHuntGameModeComponent::refreshWeaknessKnown()
    {
        vector<const MonsterHuntWeakness*> listWeakness;
        getBestiary().collectKnownWeaknesses( _monster.key(), listWeakness );
        _bWeaknessKnown = listWeakness.empty() == false ? SW_TRUE : SW_FALSE;
    }

    bool MonsterHuntGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( getPlayerPosition()._value, outFocusObject, outFocusPosition );
    }

    void MonsterHuntGameModeComponent::openProgress()
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr && pStats->readProgress( *this, _progress ) == false )
            SW_LOG_ERROR_ID( "MonsterHunt.ProgressRefused", "[MonsterHunt] 저장한 진행 '%#' 을 읽지 못해 지금 값을 둔다", string( getProgressFile() ).c_str() );
        advanceFatigueDay();
    }

    void MonsterHuntGameModeComponent::saveProgress() const
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr )
            return; // 플랫폼 저장이 없는 실행(전용 서버 · 테스트)은 컴포넌트가 사는 동안만 남긴다
        if ( pStats->writeProgress( *this, _progress ) == false )
            SW_LOG_WARNING_ID( "MonsterHunt.ProgressNotSaved", "[MonsterHunt] 진행을 저장하지 못했다 — 게임을 끄면 사라진다" );
    }

    void MonsterHuntGameModeComponent::advanceFatigueDay()
    {
        const int64 unixSeconds = DeterministicRunUtil::nowUnixMilliseconds().count() / MonsterHuntGameModeComponentInternal::kMillisecondsPerSecond;
        _progress._fatigue.advanceDay( _fatigueRules, PeriodicProgress::computeDay( unixSeconds, _fatigueRules._resetHour ) );
    }

    int32 MonsterHuntGameModeComponent::getFatigueLeft() const
    {
        return _progress._fatigue.getRemaining( _fatigueRules, hashed_string( MonsterHuntGameModeComponentInternal::kFatigueAllowance ) );
    }

    bool MonsterHuntGameModeComponent::pollCanPayFatigue()
    {
        advanceFatigueDay();
        const int32 cost = _pCatalog->findContract( _contract.key() )->_fatigue;
        if ( cost == 0 || getFatigueLeft() >= cost )
            return true;
        SW_LOG_INFO_ID( "MonsterHunt.TooTired", "[MonsterHunt] contract '%#' needs %# fatigue, %# left today", _contract.c_str(), cost, getFatigueLeft() );
        return false;
    }

    bool MonsterHuntGameModeComponent::submitJob( const hashed_string& jobID )
    {
        const bool bTown = isMatchInProgress() && _phase != MonsterHuntPhase::Hunt;
        if ( bTown == false || _progress._job.setMainJob( _pCatalog->getJobTree(), jobID ) == false )
            return false;
        refreshSignIntensity();
        saveProgress();
        SW_LOG_INFO_ID( "MonsterHunt.JobTaken", "[MonsterHunt] the hunter is a '%#' of level %# now", jobID.c_str(), getJobLevel() );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitNextJob()
    {
        if ( isMatchInProgress() == false )
            return false;
        const vector<JobDef>& listJob = _pCatalog->getJobTree()._listJob;
        const int32           count   = static_cast<int32>( listJob.size() );
        int32                 start   = 0; // 지금 직업의 다음 칸(직업이 없으면 처음)
        for ( int32 index = 0; index < count; ++index )
        {
            if ( listJob[static_cast<size_t>( index )]._id == _progress._job.getMainJob() )
                start = index + 1;
        }
        for ( int32 offset = 0; offset < count; ++offset )
        {
            const hashed_string& jobID = listJob[static_cast<size_t>( MathUtil::wrapIndex( start + offset, count ) )]._id;
            if ( jobID != _progress._job.getMainJob() && submitJob( jobID ) )
                return true;
        }
        return false;
    }

    void MonsterHuntGameModeComponent::resetProgress()
    {
        if ( isStarted() == false )
            return;
        _progress = MonsterHuntProgress{};
        advanceFatigueDay();
        refreshSignIntensity();
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr )
            pStats->discardRefusedProgress( *this ); // 일부러 비웠으니 거절한 파일도 덮는다
        saveProgress();
    }

    bool MonsterHuntGameModeComponent::submitRaise()
    {
        const bool bInHaggle = isMatchInProgress() && _phase == MonsterHuntPhase::Haggle;
        if ( bInHaggle == false || pollCanPayFatigue() == false )
            return false;
        MonsterHuntHaggle&            haggle = requireRun()._haggle;
        const MonsterHuntHaggleResult result = haggle.propose( haggle.getOffer() + _askStep );
        SW_LOG_INFO_ID( "MonsterHunt.Haggled", "[MonsterHunt] haggling result %#, offer %#", static_cast<int32>( result ), getReward() );
        beginInvestigation();
        return true;
    }

    bool MonsterHuntGameModeComponent::submitAccept()
    {
        const bool bInHaggle = isMatchInProgress() && _phase == MonsterHuntPhase::Haggle;
        if ( bInHaggle == false || pollCanPayFatigue() == false )
            return false;
        (void)requireRun()._haggle.acceptOffer(); // 받을 보상은 `getFinalReward` 로 읽는다
        beginInvestigation();
        return true;
    }

    void MonsterHuntGameModeComponent::beginInvestigation()
    {
        MonsterHuntGameState& run = requireRun();
        if ( run._haggle.isClosed() == false )
            return;
        _phase           = MonsterHuntPhase::Investigate;
        const int32 cost = _pCatalog->findContract( _contract.key() )->_fatigue;
        if ( cost > 0 )
        {
            (void)_progress._fatigue.trySpend( _fatigueRules, hashed_string( MonsterHuntGameModeComponentInternal::kFatigueAllowance ), cost ); // 흥정 명령이 남음을 보았다
            saveProgress();
        }
        getSoundQueue().queueEvent( _contractSound );
        if ( run._alchemy.meditate( *_bag ) == false )
            SW_LOG_WARNING_ID( "MonsterHunt.NoAlcohol", "[MonsterHunt] no alcohol in the bag - oil and potion stay empty" );
        SW_LOG_INFO_ID( "MonsterHunt.ContractTaken", "[MonsterHunt] contract taken for %#", run._haggle.getFinalReward() );
        if ( run._investigation.isSolved() )
            beginHunt(); // 단서 없는 의뢰
    }

    bool MonsterHuntGameModeComponent::submitMove( float2 move )
    {
        if ( isStarted() == false || isAlive() == false )
            return false;
        _commandMove = move;
        return true;
    }

    bool MonsterHuntGameModeComponent::submitInvestigate()
    {
        if ( isMatchInProgress() == false || _phase != MonsterHuntPhase::Investigate )
            return false;
        MonsterHuntInvestigation&         investigation = requireRun()._investigation;
        vector<const MonsterHuntClueDef*> listClue;
        collectNearbyClues( listClue );
        for ( const MonsterHuntClueDef* pClue : listClue )
        {
            if ( investigation.investigate( pClue->_id, getPlayerPosition()._value ) != MonsterHuntClueResult::Found )
                continue; // 감각 안이지만 아직 멀다
            ++_foundClueCount;
            reportEvents();
            if ( investigation.isSolved() )
                beginHunt();
            return true;
        }
        return false;
    }

    void MonsterHuntGameModeComponent::beginHunt()
    {
        _phase           = MonsterHuntPhase::Hunt;
        _monsterHP       = _monsterMaxHP;
        _monsterPosition = _spawnPosition;
        _monsterAttack.start( _monsterAttackInterval );
        getSoundQueue().queueEvent( _monsterSound );
        (void)requireRun()._bestiary.investigate( _monster.key() ); // 이미 아는 단계면 그대로다
        reportEvents();
        SW_LOG_INFO_ID( "MonsterHunt.HuntStarted", "[MonsterHunt] '%#' comes out of its lair", _monster.c_str() );
    }

    bool MonsterHuntGameModeComponent::submitAttack( bool bStrong )
    {
        const bool bHunting = isMatchInProgress() && _phase == MonsterHuntPhase::Hunt;
        if ( bHunting == false || _attackCooldown.isActive() )
            return false;
        MonsterHuntGameState& run = requireRun();
        if ( run._combat.spendActionCost( bStrong ? MonsterHuntAction::StrongAttack : MonsterHuntAction::FastAttack ) != MonsterHuntCombatResult::Ok )
            return false;
        _attackCooldown.start( _attackCooldownDuration );
        const hashed_string& swingSound = bStrong ? _strongSound : _fastSound;
        getSoundQueue().queueEvent( swingSound );
        if ( computeMonsterDistance() > _attackReach )
            return true; // 빗나갔다 — 오일 횟수는 쓰지 않는다
        StatBlock stats;
        computeStats( stats );
        const float32       attackScale = 1.0f + stats.getValue( _attackStat ) / MonsterHuntGameModeComponentInternal::kPercent;
        const float32       baseDamage  = ( bStrong ? _strongDamage : _fastDamage ) * attackScale * run._combat.computeDamageScale();
        const hashed_string element     = run._alchemy.consumeOilHit();
        run._combat.recordHitLanded();
        damageMonster( baseDamage, element );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitDodge()
    {
        const bool bHunting = isMatchInProgress() && _phase == MonsterHuntPhase::Hunt;
        if ( bHunting == false || requireRun()._combat.spendActionCost( MonsterHuntAction::Dodge ) != MonsterHuntCombatResult::Ok )
            return false;
        _dodge.start( _dodgeDuration );
        getSoundQueue().queueEvent( _dodgeSound );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitRoll()
    {
        const bool bHunting = isMatchInProgress() && _phase == MonsterHuntPhase::Hunt;
        if ( bHunting == false || requireRun()._combat.spendActionCost( MonsterHuntAction::Roll ) != MonsterHuntCombatResult::Ok )
            return false;
        _dodge.start( _rollDuration );
        getSoundQueue().queueEvent( _dodgeSound );
        SW_LOG_INFO_ID( "MonsterHunt.Rolled", "[MonsterHunt] the hunter rolls for %# s", _rollDuration.toSecondsFloat32() );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitSign( bool bAlternate )
    {
        const bool bHunting = isMatchInProgress() && _phase == MonsterHuntPhase::Hunt;
        if ( bHunting == false || computeMonsterDistance() > _signReach )
            return false;
        StatBlock stats;
        computeStats( stats );
        const MonsterHuntSignCast cast = requireRun()._combat.castSign( _sign.key(), bAlternate, &_skills, stats, _pChart.get() );
        if ( cast._result != MonsterHuntCombatResult::Ok )
            return false;
        const MonsterHuntSignDef* const pSign = _pCatalog->findSign( _sign.key() );
        if ( pSign != nullptr )
            getSoundQueue().queueEvent( pSign->_castSound );
        if ( cast._status.empty() == false )
            applyStatus( cast._status );
        damageMonster( cast._power, cast._element );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitOil()
    {
        return isStarted() && isAlive() && requireRun()._alchemy.applyOil( _oil.key(), *_bag ) == MonsterHuntUseResult::Ok;
    }

    bool MonsterHuntGameModeComponent::submitBrew()
    {
        const bool bCanBrew = isStarted() && isAlive() && _brewRecipe.empty() == false;
        if ( bCanBrew == false || requireRun()._alchemy.brew( _brewRecipe.key(), *_bag, hashed_string{}, getHunterLevel() ) != CraftResult::Ok )
            return false;
        getSoundQueue().queueEvent( _brewSound );
        SW_LOG_INFO_ID( "MonsterHunt.Brewed", "[MonsterHunt] brewed '%#'", _brewRecipe.c_str() );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitPotion()
    {
        const bool bHunterActive = isStarted() && isAlive();
        if ( bHunterActive == false || requireRun()._alchemy.drink( _potion.key(), *_bag ) != MonsterHuntUseResult::Ok )
            return false;
        getSoundQueue().queueEvent( _potionSound );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitBomb()
    {
        const bool bHunting = isStarted() && isAlive() && _phase == MonsterHuntPhase::Hunt && _bomb.empty() == false;
        if ( bHunting == false || computeMonsterDistance() > _signReach )
            return false;
        hashed_string element;
        if ( requireRun()._alchemy.throwBomb( _bomb.key(), *_bag, element ) != MonsterHuntUseResult::Ok )
            return false;
        SW_LOG_INFO_ID( "MonsterHunt.BombThrown", "[MonsterHunt] bomb '%#' hits for %# base damage", _bomb.c_str(), _bombDamage );
        damageMonster( _bombDamage, element );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitReadBook()
    {
        const bool bReading = isStarted() && isAlive();
        if ( bReading == false || requireRun()._bestiary.readBook( _monster.key() ) == false )
            return false;
        reportEvents();
        return true;
    }

    bool MonsterHuntGameModeComponent::submitAdrenaline()
    {
        const bool bHunting = isMatchInProgress() && _phase == MonsterHuntPhase::Hunt;
        if ( bHunting == false || requireRun()._combat.getAdrenalinePoints() <= 0 )
            return false;
        const int32 points = requireRun()._combat.consumeAdrenalinePoints();
        _playerHP          = MathUtil::min( _playerMaxHP, _playerHP + points * _adrenalineHeal );
        getSoundQueue().queueEvent( _potionSound );
        SW_LOG_INFO_ID( "MonsterHunt.AdrenalineSpent", "[MonsterHunt] %# adrenaline points heal the hunter to %# HP", points, _playerHP );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitLevelUp()
    {
        const bool bTrainable = isStarted() && isAlive() && _levelUpGain > 0 && _bonusLevel == 0;
        if ( bTrainable == false )
            return false;
        _bonusLevel = _levelUpGain;
        requireRun()._mutagens.setCharacterLevel( getHunterLevel() );
        _progress._job.addLevel( _levelUpGain );
        saveProgress();
        refreshSignIntensity();
        getSoundQueue().queueEvent( _learnSound );
        SW_LOG_INFO_ID( "MonsterHunt.LevelUp", "[MonsterHunt] training done: the hunter is level %# now", getHunterLevel() );
        return true;
    }

    bool MonsterHuntGameModeComponent::submitUnequip()
    {
        if ( isStarted() == false || isAlive() == false )
            return false;
        MonsterHuntMutagens&  mutagens = requireRun()._mutagens;
        vector<hashed_string> listEquipped;
        mutagens.collectEquippedSkills( listEquipped );
        if ( listEquipped.empty() )
            return false;
        for ( int32 group = 0; group < mutagens.getGroupCount(); ++group )
        {
            const int32 slotCount = _pCatalog->getSlotGroups()[static_cast<size_t>( group )]._slotCount;
            for ( int32 slot = 0; slot < slotCount; ++slot )
            {
                if ( mutagens.getSkill( group, slot ) == listEquipped.front() )
                {
                    mutagens.clearSlot( group, slot );
                    SW_LOG_INFO_ID( "MonsterHunt.SkillUnequipped", "[MonsterHunt] '%#' leaves its slot", listEquipped.front().c_str() );
                    refreshSignIntensity();
                    return true;
                }
            }
        }
        return false;
    }

    void MonsterHuntGameModeComponent::damageMonster( float32 baseDamage, const hashed_string& element )
    {
        getSoundQueue().queueEvent( _hitSound );
        hurtMonster( MathUtil::roundToIntClamped<int32>( MathUtil::floor( baseDamage * getBestiary().computeMultiplier( _monster.key(), element ) ) ) );
    }

    void MonsterHuntGameModeComponent::hurtMonster( int32 damage )
    {
        if ( DepletionUtil::take( _monsterHP, damage )._bDepleted == SW_FALSE )
        {
            addRage( damage );
            return;
        }
        (void)requireRun()._bestiary.recordKill( _monster.key() ); // 지식이 오르지 않아도 처치다
        reportEvents();
        finishGame( MatchResult::Win );
    }

    void MonsterHuntGameModeComponent::addRage( int32 damage )
    {
        _enrage.addDamageTaken( _enrageRules, damage );
        if ( _enrage.tryActivate( _enrageRules ) == false )
            return;
        getSoundQueue().queueEvent( _monsterSound );
        SW_LOG_INFO_ID( "MonsterHunt.Enraged", "[MonsterHunt] '%#' flies into a rage", _monster.c_str() );
    }

    void MonsterHuntGameModeComponent::applyStatus( const hashed_string& statusID )
    {
        const MonsterHuntStatusDef* const pStatus = _pCatalog->findStatus( statusID ); // 상성표의 상태이상은 `validateSetup` 이 카탈로그에 있음을 보았다
        if ( pStatus == nullptr )
            return;
        _monsterStatus = statusID;
        _statusRemaining.start( pStatus->_duration );
        _statusTick.start( pStatus->_tickInterval );
        SW_LOG_INFO_ID( "MonsterHunt.StatusApplied", "[MonsterHunt] '%#' is on the monster for %# s", statusID.c_str(), pStatus->_duration.toSecondsFloat32() );
    }

    float32 MonsterHuntGameModeComponent::updateStatus( GameSeconds frameTime )
    {
        const MonsterHuntStatusDef* const pStatus = _monsterStatus.empty() ? nullptr : _pCatalog->findStatus( _monsterStatus );
        if ( pStatus == nullptr )
            return 1.0f;
        const bool bTicked = _statusTick.updateRepeat( frameTime, pStatus->_tickInterval, pStatus->_tickDamage > 0 );
        (void)_statusRemaining.update( frameTime ); // 끝났는지는 `isActive` 로 본다
        const float32 speedScale = pStatus->_speedScale;
        if ( _statusRemaining.isActive() == false )
        {
            SW_LOG_INFO_ID( "MonsterHunt.StatusEnded", "[MonsterHunt] '%#' wears off", _monsterStatus.c_str() );
            _monsterStatus = hashed_string{};
        }
        if ( bTicked )
            hurtMonster( pStatus->_tickDamage );
        return speedScale;
    }

    void MonsterHuntGameModeComponent::reportEvents()
    {
        MonsterHuntGameState& run = requireRun();
        _listInvestigationEvent.clear();
        run._investigation.pollEvents( _listInvestigationEvent );
        for ( const MonsterHuntInvestigationEvent& event : _listInvestigationEvent )
        {
            getSoundQueue().queueEvent( _arrInvestigationSound[event._kind] );
            switch ( event._kind )
            {
                case MonsterHuntInvestigationEvent::Kind::ClueFound:
                {
                    SW_LOG_INFO_ID( "MonsterHunt.ClueFound", "[MonsterHunt] clue '%#' of step '%#'", event._clueID.c_str(), event._stepID.c_str() );
                    break;
                }
                case MonsterHuntInvestigationEvent::Kind::StepCompleted:
                {
                    SW_LOG_INFO_ID( "MonsterHunt.StepCompleted", "[MonsterHunt] step '%#' is done", event._stepID.c_str() );
                    break;
                }
                case MonsterHuntInvestigationEvent::Kind::Solved:
                {
                    SW_LOG_INFO_ID( "MonsterHunt.Solved", "[MonsterHunt] the investigation is solved" );
                    break;
                }
                case MonsterHuntInvestigationEvent::Kind::Count:
                {
                    break;
                }
            }
        }
        _listQuestEvent.clear();
        _questLog->pollEvents( _listQuestEvent );
        for ( const QuestEvent& event : _listQuestEvent )
        {
            if ( event._kind != QuestEvent::Kind::Completed )
                continue;
            getSoundQueue().queueEvent( _questSound );
            SW_LOG_INFO_ID( "MonsterHunt.QuestCompleted", "[MonsterHunt] quest '%#' is done", event._questID.c_str() );
        }
        _listBestiaryEvent.clear();
        run._bestiary.pollEvents( _listBestiaryEvent );
        if ( _listBestiaryEvent.empty() == false )
            refreshWeaknessKnown(); // 도감은 이 알림과 함께 바뀐다
        for ( const MonsterHuntBestiaryEvent& event : _listBestiaryEvent )
        {
            getSoundQueue().queueEvent( _knowledgeSound );
            if ( event._kind == MonsterHuntBestiaryEvent::Kind::KnowledgeRaised )
                SW_LOG_INFO_ID( "MonsterHunt.KnowledgeRaised", "[MonsterHunt] knowledge of '%#' is %# now", event._monsterID.c_str(), event._value );
            else
                SW_LOG_INFO_ID( "MonsterHunt.WeaknessRevealed", "[MonsterHunt] '%#' is weak to '%#'", event._monsterID.c_str(), event._weaknessID.c_str() );
        }
    }

    void MonsterHuntGameModeComponent::updateHunt( GameSeconds frameTime )
    {
        const float32         deltaTime = frameTime.count();
        MonsterHuntGameState& run       = requireRun();
        run._combat.update( frameTime );
        run._alchemy.update( frameTime );
        (void)_attackCooldown.update( frameTime ); // 끝났는지는 `isActive` 로 본다
        (void)_dodge.update( frameTime );
        if ( run._alchemy.isEffectActive( _potion.key() ) )
        {
            _healProgress.add( _potionHealPerSecond * deltaTime );
            _playerHP = MathUtil::min( _playerMaxHP, _playerHP + _healProgress.takeWhole() );
        }
        _enrage.update( frameTime );
        const bool    bEnraged   = _enrage.isActive();
        const float32 speedScale = updateStatus( frameTime ) * ( bEnraged ? _enrageSpeedScale : 1.0f );
        if ( isMatchEnded() )
            return; // 상태이상 피해로 괴물이 쓰러졌다
        const float32 distance = computeMonsterDistance();
        const float32 approach = MathUtil::min( _monsterSpeed * speedScale * deltaTime, distance - _monsterReach );
        if ( approach > 0.0f )
        {
            const float2 toPlayer = ( _playerPosition - _monsterPosition ) * ( approach / distance );
            _monsterPosition += WalkSweep::walkOnGround( findManager(), getMonsterPosition(), toPlayer, _walkSettings._bodyRadius ); // 바위에 막히면 따라 미끄러진다
        }
        const bool bInReach = computeMonsterDistance() <= _monsterReach + MathUtil::kLooseEpsilon;
        if ( _monsterAttack.updateRepeat( frameTime, _monsterAttackInterval, bInReach ) == false || _dodge.isActive() )
            return;
        run._combat.recordHitTaken();
        getSoundQueue().queueEvent( _hurtSound );
        const int32 strikeDamage = MathUtil::roundToIntClamped<int32>( static_cast<float32>( _monsterDamage ) * _enrage.getDamageScale( _enrageRules ) );
        if ( DepletionUtil::take( _playerHP, strikeDamage )._bDepleted == SW_TRUE )
            finishGame( MatchResult::Lose );
    }

    void MonsterHuntGameModeComponent::finishGame( MatchResult result )
    {
        finishMatch( result );
        if ( result == MatchResult::Win )
        {
            _progress._job.addLevel( _pCatalog->findContract( _contract.key() )->_jobLevels );
            saveProgress();
        }
        if ( result == MatchResult::Win )
            SW_LOG_INFO_ID( "MonsterHunt.Victory", "[MonsterHunt] '%#' is slain - the reward is %#", _monster.c_str(), getHaggle().getFinalReward() );
        else
            SW_LOG_INFO_ID( "MonsterHunt.Defeat", "[MonsterHunt] the hunter fell" );
    }

    void MonsterHuntGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( isAlive() == false )
            return; // 흥정은 명령이 진행한다
        _playerPosition = _walkSettings.walk( findManager(), _playerPosition, _commandMove, deltaTime );
        if ( _questLog.has_value() )
        {
            // 이 일지는 컴포넌트 밖이라 동작 문맥과 시간 제한을 여기서 챙긴다
            QuestLogComponent::bindActionContext( *_questLog, findManager(), findOnPlayerState<ReputationComponent>() );
            _questLog->update( deltaTime );
        }
        if ( _phase == MonsterHuntPhase::Hunt )
            updateHunt( frameTime );
    }

    void MonsterHuntGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        if ( getMatchResult() == MatchResult::Win )
            MinigameResultValue::addMoney( outListValue, getHaggle().getFinalReward() );
    }

    void MonsterHuntGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( MonsterHuntGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 자리 · 체력 · 단계 · 공격 · 회피 · 괴물 공격 타이머는 상태 칸이다(`GameModeComponent::serializeState`). 규칙 객체는 같은 카탈로그로 연 뒤에 읽는다(키트 계약).
        // 열린 판(`_run`)만 쓰고 읽는다. 열리지 않은 판은 규칙 상태도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( _run.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MonsterHunt.StateNeedsRun", "Monster hunt game mode: state read or written before the contract is open - refused" );
            io.fail();
            return;
        }
        // 규칙 상태는 같은 카탈로그로 새로 만들어 읽고 끝까지 맞을 때만 갈아 끼운다(`StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다). 칸 순서는 흥정 · 조사 · 일지 · 도감 · 전투 · 연금술 · 가방 · 변이원이다.
        const auto ioRun = [&]( MonsterHuntGameState& run )
        {
            io.value( run._haggle );
            io.value( run._investigation );
            const bool bQuestLogRead = io.optionalValue( _questLog, [this]
            { return optional<QuestLog>{ QuestLog{ _pQuests != nullptr ? *_pQuests : QuestCatalog::getEmpty() } }; } );
            io.value( run._bestiary );
            io.value( run._combat );
            io.value( run._alchemy );
            const bool bBagRead = io.optionalValue( _bag, [this]
            { return optional<Inventory>{
                  Inventory{ *_pItemCatalog, _bagSlotCount }
 }; } );
            io.value( run._mutagens );
            return bQuestLogRead && bBagRead;
        };
        if ( io.isWriting() )
        {
            if ( ioRun( *_run ) == false )
                return;
        }
        else
        {
            optional<MonsterHuntGameState> made  = makeRun();
            const bool                     bRead = io.validate( made.has_value() ) && ioRun( *made );
            if ( bRead == false || io.isOk() == false )
                return;
            _run.emplace( std::move( *made ) );
        }
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        const bool bHealthValid = _playerHP <= _playerMaxHP && _monsterHP <= _monsterMaxHP;
        const bool bPhaseValid  = ( _phase == MonsterHuntPhase::Haggle ) != _run->_haggle.isClosed();
        const bool bLevelValid  = _bonusLevel == 0 || _bonusLevel == _levelUpGain; // 훈련은 한 번에 `_levelUpGain` 이다
        const bool bStatusValid = _monsterStatus.empty() || _pCatalog->findStatus( _monsterStatus ) != nullptr;
        const bool bStateValid  = bHealthValid && bPhaseValid;
        const bool bExtraValid  = bLevelValid && bStatusValid;
        if ( io.validate( bStateValid && bExtraValid ) == false )
            return;
        _run->_mutagens.setCharacterLevel( getHunterLevel() ); // 변이원 슬롯은 레벨을 싣지 않는다 — 훈련으로 오른 레벨까지 다시 건다
        SkillTreeState skills;                                 // 배운 것은 상태 칸(`_listLearnedSkill`)이다 — 트리에 다시 건다
        skills.initialize( _skills.getTree() );
        skills.addPoints( _skillPoints );
        for ( const hashed_string& skillID : _listLearnedSkill )
        {
            if ( io.validate( skills.rankUp( skillID, getHunterLevel() ) == SkillResult::Ok ) == false ) // 트리가 바뀌어 배울 수 없는 저장은 거절한다
                return;
        }
        _skills = std::move( skills );
        refreshSignIntensity();
        refreshWeaknessKnown();
    }
} // namespace sw
