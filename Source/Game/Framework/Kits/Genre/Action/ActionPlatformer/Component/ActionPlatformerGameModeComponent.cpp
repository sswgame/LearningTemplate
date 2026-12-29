#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionStageRun.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

namespace sw
{
    namespace
    {
        struct ActionPlatformerGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "KDAP" };

            static constexpr const utf8* kStartPointID = "start";

            /** @brief 칸 한 변(m)과 원점입니다. 씬의 자리(체크포인트 X · 비밀 · 골)가 이 격자의 월드 좌표다. */
            static constexpr float32 kTileSize = 1.0f;

            /** @brief 바라보는 쪽(−1 왼쪽 · 1 오른쪽)입니다. 플레이어와 적이 같이 씁니다. */
            static constexpr int32 kFacingLeft  = -1;
            static constexpr int32 kFacingRight = 1;

            /** @brief 이보다 짧은 조준 입력은 겨누지 않은 것입니다(스틱이 가운데로 돌아오며 남기는 값). */
            static constexpr float32 kAimDeadzone = 0.3f;
        };
    } // namespace

    ActionPlatformerGameModeComponent::ActionPlatformerGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pMoves{}
        , _pWeapons{}
        , _pProjectiles{}
        , _map{}
        , _terrain{}
        , _body{}
        , _run{}
        , _respawn{}
        , _listSpawnPoint{}
        , _combat{}
        , _listEnemy{}
        , _listCombatEvent{}
        , _rogue{}
        , _command{}
        , _bJumpHeldLastFrame{ SW_FALSE }
        , _bGrappleHeldLastFrame{ SW_FALSE }
        , _bFireHeldLastStep{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ActionPlatformerGameModeComponent::~ActionPlatformerGameModeComponent() = default;

    bool ActionPlatformerGameModeComponent::populateTerrain( const vector<string>& listRow )
    {
        if ( listRow.empty() )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.NoTerrain", "Action platformer game mode: the scene has no terrain rows - the stage does not open" );
            return false;
        }
        string text = StringUtil::join( listRow, "\n" );
        text += '\n'; // 줄마다 줄바꿈으로 끝난다
        // 키트 격자가 칸 지형도 함께 칠한다('D' 흙은 지형에서 벽, 'O' 는 빈 칸 가운데의 갈고리 지점).
        if ( _terrain.loadFromDetachedText( text, ActionPlatformerGameModeComponentInternal::kTileSize, float2{ 0.0f, 0.0f }, _map ) == false )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.TerrainUnreadable", "Action platformer game mode: the terrain rows could not be read - the stage does not open" );
            return false;
        }
        return true;
    }

    bool ActionPlatformerGameModeComponent::validateMarkers( const ActionStageDef& stage ) const
    {
        const bool bCheckpointsMatch = _listCheckpointX.size() == stage._listCheckpoint.size();
        const bool bSecretsMatch     = _listSecretPosition.size() == stage._listSecret.size();
        if ( bCheckpointsMatch && bSecretsMatch )
            return true;
        SW_LOG_ERROR_ID( "ActionPlatformer.MarkerMismatch", "Action platformer game mode: stage '%#' has %# checkpoints and %# secrets but the scene places %# and %# - the stage does not open",
                         stage._id.c_str(), stage._listCheckpoint.size(), stage._listSecret.size(), _listCheckpointX.size(), _listSecretPosition.size() );
        return false;
    }

    void ActionPlatformerGameModeComponent::placeBody( const float2& position )
    {
        _body.initialize( *_pCatalog );
        _body.setPosition( position );
    }

    bool ActionPlatformerGameModeComponent::startGame()
    {
        _run.reset(); // 열지 못하면 비어 있다(기반이 `isStarted` 를 끈다)
        if ( followBoundCatalog( _pCatalog ) == false )
            return false;
        ActionStageRun run{ *_pCatalog };
        if ( run.start( _stageID.key() ) == false )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.UnknownStage", "Action platformer game mode: stage '%#' is not in the catalog - the stage does not open", _stageID.c_str() );
            return false;
        }
        if ( validateMarkers( *run.getStage() ) == false || populateTerrain( _listTerrainRow ) == false )
            return false;
        // 부활 규칙은 스테이지 데이터다 — 적지 않은 스테이지는 대신 정한 규칙으로 돌지 않고 열리지 않는다.
        if ( _respawn.initialize( run.getStage()->_respawn ) == false )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.NoRespawnRules", "Action platformer game mode: stage '%#' has no valid <Respawn> rules - the stage does not open", _stageID.c_str() );
            return false;
        }
        RespawnSpawnPoint startPoint;
        startPoint._id       = hashed_string( ActionPlatformerGameModeComponentInternal::kStartPointID );
        startPoint._position = float3::fromPlanar( _startPosition );
        _listSpawnPoint.clear();
        _listSpawnPoint.push_back( startPoint );
        placeBody( _startPosition );
        _hook.reset( _pCatalog->getHookSettings() );
        _command     = ActionPlatformerPlayerCommand{};
        _combatTimer = FixedStepTimer{ ActionPlatformerCombatSimulation::kFrameTime, constant::time::kDefaultMaxFrameSeconds };
        _combat.reset(); // 싸움을 쓰지 않는 판이나 못 연 판은 앞 판을 남기지 않는다
        _listEnemy.clear();
        if ( loadCombatData() == false )
            return false;
        _rogue.clear();
        _cutsceneID   = hashed_string{};
        _cutsceneTime = 0.0f;
        if ( isRogue() && openRogue() == false )
            return false;
        if ( _comboID.empty() == false )
        {
            optional<ActionPlatformerCombatSimulation> combat = makeCombat();
            if ( combat.has_value() == false || populateAreaEnemies() == false )
                return false;
            _combat.emplace( std::move( *combat ) );
        }
        _run.emplace( std::move( run ) );
        return true;
    }

    bool ActionPlatformerGameModeComponent::loadCombatData()
    {
        _pMoves.reset();
        _pWeapons.reset();
        _pProjectiles.reset();
        if ( _comboID.empty() )
        {
            if ( _listEnemyPlacement.empty() && _weaponID.empty() )
                return true;
            SW_LOG_ERROR_ID( "ActionPlatformer.CombatWithoutCombo", "Action platformer game mode: the scene places %# enemies and weapon '%#' but no Combo - the stage does not open", _listEnemyPlacement.size(),
                             _weaponID.c_str() );
            return false;
        }
        if ( loadRequired( _moveDataPath, _pMoves ) == false )
            return false;
        return _weaponID.empty() || ( followBoundCatalog( _pWeapons ) && followBoundCatalog( _pProjectiles ) );
    }

    optional<ActionPlatformerCombatSimulation> ActionPlatformerGameModeComponent::makeCombat() const
    {
        optional<ActionPlatformerCombatSimulation> combat;
        combat.emplace( *_pCatalog, *_pMoves );
        if ( combat->initialize( getActiveComboID() ) == false )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.UnknownCombo", "Action platformer game mode: combo '%#' is not in the move catalog - the stage does not open", getActiveComboID().c_str() );
            return nullopt;
        }
        if ( _switchComboID.empty() == false && _pMoves->findCombo( _switchComboID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.UnknownSwitchCombo", "Action platformer game mode: switch combo '%#' is not in the move catalog - the stage does not open", _switchComboID.c_str() );
            return nullopt;
        }
        if ( _weaponID.empty() )
            return combat;
        const WeaponDef*     pWeapon     = _pWeapons->find( _weaponID );
        const ProjectileDef* pProjectile = pWeapon != nullptr ? _pProjectiles->find( pWeapon->_projectileID.key() ) : nullptr;
        if ( pProjectile == nullptr )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.UnknownWeapon", "Action platformer game mode: weapon '%#' or its projectile is not in the catalogs - the stage does not open", _weaponID.c_str() );
            return nullopt;
        }
        if ( combat->equipGun( *pWeapon, *pProjectile, _gunReserveAmmo, WorldSeed::makeFixed( _gunSeed ) ) == false )
            return nullopt; // 까닭은 시뮬레이션이 남겼다
        return combat;
    }

    const hashed_string& ActionPlatformerGameModeComponent::getActiveComboID() const
    {
        return isRogue() && _rogue.getRun().getComboID().empty() == false ? _rogue.getRun().getComboID() : _comboID;
    }

    optional<ActionRoomDef> ActionPlatformerGameModeComponent::makeActiveRoom() const
    {
        if ( isRogue() == false || _rogue.getRun().isInDungeon() == false )
            return nullopt;
        return _pCatalog->makeRoom( _rogue.getRun().getRoomType(), _rogue.getRun().getRoomVariant(), _rogue.getRun().getRoomSeed() );
    }

    bool ActionPlatformerGameModeComponent::populateAreaTerrain()
    {
        const optional<ActionRoomDef> room = makeActiveRoom();
        if ( room.has_value() == false )
            return populateTerrain( _listTerrainRow );
        vector<string> listRow;
        for ( const ActionRoomRowDef& row : room->_listRow )
        {
            listRow.push_back( row._tiles );
        }
        return populateTerrain( listRow );
    }

    bool ActionPlatformerGameModeComponent::populateAreaEnemies()
    {
        const optional<ActionRoomDef> room = makeActiveRoom();
        if ( room.has_value() == false )
            return populateEnemies( _listEnemyPlacement );
        vector<ActionPlatformerEnemyPlacement> listPlacement;
        for ( const ActionRoomEnemyDef& enemy : room->_listEnemy )
        {
            ActionPlatformerEnemyPlacement placement;
            placement._patternID = enemy._patternID;
            placement._position  = float2{ enemy._x, enemy._y };
            placement._health    = enemy._health;
            listPlacement.push_back( placement );
        }
        return populateEnemies( listPlacement );
    }

    bool ActionPlatformerGameModeComponent::openArea()
    {
        const optional<ActionRoomDef> room = makeActiveRoom();
        if ( populateAreaTerrain() == false || populateAreaEnemies() == false )
            return false;
        placeBody( room.has_value() ? float2{ room->_startX, room->_startY } : _startPosition );
        _playerFacing = ActionPlatformerGameModeComponentInternal::kFacingRight;
        _hook.reset( _pCatalog->getHookSettings() );
        _combatTimer                                      = FixedStepTimer{ ActionPlatformerCombatSimulation::kFrameTime, constant::time::kDefaultMaxFrameSeconds };
        optional<ActionPlatformerCombatSimulation> combat = makeCombat();
        _combat.reset();
        if ( combat.has_value() == false )
            return false;
        _combat.emplace( std::move( *combat ) );
        _cutsceneID   = room.has_value() ? room->_cutscene : hashed_string{};
        _cutsceneTime = 0.0f;
        if ( _cutsceneID.empty() == false )
            SW_LOG_INFO_ID( "ActionPlatformer.CutsceneStarted", "[ActionPlatformer] cutscene '%#'", _cutsceneID.c_str() );
        return true;
    }

    const ActionCutsceneDef* ActionPlatformerGameModeComponent::findCutscene() const
    {
        return _cutsceneID.empty() || _pCatalog == nullptr ? nullptr : _pCatalog->findCutscene( _cutsceneID );
    }

    optional<int32> ActionPlatformerGameModeComponent::findCutscenePanel() const
    {
        const ActionCutsceneDef* pCutscene = findCutscene();
        return pCutscene != nullptr ? pCutscene->findPanelIndex( _cutsceneTime ) : optional<int32>{};
    }

    void ActionPlatformerGameModeComponent::updateCutscene( float32 deltaTime )
    {
        const bool bSkip = _command.takePress( ActionPlatformerPress::Attack );
        _command.clearPresses();
        _cutsceneTime += deltaTime;
        if ( bSkip == false && findCutscenePanel().has_value() )
            return;
        SW_LOG_INFO_ID( "ActionPlatformer.CutsceneEnded", "[ActionPlatformer] cutscene '%#' ended (skipped %#)", _cutsceneID.c_str(), bSkip ? 1 : 0 );
        _cutsceneID = hashed_string{};
    }

    void ActionPlatformerGameModeComponent::describeRogueChoices( vector<string>& outListText ) const
    {
        outListText.clear();
        const ActionRogueDef* const pRogue = isRogue() && _pCatalog != nullptr ? _pCatalog->findRogue( _rogueID ) : nullptr;
        if ( pRogue != nullptr )
            _rogue.describeChoices( *pRogue, outListText );
    }

    void ActionPlatformerGameModeComponent::updateRogueChoice()
    {
        const int32 slot = static_cast<int32>( _command._choice ) - 1;
        _command.clearPresses(); // 싸우지 않는 단계의 누름은 방까지 남기지 않는다
        const ActionRogueDef*  pRogue   = _pCatalog->findRogue( _rogueID );
        const ActionRoguePhase before   = _rogue.getRun().getPhase();
        const int32            chapter  = _rogue.getRun().getChapterIndex();
        const bool             bPressed = slot >= 0 && pRogue != nullptr;
        if ( bPressed == false || _rogue.choose( *pRogue, slot ) == false )
            return;
        _rogue.saveProgress( *this ); // 산 강화 · 쓴 금화 · 판 수
        const ActionRoguePhase after = _rogue.getRun().getPhase();
        if ( before == ActionRoguePhase::Prepare && after == ActionRoguePhase::Path )
        {
            SW_LOG_INFO_ID( "ActionPlatformer.RogueRunStarted", "[ActionPlatformer] run %# with combo '%#' and spell '%#'", _rogue.getRun().getRunCount(), _rogue.getRun().getComboID().c_str(), _rogue.getRun().getSpellID().c_str() );
        }
        else if ( before == ActionRoguePhase::Prepare )
        {
            SW_LOG_INFO_ID( "ActionPlatformer.RogueBought", "[ActionPlatformer] bought a permanent upgrade - %# gold left", _rogue.getRun().getGold() );
        }
        else if ( before == ActionRoguePhase::Boon )
        {
            SW_LOG_INFO_ID( "ActionPlatformer.RogueBoon", "[ActionPlatformer] took a boon - %# cursed", getCurseCount() );
            enterNewChapter( chapter );
        }
        else if ( before == ActionRoguePhase::Mask && after == ActionRoguePhase::Discard )
        {
            SW_LOG_INFO_ID( "ActionPlatformer.MaskSlotsFull", "[ActionPlatformer] 가면 칸이 찼습니다 - 셋 가운데 하나를 버립니다" );
        }
        else if ( before == ActionRoguePhase::Mask || before == ActionRoguePhase::Discard )
        {
            SW_LOG_INFO_ID( "ActionPlatformer.MaskKept", "[ActionPlatformer] 가면을 정했습니다 - 쓴 가면 '%#', 든 가면 %# 개", getWornMaskID().c_str(), getMaskCount() );
            enterNewChapter( chapter ); // 뽑을 축복이 없으면 가면을 고르며 바로 다음 챕터다
        }
        else if ( after == ActionRoguePhase::Room )
        {
            if ( openArea() == false )
            {
                finishMatch( MatchResult::Lose ); // 까닭은 여는 쪽이 남겼다
                return;
            }
            SW_LOG_INFO_ID( "ActionPlatformer.RogueRoomEntered", "[ActionPlatformer] entered a '%#' room", _rogue.getRun().getRoomType().c_str() );
        }
    }

    void ActionPlatformerGameModeComponent::castSpell( const ActionSpellDef& spell, int32 manaCost )
    {
        const ActionRogueDef* const pRogue = _pCatalog->findRogue( _rogueID );
        if ( pRogue == nullptr || _combat.has_value() == false )
            return;
        vector<float2> listPosition;
        vector<size_t> listEnemyIndex;
        gatherAliveEnemies( nullptr, listPosition, listEnemyIndex );
        vector<int32> listTarget;
        ActionRogueRun::findSpellTargets( spell, _body.getPosition(), computeAim(), _enemyRadius + _playerRadius, listPosition, listTarget );
        if ( listTarget.empty() || _rogue.spendMana( manaCost ) == false )
            return;
        SW_LOG_INFO_ID( "ActionPlatformer.SpellCast", "[ActionPlatformer] cast '%#' at %# enemies", spell._id.c_str(), listTarget.size() );
        const int32 damage = spell._damage + _rogue.getBonus( *pRogue, ActionRogueStat::kSpell );
        for ( const int32 target : listTarget )
        {
            hurtEnemy( _listEnemy[listEnemyIndex[static_cast<size_t>( target )]], damage );
        }
    }

    void ActionPlatformerGameModeComponent::swapMask()
    {
        const ActionRogueDef* const pRogue = _pCatalog->findRogue( _rogueID );
        const ActionMaskDef* const  pMask  = pRogue != nullptr ? _rogue.swapMask( *pRogue, *_combat ) : nullptr;
        if ( pMask == nullptr )
            return;
        SW_LOG_INFO_ID( "ActionPlatformer.MaskSwapped", "[ActionPlatformer] 가면 '%#' 으로 바꿔 썼습니다", pMask->_id.c_str() );
        const ActionSpellDef* const pSwapSpell = _pCatalog->findSpell( pMask->_swapSpellID );
        if ( pSwapSpell != nullptr )
            castSpell( *pSwapSpell, 0 ); // 교대 기술은 마나를 받지 않는다
    }

    string_view ActionPlatformerGameModeComponent::findMaskName( int32 slot ) const
    {
        const ActionRogueDef* const pRogue = isStarted() && isRogue() ? _pCatalog->findRogue( _rogueID ) : nullptr;
        const SkillRank* const      pHeld  = VectorUtil::findAt( _rogue.getRun().getMasks(), slot );
        const bool                  bHeld  = pRogue != nullptr && pHeld != nullptr;
        const ActionMaskDef* const  pMask  = bHeld ? pRogue->findMask( pHeld->_id ) : nullptr;
        return pMask != nullptr ? string_view{ pMask->_name } : string_view{};
    }

    optional<int32> ActionPlatformerGameModeComponent::findMaskRank( int32 slot ) const
    {
        const SkillRank* const pHeld = VectorUtil::findAt( _rogue.getRun().getMasks(), slot );
        if ( pHeld == nullptr )
            return nullopt;
        return pHeld->_rank;
    }

    float32 ActionPlatformerGameModeComponent::computeSwapReadyRatio() const
    {
        // 쿨다운은 지금 콤보로 전환하며 걸린 것이다(`MoveComboDef::_switchCooldownFrames`).
        const MoveComboDef* const pCombo = _combat.has_value() ? _pMoves->findCombo( _combat->getComboID() ) : nullptr;
        if ( pCombo == nullptr || pCombo->_switchCooldownFrames <= 0 )
            return 1.0f;
        return 1.0f - DepletionUtil::ratio( _combat->getSwitchCooldownFrames(), pCombo->_switchCooldownFrames );
    }

    void ActionPlatformerGameModeComponent::eatFood()
    {
        const ActionRogueDef* pRogue = _pCatalog->findRogue( _rogueID );
        const ActionFoodDef*  pFood  = pRogue != nullptr ? _rogue.eatFood( *pRogue, *_pCatalog ) : nullptr;
        if ( pFood != nullptr )
            SW_LOG_INFO_ID( "ActionPlatformer.FoodEaten", "[ActionPlatformer] '%#' 을 먹었습니다 - 배부름 %#, 체력 %#", pFood->_id.c_str(), _rogue.getRun().getSatiety(), _rogue.getRun().getHealth() );
    }

    float3 ActionPlatformerGameModeComponent::computeRogueRatio() const
    {
        const ActionRogueDef* pRogue = isStarted() && isRogue() ? _pCatalog->findRogue( _rogueID ) : nullptr;
        return pRogue != nullptr ? _rogue.computeRatio( *pRogue ) : float3{};
    }

    string_view ActionPlatformerGameModeComponent::findNextFoodName() const
    {
        const ActionFoodDef* pFood = _rogue.getRun().getFoods().empty() ? nullptr : _pCatalog->findFood( _rogue.getRun().getFoods().front() );
        return pFood != nullptr ? string_view{ pFood->_name } : string_view{};
    }

    int32 ActionPlatformerGameModeComponent::countTagBonuses() const
    {
        return _rogue.countTagBonuses();
    }

    bool ActionPlatformerGameModeComponent::openRogue()
    {
        const ActionRogueDef* pRogue = _pCatalog->findRogue( _rogueID );
        if ( pRogue == nullptr || _comboID.empty() )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.UnknownRogue", "Action platformer game mode: rogue '%#' is not in the catalog or the scene writes no Combo - the stage does not open", _rogueID.c_str() );
            return false;
        }
        // 판마다 뽑는 콤보와 가면의 콤보는 기술 카탈로그의 것이라 카탈로그 읽기가 못 본다 — 열 때 모두 본다(뽑히거나 쓴 뒤에야 근접이 없는 판이 되지 않게).
        vector<hashed_string> listComboID = pRogue->_listCombo;
        for ( const ActionMaskDef& mask : pRogue->_listMask )
        {
            listComboID.push_back( mask._comboID );
        }
        for ( const hashed_string& comboID : listComboID )
        {
            if ( _pMoves->findCombo( comboID ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "ActionPlatformer.UnknownRogueCombo", "Action platformer game mode: rogue '%#' names combo '%#' that the move catalog lacks - the stage does not open", _rogueID.c_str(), comboID.c_str() );
            return false;
        }
        BoundAssetRef<RunUpgradeCatalog>& pUpgrades = _rogue.getUpgradeRef();
        if ( loadRequired( _upgradeDataPath, pUpgrades ) == false || pUpgrades->validateStatNames( ActionRogueStat::kArrName ) == false )
            return false;
        if ( pRogue->validateFacilityUpgrades( *pUpgrades ) == false || _pCatalog->validateFoodUpgrades( *pUpgrades ) == false )
            return false;
        return _rogue.open( *this, *pRogue, _rogueSeed );
    }

    void ActionPlatformerGameModeComponent::resetRogueProgress()
    {
        const ActionRogueDef* const pRogue = isStarted() && isRogue() ? _pCatalog->findRogue( _rogueID ) : nullptr;
        if ( pRogue != nullptr )
            _rogue.resetProgress( *this, *pRogue, _rogueSeed );
    }

    void ActionPlatformerGameModeComponent::defeatEnemies()
    {
        if ( isAcceptingInput() == false )
            return;
        for ( ActionPlatformerEnemy& enemy : _listEnemy )
        {
            if ( enemy._bAlive == SW_TRUE )
                hurtEnemy( enemy, enemy._health );
        }
    }

    void ActionPlatformerGameModeComponent::clearRogueRoom()
    {
        const ActionRogueDef* pRogue = _pCatalog->findRogue( _rogueID );
        if ( pRogue == nullptr )
            return;
        const int32 rescuedBefore = getFacilityCount();
        const int32 chapterBefore = _rogue.getRun().getChapterIndex();
        // 다음 챕터로 넘어가면 지금 방을 알 수 없으므로 지나기 전에 음식을 받는다.
        const optional<ActionRoomDef> room  = makeActiveRoom();
        const bool                    bFood = room.has_value() && room->_listFood.empty() == false;
        if ( bFood )
        {
            _rogue.takeFood( room->_listFood.front() );
            SW_LOG_INFO_ID( "ActionPlatformer.FoodTaken", "[ActionPlatformer] 음식 '%#' 을 받았습니다", room->_listFood.front().c_str() );
        }
        _rogue.clearRoom( *pRogue );
        _rogue.saveProgress( *this );
        if ( rescuedBefore < getFacilityCount() )
            SW_LOG_INFO_ID( "ActionPlatformer.RogueRescued", "[ActionPlatformer] '%#' 을 구했습니다 - 다음 준비 단계부터 시설이 열립니다", _rogue.getRun().getRescued().back().c_str() );
        SW_LOG_INFO_ID( "ActionPlatformer.RogueRoomCleared", "[ActionPlatformer] room cleared - %# gold", _rogue.getRun().getGold() );
        enterNewChapter( chapterBefore ); // 뽑을 축복이 없으면 방을 지나며 바로 다음 챕터다
        if ( _rogue.getRun().getPhase() != ActionRoguePhase::Won || requireRun().clearStage() == false )
            return;
        SW_LOG_INFO_ID( "ActionPlatformer.RogueWon", "[ActionPlatformer] the run beat the last room" );
        finishMatch( MatchResult::Win );
    }

    void ActionPlatformerGameModeComponent::enterNewChapter( int32 chapterBefore )
    {
        if ( _rogue.getRun().getChapterIndex() == chapterBefore )
            return;
        SW_LOG_INFO_ID( "ActionPlatformer.RogueChapter", "[ActionPlatformer] entered chapter %#", _rogue.getRun().getChapterIndex() );
        if ( openArea() == false )
            finishMatch( MatchResult::Lose ); // 까닭은 여는 쪽이 남겼다
    }

    bool ActionPlatformerGameModeComponent::populateEnemies( const vector<ActionPlatformerEnemyPlacement>& listPlacement )
    {
        _listEnemy.clear();
        for ( const ActionPlatformerEnemyPlacement& placement : listPlacement )
        {
            const AIPatternDef* pPattern = _pCatalog->findPattern( placement._patternID );
            AIPatternBrain      brain{ _pCatalog->getPatternCatalog() };
            if ( pPattern == nullptr || brain.initialize( *pPattern, ActionPlatformerGameModeComponentInternal::kFacingLeft ) == false )
            {
                SW_LOG_ERROR_ID( "ActionPlatformer.UnknownPattern", "Action platformer game mode: enemy pattern '%#' is not in the catalog or has no start state - the stage does not open", placement._patternID.c_str() );
                return false;
            }
            ActionPlatformerEnemy enemy{ brain };
            enemy._patternID = placement._patternID;
            enemy._position  = placement._position;
            enemy._health    = placement._health;
            enemy._maxHealth = placement._health;
            _listEnemy.push_back( enemy );
        }
        return true;
    }

    optional<int32> ActionPlatformerGameModeComponent::findEnemiesAlive() const
    {
        if ( _run.has_value() == false )
            return nullopt;
        int32 count = 0;
        for ( const ActionPlatformerEnemy& enemy : _listEnemy )
        {
            if ( enemy._bAlive == SW_TRUE )
                ++count;
        }
        return count;
    }

    void ActionPlatformerGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "ActionPlatformer.Started", "[ActionPlatformer] stage '%#' with %# lives - the player input arrives as commands (run, jump)", _stageID.c_str(), requireRun().getLives() );
    }

    void ActionPlatformerGameModeComponent::applyMarkers()
    {
        ActionStageRun&       run      = requireRun();
        const ActionStageDef& stage    = *run.getStage();
        const float2          position = _body.getPosition();
        if ( isRogue() )
        {
            if ( position._y < _fallY || _rogue.getRun().getHealth() <= 0 )
                (void)killPlayer();
            else if ( findEnemiesAlive().value() == 0 )
                clearRogueRoom();
            return;
        }
        // 체크포인트는 순서대로만 지난다(키트가 앞쪽으로 되돌아가지 않게 막는다) — 지금 지난 다음 것만 본다.
        const size_t nextCheckpoint = static_cast<size_t>( run.getCheckpointIndex() ) + 1;
        // 체크포인트의 부활 자리는 그 X 와 시작 높이다(내려앉는다).
        const bool bCheckpointReached = nextCheckpoint < _listCheckpointX.size() && position._x >= _listCheckpointX[nextCheckpoint] &&
                                        run.reachCheckpoint( stage._listCheckpoint[nextCheckpoint], float3{ _listCheckpointX[nextCheckpoint], _startPosition._y, 0.0f } );
        if ( bCheckpointReached )
            SW_LOG_INFO_ID( "ActionPlatformer.Checkpoint", "[ActionPlatformer] checkpoint '%#'", stage._listCheckpoint[nextCheckpoint].c_str() );
        for ( size_t secretIndex = 0; secretIndex < _listSecretPosition.size(); ++secretIndex )
        {
            const bool bInReach  = float2::isWithinDistance( position, _listSecretPosition[secretIndex], _pickupRadius );
            const bool bPickedUp = bInReach && run.collectSecret( stage._listSecret[secretIndex] );
            if ( bPickedUp )
                SW_LOG_INFO_ID( "ActionPlatformer.Secret", "[ActionPlatformer] secret '%#' picked up", stage._listSecret[secretIndex].c_str() );
        }
        if ( position._y < _fallY )
        {
            (void)killPlayer();
            return;
        }
        if ( position._x < _goalX || run.clearStage() == false )
            return;
        const ActionStageResult result = run.computeResult();
        SW_LOG_INFO_ID( "ActionPlatformer.Cleared", "[ActionPlatformer] cleared in %# s - score %#, grade '%#', secrets %#/%#, deaths %#", result._clearTime, result._score,
                        result._grade.empty() ? "-" : result._grade.c_str(), result._secretFound, result._secretTotal, result._deathCount );
        finishMatch( MatchResult::Win );
    }

    bool ActionPlatformerGameModeComponent::isAcceptingInput() const
    {
        return isStarted() && requireRun().getState() == ActionStageState::Playing;
    }

    bool ActionPlatformerGameModeComponent::submitPlayerInput( const ActionPlatformerPlayerCommand& command )
    {
        if ( isAcceptingInput() == false )
            return false;
        const ActionPlatformerPlayerCommand queued = _command;
        _command                                   = command;
        _command.mergeQueuedPresses( queued );
        return true;
    }

    bool ActionPlatformerGameModeComponent::killPlayer()
    {
        if ( isStarted() == false ) // 열리기 전 개발 명령도 부른다
            return false;
        ActionStageRun& run = requireRun();
        if ( run.getState() != ActionStageState::Playing || _respawn.isDead() )
            return false;
        if ( isRogue() )
        {
            const ActionRogueDef* pRogue = _pCatalog->findRogue( _rogueID );
            if ( pRogue == nullptr || _rogue.getRun().getPhase() != ActionRoguePhase::Room )
                return false;
            _rogue.fail( *pRogue );
            _rogue.saveProgress( *this );
            SW_LOG_INFO_ID( "ActionPlatformer.RogueDied", "[ActionPlatformer] the run ended - %# gold kept", _rogue.getRun().getGold() );
            // 다시 열지 못한 까닭은 여는 쪽이 남긴다. 지는 판도 준비 단계의 자리를 연다 — 결과를 보이는 동안 저장한 상태의 지형 · 적이 단계와 맞아야 한다.
            const bool bOpened = openArea();
            if ( bOpened && pRogue->_bEndsOnDeath == false )
                return true;
            (void)run.die();
            finishMatch( MatchResult::Lose );
            return true;
        }
        // 죽은 자리에서 쥐고 휘두르던 것은 놓는다. 쥔 적은 두뇌를 쉬므로, 두면 일어선 몸이 먼 적을 그대로 끌어온다.
        _hook.release();
        if ( _combat.has_value() )
            _combat->cancelActions();
        const float2        position   = _body.getPosition();
        const hashed_string checkpoint = run.die();
        if ( run.getResult() == MatchResult::Lose )
        {
            SW_LOG_INFO_ID( "ActionPlatformer.GameOver", "[ActionPlatformer] game over" );
            finishMatch( MatchResult::Lose );
            return true;
        }
        (void)_respawn.notifyDied( float3::fromPlanar( position ), 0.0f );
        SW_LOG_INFO_ID( "ActionPlatformer.Died", "[ActionPlatformer] died at (%#, %#) - %# lives left, last checkpoint '%#'", position._x, position._y, run.getLives(),
                        checkpoint.empty() ? ActionPlatformerGameModeComponentInternal::kStartPointID : checkpoint.c_str() );
        return true;
    }

    void ActionPlatformerGameModeComponent::updateRespawn( GameSeconds frameTime )
    {
        const ActionPlatformerRespawnWorld world( _map, _pCatalog->getMotorSettings()._halfExtents );
        RespawnContext                     context;
        context._pCheckpoints                 = &requireRun().getCheckpoints();
        context._pListSpawnPoint              = &_listSpawnPoint;
        context._pWorld                       = &world;
        const float3                  death   = _respawn.getDeathPosition();
        const optional<RespawnResult> respawn = _respawn.update( frameTime, context );
        if ( respawn.has_value() == false )
            return;
        placeBody( float2{ respawn->_position._x, respawn->_position._y } );
        ++_respawnCount;
        _lastRespawnPolicy = respawn->_policy;
        _lastRespawnShift  = float3::getDistance( respawn->_position, death );
        SW_LOG_INFO_ID( "ActionPlatformer.Respawned", "[ActionPlatformer] stood up by policy %# at (%#, %#) at '%#'", static_cast<int32>( respawn->_policy ), respawn->_position._x,
                        respawn->_position._y,
                        respawn->_pointID.empty() ? "-" : respawn->_pointID.c_str() );
    }

    void ActionPlatformerGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32   deltaTime = frameTime.count();
        ActionStageRun& run       = requireRun();
        if ( run.getState() != ActionStageState::Playing )
            return;
        const bool bEat = _command.takePress( ActionPlatformerPress::Eat );
        if ( bEat && isRogue() )
            eatFood(); // 고르는 동안에도 먹는다
        if ( isRogue() && _rogue.getRun().getPhase() != ActionRoguePhase::Room )
        {
            updateRogueChoice(); // 고르는 동안 세상은 멈춘다
            return;
        }
        _command._choice = 0;
        if ( _cutsceneID.empty() == false )
        {
            updateCutscene( deltaTime );
            return;
        }
        const bool                  bCast  = _command.takePress( ActionPlatformerPress::Cast );
        const ActionSpellDef* const pSpell = bCast && isRogue() ? _pCatalog->findSpell( _rogue.getRun().getSpellID() ) : nullptr;
        if ( pSpell != nullptr )
            castSpell( *pSpell, pSpell->_mana );
        // 죽어 있는 동안 몸은 멈춘다 — 흐름이 다시 세울 때까지 입력 · 몸을 진행하지 않는다.
        if ( _respawn.isDead() )
        {
            _command.clearPresses(); // 죽어 있는 동안의 누름은 일어선 뒤로 남기지 않는다
            updateRespawn( frameTime );
            return;
        }
        const bool bJumpHeld = _command._bJumpHeld == SW_TRUE;

        ActionMotorInput input;
        input._motor._move         = _command._move;
        input._motor._bDashPressed = _command.takePress( ActionPlatformerPress::Dash ) ? SW_TRUE : SW_FALSE;
        input._motor._bJumpHeld    = bJumpHeld ? SW_TRUE : SW_FALSE;
        input._motor._bJumpPressed = bJumpHeld && _bJumpHeldLastFrame == SW_FALSE ? SW_TRUE : SW_FALSE;
        input._bGlideHeld          = _command._bGlideHeld;
        input._bGrappleHeld        = _command._bGrappleHeld;
        input._bGrapplePressed     = _command._bGrappleHeld == SW_TRUE && _bGrappleHeldLastFrame == SW_FALSE ? SW_TRUE : SW_FALSE;
        input._bDrillHeld          = _command._bDrillHeld;
        _bJumpHeldLastFrame        = bJumpHeld ? SW_TRUE : SW_FALSE;
        _bGrappleHeldLastFrame     = _command._bGrappleHeld == SW_TRUE ? SW_TRUE : SW_FALSE;

        // 겨눈 쪽을 보고, 겨누지 않으면 걷는 쪽을 본다(뒤로 걸으며 앞을 겨눌 수 있다).
        const bool    bAimed = _command._aim.getLength() > ActionPlatformerGameModeComponentInternal::kAimDeadzone;
        const float32 lookX  = bAimed ? _command._aim._x : _command._move._x;
        if ( lookX != 0.0f )
            _playerFacing = lookX < 0.0f ? ActionPlatformerGameModeComponentInternal::kFacingLeft : ActionPlatformerGameModeComponentInternal::kFacingRight;
        // 조준(감속 키를 누르거나 걸어 쥔 채)하는 동안 세상만 느려진다. 진행 시간(점수)은 그대로 흐른다.
        const ActionGrapplingHookDef& hookDef = _pCatalog->getHookSettings();
        _timeScale                            = 1.0f;
        if ( _combat.has_value() && hookDef._range > 0.0f )
        {
            updateHook( input, deltaTime );
            const bool bAimActive = _command._bAimHeld == SW_TRUE || _hook.getTarget() != ActionGrapplingHookTarget::None;
            _timeScale            = _hook.updateAim( bAimActive, hookDef, deltaTime );
        }
        const GameSeconds worldTime = frameTime * _timeScale;
        _body.update( _map, _terrain, input, worldTime );
        if ( _combat.has_value() )
        {
            const int32 stepCount = _combatTimer.consume( worldTime ).getCount();
            for ( int32 step = 0; step < stepCount; ++step )
            {
                stepCombat();
            }
            settleCombatEvents();
        }
        else
        {
            _command.clearPresses(); // 싸움이 없는 판은 공격 · 패리를 받지 않는다
        }
        run.update( deltaTime );
        applyMarkers();
    }

    float2 ActionPlatformerGameModeComponent::computeAim() const
    {
        const float2 forward{ static_cast<float32>( _playerFacing ), 0.0f };
        return _command._aim.normalizedOr( forward, ActionPlatformerGameModeComponentInternal::kAimDeadzone );
    }

    void ActionPlatformerGameModeComponent::hurtPlayer()
    {
        requireRun().recordHit();
        const ActionRogueDef* const pRogue = isRogue() ? _pCatalog->findRogue( _rogueID ) : nullptr;
        if ( pRogue != nullptr )
            _rogue.hurt( *pRogue, 1 ); // 쓰러짐은 걸음이 끝난 뒤 `applyMarkers` 가 본다(적을 도는 중에 방을 바꾸지 않는다)
        SW_LOG_INFO_ID( "ActionPlatformer.PlayerHit", "[ActionPlatformer] the player was hit - %# hits", requireRun().computeResult()._hitCount );
    }

    void ActionPlatformerGameModeComponent::hurtEnemy( ActionPlatformerEnemy& enemy, int32 damage )
    {
        (void)DepletionUtil::take( enemy._health, damage );
        if ( enemy._health > 0 )
        {
            // 보스 단계에 들어선 맞음은 경직보다 단계가 먼저다.
            if ( enemy._brain.enterPhase( DepletionUtil::ratio( enemy._health, enemy._maxHealth ) ) )
                SW_LOG_INFO_ID( "ActionPlatformer.BossPhase", "[ActionPlatformer] enemy entered phase %#", enemy._brain.getPhaseCount() );
            else
                (void)enemy._brain.notifyHit(); // 맞은 상태가 없는 패턴은 그대로 걷는다
            return;
        }
        enemy._bAlive                = SW_FALSE;
        const ActionRogueDef* pRogue = isRogue() ? _pCatalog->findRogue( _rogueID ) : nullptr;
        if ( pRogue != nullptr )
            _rogue.gainMana( *pRogue );
        SW_LOG_INFO_ID( "ActionPlatformer.EnemyDefeated", "[ActionPlatformer] enemy at (%#, %#) defeated - %# left", enemy._position._x, enemy._position._y, findEnemiesAlive().value() );
    }

    void ActionPlatformerGameModeComponent::stepMelee()
    {
        ActionPlatformerCombatSimulation& combat   = *_combat;
        const MoveTimeline&               timeline = combat.getTimeline();
        // 기술 하나는 적 하나만 맞힌다(맞힌 뒤에는 접촉이 켜져 있다).
        const bool bCanHit = timeline.isPlaying() && timeline.getPhase() == MovePhase::Active && timeline.hasContact() == false;
        if ( bCanHit == false )
            return;
        const float2                playerPosition = _body.getPosition();
        const float2                aim            = computeAim();
        const ActionRogueDef* const pRogue         = isRogue() ? _pCatalog->findRogue( _rogueID ) : nullptr;
        for ( ActionPlatformerEnemy& enemy : _listEnemy )
        {
            const float2 local    = ActionGrapplingHook::toAimSpace( enemy._position - playerPosition, aim );
            const bool   bInReach = 0.0f <= local._x && local._x <= _meleeReach;
            const bool   bInLine  = local._y <= _enemyRadius + _playerRadius;
            const bool   bTarget  = enemy._bAlive == SW_TRUE && bInReach && bInLine;
            if ( bTarget == false )
                continue;
            combat.onMeleeContact( false );
            const int32 bonus = pRogue != nullptr ? _rogue.getBonus( *pRogue, ActionRogueStat::kMelee ) : 0;
            hurtEnemy( enemy, 1 + bonus );
            return;
        }
    }

    void ActionPlatformerGameModeComponent::stepEnemies()
    {
        ActionPlatformerCombatSimulation& combat         = *_combat;
        const float2                      playerPosition = _body.getPosition();
        for ( size_t enemyIndex = 0; enemyIndex < _listEnemy.size(); ++enemyIndex )
        {
            ActionPlatformerEnemy& enemy = _listEnemy[enemyIndex];
            if ( enemy._bAlive == SW_FALSE )
                continue;
            if ( enemy._throwSpeed != 0.0f )
            {
                stepThrownEnemy( enemy );
                continue;
            }
            const bool bHooked = _hook.getTarget() == ActionGrapplingHookTarget::Enemy && _hook.getEnemyIndex() == static_cast<int32>( enemyIndex );
            if ( bHooked )
                continue; // 끌려오는 적은 두뇌를 쉰다
            // 패턴의 `moveX` 는 플레이어 쪽이 양수다(다가가기 · 물러나기를 데이터가 정한다).
            enemy._brain.setFacing( playerPosition._x < enemy._position._x ? ActionPlatformerGameModeComponentInternal::kFacingLeft : ActionPlatformerGameModeComponentInternal::kFacingRight );
            const float32         distance = float2::getDistance( enemy._position, playerPosition );
            const AIPatternAction action   = enemy._brain.advanceFrame( distance );
            const float32         delta    = enemy._brain.computeWalkDelta( action, _enemySpeed * ActionPlatformerCombatSimulation::kFrameTime, playerPosition._x - enemy._position._x );
            enemy._position._x             = _map.computeWalkX( enemy._position, delta, _enemyRadius );
            if ( action._bFire == SW_TRUE )
            {
                const float2 velocity{ static_cast<float32>( enemy._brain.getFacing() ) * action._fireSpeed, 0.0f };
                (void)combat.spawnProjectile( ActionPlatformerCombatSimulation::makeProjectile( enemy._position, velocity, kEnemyTeam, _enemyShotDamage, _enemyShotLifetime ) );
            }
            const bool bStrike = action._bAttack == SW_TRUE && action._bStateChanged == SW_TRUE && distance <= _enemyReach; // 근접은 공격 상태에 들어선 프레임에 한 번
            if ( bStrike )
                hurtPlayer();
        }
    }

    void ActionPlatformerGameModeComponent::updateHook( ActionMotorInput& input, float32 deltaTime )
    {
        ActionPlatformerCombatSimulation& combat = *_combat;
        const ActionGrapplingHookDef&     def    = _pCatalog->getHookSettings();
        const float2                      player = _body.getPosition();
        if ( _hook.getTarget() == ActionGrapplingHookTarget::None && input._bGrapplePressed == SW_TRUE )
        {
            // 눈앞의 적 탄, 다음으로 적. 둘 다 없으면 몸이 지점 · 벽에 건다.
            vector<float2> listTarget;
            vector<size_t> listEnemyIndex;
            gatherAliveEnemies( nullptr, listTarget, listEnemyIndex );
            const optional<ProjectileState> shot  = findShotInReach();
            const optional<int32>           enemy = ActionGrapplingHook::findTarget( player, float2{ static_cast<float32>( _playerFacing ), 0.0f }, def._range, def._height, false, listTarget );
            if ( shot.has_value() )
            {
                const float2 position{ shot->_position._x, shot->_position._y };
                _hook.attachShot( position, shot->_damage );
                vector<ProjectileState> listTaken;
                (void)combat.takeProjectileHits( kEnemyTeam, position, MathUtil::kCoarseEpsilon, listTaken );
                SW_LOG_INFO_ID( "ActionPlatformer.HookedShot", "[ActionPlatformer] chain caught a shot" );
            }
            else if ( enemy.has_value() )
            {
                const size_t enemyIndex = listEnemyIndex[static_cast<size_t>( *enemy )];
                _hook.attachEnemy( static_cast<int32>( enemyIndex ), listTarget[static_cast<size_t>( *enemy )] );
                _listEnemy[enemyIndex]._throwSpeed = 0.0f;
                SW_LOG_INFO_ID( "ActionPlatformer.Hooked", "[ActionPlatformer] chain caught an enemy" );
            }
        }
        if ( _hook.getTarget() == ActionGrapplingHookTarget::None )
            return;
        input._bGrapplePressed = SW_FALSE;
        input._bGrappleHeld    = SW_FALSE;
        (void)_hook.pull( player, _playerFacing, def, deltaTime );
        if ( _hook.getTarget() == ActionGrapplingHookTarget::Enemy )
        {
            ActionPlatformerEnemy& enemy = _listEnemy[static_cast<size_t>( _hook.getEnemyIndex() )];
            if ( enemy._bAlive == SW_FALSE )
            {
                _hook.release();
                return;
            }
            enemy._position = _hook.getPosition();
            if ( _command.takePress( ActionPlatformerPress::Attack ) )
            {
                // shortcut: 돌진은 적 앞으로 한 번에 옮기고 지나는 길의 벽은 보지 않는다(끌려온 적과의 사이라 비어 있다). 돌진 연출을 넣으면 몸의 이동 모드로 올린다.
                _body.setPosition( ActionGrapplingHook::computeDashPosition( enemy._position, _playerFacing, def ) );
                SW_LOG_INFO_ID( "ActionPlatformer.HookDash", "[ActionPlatformer] dashed along the chain" );
                _hook.release();
                hurtEnemy( enemy, def._dashDamage );
                return;
            }
        }
        if ( _command._bGrappleHeld == SW_FALSE )
            throwHooked();
    }

    void ActionPlatformerGameModeComponent::gatherAliveEnemies( const ActionPlatformerEnemy* pExclude, vector<float2>& outListPosition, vector<size_t>& outListIndex ) const
    {
        for ( size_t index = 0; index < _listEnemy.size(); ++index )
        {
            const ActionPlatformerEnemy& enemy    = _listEnemy[index];
            const bool                   bSkipped = enemy._bAlive == SW_FALSE || &enemy == pExclude;
            if ( bSkipped )
                continue;
            outListPosition.push_back( enemy._position );
            outListIndex.push_back( index );
        }
    }

    optional<ProjectileState> ActionPlatformerGameModeComponent::findShotInReach() const
    {
        if ( _combat.has_value() == false )
            return nullopt;
        vector<float2>                 listPosition;
        vector<const ProjectileState*> listShot;
        for ( const ProjectileState& projectile : _combat->getProjectiles() )
        {
            if ( projectile._team != kEnemyTeam )
                continue;
            listPosition.push_back( float2{ projectile._position._x, projectile._position._y } );
            listShot.push_back( &projectile );
        }
        const ActionGrapplingHookDef& def    = _pCatalog->getHookSettings();
        const optional<int32>         picked = ActionGrapplingHook::findTarget( _body.getPosition(), float2{ static_cast<float32>( _playerFacing ), 0.0f }, def._range, def._height, false, listPosition );
        if ( picked.has_value() == false )
            return nullopt;
        return *listShot[static_cast<size_t>( *picked )];
    }

    void ActionPlatformerGameModeComponent::throwHooked()
    {
        const ActionGrapplingHookDef& def      = _pCatalog->getHookSettings();
        const float32                 velocity = static_cast<float32>( _playerFacing ) * def._throwSpeed;
        if ( _hook.getTarget() == ActionGrapplingHookTarget::Enemy )
        {
            ActionPlatformerEnemy& enemy = _listEnemy[static_cast<size_t>( _hook.getEnemyIndex() )];
            enemy._throwSpeed            = velocity;
            enemy._throwLeft             = def._throwRange;
        }
        else
        {
            (void)_combat->spawnProjectile( ActionPlatformerCombatSimulation::makeProjectile( _hook.getPosition(), float2{ velocity, 0.0f }, kPlayerTeam,
                                                                                              _hook.getShotDamage(), _enemyShotLifetime ) );
        }
        SW_LOG_INFO_ID( "ActionPlatformer.Thrown", "[ActionPlatformer] chain threw what it held" );
        _hook.release();
    }

    void ActionPlatformerGameModeComponent::stepThrownEnemy( ActionPlatformerEnemy& enemy )
    {
        const ActionGrapplingHookDef& def  = _pCatalog->getHookSettings();
        const float32                 step = enemy._throwSpeed * ActionPlatformerCombatSimulation::kFrameTime;
        vector<float2>                listOther;
        vector<size_t>                listOtherIndex;
        gatherAliveEnemies( &enemy, listOther, listOtherIndex );
        const ActionThrowStep flight = ActionGrapplingHook::stepThrow( enemy._position, step, enemy._throwLeft, _enemyRadius, listOther, _map );
        enemy._position              = flight._position;
        enemy._throwLeft -= MathUtil::abs( step );
        if ( flight._bEnded == false )
            return;
        enemy._throwSpeed = 0.0f;
        if ( flight._hitIndex.has_value() )
            hurtEnemy( _listEnemy[listOtherIndex[static_cast<size_t>( *flight._hitIndex )]], def._throwDamage );
        hurtEnemy( enemy, def._throwDamage );
    }

    void ActionPlatformerGameModeComponent::stepCombat()
    {
        ActionPlatformerCombatSimulation& combat         = *_combat;
        const float2                      playerPosition = _body.getPosition();
        const bool                        bSwitchPressed = _command.takePress( ActionPlatformerPress::Switch );
        const bool                        bSwitch        = bSwitchPressed && _switchComboID.empty() == false;
        if ( bSwitchPressed && _rogue.getRun().getMasks().empty() == false )
            swapMask(); // 가면을 든 판의 전환은 가면 바꿔 쓰기다
        else if ( bSwitch )
            (void)combat.switchCombo( combat.getComboID() == _switchComboID ? getActiveComboID() : _switchComboID ); // 창이 닫혔거나 쿨다운이면 누름을 버린다
        if ( _command.takePress( ActionPlatformerPress::Attack ) )
            combat.pressAttack();
        if ( _command.takePress( ActionPlatformerPress::Parry ) )
            combat.pressGuard();
        if ( _weaponID.empty() == false )
        {
            const bool bFireHeld = _command._bFireHeld == SW_TRUE;
            if ( bFireHeld )
            {
                const float2 aim = computeAim();
                (void)combat.fireGun( playerPosition + aim * _muzzleOffset, aim, _bFireHeldLastStep == SW_FALSE ); // 막힌 발사(쿨다운 · 재장전)는 총이 알린다
            }
            _bFireHeldLastStep = bFireHeld ? SW_TRUE : SW_FALSE;
        }
        combat.advanceFrame( _map, playerPosition );
        if ( combat.isFrozen() ) // 히트스톱은 세상을 멈춘다
            return;
        stepMelee();
        vector<ProjectileState> listHit;
        for ( ActionPlatformerEnemy& enemy : _listEnemy )
        {
            if ( enemy._bAlive == SW_FALSE )
                continue;
            const int32 hitCount = combat.takeProjectileHits( kPlayerTeam, enemy._position, _enemyRadius, listHit );
            for ( int32 hit = 0; hit < hitCount && enemy._bAlive == SW_TRUE; ++hit )
            {
                hurtEnemy( enemy );
            }
        }
        stepEnemies();
        const int32 playerHitCount = combat.takeProjectileHits( kEnemyTeam, _body.getPosition(), _playerRadius, listHit );
        for ( int32 hit = 0; hit < playerHitCount; ++hit )
        {
            hurtPlayer();
        }
    }

    void ActionPlatformerGameModeComponent::settleCombatEvents()
    {
        _listCombatEvent.clear();
        _combat->pollEvents( _listCombatEvent );
        for ( const ActionPlatformerCombatEvent& event : _listCombatEvent )
        {
            switch ( event._type )
            {
                case ActionPlatformerCombatEventType::MoveStarted:
                {
                    SW_LOG_INFO_ID( "ActionPlatformer.MoveStarted", "[ActionPlatformer] move '%#' (combo index %#)", event._id.c_str(), event._value );
                    break;
                }
                case ActionPlatformerCombatEventType::ComboEnded:
                {
                    SW_LOG_INFO_ID( "ActionPlatformer.ComboEnded", "[ActionPlatformer] combo ended after %# moves", event._value );
                    break;
                }
                case ActionPlatformerCombatEventType::GunFired:
                {
                    SW_LOG_INFO_ID( "ActionPlatformer.GunFired", "[ActionPlatformer] gun '%#' fired %# shots", event._id.c_str(), event._value );
                    break;
                }
                case ActionPlatformerCombatEventType::ParryStarted:
                {
                    SW_LOG_INFO_ID( "ActionPlatformer.ParryStarted", "[ActionPlatformer] parry window %# frames", event._value );
                    break;
                }
                case ActionPlatformerCombatEventType::ProjectileReflected:
                {
                    SW_LOG_INFO_ID( "ActionPlatformer.ProjectileReflected", "[ActionPlatformer] shot %# reflected", event._value );
                    break;
                }
                case ActionPlatformerCombatEventType::ComboSwitched:
                {
                    SW_LOG_INFO_ID( "ActionPlatformer.ComboSwitched", "[ActionPlatformer] switched to combo '%#' after %# moves", event._id.c_str(), event._value );
                    break;
                }
                case ActionPlatformerCombatEventType::HitstopStarted:
                {
                    break; // 멈춤은 화면의 몫이라 로그를 남기지 않는다
                }
            }
        }
    }

    void ActionPlatformerGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( ActionPlatformerGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 지형 · 카탈로그는 씬 데이터에서 `startGame` 이 이미 세웠다. 몸과 진행만 싣는다(진행은 카탈로그를 빌려 id 로 스테이지를 찾는다). 부활 흐름은 읽은 진행의 스테이지 규칙으로 연다.
        // 열리지 않은 판은 진행도 카탈로그도 없어 쓰기 · 읽기 모두 거절이다.
        if ( io.validateFilled( _run ) == false )
            return;
        const bool bRead = io.valueInitialized( _body, [this]( ActionPlatformerMotor& body )
        {
            body.initialize( *_pCatalog );
            return true;
        } ) && io.optionalValue( _run, [this]
        { return optional<ActionStageRun>{ ActionStageRun{ *_pCatalog } }; } ) &&
                           io.valueInitialized( _respawn, [this]( RespawnFlow& respawn )
        { return requireRun().getStage() != nullptr && respawn.initialize( requireRun().getStage()->_respawn ); } ); // 점프 키 깃발 · 부활 셈은 상태 칸이다(`GameModeComponent::serializeState`)
        if ( bRead == false )
            return;
        if ( isRogue() )
        {
            // 콤보 · 방이 갈림길 상태에서 나오므로 싸움 · 적보다 먼저 읽는다.
            _rogue.serialize( io );
            const ActionRogueDef* const pRogue   = _pCatalog->findRogue( _rogueID );
            const bool                  bChapter = pRogue != nullptr && VectorUtil::isValidIndex( pRogue->_listChapter, _rogue.getRun().getChapterIndex() );
            const bool                  bKnown   = bChapter && _rogue.getRun().isMaskStateValid( *pRogue );
            if ( io.isReading() && io.validate( bKnown ) == false )
                return;
            if ( io.isReading() && io.validate( populateAreaTerrain() ) == false )
                return;
        }
        if ( _comboID.empty() == false )
        {
            // 싸움은 같은 콤보 · 총으로 새로 세워 읽고, 적은 씬 배치로 다시 세운 뒤 두뇌 · 자리 · 체력을 덮는다(수는 배치가 정한다).
            if ( io.optionalValue( _combat, [this]
            { return makeCombat(); } ) == false )
                return;
            if ( io.isReading() && io.validate( populateAreaEnemies() ) == false )
                return;
            io.expect( static_cast<uint32>( _listEnemy.size() ) );
            for ( ActionPlatformerEnemy& enemy : _listEnemy )
            {
                io.value( enemy._brain );
                io.value( enemy._position );
                io.value( enemy._health );
                io.flag( enemy._bAlive );
                io.value( enemy._throwSpeed );
                io.value( enemy._throwLeft );
                io.validate( enemy._health >= 0 );
                if ( io.isOk() == false )
                    return;
            }
        }
        io.end();
    }

    // ------------------------------------------------------------------------------
    // RogueSession
    // ------------------------------------------------------------------------------
    ActionPlatformerGameModeComponent::RogueSession::RogueSession()
        : _run{}
        , _pUpgrades{}
    {
    }

    bool ActionPlatformerGameModeComponent::RogueSession::open( const GameModeComponent& gameMode, const ActionRogueDef& def, uint32 seed )
    {
        _run.initialize( def, *_pUpgrades, seed );
        RunAccountProgress progress;
        if ( progress.open( *_pUpgrades, gameMode ) == false )
            return false;
        if ( _run.applyProgress( def, *_pUpgrades, progress ) == false )
            PlayerStatsSubsystem::refuseProgress( gameMode, "이 판에 시설이 없는 NPC 를 구했다" ); // 읽은 파일에서만 온다(빈 진행에는 구한 NPC 가 없다)
        return true;
    }

    void ActionPlatformerGameModeComponent::RogueSession::resetProgress( const GameModeComponent& gameMode, const ActionRogueDef& def, uint32 seed )
    {
        _run.initialize( def, *_pUpgrades, seed );
        PlayerStatsSubsystem::resetProgress( gameMode, _run.captureProgress() );
    }

    void ActionPlatformerGameModeComponent::RogueSession::saveProgress( const GameModeComponent& gameMode ) const
    {
        PlayerStatsSubsystem::saveProgress( gameMode, _run.captureProgress() );
    }

    bool ActionPlatformerGameModeComponent::RogueSession::choose( const ActionRogueDef& def, int32 slot )
    {
        return _run.choose( def, *_pUpgrades, slot );
    }

    void ActionPlatformerGameModeComponent::RogueSession::clearRoom( const ActionRogueDef& def )
    {
        _run.clearRoom( def, *_pUpgrades );
    }

    void ActionPlatformerGameModeComponent::RogueSession::fail( const ActionRogueDef& def )
    {
        _run.fail( def, *_pUpgrades );
    }

    void ActionPlatformerGameModeComponent::RogueSession::hurt( const ActionRogueDef& def, int32 damage )
    {
        _run.hurt( def, *_pUpgrades, damage );
    }

    void ActionPlatformerGameModeComponent::RogueSession::gainMana( const ActionRogueDef& def )
    {
        _run.gainMana( def, *_pUpgrades );
    }

    const ActionFoodDef* ActionPlatformerGameModeComponent::RogueSession::eatFood( const ActionRogueDef& def, const ActionPlatformerCatalog& catalog )
    {
        return _run.eatFood( def, *_pUpgrades, catalog );
    }

    const ActionMaskDef* ActionPlatformerGameModeComponent::RogueSession::swapMask( const ActionRogueDef& def, ActionPlatformerCombatSimulation& combat )
    {
        return _run.swapMask( def, *_pUpgrades, combat );
    }

    int32 ActionPlatformerGameModeComponent::RogueSession::getBonus( const ActionRogueDef& def, const utf8* pStat ) const
    {
        return _run.getBonus( def, *_pUpgrades, hashed_string( pStat ) );
    }

    int32 ActionPlatformerGameModeComponent::RogueSession::countTagBonuses() const
    {
        return _pUpgrades != nullptr ? _run.getBuild().countTagBonuses( *_pUpgrades ) : 0;
    }

    float3 ActionPlatformerGameModeComponent::RogueSession::computeRatio( const ActionRogueDef& def ) const
    {
        return float3{ DepletionUtil::ratio( _run.getHealth(), _run.getMaxHealth( def, *_pUpgrades ) ), DepletionUtil::ratio( _run.getMana(), _run.getMaxMana( def, *_pUpgrades ) ),
                       DepletionUtil::ratio( _run.getSatiety(), def._satietyMax ) };
    }

    void ActionPlatformerGameModeComponent::RogueSession::describeChoices( const ActionRogueDef& def, vector<string>& outListText ) const
    {
        if ( _pUpgrades != nullptr )
            _run.describeChoices( def, *_pUpgrades, outListText );
    }
} // namespace sw
