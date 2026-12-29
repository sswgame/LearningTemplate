#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCombatResult.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{
    namespace
    {
        struct SRPGGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "KDTS" };

            /** @brief 지도는 한 줄(열 · 길 하나)이다 — 갈림길을 고르는 입력이 없어 노드마다 갈 곳이 하나여야 한다. */
            static constexpr int32 kMapColumnCount = 1;
            static constexpr int32 kMapPathCount   = 1;

            /** @brief 양 끝을 포함한 사각형의 셀 수입니다(끝 순서는 상관없다). */
            static int32 countRectCells( const int2& from, const int2& to )
            {
                const int32 width  = MathUtil::max( from._x, to._x ) - MathUtil::min( from._x, to._x ) + 1;
                const int32 height = MathUtil::max( from._y, to._y ) - MathUtil::min( from._y, to._y ) + 1;
                return width * height;
            }
        };
    } // namespace

    SRPGGameModeComponent::SRPGGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _campaign{}
        , _field{}
        , _ai{}
        , _eventToken{}
        , _listEvent{}
        , _growthLog{}
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    SRPGGameModeComponent::~SRPGGameModeComponent() = default;

    bool SRPGGameModeComponent::validateCampaignData() const
    {
        bool bValid = true;
        if ( _listNodeRule.empty() || _listRosterStart.empty() )
        {
            SW_LOG_ERROR_ID( "SRPG.CampaignDataEmpty", "SRPG game mode: the campaign needs at least one node type (%#) and one roster unit (%#) - the campaign does not open", _listNodeRule.size(), _listRosterStart.size() );
            bValid = false;
        }
        for ( const RunNodeRule& rule : _listNodeRule )
        {
            if ( VectorUtil::containsBy<&SRPGMissionLayout::_type>( _listMission, rule._type ) == false )
            {
                SW_LOG_ERROR_ID( "SRPG.NodeTypeNoMission", "SRPG game mode: node type '%#' has no mission battle - the campaign does not open", rule._type.c_str() );
                bValid = false;
            }
        }
        for ( const SRPGMissionLayout& layout : _listMission )
        {
            const bool bFits = layout._listEnemyPlacement.empty() == false && _listRosterStart.size() <= layout._listDeployCell.size();
            if ( bFits == false )
            {
                SW_LOG_ERROR_ID( "SRPG.MissionLayoutInvalid", "SRPG game mode: mission '%#' needs an enemy and a deploy cell for every roster unit (enemies %#, deploy cells %#, roster %#) - the campaign does not open",
                                 layout._type.c_str(), layout._listEnemyPlacement.size(), layout._listDeployCell.size(), _listRosterStart.size() );
                bValid = false;
            }
        }
        return bValid;
    }

    const SRPGMissionLayout* SRPGGameModeComponent::findMissionLayout( const SRPGCampaign& campaign ) const
    {
        const hashed_string type  = campaign.getMissionType();
        const int32         count = VectorUtil::countBy<&SRPGMissionLayout::_type>( _listMission, type );
        if ( count <= 0 )
            return nullptr;
        int32 pick = static_cast<int32>( campaign.getMissionSeed() % static_cast<uint32>( count ) ); // 같은 판의 같은 노드는 같은 전장이다
        for ( const SRPGMissionLayout& layout : _listMission )
        {
            if ( layout._type == type && pick-- == 0 )
                return &layout;
        }
        return nullptr;
    }

    optional<int32> SRPGGameModeComponent::findMission() const
    {
        const RunNode* const pNode = _field.has_value() ? _campaign.getRunMap().findNode( _campaign.getRunMap().getCurrent() ) : nullptr;
        return pNode != nullptr ? optional<int32>( pNode->_floor + 1 ) : nullopt;
    }

    optional<SRPGBattlefield> SRPGGameModeComponent::makeField( const SRPGMissionLayout& layout ) const
    {
        const SRPGTerrainDef* const pDefaultTerrain = _pCatalog->findTerrain( layout._defaultTerrain.key() );
        if ( pDefaultTerrain == nullptr )
        {
            SW_LOG_ERROR_ID( "SRPG.UnknownDefaultTerrain", "SRPG game mode: mission '%#' names an unknown default terrain '%#'; the battle does not open", layout._type.c_str(), layout._defaultTerrain.c_str() );
            return nullopt;
        }
        optional<SRPGBattlefield> field;
        field.emplace( *_pCatalog, layout._width, layout._height, *pDefaultTerrain, _campaign.getMissionSeed() ); // 규칙은 카탈로그의 `<Rules>` 다
        // 지형은 유닛보다 먼저 칠한다(놓을 칸의 이동 비용이 지형으로 정해진다). 칠한 칸 수가 사각형과 다르면 격자 밖이거나 모르는 지형이다.
        for ( const SRPGTerrainPatch& patch : layout._listTerrainPatch )
        {
            const int32 painted = field->fillTerrain( patch._from, patch._to, patch._terrainID.key() );
            if ( painted != SRPGGameModeComponentInternal::countRectCells( patch._from, patch._to ) )
            {
                SW_LOG_ERROR_ID( "SRPG.TerrainPatchInvalid", "SRPG game mode: terrain patch '%#' (%#, %#)-(%#, %#) painted only %# cells - unknown terrain id or outside the field; the battle does not open",
                                 patch._terrainID.c_str(), patch._from._x, patch._from._y, patch._to._x, patch._to._y, painted );
                return nullopt;
            }
            SW_LOG_INFO_ID( "SRPG.TerrainPainted", "[SRPG] terrain '%#' painted on %# cells", patch._terrainID.c_str(), painted );
        }
        // 아군(명단)이 먼저 선다 — 유닛 번호가 아군부터 이어진다. 명단은 줄어들 수만 있어 서지 못한 유닛이 있으면 칸이 막힌 것이다.
        const int32  expectedCount = MathUtil::min( VectorUtil::countBy<&SRPGRosterEntry::_bLost>( _campaign.getRoster(), SW_FALSE ), static_cast<int32>( layout._listDeployCell.size() ) );
        vector<int2> listDeployCell;
        for ( const SRPGDeployCell& deploy : layout._listDeployCell )
        {
            listDeployCell.push_back( deploy._cell );
        }
        const int32 placedCount = _campaign.deployRoster( *field, listDeployCell );
        if ( placedCount != expectedCount )
        {
            SW_LOG_ERROR_ID( "SRPG.RosterNotDeployed", "SRPG game mode: mission '%#' deployed %# of %# roster units - a deploy cell is outside the field, taken or impassable; the battle does not open", layout._type.c_str(),
                             placedCount, expectedCount );
            return nullopt;
        }
        for ( const SRPGUnitPlacement& placement : layout._listEnemyPlacement )
        {
            const expected<int32> unitIndex = field->addUnit( placement._unitID.key(), _pilot.key(), kEnemyTeam, placement._cell );
            if ( unitIndex.has_value() )
            {
                field->setCommander( *unitIndex, placement._bCommander == SW_TRUE );
                continue;
            }
            SW_LOG_ERROR_ID( "SRPG.UnitNotPlaced", "SRPG game mode: unit '%#' with pilot '%#' cannot stand at (%#, %#) - unknown id, outside the field, taken or impassable; the battle does not open", placement._unitID.c_str(),
                             _pilot.c_str(), placement._cell._x, placement._cell._y );
            return nullopt;
        }
        return field;
    }

    bool SRPGGameModeComponent::claimFieldLand()
    {
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->getLand().isInitialized() == false )
            return true; // 공유 땅이 없으면 단독으로 돈다
        if ( requireField().claimLand( pState->getLand(), int2{ 0, 0 } ) )
            return true;
        SW_LOG_ERROR_ID( "SRPG.LandTaken", "SRPG game mode: the %#x%# battlefield is outside the shared land or used by another kit - the battle does not open", requireField().getWidth(), requireField().getHeight() );
        return false;
    }

    bool SRPGGameModeComponent::openMission( int32 nodeIndex )
    {
        if ( _campaign.startMission( nodeIndex ) == false )
        {
            SW_LOG_ERROR_ID( "SRPG.MissionNotStarted", "SRPG game mode: the campaign cannot go to node %# - the battle does not open", nodeIndex );
            return false;
        }
        const SRPGMissionLayout* const pLayout = findMissionLayout( _campaign );
        if ( pLayout == nullptr )
        {
            SW_LOG_ERROR_ID( "SRPG.MissionLayoutMissing", "SRPG game mode: node type '%#' has no mission battle - the battle does not open", _campaign.getMissionType().c_str() );
            return false;
        }
        optional<SRPGBattlefield> next = makeField( *pLayout );
        if ( next.has_value() == false )
            return false;
        const bool bFirstMission = _field.has_value() == false;
        if ( bFirstMission )
        {
            _field = std::move( next );
        }
        else
        {
            // 대입은 꺼내기 표를 옮기지 않아(`serializeGameState`) 이 디렉터의 이벤트 표와 받은 표지가 이어진다. 빌린 땅은 앞 전장의 몫이라 먼저 놓는다.
            _field->releaseLand();
            *_field = std::move( *next );
        }
        _selectedUnit = constant::InvalidIndex::kInt32;
        _field->startBattle();
        if ( bFirstMission && _field->makeEventPoller().claim( _eventToken ) == false )
            return false; // 이 디렉터의 표뿐이라 일어날 수 없다 — 둘째 소비자가 생기면 게이트가 어서션을 남긴다
        return claimFieldLand();
    }

    bool SRPGGameModeComponent::startGame()
    {
        _field.reset(); // 다시 여는 판이 앞 판의 전장을 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        if ( followBoundCatalog( _pCatalog ) == false || validateCampaignData() == false )
            return false;
        RunMapRules mapRules;
        mapRules._listRule    = _listNodeRule;
        mapRules._floorCount  = _floorCount;
        mapRules._columnCount = SRPGGameModeComponentInternal::kMapColumnCount;
        mapRules._pathCount   = SRPGGameModeComponentInternal::kMapPathCount;
        if ( _campaign.initialize( mapRules, getSeed() ) == false )
            return false; // 까닭은 지도가 남겼다
        for ( const SRPGRosterStart& start : _listRosterStart )
        {
            const expected<int32> entry = _campaign.addRosterEntry( *_pCatalog, start._unitID.key(), _pilot.key(), 1, start._bCommander == SW_TRUE );
            if ( entry.has_value() == false )
            {
                SW_LOG_ERROR_ID( "SRPG.RosterUnitUnknown", "SRPG game mode: roster unit '%#' or pilot '%#' is not in the catalog - the campaign does not open", start._unitID.c_str(), _pilot.c_str() );
                return false;
            }
        }
        vector<int32> listChoice;
        _campaign.collectChoices( listChoice );
        if ( listChoice.size() != 1 ) // 한 줄 지도라 첫 층도 노드 하나다
        {
            SW_LOG_ERROR_ID( "SRPG.FirstMissionAmbiguous", "SRPG game mode: the first floor has %# nodes, the campaign map is one node per floor - the campaign does not open", listChoice.size() );
            return false;
        }
        // AI 걸음 간격을 둔 판만 배속이 있다. 간격이 0 이면 프레임마다 한 유닛이라 배율을 곱할 시간이 없다.
        if ( _aiStepInterval > Duration::zero() && _speed.initialize( _speedRange ) == false )
            return false; // 까닭은 배속이 남겼다
        _aiStepTimer.start( _aiStepInterval );
        _ai.setSettings( _aiSettings );
        _listEvent.clear();
        _growthLog.clear();
        return openMission( listChoice.front() );
    }

    void SRPGGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "SRPG.Started", "[SRPG] battle: %# against %# - the player phase waits for commands (confirm cell, end phase)", requireField().countAlive( kPlayerTeam ), requireField().countAlive( kEnemyTeam ) );
    }

    bool SRPGGameModeComponent::isAwaitingCommand() const
    {
        return isMatchInProgress() && isAITurn() == false;
    }

    bool SRPGGameModeComponent::isAITurn() const
    {
        return requireField().getPhaseTeam() != kPlayerTeam || isAutoBattleOn();
    }

    bool SRPGGameModeComponent::toggleAutoBattle()
    {
        if ( isMatchInProgress() == false )
            return false;
        _bAutoBattle  = _bAutoBattle == SW_TRUE ? SW_FALSE : SW_TRUE;
        _selectedUnit = constant::InvalidIndex::kInt32; // 고르던 유닛은 놓는다. 자동이면 AI 가 고른다
        _aiStepTimer.start( _aiStepInterval );          // 켠 뒤 첫 AI 걸음은 한 간격 뒤다(켜자마자 움직이지 않는다)
        SW_LOG_INFO_ID( "SRPG.AutoBattle", "[SRPG] 자동 전투 %#", _bAutoBattle == SW_TRUE ? "켬" : "끔" );
        return true;
    }

    bool SRPGGameModeComponent::skipAIPhase()
    {
        if ( isMatchInProgress() == false || isAITurn() == false )
            return false;
        // 유닛마다 행동은 한 번에 추가 행동 상한까지라, 그만큼 돌리고 페이즈를 넘기는 걸음 하나를 더하면 반드시 넘어간다.
        const int32           team    = requireField().getPhaseTeam();
        const optional<int32> mission = findMission();
        const int32           limit   = static_cast<int32>( requireField().getUnits().size() ) * ( 1 + requireField().getSettings()._extraActionLimit ) + 1;
        for ( int32 step = 0; step < limit; ++step )
        {
            // 판이 끝났거나 다음 작전이 열렸거나 페이즈가 넘어갔으면 멈춘다.
            const bool bSamePhase = isMatchInProgress() && findMission() == mission && requireField().getPhaseTeam() == team;
            if ( bSamePhase == false )
                break;
            runAIPhase();
            settle();
        }
        _aiStepTimer.start( _aiStepInterval ); // 건너뛴 뒤의 AI 걸음은 한 간격 뒤다
        return true;
    }

    optional<int32> SRPGGameModeComponent::findSelectedMoraleTier() const
    {
        const SRPGBattlefield::Unit* const pUnit = _field.has_value() ? _field->findUnit( _selectedUnit ) : nullptr;
        return pUnit != nullptr ? optional<int32>( _field->getSettings().countMoraleTier( pUnit->_morale ) ) : nullopt;
    }

    bool SRPGGameModeComponent::submitTimeInput( GameSpeedCommand command )
    {
        return _speed.submitCommand( isMatchInProgress() && _aiStepInterval > Duration::zero(), command );
    }

    bool SRPGGameModeComponent::attackTarget( int32 targetIndex )
    {
        const SRPGBattlefield::Unit* pUnit   = requireField().findUnit( _selectedUnit );
        const SRPGBattlefield::Unit* pTarget = requireField().findUnit( targetIndex );
        for ( int32 weaponIndex = 0; pUnit != nullptr && pTarget != nullptr && weaponIndex < static_cast<int32>( pUnit->_listWeapon.size() ); ++weaponIndex )
        {
            // 무기를 쓸 수 있는지(EN · 탄 · 사거리)는 executeAttack · executeMapAttack 의 예보 한 곳이 가른다. 거절은 상태를 바꾸지 않아 다음 무기로 넘어간다.
            // 단일 대상 무기가 닿지 않을 때 MAP 병기(범위 · 맞을 적이 있어야 쏜다)가 이어 받는다.
            SRPGCombatResult       result;
            const SRPGWeaponDef*   pWeapon   = requireField().findWeapon( *pUnit, weaponIndex );
            const bool             bMap      = pWeapon != nullptr && pWeapon->isMap();
            const bool             bFriendly = bMap && isMapFriendlyFire( getOwner().getManager(), requireField().getSettings() );
            const SRPGWeaponStatus status    = bMap ? requireField().executeMapAttack( _selectedUnit, weaponIndex, pTarget->_cell, bFriendly, result )
                                                    : requireField().executeAttack( _selectedUnit, weaponIndex, targetIndex, result );
            if ( status != SRPGWeaponStatus::Ok )
                continue;
            requireField().endUnitAction( _selectedUnit );
            // 격파로 추가 행동을 얻은 유닛은 고른 채 둔다. 그 밖에는 행동이 끝나 놓는다.
            if ( requireField().canAct( _selectedUnit ) == false )
                _selectedUnit = constant::InvalidIndex::kInt32;
            return true;
        }
        return false;
    }

    bool SRPGGameModeComponent::isMapFriendlyFire( const GameObjectManager* pManager, const SRPGRules& rules )
    {
        static const hashed_string s_friendlyFireRule( "friendly_fire" );
        const optional<int32>      declared = ContentRulesComponent::readRule( pManager, s_friendlyFireRule );
        return declared.has_value() ? *declared != 0 : rules._bMapFriendlyFire;
    }

    bool SRPGGameModeComponent::confirmCell( int2 cell )
    {
        if ( isAwaitingCommand() == false || requireField().isInside( cell ) == false )
            return false;
        const optional<int32> cellUnit = requireField().findUnitAt( cell );
        if ( _selectedUnit < 0 )
        {
            const SRPGBattlefield::Unit* pUnit       = cellUnit.has_value() ? requireField().findUnit( *cellUnit ) : nullptr;
            const bool                   bSelectable = pUnit != nullptr && pUnit->_team == kPlayerTeam && requireField().canAct( *cellUnit );
            if ( bSelectable )
                _selectedUnit = *cellUnit;
            return bSelectable;
        }
        const SRPGBattlefield::Unit* pSelected  = requireField().findUnit( _selectedUnit );
        const SRPGBattlefield::Unit* pTarget    = cellUnit.has_value() ? requireField().findUnit( *cellUnit ) : nullptr;
        bool                         bChanged   = false;
        const bool                   bBothUnits = pTarget != nullptr && pSelected != nullptr;
        if ( cellUnit == _selectedUnit )
        {
            // 제자리에서 다시 고르면 대기 — 행동을 끝낸다.
            requireField().endUnitAction( _selectedUnit );
            _selectedUnit = constant::InvalidIndex::kInt32;
            bChanged      = true;
        }
        else if ( bBothUnits && TeamAttitudeInfo::isHostileTeam( pSelected->_team, pTarget->_team ) )
        {
            bChanged = attackTarget( *cellUnit );
            if ( bChanged == false )
                SW_LOG_INFO_ID( "SRPG.CannotAttack", "[SRPG] no weapon reaches (%#, %#) from (%#, %#)", cell._x, cell._y, pSelected->_cell._x, pSelected->_cell._y );
        }
        else if ( cellUnit.has_value() == false )
        {
            bChanged = requireField().moveUnit( _selectedUnit, cell );
            if ( bChanged == false )
                SW_LOG_INFO_ID( "SRPG.CannotMove", "[SRPG] the unit cannot move to (%#, %#)", cell._x, cell._y );
        }
        settle();
        return bChanged;
    }

    bool SRPGGameModeComponent::endPlayerPhase()
    {
        if ( isAwaitingCommand() == false )
            return false;
        _selectedUnit = constant::InvalidIndex::kInt32;
        requireField().endPhase();
        settle();
        return true;
    }

    bool SRPGGameModeComponent::upgradeSelected()
    {
        if ( isAwaitingCommand() == false || _selectedUnit < 0 )
            return false;
        vector<hashed_string> listChoice;
        requireField().collectDevelopChoices( _selectedUnit, listChoice );
        if ( listChoice.empty() || requireField().upgradeUnit( _selectedUnit, listChoice.front() ) == false )
        {
            SW_LOG_INFO_ID( "SRPG.CannotDevelop", "[SRPG] unit %# has no develop branch it can take (unit level too low or none defined)", _selectedUnit );
            return false;
        }
        settle();
        return true;
    }

    bool SRPGGameModeComponent::shoveCell( int2 cell )
    {
        if ( isAwaitingCommand() == false || _selectedUnit < 0 )
            return false;
        const optional<int32> target = requireField().findUnitAt( cell );
        if ( target.has_value() == false || requireField().shoveUnit( _selectedUnit, *target ) == false )
        {
            SW_LOG_INFO_ID( "SRPG.CannotShove", "[SRPG] unit %# cannot shove (%#, %#)", _selectedUnit, cell._x, cell._y );
            return false;
        }
        settle();
        return true;
    }

    bool SRPGGameModeComponent::drawUnit()
    {
        if ( isAwaitingCommand() == false )
            return false;
        const expected<hashed_string> drawn = _campaign.drawUnit( *_pCatalog, _pilot.key() );
        if ( drawn.has_value() == false )
        {
            SW_LOG_INFO_ID( "SRPG.CannotDraw", "[SRPG] 뽑기를 할 수 없다(자금 %#): %#", _campaign.getFunds(), drawn.error() );
            return false;
        }
        SW_LOG_INFO_ID( "SRPG.Drawn", "[SRPG] 뽑기에서 '%#' 이(가) 나와 명단에 들었다(남은 자금 %#)", drawn->c_str(), _campaign.getFunds() );
        return true;
    }

    void SRPGGameModeComponent::runAIPhase()
    {
        // 걸음마다 한 유닛만 움직인다. 페이즈를 한 걸음에 다 돌리면 유닛 수만큼의 계획(설 칸 × 무기 × 표적)이 한 프레임에 몰린다.
        // 누가 행동했는지는 전장 상태라 세이브 · 다시 읽기 뒤에도 이어진다.
        SRPGBattlefield& field = requireField();
        const int32      team  = field.getPhaseTeam();
        if ( _ai.runNext( field, team ) )
            return;
        // 행동할 유닛이 없다(다 움직였거나 이동 0 · 칠 적 없는 유닛만 남았다) — 페이즈를 넘긴다.
        if ( field.getPhaseTeam() == team )
            field.endPhase();
    }

    void SRPGGameModeComponent::settle()
    {
        _listEvent.clear();
        requireField().makeEventPoller().takeAll( _eventToken, _listEvent );
        fixed_string<constant::buffer::kMax64> cause; // 레벨 오름의 출처 — 같은 이벤트 묶음에서 그 앞의 명중 · 격파다(전장은 경험치를 그 자리에서 준다)
        for ( const SRPGEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._type] );
            if ( event._type == SRPGEvent::Type::Destroyed )
                SW_LOG_INFO_ID( "SRPG.Destroyed", "[SRPG] unit %# destroyed by %#", event._unit.value(), event._other.has_value() ? to_string( *event._other ).c_str() : "nothing" );
            else if ( event._type == SRPGEvent::Type::PhaseStarted )
                SW_LOG_INFO_ID( "SRPG.Phase", "[SRPG] turn %# - %# phase", requireField().getTurn(), event._team );
            else if ( event._type == SRPGEvent::Type::Developed )
                SW_LOG_INFO_ID( "SRPG.Developed", "[SRPG] unit %# developed", event._unit.value() );
            else if ( event._type == SRPGEvent::Type::Shoved )
                SW_LOG_INFO_ID( "SRPG.Shoved", "[SRPG] unit %# shoved unit %#", event._unit.value(), event._other.value() );
            else if ( event._type == SRPGEvent::Type::Fell )
                SW_LOG_INFO_ID( "SRPG.Fell", "[SRPG] unit %# fell and took %# damage", event._unit.value(), event._value );
            else if ( event._type == SRPGEvent::Type::Burned )
                SW_LOG_INFO_ID( "SRPG.Burned", "[SRPG] unit %# burned for %# damage", event._unit.value(), event._value );
            else if ( event._type == SRPGEvent::Type::ExtraAction )
                SW_LOG_INFO_ID( "SRPG.ExtraAction", "[SRPG] 유닛 %# 이(가) 격파로 추가 행동을 얻었다(이번 차례 %# 번째)", event._unit.value(), event._value );
            else if ( event._type == SRPGEvent::Type::MoraleTier )
                SW_LOG_INFO_ID( "SRPG.MoraleTier", "[SRPG] 유닛 %# 의 사기 단계가 %# 이(가) 되었다", event._unit.value(), event._value );
            else if ( event._type == SRPGEvent::Type::Supported )
                SW_LOG_INFO_ID( "SRPG.Supported", "[SRPG] 지원 유닛 %# 이(가) 유닛 %# 을(를) 고쳤다(HP %#)", event._unit.value(), event._other.value(), event._value );
            if ( event._type == SRPGEvent::Type::Hit )
                formatstring( cause, "hit unit %#", event._other.value() );
            else if ( event._type == SRPGEvent::Type::Destroyed )
                formatstring( cause, "destroyed unit %#", event._unit.value() );
            const bool bLevelUp = event._type == SRPGEvent::Type::PilotLevelUp || event._type == SRPGEvent::Type::UnitLevelUp;
            if ( bLevelUp )
            {
                fixed_string<constant::buffer::kMax32> subject;
                formatstring( subject, "unit %#", event._unit.value() );
                _growthLog.record( GrowthEventType::LevelUp, subject.view(), event._type == SRPGEvent::Type::PilotLevelUp ? "pilot" : "unit", event._value, cause.view() );
            }
        }
        if ( isMatchEnded() )
            return;
        // 승패는 이 작전 전장의 작전 규칙이 정한다(기본 규칙은 적 전멸 승리 · 아군 전멸 패배). 패배를 먼저 본다.
        const SRPGMissionRule& rule   = findMissionLayout( _campaign )->_missionRule; // 작전을 열 때 전장 데이터가 있음을 보았다
        MatchResult            result = SRPGMissionRule::evaluate( requireField(), rule );
        // 승부가 난 전장은 페이즈 · 턴이 넘어가지 않아 규칙의 답이 더 변하지 않는다(턴 버티기 · 지점 도달이 영영 안 끝난다).
        // 패배는 위에서 이미 가려졌으니 여기서 남은 팀은 아군뿐이고, 규칙이 답을 못 낸 판은 적을 모두 이긴 것으로 끝낸다.
        if ( result == MatchResult::Ongoing && requireField().isBattleDecided() )
            result = MatchResult::Win;
        if ( result == MatchResult::Ongoing )
            return;
        // 작전 하나가 끝났다 — 명단(레벨 · 개발 · 잃음)을 캠페인으로 돌려 판이 이어지는지 본다.
        const int32 missionNumber = *findMission();
        const int32 endTurn       = requireField().getTurn();
        const int32 fundsBefore   = _campaign.getFunds();
        const int32 rosterBefore  = static_cast<int32>( _campaign.getRoster().size() );
        _campaign.finishMission( requireField(), result, rule ); // 이긴 작전은 도전 조건 보상과 노획을 함께 받는다
        const int32 earned   = _campaign.getFunds() - fundsBefore;
        const int32 captured = static_cast<int32>( _campaign.getRoster().size() ) - rosterBefore;
        if ( earned > 0 || captured > 0 )
            SW_LOG_INFO_ID( "SRPG.MissionRewards", "[SRPG] 작전 %# 보상: 자금 %#(도전 조건), 노획 %# 기", missionNumber, earned, captured );
        if ( _campaign.getResult() == MatchResult::Ongoing )
        {
            SW_LOG_INFO_ID( "SRPG.MissionWon", "[SRPG] mission %# won on turn %#", missionNumber, endTurn );
            vector<int32> listChoice;
            _campaign.collectChoices( listChoice );
            if ( listChoice.size() == 1 && openMission( listChoice.front() ) )
                return;
            SW_LOG_ERROR_ID( "SRPG.NextMissionNotOpen", "SRPG game mode: the mission after %# does not open - the campaign ends in defeat", missionNumber );
            finishMatch( MatchResult::Lose );
            return;
        }
        requireField().releaseLand(); // 판이 끝나면 빌린 땅을 돌려준다
        finishMatch( _campaign.getResult() );
        if ( _campaign.getResult() == MatchResult::Win )
            SW_LOG_INFO_ID( "SRPG.Victory", "[SRPG] victory on turn %#", endTurn );
        else
            SW_LOG_INFO_ID( "SRPG.Defeat", "[SRPG] defeat on turn %#", endTurn );
    }

    void SRPGGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        // 아군 페이즈는 명령(`confirmCell` · `endPlayerPhase`)이 진행한다. 디렉터는 적 · 제3세력 페이즈와 자동 전투의 아군 페이즈만 스스로 돈다.
        if ( isAITurn() == false || _speed.isPaused() )
            return;
        // AI 는 걸음마다 한 유닛씩 돈다(`runAIPhase`). 걸음 간격이 있으면 배속을 곱한 시간으로 세고, 없으면(0) 프레임마다 한 유닛이다.
        const bool bHasStepInterval = _aiStepInterval > Duration::zero();
        if ( bHasStepInterval && _aiStepTimer.updateRepeat( frameTime * _speed.getTimeScale(), _aiStepInterval, true ) == false )
            return;
        runAIPhase();
        settle();
    }

    void SRPGGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( SRPGGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_field`)만 쓰고 읽는다. 열리지 않은 판은 전장도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _field ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( _campaign ); // 캠페인이 먼저다 — 읽을 때 지금 작전의 전장 데이터(크기 · 지형)를 이것이 정한다
            io.value( *_field );
        }
        else
        {
            SRPGCampaign restoredCampaign;
            io.value( restoredCampaign );
            if ( io.isOk() == false )
                return;
            const SRPGMissionLayout* const pLayout         = findMissionLayout( restoredCampaign );
            const SRPGTerrainDef* const    pDefaultTerrain = pLayout != nullptr ? _pCatalog->findTerrain( pLayout->_defaultTerrain.key() ) : nullptr;
            if ( pDefaultTerrain == nullptr )
            {
                io.fail();
                return;
            }
            // 같은 카탈로그 · 같은 크기로 새로 지은 전장에 읽고 끝까지 맞을 때만 갈아 끼운다(`StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다).
            // 꺼내기 표는 대입이 옮기지 않아 이 디렉터의 표가 그대로다. 고른 유닛 · 결과는 상태 칸이다(`GameModeComponent::serializeState`).
            optional<SRPGBattlefield> restored;
            restored.emplace( *_pCatalog, pLayout->_width, pLayout->_height, *pDefaultTerrain, restoredCampaign.getMissionSeed() );
            io.value( *restored );
            if ( io.isOk() == false )
                return;
            _field->releaseLand(); // 대입은 땅 바인딩을 비우므로 놓고 다시 빌린다(같은 주인의 칸이라 다시 빌릴 수 있다)
            _campaign = std::move( restoredCampaign );
            *_field   = std::move( *restored );
            if ( io.validate( claimFieldLand() ) == false )
                return;
        }
        io.end();
    }
} // namespace sw
