#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Component/JRPGGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/AABB2D.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

namespace sw
{
    namespace
    {
        struct JRPGGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "JRGM" };
            static constexpr const utf8*     kDungeonAllowance      = "jrpg_dungeon";
            static constexpr int64           kMillisecondsPerSecond = 1000;

            static int64 computeUnixSeconds() { return DeterministicRunUtil::nowUnixMilliseconds().count() / kMillisecondsPerSecond; }
        };
    } // namespace

    JRPGGameModeComponent::JRPGGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pItemCatalog{}
        , _pChart{}
        , _bag{}
        , _judge{}
        , _run{}
        , _listBattleEvent{}
        , _listPartyEvent{}
        , _progress{}
        , _commandMove{ 0.0f, 0.0f }
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    JRPGGameModeComponent::~JRPGGameModeComponent() = default;

    class JRPGGameModeComponent::TimingInput final : public IJRPGTimingInput
    {
    public:
        explicit TimingInput( const JRPGGameModeComponent& owner )
            : _owner{ owner }
        {
        }

        bool tryGetPressOffset( JRPGTimingKind kind, int32 memberIndex, float32& outOffset ) const override
        {
            const size_t step = static_cast<size_t>( kind != JRPGTimingKind::Block ? memberIndex : _owner.getParty().getMemberCount() ); // 막기는 라운드에 한 번 누른다
            if ( step >= _owner._listTimingPressed.size() || _owner._listTimingPressed[step] == SW_FALSE )
                return false;
            outOffset = _owner._listTimingOffset[step];
            return true;
        }

        bool tryGetHitResponse( int32 hitIndex, JRPGDefenseResponse& outResponse, float32& outOffset ) const override
        {
            const size_t step = static_cast<size_t>( _owner.getParty().getMemberCount() ) + 1 + static_cast<size_t>( hitIndex );
            if ( step >= _owner._listTimingPressed.size() || _owner._listTimingPressed[step] == SW_FALSE )
                return false;
            outResponse = static_cast<JRPGDefenseResponse>( _owner._listTimingResponse[step] );
            outOffset   = _owner._listTimingOffset[step];
            return true;
        }

    private:
        const JRPGGameModeComponent& _owner;
    };

    bool JRPGGameModeComponent::validateSetup() const
    {
        const bool bBothTeamsSet = _listHero.empty() == false && _listBoss.empty() == false;
        const bool bAreaKnown    = _listPlace.empty() == false || _pCatalog->findArea( _area.key() ) != nullptr; // 장소가 있는 판은 장소마다 지역을 적는다(`validatePlaces`)
        if ( bBothTeamsSet == false || bAreaKnown == false )
        {
            SW_LOG_ERROR_ID( "JRPG.SetupIncomplete", "JRPG game mode: heroes (%#), boss enemies (%#) and a known encounter area ('%#') are all required - the trail does not open",
                             _listHero.size(), _listBoss.size(), _area.c_str() );
            return false;
        }
        if ( _restClass.empty() == false && _pCatalog->findClass( _restClass.key() ) == nullptr )
        {
            SW_LOG_ERROR_ID( "JRPG.UnknownRestClass", "JRPG game mode: the catalog has no class '%#' to teach at the inn - the trail does not open", _restClass.c_str() );
            return false;
        }
        if ( _combo.empty() == false && _pCatalog->findCombo( _combo.key() ) == nullptr )
        {
            SW_LOG_ERROR_ID( "JRPG.UnknownCombo", "JRPG game mode: the catalog has no combo '%#' - the trail does not open", _combo.c_str() );
            return false;
        }
        for ( const CatalogKey<JRPGEnemyDef>& boss : _listBoss )
        {
            if ( _pCatalog->findEnemy( boss.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "JRPG.UnknownBoss", "JRPG game mode: the catalog has no enemy '%#' - the trail does not open", boss.c_str() );
            return false;
        }
        return validatePlaces() && validateStory();
    }

    bool JRPGGameModeComponent::validatePlaces() const
    {
        for ( const JRPGPlaceDef& place : _listPlace )
        {
            const AABB2D box{ place._min, place._max };
            const bool   bAreaKnown = place._area.empty() || _pCatalog->findArea( place._area.key() ) != nullptr;
            const bool   bInsideBox = box.contains( place._arrival ) && box.contains( place._gate );
            const bool   bValid     = place._id.empty() == false && bAreaKnown && bInsideBox;
            if ( bValid )
                continue;
            SW_LOG_ERROR_ID( "JRPG.PlaceInvalid", "JRPG 판: 장소 '%#' 는 id 가 있고, 조우 지역 '%#' 이 카탈로그에 있고, 도착 자리와 문이 걷는 네모 안이어야 한다", place._id.c_str(), place._area.c_str() );
            return false;
        }
        if ( VectorUtil::findDuplicateBy<&JRPGPlaceDef::_id>( _listPlace ) != nullptr )
        {
            SW_LOG_ERROR_ID( "JRPG.PlaceDuplicate", "JRPG 판: 장소 id 가 겹친다" );
            return false;
        }
        if ( _listPlace.empty() == false && findGoalPlace() == nullptr )
        {
            SW_LOG_ERROR_ID( "JRPG.GoalOutsidePlaces", "JRPG 판: 목표 자리가 어느 장소의 걷는 네모에도 없어 보스에 닿을 수 없다" );
            return false;
        }
        return true;
    }

    const JRPGPlaceDef* JRPGGameModeComponent::findPlace() const
    {
        return VectorUtil::findBy<&JRPGPlaceDef::_id>( _listPlace, _placeID );
    }

    const JRPGPlaceDef* JRPGGameModeComponent::findGoalPlace() const
    {
        return VectorUtil::findIf( _listPlace, [this]( const JRPGPlaceDef& place )
        { return AABB2D{ place._min, place._max }.contains( _goalPosition ); } );
    }

    int32 JRPGGameModeComponent::getPlaceIndex() const
    {
        const JRPGPlaceDef* const pPlace = findPlace();
        return pPlace != nullptr ? static_cast<int32>( pPlace - _listPlace.data() ) : constant::invalid_index::kInt32;
    }

    bool JRPGGameModeComponent::isNearGate() const
    {
        const JRPGPlaceDef* const pPlace = findPlace();
        return pPlace != nullptr && isNear( pPlace->_gate );
    }

    GroundWalkSettings JRPGGameModeComponent::makeWalkSettings() const
    {
        GroundWalkSettings        settings = _walkSettings;
        const JRPGPlaceDef* const pPlace   = findPlace();
        if ( pPlace != nullptr )
        {
            settings._min = pPlace->_min;
            settings._max = pPlace->_max;
        }
        return settings;
    }

    bool JRPGGameModeComponent::submitWorldMap()
    {
        if ( isMatchInProgress() == false )
            return false;
        if ( _phase == JRPGGamePhase::WorldMap )
        {
            _phase = JRPGGamePhase::Explore; // 고르지 않고 닫는다 — 걷던 자리 그대로다
            return true;
        }
        if ( _phase != JRPGGamePhase::Explore || isNearGate() == false )
            return false;
        _commandMove = float2{ 0.0f, 0.0f };
        _phase       = JRPGGamePhase::WorldMap;
        return true;
    }

    bool JRPGGameModeComponent::submitTravel( const hashed_string& placeID )
    {
        const JRPGPlaceDef* const pDestination = VectorUtil::findBy<&JRPGPlaceDef::_id>( _listPlace, placeID );
        const bool                bMapOpen     = isMatchInProgress() && _phase == JRPGGamePhase::WorldMap;
        const bool                bElsewhere   = pDestination != nullptr && ( placeID == _placeID ) == false;
        if ( bMapOpen == false || bElsewhere == false )
            return false;
        _placeID        = placeID;
        _playerPosition = pDestination->_arrival;
        _stride.reset();
        requireRun()._walker.restartGrace(); // 조우 거리는 도착한 자리부터 센다
        ++_travelCount;
        _phase = JRPGGamePhase::Explore;
        SW_LOG_INFO_ID( "JRPG.Traveled", "[JRPG] 세계 지도에서 '%#' 로 간다", placeID.c_str() );
        return true;
    }

    bool JRPGGameModeComponent::validateStory() const
    {
        const auto isKnownEnemy = [this]( const CatalogKey<JRPGEnemyDef>& enemy )
        { return _pCatalog->findEnemy( enemy.key() ) != nullptr; };
        for ( const StoryCharacterDef& character : _storyRules._listCharacter )
        {
            const bool bHero = VectorUtil::findIf( _listHero, [&character]( const CatalogKey<JRPGClassDef>& hero )
            { return hero.key() == character._id; } ) != nullptr;
            if ( bHero == false || character._listChapter.empty() )
            {
                SW_LOG_ERROR_ID( "JRPG.StoryHeroInvalid", "JRPG 판: 챕터의 주인공 '%#' 은 영웅 목록에 있고 챕터가 하나 이상이어야 한다", character._id.c_str() );
                return false;
            }
            for ( const hashed_string& chapterID : character._listChapter )
            {
                const JRPGChapterDef* pChapter = VectorUtil::findBy<&JRPGChapterDef::_id>( _listChapter, chapterID );
                const bool            bUsable  = pChapter != nullptr && pChapter->_listBoss.empty() == false && ContainerUtil::countIf( pChapter->_listBoss, isKnownEnemy ) == static_cast<int32>( pChapter->_listBoss.size() );
                if ( bUsable == false )
                {
                    SW_LOG_ERROR_ID( "JRPG.ChapterBossInvalid", "JRPG 판: 챕터 '%#' 의 보스가 없거나 카탈로그에 없는 적이다", chapterID.c_str() );
                    return false;
                }
            }
        }
        for ( const PartyChatDef& chat : _storyRules._listChat )
        {
            if ( VectorUtil::findBy<&JRPGChatLineDef::_id>( _listChatLine, chat._id ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "JRPG.ChatLineMissing", "JRPG 판: 파티 대화 '%#' 의 글이 없다", chat._id.c_str() );
            return false;
        }
        for ( const JRPGFieldNPCDef& npc : _listNPC )
        {
            const bool bKnownEnemy = npc._duelEnemy.empty() || isKnownEnemy( npc._duelEnemy );
            const bool bKnownItem  = npc._item.empty() || _pItemCatalog->find( npc._item.key() ) != nullptr;
            const bool bUsable     = npc.supports( JRPGFieldCommand::Challenge ) || npc.supports( JRPGFieldCommand::Ask );
            const bool bValid      = bKnownEnemy && bKnownItem;
            if ( bValid && bUsable )
                continue;
            SW_LOG_ERROR_ID( "JRPG.NPCInvalid", "JRPG 판: NPC '%#' 은 카탈로그의 상대나 보상이 있어야 한다", npc._id.c_str() );
            return false;
        }
        if ( VectorUtil::findDuplicateBy<&JRPGFieldNPCDef::_id>( _listNPC ) != nullptr )
        {
            SW_LOG_ERROR_ID( "JRPG.NPCDuplicate", "JRPG 판: NPC id 가 겹친다" );
            return false;
        }
        if ( _listDungeon.empty() )
            return true;
        const bool bDungeonUsable = ContainerUtil::countIf( _listDungeon, isKnownEnemy ) == static_cast<int32>( _listDungeon.size() ) &&
                                    _dungeonRules.findAllowance( hashed_string( JRPGGameModeComponentInternal::kDungeonAllowance ) ) != nullptr;
        if ( bDungeonUsable == false )
            SW_LOG_ERROR_ID( "JRPG.DungeonInvalid", "JRPG 판: 던전의 적이 카탈로그에 없거나 입장 횟수 '%#' 가 없다", JRPGGameModeComponentInternal::kDungeonAllowance );
        return bDungeonUsable;
    }

    void JRPGGameModeComponent::openProgress()
    {
        _progress                          = JRPGStoryProgress{};
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr && pStats->readProgress( *this, _progress ) == false )
            SW_LOG_ERROR_ID( "JRPG.ProgressRefused", "JRPG 판: 저장한 진행 '%#' 을 읽지 못해 처음부터 시작한다", string( getProgressFile() ).c_str() );
        prepareProgress();
    }

    void JRPGGameModeComponent::prepareProgress()
    {
        if ( _progress._roster.getCurrent().empty() && _storyRules._listCharacter.empty() == false )
            (void)_progress._roster.switchTo( _storyRules, _storyRules._listCharacter.front()._id ); // 목록의 주인공이라 거절되지 않는다
        advanceDungeonDay();
    }

    void JRPGGameModeComponent::saveProgress() const
    {
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats == nullptr )
            return; // 플랫폼 저장이 없는 실행(전용 서버 · 테스트)은 이 판 동안만 남긴다
        if ( pStats->writeProgress( *this, _progress ) == false )
            SW_LOG_WARNING_ID( "JRPG.ProgressNotSaved", "JRPG 판: 진행을 저장하지 못했다 — 게임을 끄면 사라진다" );
    }

    void JRPGGameModeComponent::advanceDungeonDay()
    {
        _progress._dungeon.advanceDay( _dungeonRules, PeriodicProgress::computeDay( JRPGGameModeComponentInternal::computeUnixSeconds(), _dungeonRules._resetHour ) );
    }

    const vector<CatalogKey<JRPGEnemyDef>>& JRPGGameModeComponent::findTrailBoss() const
    {
        const StoryCharacterDef* pCharacter = _storyRules.findCharacter( _progress._roster.getCurrent() );
        if ( pCharacter == nullptr )
            return _listBoss;
        const size_t          index    = MathUtil::min( static_cast<size_t>( getHeroChapters() ), pCharacter->_listChapter.size() - 1 );
        const JRPGChapterDef* pChapter = VectorUtil::findBy<&JRPGChapterDef::_id>( _listChapter, pCharacter->_listChapter[index] );
        return pChapter->_listBoss; // `validateStory` 가 챕터마다 있음을 보았다
    }

    int32 JRPGGameModeComponent::getStoryHeroIndex() const
    {
        const StoryCharacterDef* pCharacter = _storyRules.findCharacter( _progress._roster.getCurrent() );
        return pCharacter != nullptr ? static_cast<int32>( pCharacter - _storyRules._listCharacter.data() ) : constant::invalid_index::kInt32;
    }

    int32 JRPGGameModeComponent::getDungeonEntries() const
    {
        return _progress._dungeon.getRemaining( _dungeonRules, hashed_string( JRPGGameModeComponentInternal::kDungeonAllowance ) );
    }

    bool JRPGGameModeComponent::submitHero( const hashed_string& heroID )
    {
        const bool bCannotSwitch = isMatchInProgress() == false || _phase != JRPGGamePhase::Explore;
        if ( bCannotSwitch || _progress._roster.switchTo( _storyRules, heroID ) == false )
            return false;
        saveProgress();
        SW_LOG_INFO_ID( "JRPG.HeroSwitched", "[JRPG] '%#' 의 이야기로 바꾼다(마친 챕터 %#)", heroID.c_str(), getHeroChapters() );
        return true;
    }

    bool JRPGGameModeComponent::submitNextHero()
    {
        const int32 count = static_cast<int32>( _storyRules._listCharacter.size() );
        if ( count < 2 )
            return false;
        return submitHero( _storyRules._listCharacter[static_cast<size_t>( MathUtil::wrapIndex( getStoryHeroIndex() + 1, count ) )]._id );
    }

    bool JRPGGameModeComponent::submitDungeon()
    {
        const bool bAtGate = isMatchInProgress() && _phase == JRPGGamePhase::Explore && _listDungeon.empty() == false && isNear( _dungeonPosition );
        if ( bAtGate == false )
            return false;
        advanceDungeonDay();
        if ( getDungeonEntries() <= 0 )
        {
            SW_LOG_INFO_ID( "JRPG.DungeonClosed", "[JRPG] 이번 주기의 던전 입장 횟수를 다 썼다" );
            return false;
        }
        vector<hashed_string> listEnemyID;
        for ( const CatalogKey<JRPGEnemyDef>& enemy : _listDungeon )
        {
            listEnemyID.push_back( enemy.key() );
        }
        startBattle( listEnemyID, false );
        if ( _phase != JRPGGamePhase::Battle )
            return false;                                                                                                         // 전투를 못 열었으면 횟수를 쓰지 않는다
        (void)_progress._dungeon.trySpend( _dungeonRules, hashed_string( JRPGGameModeComponentInternal::kDungeonAllowance ), 1 ); // 바로 위에서 남음을 보았다
        saveProgress();
        SW_LOG_INFO_ID( "JRPG.DungeonEntered", "[JRPG] 던전에 들어간다(남은 횟수 %#)", getDungeonEntries() );
        return true;
    }

    bool JRPGGameModeComponent::isNPCDone( const hashed_string& npcID ) const
    {
        return VectorUtil::contains( _progress._listNPCDone, npcID );
    }

    bool JRPGGameModeComponent::submitFieldCommand()
    {
        const bool bExplorePhase = isMatchInProgress() && _phase == JRPGGamePhase::Explore;
        if ( bExplorePhase == false )
            return false;
        // 챕터 규칙이 없는 판은 맨 앞 멤버의 커맨드다
        const hashed_string       heroID = _progress._roster.getCurrent().empty() ? getParty().getMember( 0 )._id : _progress._roster.getCurrent();
        const JRPGClassDef* const pHero  = _pCatalog->findClass( heroID );
        if ( pHero == nullptr || pHero->_fieldCommand == JRPGFieldCommand::None )
            return false;
        const JRPGFieldNPCDef* pNearest = nullptr;
        float32                nearest  = 0.0f;
        for ( const JRPGFieldNPCDef& npc : _listNPC )
        {
            const bool bOpen = isNPCDone( npc._id ) == false && npc.supports( pHero->_fieldCommand );
            if ( bOpen == false || isNear( npc._position ) == false )
                continue;
            const float32 distance = float2::getDistanceSquared( npc._position, _playerPosition );
            if ( pNearest != nullptr && distance >= nearest )
                continue;
            pNearest = &npc;
            nearest  = distance;
        }
        if ( pNearest == nullptr )
            return false;
        if ( pHero->_fieldCommand == JRPGFieldCommand::Challenge )
        {
            vector<hashed_string> listEnemyID;
            listEnemyID.push_back( pNearest->_duelEnemy.key() );
            startBattle( listEnemyID, false );
            if ( _phase != JRPGGamePhase::Battle )
                return false;
            _duelNPCID = pNearest->_id;
            SW_LOG_INFO_ID( "JRPG.Duel", "[JRPG] '%#' 에게 겨루기를 청한다", pNearest->_id.c_str() );
            return true;
        }
        if ( pNearest->_item.empty() == false && _bag->addItem( pNearest->_item.key(), 1 ) != 1 )
            return false; // 가방이 차면 다음에 다시 묻는다
        if ( pNearest->_gold > 0 )
        {
            _wallet.add( _pCatalog->getCurrency(), pNearest->_gold );
            _runFieldGold += pNearest->_gold;
            _progress._fieldGold += pNearest->_gold;
        }
        finishFieldCommand( *pNearest );
        return true;
    }

    void JRPGGameModeComponent::finishFieldCommand( const JRPGFieldNPCDef& npc )
    {
        _progress._listNPCDone.push_back( npc._id );
        _message = npc._line;
        saveProgress();
        SW_LOG_INFO_ID( "JRPG.FieldDone", "[JRPG] '%#': %#", npc._id.c_str(), npc._line.c_str() );
    }

    bool JRPGGameModeComponent::submitPartyChat()
    {
        const bool bAtInn = isMatchInProgress() && _phase == JRPGGamePhase::Explore && isNearRest();
        if ( bAtInn == false )
            return false;
        const JRPGParty&      party = getParty();
        vector<hashed_string> listParty;
        for ( int32 memberIndex = 0; memberIndex < party.getMemberCount(); ++memberIndex )
        {
            listParty.push_back( party.getMember( memberIndex )._id );
        }
        const optional<hashed_string> chatID = _progress._roster.playPartyChat( _storyRules, listParty );
        if ( chatID.has_value() == false )
            return false;
        _message = VectorUtil::findBy<&JRPGChatLineDef::_id>( _listChatLine, *chatID )->_line; // `validateStory` 가 글이 있음을 보았다
        ++_chatCount;
        saveProgress();
        SW_LOG_INFO_ID( "JRPG.PartyChat", "[JRPG] 파티 대화 '%#': %#", chatID->c_str(), _message.c_str() );
        return true;
    }

    void JRPGGameModeComponent::resetStory()
    {
        _progress = JRPGStoryProgress{};
        prepareProgress();
        PlayerStatsSubsystem* const pStats = game::findSubsystem<PlayerStatsSubsystem>();
        if ( pStats != nullptr )
            pStats->discardRefusedProgress( *this ); // 일부러 비웠으니 거절한 파일도 덮는다
        saveProgress();
        if ( _run.has_value() )
            applyPassive();
    }

    PassiveRules JRPGGameModeComponent::makePassiveRules() const
    {
        PassiveRules rules = _pCatalog->getPassiveRules();
        rules._budget      = _passiveBudget;
        return rules;
    }

    void JRPGGameModeComponent::applyPassive()
    {
        JRPGParty& party = requireRun()._party;
        for ( int32 memberIndex = 0; memberIndex < party.getMemberCount(); ++memberIndex )
        {
            const hashed_string   memberID = party.getMember( memberIndex )._id;
            vector<hashed_string> listPassive;
            for ( const PassiveDef& rule : _pCatalog->getPassiveRules()._listPassive )
            {
                if ( _progress.editLoadout( memberID ).isEquipped( rule._id ) )
                    listPassive.push_back( rule._id );
            }
            party.setPassive( memberIndex, listPassive );
        }
    }

    void JRPGGameModeComponent::trainPassive()
    {
        const PassiveRules rules = makePassiveRules();
        const JRPGParty&   party = getParty();
        for ( int32 memberIndex = 0; memberIndex < party.getMemberCount(); ++memberIndex )
        {
            vector<hashed_string> listWorn;
            party.collectTrainingPassive( memberIndex, listWorn );
            _progress.editLoadout( party.getMember( memberIndex )._id ).finishBattle( rules, listWorn );
        }
        saveProgress();
    }

    bool JRPGGameModeComponent::submitEquipPassive()
    {
        if ( isMatchInProgress() == false || _phase != JRPGGamePhase::Explore )
            return false;
        const PassiveRules rules     = makePassiveRules();
        const JRPGParty&   party     = getParty();
        bool               bAnyAdded = false;
        for ( int32 memberIndex = 0; memberIndex < party.getMemberCount(); ++memberIndex )
        {
            PassiveLoadout& loadout = _progress.editLoadout( party.getMember( memberIndex )._id );
            for ( const PassiveDef& rule : rules._listPassive )
            {
                bAnyAdded = loadout.equip( rules, rule._id ) || bAnyAdded; // 못 배웠거나 상한을 넘으면 거절된다
            }
        }
        if ( bAnyAdded == false )
            return false;
        applyPassive();
        saveProgress();
        SW_LOG_INFO_ID( "JRPG.PassiveEquipped", "[JRPG] 배운 패시브를 끼웠다(끼운 수 %#)", getEquippedPassiveCount() );
        return true;
    }

    int32 JRPGGameModeComponent::getLearnedPassiveCount() const
    {
        if ( _run.has_value() == false )
            return 0;
        const PassiveRules rules = makePassiveRules();
        int32              count = 0;
        for ( const JRPGPassiveMastery& mastery : _progress._listMastery )
        {
            for ( const PassiveDef& rule : rules._listPassive )
            {
                count += mastery._loadout.isLearned( rules, rule._id ) ? 1 : 0;
            }
        }
        return count;
    }

    int32 JRPGGameModeComponent::getEquippedPassiveCount() const
    {
        int32 count = 0;
        for ( int32 memberIndex = 0; _run.has_value() && memberIndex < getParty().getMemberCount(); ++memberIndex )
        {
            count += static_cast<int32>( getParty().getMember( memberIndex )._listPassive.size() );
        }
        return count;
    }

    int32 JRPGGameModeComponent::getSubJobCount() const
    {
        int32 count = 0;
        for ( int32 memberIndex = 0; _run.has_value() && memberIndex < getParty().getMemberCount(); ++memberIndex )
        {
            count += getParty().getMember( memberIndex )._subClassID.empty() ? 0 : 1;
        }
        return count;
    }

    bool JRPGGameModeComponent::submitSubJob( int32 memberIndex )
    {
        const bool bAtInn = isMatchInProgress() && _phase == JRPGGamePhase::Explore && isNearRest();
        if ( bAtInn == false )
            return false;
        const bool bMember = 0 <= memberIndex && memberIndex < getParty().getMemberCount();
        if ( bMember == false )
            return false;
        vector<hashed_string> listCandidate;
        for ( const CatalogKey<JRPGClassDef>& hero : _listHero )
        {
            listCandidate.push_back( hero.key() );
        }
        if ( _restClass.empty() == false )
            listCandidate.push_back( _restClass.key() );
        const int32            count   = static_cast<int32>( listCandidate.size() );
        const optional<size_t> current = VectorUtil::findIndex( listCandidate, getParty().getMember( memberIndex )._subClassID );
        const int32            first   = current.has_value() ? static_cast<int32>( *current ) + 1 : 0;
        for ( int32 step = 0; step < count; ++step )
        {
            const size_t candidate = static_cast<size_t>( MathUtil::wrapIndex( first + step, count ) );
            if ( requireRun()._party.setSubClass( memberIndex, listCandidate[candidate] ) != JRPGClassChangeResult::Ok )
                continue;
            reportPartyEvents();
            return true;
        }
        return false;
    }

    bool JRPGGameModeComponent::submitSkill( int32 target )
    {
        const optional<int32> member = findCommandMember();
        if ( member.has_value() == false )
            return false;
        const JRPGMember&   caster = getParty().getMember( *member );
        const JRPGClassDef* pClass = _pCatalog->findClass( caster._classID );
        for ( const JRPGLearnEntry& learn : pClass->_listLearn )
        {
            const JRPGSpellDef* pSpell = _pCatalog->findSpell( learn._spellID );
            if ( pSpell != nullptr && pSpell->_resourceCost > 0 )
                return submitCommand( JRPGCommand::makeSpell( learn._spellID, target ) );
        }
        return false;
    }

    optional<JRPGParty> JRPGGameModeComponent::makeParty()
    {
        _bag.emplace( *_pItemCatalog, _bagSlotCount ); // 파티는 아직 없어 빌린 주소가 없다. 슬롯 수의 범위는 `PROPERTY( Min )` 가 거른다
        for ( const CatalogKey<ItemDef>& item : _listStartItem )
        {
            if ( _pItemCatalog->find( item.key() ) != nullptr && _bag->addItem( item.key(), 1 ) == 1 )
                continue;
            SW_LOG_ERROR_ID( "JRPG.StartItemNotPacked", "JRPG game mode: start item '%#' is unknown or does not fit a bag of %# slots - the trail does not open", item.c_str(), _bagSlotCount );
            return nullopt;
        }
        JRPGParty party{ *_pCatalog, *_pItemCatalog, *_bag, _wallet };
        for ( const CatalogKey<JRPGClassDef>& hero : _listHero )
        {
            const JRPGClassDef* pClass = _pCatalog->findClass( hero.key() );
            if ( pClass == nullptr || party.addMember( hero.key(), pClass->_name, hero.key() ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "JRPG.HeroNotAdded", "JRPG game mode: hero '%#' cannot join - unknown class, listed twice or more than %# heroes; the trail does not open", hero.c_str(),
                                 JRPGParty::kMaxMembers );
                return nullopt;
            }
        }
        return optional<JRPGParty>{ std::move( party ) };
    }

    bool JRPGGameModeComponent::startGame()
    {
        _run.reset(); // 열지 못하면 열리지 않은 판으로 남는다
        const bool bCatalogsBound = acquireBoundCatalog( _pCatalog ) && acquireBoundCatalog( _pItemCatalog );
        // 상성표보다 씬 데이터를 먼저 본다 — 영웅 · 보스 · 지역이 빈 판은 그 까닭으로 알린다
        const bool bSetupValid = bCatalogsBound && validateSetup();
        if ( bSetupValid == false || acquireRequired( _elementChart.path(), _pChart ) == false )
            return false;
        // 전투를 열 때 알면 늦다 - 목표 자리의 보스 전투가 프레임마다 거절되어 판이 끝나지 않는다
        for ( const JRPGEnemyDef& enemy : _pCatalog->getEnemies() )
        {
            for ( const hashed_string& element : enemy._listElement )
            {
                if ( _pChart->hasElement( element ) )
                    continue;
                SW_LOG_ERROR_ID( "JRPG.UnknownElement", "JRPG 판: 적 '%#' 의 속성 '%#' 이 상성표에 없어 판을 열지 않는다", enemy._id.c_str(), element.c_str() );
                return false;
            }
        }
        optional<JRPGParty> party = makeParty();
        if ( party.has_value() == false )
            return false;
        // 챕터 · 던전 입장을 남기고, NPC 가 한 번만 주는 돈의 받기 이름도 진행 파일 이름이다(`collectExtraResult`) — 비면 그 돈이 판의 돈과 합쳐진다.
        if ( PlayerStatsSubsystem::findProgressFileName( *this ).empty() )
            return false; // 진행 파일 이름 없이는 열지 않는다(까닭은 위 함수가 남겼다)
        _judge.setWindows( _listTimingWindow );
        _wallet.clear();
        _runFieldGold = 0;
        if ( _startGold > 0 )
            _wallet.add( _pCatalog->getCurrency(), _startGold );
        _run.emplace( std::move( *party ), JRPGRandomEncounter{ *_pCatalog, getSeed() }, JRPGBattle{ *_pCatalog, *_pChart, _judge, _battleSettings, getSeed() } );
        _run->_walker.restartGrace(); // 첫 걸음에 조우하지 않는다
        // 장소가 있는 판은 첫 장소의 도착 자리에서 연다
        _placeID        = _listPlace.empty() ? hashed_string{} : _listPlace.front()._id;
        _playerPosition = _listPlace.empty() ? _startPosition : _listPlace.front()._arrival;
        _commandMove    = float2{ 0.0f, 0.0f };
        openProgress();
        applyPassive();
        return true;
    }

    void JRPGGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "JRPG.Started", "[JRPG] a party of %# sets out - the input arrives as commands (move, attack, spell, defend, flee, rest)", getParty().getMemberCount() );
    }

    bool JRPGGameModeComponent::isNear( const float2& target ) const
    {
        return float2::getDistanceSquared( _playerPosition, target ) <= _useRadius * _useRadius;
    }

    optional<int32> JRPGGameModeComponent::findLivingMember( int32 firstMember ) const
    {
        const JRPGParty& party = getParty();
        for ( int32 memberIndex = firstMember; memberIndex < party.getMemberCount(); ++memberIndex )
        {
            if ( party.getMember( memberIndex ).isAlive() )
                return memberIndex;
        }
        return nullopt;
    }

    optional<int32> JRPGGameModeComponent::findCommandMember() const
    {
        if ( isMatchInProgress() == false || _phase != JRPGGamePhase::Battle )
            return nullopt;
        return _commandMember;
    }

    int32 JRPGGameModeComponent::getCommandMember() const
    {
        return findCommandMember().value_or( constant::invalid_index::kInt32 );
    }

    int32 JRPGGameModeComponent::getEnemiesAlive() const
    {
        if ( isInBattle() == false )
            return 0;
        return ContainerUtil::countIf( getBattle().getEnemies(), []( const JRPGEnemyState& enemy )
        { return enemy.isAlive(); } );
    }

    int32 JRPGGameModeComponent::getGold() const
    {
        if ( _pCatalog.get() == nullptr )
            return 0; // 열리지 않은 판은 카탈로그가 없다
        return static_cast<int32>( _wallet.getBalance( _pCatalog->getCurrency() ) );
    }

    int32 JRPGGameModeComponent::getLeaderHP() const
    {
        return getParty().getMember( 0 )._hp; // 열린 판의 파티는 비지 않는다(`validateSetup` 이 영웅을 요구한다)
    }

    int32 JRPGGameModeComponent::getLeaderXP() const
    {
        return static_cast<int32>( getParty().getMember( 0 )._level.getXP() );
    }

    bool JRPGGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        // 세계 지도가 열린 동안은 지도 판에서 지금 장소의 표식을 본다
        const JRPGPlaceDef* const pPlace = _phase == JRPGGamePhase::WorldMap ? findPlace() : nullptr;
        const AbsolutePosition    focus  = pPlace != nullptr ? AbsolutePosition::fromGround( pPlace->_mapPosition ) : getPlayerPosition();
        return tryMakeCameraFocus( focus._value, outFocusObject, outFocusPosition );
    }

    bool JRPGGameModeComponent::submitMove( float2 move )
    {
        if ( isMatchInProgress() == false || _phase != JRPGGamePhase::Explore )
            return false;
        _commandMove = move;
        return true;
    }

    bool JRPGGameModeComponent::submitCommand( const JRPGCommand& command )
    {
        const optional<int32> member = findCommandMember();
        if ( member.has_value() == false || requireRun()._battle.setCommand( *member, command ) == false )
            return false;
        const optional<int32> next = findLivingMember( *member + 1 );
        if ( next.has_value() )
        {
            _commandMember = *next;
            return true;
        }
        if ( _listTimingWindow.empty() )
        {
            resolveRound();
            return true;
        }
        const size_t stepCount = static_cast<size_t>( computeTimingStepCount() );
        _listTimingResponse.assign( stepCount, static_cast<uint8>( JRPGDefenseResponse::Parry ) );
        _listTimingOffset.assign( stepCount, 0.0f );
        _listTimingPressed.assign( stepCount, SW_FALSE );
        _phase = JRPGGamePhase::Timing;
        advanceTiming( 0 );
        return true;
    }

    bool JRPGGameModeComponent::isTimingStep( int32 step ) const
    {
        const JRPGParty& party = getParty();
        if ( step >= party.getMemberCount() )
            return step < computeTimingStepCount();
        const JRPGCommandKind kind   = getBattle().getCommands()[static_cast<size_t>( step )]._kind;
        const bool            bSwing = kind == JRPGCommandKind::Attack || kind == JRPGCommandKind::Shot;
        return party.getMember( step ).isAlive() && bSwing;
    }

    int32 JRPGGameModeComponent::computeTimingStepCount() const
    {
        int32 hitCount = 0;
        for ( const JRPGEnemyState& enemy : getBattle().getEnemies() )
        {
            const JRPGEnemyDef* pEnemy = enemy.isAlive() ? _pCatalog->findEnemy( enemy._enemyID ) : nullptr;
            if ( pEnemy != nullptr )
                hitCount = MathUtil::max( hitCount, static_cast<int32>( pEnemy->_listHit.size() ) );
        }
        return getParty().getMemberCount() + 1 + hitCount;
    }

    void JRPGGameModeComponent::advanceTiming( int32 firstStep )
    {
        _timingElapsed        = 0.0f;
        const int32 stepCount = computeTimingStepCount();
        for ( int32 step = firstStep; step < stepCount; ++step )
        {
            if ( isTimingStep( step ) == false )
                continue;
            _timingStep = step;
            return;
        }
        _phase = JRPGGamePhase::Battle;
        resolveRound();
    }

    void JRPGGameModeComponent::resolveRound()
    {
        const TimingInput timingInput( *this );
        JRPGBattle&       battle = requireRun()._battle;
        battle.setTimingInput( &timingInput );
        battle.resolveRound();
        battle.setTimingInput( nullptr ); // 누름은 이 라운드의 것이다(도망친 라운드에는 없다)
        _listTimingOffset.clear();
        _listTimingPressed.clear();
        _listTimingResponse.clear();
        settleBattle();
    }

    bool JRPGGameModeComponent::submitTiming( JRPGDefenseResponse response )
    {
        if ( isMatchInProgress() == false || _phase != JRPGGamePhase::Timing )
            return false;
        _listTimingOffset[static_cast<size_t>( _timingStep )]   = _timingElapsed - _timingTarget.toSecondsFloat32();
        _listTimingPressed[static_cast<size_t>( _timingStep )]  = SW_TRUE;
        _listTimingResponse[static_cast<size_t>( _timingStep )] = static_cast<uint8>( response );
        advanceTiming( _timingStep + 1 );
        return true;
    }

    void JRPGGameModeComponent::updateTiming( float32 deltaTime )
    {
        _timingElapsed += deltaTime;
        if ( _timingDuration.toSecondsFloat32() <= _timingElapsed )
            advanceTiming( _timingStep + 1 ); // 누르지 않았다
    }

    int32 JRPGGameModeComponent::getTimingStep() const
    {
        return _phase == JRPGGamePhase::Timing ? _timingStep : constant::invalid_index::kInt32;
    }

    float32 JRPGGameModeComponent::computeTimingRatio() const
    {
        const float32 target = _timingTarget.toSecondsFloat32();
        return target > 0.0f ? MathUtil::saturate( _timingElapsed / target ) : 1.0f;
    }

    bool JRPGGameModeComponent::tryGetNextGear( int32& outMemberIndex, int32& outBagSlot ) const
    {
        const JRPGParty& party = getParty();
        for ( int32 memberIndex = 0; memberIndex < party.getMemberCount(); ++memberIndex )
        {
            const Equipment& equipment = party.getMember( memberIndex ).requireEquipment();
            for ( int32 bagSlot = 0; bagSlot < _bag->getSlotCount(); ++bagSlot ) // 파티가 있으면 가방도 있다(`makeParty`)
            {
                const InventorySlot& item = _bag->getSlot( bagSlot );
                if ( item.isEmpty() )
                    continue;
                const hashed_string equipSlot = equipment.findSlotFor( item._itemID );
                const bool          bOpen     = equipSlot.empty() == false && equipment.findEquipped( equipSlot ) == nullptr;
                if ( bOpen == false || equipment.canEquip( equipSlot, item._itemID ) == false )
                    continue;
                outMemberIndex = memberIndex;
                outBagSlot     = bagSlot;
                return true;
            }
        }
        return false;
    }

    bool JRPGGameModeComponent::submitEquip()
    {
        int32      memberIndex   = 0;
        int32      bagSlot       = 0;
        const bool bExplorePhase = isMatchInProgress() && _phase == JRPGGamePhase::Explore;
        if ( bExplorePhase == false || tryGetNextGear( memberIndex, bagSlot ) == false )
            return false;
        const hashed_string itemID = _bag->getSlot( bagSlot )._itemID;
        JRPGMember&         member = requireRun()._party.getMember( memberIndex );
        if ( member.requireEquipment().equipFromInventory( *_bag, bagSlot ) != EquipResult::Ok )
            return false;
        getSoundQueue().queueEvent( _equipSound );
        SW_LOG_INFO_ID( "JRPG.Equipped", "[JRPG] '%#' wears '%#'", member._id.c_str(), itemID.c_str() );
        return true;
    }

    bool JRPGGameModeComponent::submitClassChange( int32 memberIndex )
    {
        const bool bCannotChange = isMatchInProgress() == false || _phase != JRPGGamePhase::Explore || isNearRest() == false || _restClass.empty();
        if ( bCannotChange || requireRun()._party.changeClass( memberIndex, _restClass.key(), _classChangeLevel ) != JRPGClassChangeResult::Ok )
            return false;
        ++_classChangeCount;
        reportPartyEvents();
        return true;
    }

    bool JRPGGameModeComponent::submitCombo( int32 target )
    {
        const JRPGComboDef* const pCombo = _combo.empty() ? nullptr : _pCatalog->findCombo( _combo.key() ); // 판을 열 때 `validateSetup` 이 있는 합동기인지 보았다
        if ( pCombo == nullptr || submitCommand( JRPGCommand::makeCombo( _combo.key(), target ) ) == false )
            return false;
        // 참여 멤버의 행동은 합동기가 대신한다. 이어서 명령을 기다리는 참여 멤버는 빈 명령으로 넘긴다(전투가 그 명령을 비운다).
        while ( true )
        {
            const optional<int32> next = findCommandMember();
            if ( next.has_value() == false )
                break;
            const JRPGMember& member       = getParty().getMember( *next );
            const bool        bParticipant = VectorUtil::contains( pCombo->_listMemberID, member._id );
            if ( bParticipant == false || submitCommand( JRPGCommand{} ) == false )
                break;
        }
        return true;
    }

    bool JRPGGameModeComponent::submitBoostAttack( int32 target, int32 boost )
    {
        JRPGCommand command = JRPGCommand::makeAttack( target );
        command._boost      = boost;
        return submitCommand( command );
    }

    bool JRPGGameModeComponent::submitShot( int32 target )
    {
        return submitCommand( JRPGCommand::makeShot( target ) );
    }

    bool JRPGGameModeComponent::submitUltimate( int32 memberIndex, int32 target )
    {
        const bool bCommandPhase = findCommandMember().has_value();
        if ( bCommandPhase == false || requireRun()._battle.useUltimate( memberIndex, target ) == false )
            return false;
        const int32 commandMember = _commandMember;
        settleBattle();
        if ( _phase == JRPGGamePhase::Battle )
            _commandMember = commandMember; // 궁극기는 차례를 쓰지 않아 고르던 자리가 그대로다
        return true;
    }

    bool JRPGGameModeComponent::submitFlee()
    {
        if ( findCommandMember().has_value() == false )
            return false;
        if ( _bBossBattle == SW_TRUE )
        {
            SW_LOG_INFO_ID( "JRPG.FleeRefused", "[JRPG] 보스전에서는 도망칠 수 없다" );
            return false;
        }
        if ( requireRun()._battle.tryFlee() == false )
            SW_LOG_INFO_ID( "JRPG.FleeFailed", "[JRPG] the party could not get away" );
        settleBattle();
        return true;
    }

    bool JRPGGameModeComponent::submitRest()
    {
        const bool bCannotRest = isMatchInProgress() == false || _phase != JRPGGamePhase::Explore || isNearRest() == false;
        if ( bCannotRest )
            return false;
        JRPGGameState& run      = requireRun();
        bool           bRevived = false;
        for ( int32 memberIndex = 0; memberIndex < run._party.getMemberCount(); ++memberIndex )
        {
            if ( run._party.getMember( memberIndex ).isAlive() == false )
                bRevived = run._party.reviveAtChurch( memberIndex, _revivePrice ) || bRevived;
        }
        const bool bRested = run._party.restAtInn( _innPrice );
        if ( bRevived == false && bRested == false )
            return false;
        run._walker.restartGrace();
        reportPartyEvents();
        return true;
    }

    void JRPGGameModeComponent::updateExplore( float32 deltaTime )
    {
        // 장소가 있는 판은 그 장소의 네모와 조우 지역이다(마을은 지역이 비어 조우가 없다)
        const JRPGPlaceDef* const pPlace    = findPlace();
        const hashed_string       areaID    = pPlace != nullptr ? pPlace->_area.key() : _area.key();
        const int32               stepCount = makeWalkSettings().walkSteps( findManager(), _playerPosition, _commandMove, deltaTime, _stepLength, _stride );
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            const JRPGEncounterGroup* pGroup = requireRun()._walker.step( areaID );
            if ( pGroup == nullptr )
                continue;
            startBattle( pGroup->_listEnemyID, false );
            return;
        }
        if ( isNear( _goalPosition ) == false )
            return;
        vector<hashed_string> listEnemyID;
        for ( const CatalogKey<JRPGEnemyDef>& boss : findTrailBoss() )
        {
            listEnemyID.push_back( boss.key() );
        }
        startBattle( listEnemyID, true );
    }

    void JRPGGameModeComponent::startBattle( const vector<hashed_string>& listEnemyID, bool bBoss )
    {
        _commandMove = float2{ 0.0f, 0.0f };
        _stride.reset();
        _duelNPCID = hashed_string{};
        _message.clear();
        ++_battleCount;
        JRPGGameState& run = requireRun();
        run._battle        = JRPGBattle{ *_pCatalog, *_pChart, _judge, _battleSettings, DeterministicRandom32::deriveSeed( getSeed(), static_cast<uint32>( _battleCount ) ) };
        if ( run._battle.start( run._party, listEnemyID ) == false )
            return; // 까닭은 전투가 남겼다
        _bBossBattle   = bBoss ? SW_TRUE : SW_FALSE;
        _commandMember = findLivingMember( 0 ).value(); // 전투를 열었으니 산 멤버가 있다
        _phase         = JRPGGamePhase::Battle;
        getSoundQueue().queueEvent( _encounterSound );
        SW_LOG_INFO_ID( "JRPG.BattleStarted", "[JRPG] battle %# against %# enemies (boss %#)", _battleCount, run._battle.getEnemies().size(), static_cast<int32>( _bBossBattle ) );
    }

    void JRPGGameModeComponent::queueBattleSound( const JRPGBattleEvent& event )
    {
        getSoundQueue().queueEvent( event._kind == JRPGBattleEvent::Kind::Damage && event._combatantTeam == kEnemyTeam ? _hurtSound : _arrEventSound[event._kind] );
        hashed_string techniqueSound;
        const bool    bPartyAttack = event._kind == JRPGBattleEvent::Kind::Attack && event._combatantTeam == kPlayerTeam;
        if ( bPartyAttack && event._combatant.has_value() )
        {
            const JRPGClassDef* const pClass = _pCatalog->findClass( getParty().getMember( *event._combatant )._classID );
            techniqueSound                   = pClass != nullptr ? pClass->_attackSound : hashed_string{};
        }
        else if ( event._kind == JRPGBattleEvent::Kind::SpellCast )
        {
            const JRPGSpellDef* const pSpell = _pCatalog->findSpell( event._id );
            techniqueSound                   = pSpell != nullptr ? pSpell->_castSound : hashed_string{};
        }
        getSoundQueue().queueEvent( techniqueSound );
    }

    void JRPGGameModeComponent::reportPartyEvents()
    {
        _listPartyEvent.clear();
        JRPGParty& party = requireRun()._party;
        party.pollEvents( _listPartyEvent );
        for ( const JRPGPartyEvent& event : _listPartyEvent )
        {
            const utf8* const pMemberID = event._memberIndex.has_value() ? party.getMember( *event._memberIndex )._id.c_str() : "the party";
            switch ( event._kind )
            {
                case JRPGPartyEvent::Kind::LevelUp:
                {
                    getSoundQueue().queueEvent( _levelUpSound );
                    SW_LOG_INFO_ID( "JRPG.LevelUp", "[JRPG] '%#' reached level %#", pMemberID, event._value );
                    break;
                }
                case JRPGPartyEvent::Kind::LearnedSpell:
                case JRPGPartyEvent::Kind::TechniqueUnlocked:
                {
                    getSoundQueue().queueEvent( _learnedSound );
                    SW_LOG_INFO_ID( "JRPG.Learned", "[JRPG] '%#' learned '%#'", pMemberID, event._id.c_str() );
                    break;
                }
                case JRPGPartyEvent::Kind::ClassChanged:
                {
                    getSoundQueue().queueEvent( _classChangeSound );
                    SW_LOG_INFO_ID( "JRPG.ClassChanged", "[JRPG] '%#' becomes '%#'", pMemberID, event._id.c_str() );
                    break;
                }
                case JRPGPartyEvent::Kind::ExpGained:
                {
                    SW_LOG_INFO_ID( "JRPG.ExpGained", "[JRPG] '%#' gains %# experience", pMemberID, event._value );
                    break;
                }
                case JRPGPartyEvent::Kind::Rested:
                {
                    getSoundQueue().queueEvent( _restSound );
                    SW_LOG_INFO_ID( "JRPG.Rested", "[JRPG] rested at the inn for %#, %# gold left", event._value, getGold() );
                    break;
                }
                case JRPGPartyEvent::Kind::Revived:
                {
                    getSoundQueue().queueEvent( _healSound );
                    SW_LOG_INFO_ID( "JRPG.Revived", "[JRPG] '%#' stands again for %#", pMemberID, event._value );
                    break;
                }
            }
        }
    }

    void JRPGGameModeComponent::settleBattle()
    {
        JRPGBattle& battle = requireRun()._battle;
        _listBattleEvent.clear();
        battle.pollEvents( _listBattleEvent );
        for ( const JRPGBattleEvent& event : _listBattleEvent )
        {
            queueBattleSound( event );
            _timedCount += event._kind == JRPGBattleEvent::Kind::TimedHit || event._kind == JRPGBattleEvent::Kind::TimedBlock ? 1 : 0;
            _counterCount += event._kind == JRPGBattleEvent::Kind::CounterAttack ? 1 : 0;
            _breakCount += event._kind == JRPGBattleEvent::Kind::Broken ? 1 : 0;
            _ultimateCount += event._kind == JRPGBattleEvent::Kind::Ultimate ? 1 : 0;
            if ( event._kind == JRPGBattleEvent::Kind::Defeated )
                SW_LOG_INFO_ID( "JRPG.Defeated", "[JRPG] '%#' is down", event._id.c_str() );
        }
        reportPartyEvents();
        switch ( battle.getResult() )
        {
            case MatchResult::Ongoing:
            {
                _commandMember = findLivingMember( 0 ).value(); // 모두 쓰러졌으면 패배다
                return;
            }
            case MatchResult::Win:
            {
                trainPassive();
                if ( _bBossBattle == SW_TRUE )
                {
                    if ( _progress._roster.completeChapter( _storyRules ).has_value() ) // 챕터 규칙이 없거나 다 마친 주인공은 빈 값이다
                        saveProgress();
                    finishGame( MatchResult::Win );
                    return;
                }
                SW_LOG_INFO_ID( "JRPG.BattleWon", "[JRPG] won in %# rounds - %# experience, %# gold", battle.getRound(), battle.getRewardXP(), battle.getRewardGold() );
                _phase                                   = JRPGGamePhase::Explore;
                const JRPGFieldNPCDef* const pDuelTarget = VectorUtil::findBy<&JRPGFieldNPCDef::_id>( _listNPC, _duelNPCID );
                if ( pDuelTarget != nullptr )
                    finishFieldCommand( *pDuelTarget );
                return;
            }
            case MatchResult::Lose:
            {
                finishGame( MatchResult::Lose );
                return;
            }
            case MatchResult::Fled:
            case MatchResult::Draw: // JRPG 전투는 비기지 않는다. 승패 없이 끝난 전투는 도망과 같이 탐험으로 돌아간다
            {
                _phase = JRPGGamePhase::Explore;
                return;
            }
        }
    }

    void JRPGGameModeComponent::finishGame( MatchResult result )
    {
        finishMatch( result );
        if ( result == MatchResult::Win )
            SW_LOG_INFO_ID( "JRPG.Victory", "[JRPG] the boss fell in %# rounds", getBattle().getRound() );
        else
            SW_LOG_INFO_ID( "JRPG.Defeat", "[JRPG] the party fell" );
    }

    void JRPGGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( isAutoPlayOn() )
            updateAutoPlay();
        if ( isMatchEnded() )
            return; // 자동 플레이가 이 걸음에 판을 끝냈을 수 있다
        // 전투와 세계 지도는 명령이 진행한다
        if ( _phase == JRPGGamePhase::Timing )
            updateTiming( deltaTime );
        else if ( _phase == JRPGGamePhase::Explore )
            updateExplore( deltaTime );
    }

    void JRPGGameModeComponent::updateAutoPlay()
    {
        // 거절(돈 부족 · 낄 것 없음)은 할 일이 없다는 뜻이라 버린다.
        if ( _phase == JRPGGamePhase::Explore )
        {
            (void)submitEquip();
            bool             bHurt = false;
            const JRPGParty& party = getParty();
            for ( int32 memberIndex = 0; memberIndex < party.getMemberCount(); ++memberIndex )
            {
                const JRPGMember& member = party.getMember( memberIndex );
                bHurt                    = bHurt || member._hp < member.getStat( JRPGStat::MaxHP ) || member._mp < member.getStat( JRPGStat::MaxMP );
            }
            if ( bHurt )
                (void)submitRest();
            // 목표가 다른 장소에 있으면 문으로 걸어 세계 지도를 연다(문 밖이면 거절되어 계속 걷는다)
            const JRPGPlaceDef* const pPlace         = findPlace();
            const bool                bGoalElsewhere = pPlace != nullptr && pPlace != findGoalPlace();
            if ( bGoalElsewhere && submitWorldMap() )
                return;
            const float2 toTarget = ( bGoalElsewhere ? pPlace->_gate : _goalPosition ) - _playerPosition;
            (void)submitMove( toTarget.normalizedOr( float2{ 0.0f, 0.0f }, MathUtil::kEpsilon ) );
        }
        else if ( _phase == JRPGGamePhase::WorldMap )
        {
            // 목표가 든 장소를 고른다. 지금 장소가 그곳이면(손으로 연 지도) 거절되어 닫는다
            if ( submitTravel( findGoalPlace()->_id ) == false ) // 지도가 열린 판은 장소가 있고 `validatePlaces` 가 목표의 장소를 보았다
                (void)submitWorldMap();
        }
        else if ( _phase == JRPGGamePhase::Timing )
        {
            if ( _timingTarget.toSecondsFloat32() <= _timingElapsed )
                (void)submitTiming();
        }
        else if ( _phase == JRPGGamePhase::Battle )
        {
            if ( submitUltimate( getCommandMember(), 0 ) )
                return;
            const vector<JRPGEnemyState>& listEnemy = getBattle().getEnemies();
            for ( size_t enemyIndex = 0; enemyIndex < listEnemy.size(); ++enemyIndex )
            {
                if ( listEnemy[enemyIndex].isAlive() && submitCommand( JRPGCommand::makeAttack( static_cast<int32>( enemyIndex ) ) ) )
                    return;
            }
        }
    }

    void JRPGGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        if ( getMatchResult() != MatchResult::Lose && _pCatalog.get() != nullptr )
            MinigameResultValue::addMoney( outListValue, _wallet.getBalance( _pCatalog->getCurrency() ) - _startGold - _runFieldGold );
        // 받기 이름은 진행 파일 이름이다 — 합이 그 파일에 있고, 키트를 같이 쓰는 게임끼리 받은 양이 섞이지 않는다
        MinigameResultValue::addCumulative( outListValue, hashed_string( getProgressFile() ), hashed_string( MinigameResultValue::kMoneyName ), _progress._fieldGold );
    }

    void JRPGGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( JRPGGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 자리 · 걸음 · 명령 멤버 · 단계 · 지갑은 상태 칸이다(`GameModeComponent::serializeState`). 규칙 객체는 같은 카탈로그로 연 뒤에 읽는다(키트 계약).
        // 전투는 전투 중일 때만 싣는다 — 다음 전투는 시작할 때 새로 열고 시드는 연 전투 수가 정한다.
        // 열린 판(`_run`)만 쓰고 읽는다. 열리지 않은 판은 규칙 상태도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( _run.has_value() == false )
        {
            SW_LOG_ERROR_ID( "JRPG.StateNeedsRun", "JRPG game mode: state read or written before the trail is open - refused" );
            io.fail();
            return;
        }
        const bool bInBattle = isInBattle();
        if ( io.optionalValue( _bag, [this]
        { return optional<Inventory>{
              Inventory{ *_pItemCatalog, _bagSlotCount }
 }; } ) == false )
            return; // 읽어 옮길 때도 칸의 주소는 그대로라 열린 파티가 빌린 가방이 이어진다
        if ( io.isWriting() )
        {
            io.value( _run->_party );
            io.value( _run->_walker );
            if ( bInBattle )
                io.value( _run->_battle );
        }
        else
        {
            // 규칙 상태는 같은 카탈로그로 새로 만들어 읽고 끝까지 맞을 때만 갈아 끼운다(`StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다).
            optional<JRPGGameState> made;
            made.emplace( JRPGParty{ *_pCatalog, *_pItemCatalog, *_bag, _wallet }, JRPGRandomEncounter{ *_pCatalog, getSeed() }, JRPGBattle{ *_pCatalog, *_pChart, _judge, _battleSettings, getSeed() } );
            io.value( made->_party );
            io.value( made->_walker );
            if ( bInBattle )
            {
                made->_battle.linkParty( made->_party ); // 읽기가 명령 수를 파티 멤버 수와 맞춰 본다
                io.value( made->_battle );
            }
            if ( io.isOk() == false )
                return;
            _run.emplace( std::move( *made ) );
            _run->_battle.linkParty( _run->_party );
        }
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        const JRPGParty&  party             = _run->_party;
        const JRPGBattle& battle            = _run->_battle;
        const bool        bCommandValid     = _commandMember < party.getMemberCount() && party.getMember( _commandMember ).isAlive();
        const bool        bBattleValid      = battle.getResult() == MatchResult::Ongoing && battle.getEnemies().empty() == false && bCommandValid;
        const bool        bBattleConsistent = bInBattle == false || bBattleValid;
        if ( io.validate( party.getMemberCount() > 0 && bBattleConsistent ) == false )
            return;
        // 장소도 상태 칸이라 앞에서 읽혔다. 장소가 있는 판은 아는 장소여야 하고 없는 판은 비어야 한다 — 세계 지도 단계는 장소가 있는 판에만 있다.
        const bool bPlaceKnown = _listPlace.empty() ? _placeID.empty() : findPlace() != nullptr;
        const bool bMapValid   = _phase != JRPGGamePhase::WorldMap || _listPlace.empty() == false;
        if ( io.validate( bPlaceKnown && bMapValid ) == false )
            return;
        // 자리는 상태 칸이라 앞에서 읽혔다. 길 밖 · NaN 은 길 자르기를 망치니 고쳐 받지 않고 거절한다(걸음 몫은 그 칸의 코덱이 거절한다).
        const GroundWalkSettings walkSettings = makeWalkSettings();
        if ( io.validate( AABB2D{ walkSettings._min, walkSettings._max }.contains( _playerPosition ) ) == false )
            return;
        if ( _phase != JRPGGamePhase::Timing )
            return;
        const size_t stepCount    = static_cast<size_t>( computeTimingStepCount() );
        const bool   bListsSized  = _listTimingOffset.size() == stepCount && _listTimingPressed.size() == stepCount && _listTimingResponse.size() == stepCount;
        const bool   bTimingValid = bListsSized && static_cast<size_t>( _timingStep ) < stepCount;
        io.validate( bTimingValid );
    }
} // namespace sw
