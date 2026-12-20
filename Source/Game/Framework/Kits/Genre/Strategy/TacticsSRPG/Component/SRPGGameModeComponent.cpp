#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"

#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCombatResult.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{
    namespace
    {
        struct SRPGGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "KDTS" };
        };
    } // namespace

    SRPGGameModeComponent::SRPGGameModeComponent()
        : _pCatalog{}
        , _field{}
        , _ai{}
        , _eventLease{}
        , _listEvent{}
        , _growthLog{}
    {
    }

    SRPGGameModeComponent::~SRPGGameModeComponent() = default;

    optional<SRPGBattlefield> SRPGGameModeComponent::makeField() const
    {
        if ( _listPlayerPlacement.empty() || _listEnemyPlacement.empty() )
        {
            SW_LOG_ERROR_ID( "SRPG.TeamEmpty", "SRPG game mode: both teams need at least one unit (player %#, enemy %#) - the battle does not open", _listPlayerPlacement.size(),
                             _listEnemyPlacement.size() );
            return nullopt;
        }
        optional<SRPGBattlefield> field;
        field.emplace( *_pCatalog, _width, _height, _defaultTerrain.key(), _seed ); // 규칙은 카탈로그의 `<Rules>` 다
        for ( const int32 team : { kSRPGPlayerTeam, kSRPGEnemyTeam } )
        {
            for ( const SRPGUnitPlacement& placement : team == kSRPGPlayerTeam ? _listPlayerPlacement : _listEnemyPlacement )
            {
                if ( field->addUnit( placement._unitID.key(), _pilot.key(), team, placement._cell ).has_value() )
                    continue;
                SW_LOG_ERROR_ID( "SRPG.UnitNotPlaced", "SRPG game mode: unit '%#' with pilot '%#' cannot stand at (%#, %#) - unknown id, outside the field, taken or impassable; the battle does not open",
                                 placement._unitID.c_str(), _pilot.c_str(), placement._cell._x, placement._cell._y );
                return nullopt;
            }
        }
        return field;
    }

    bool SRPGGameModeComponent::claimSharedLand( SRPGBattlefield& field ) const
    {
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->getLand().isInitialized() == false )
            return true; // 땅이 없는 씬이라 전장이 단독으로 돈다
        if ( field.claimLand( pState->getLand(), _landOrigin ) )
            return true;
        SW_LOG_ERROR_ID( "SRPG.LandTaken", "SRPG game mode: the field cannot take shared land at (%#, %#) - outside the land or held by another kit; the battle does not open", _landOrigin._x, _landOrigin._y );
        return false;
    }

    bool SRPGGameModeComponent::startGame()
    {
        _field.reset(); // 다시 여는 판이 앞 판의 전장을 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        _field = makeField();
        if ( _field.has_value() == false )
            return false;
        if ( claimSharedLand( *_field ) == false )
        {
            _field.reset();
            return false;
        }
        _ai.setSettings( _aiSettings );
        _field->startBattle();
        if ( _field->claimEvents( _eventLease ) == false )
            return false; // 이 디렉터의 표뿐이라 일어날 수 없다 — 둘째 소비자가 생기면 게이트가 어서션을 남긴다
        _listEvent.clear();
        _growthLog.clear();
        return true;
    }

    void SRPGGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "SRPG.Started", "[SRPG] battle: %# against %# - the player phase waits for commands (confirm cell, end phase)", requireField().countAlive( kSRPGPlayerTeam ), requireField().countAlive( kSRPGEnemyTeam ) );
    }

    bool SRPGGameModeComponent::isAwaitingCommand() const
    {
        return isMatchInProgress() && requireField().getPhaseTeam() == kSRPGPlayerTeam;
    }

    bool SRPGGameModeComponent::attackTarget( int32 targetIndex )
    {
        const SRPGUnit* pUnit = requireField().findUnit( _selectedUnit );
        for ( int32 weaponIndex = 0; pUnit != nullptr && weaponIndex < static_cast<int32>( pUnit->_listWeapon.size() ); ++weaponIndex )
        {
            // 무기를 쓸 수 있는지(EN · 탄 · 사거리 · MAP 병기 제외)는 executeAttack 의 예보 한 곳이 가른다. 거절은 상태를 바꾸지 않아 다음 무기로 넘어간다.
            SRPGCombatResult result;
            if ( requireField().executeAttack( _selectedUnit, weaponIndex, targetIndex, result ) != SRPGWeaponStatus::Ok )
                continue;
            requireField().endUnitAction( _selectedUnit );
            _selectedUnit = constant::invalid_index::kInt32;
            return true;
        }
        return false;
    }

    bool SRPGGameModeComponent::confirmCell( int2 cell )
    {
        if ( isAwaitingCommand() == false || requireField().isInside( cell ) == false )
            return false;
        const optional<int32> cellUnit = requireField().findUnitAt( cell );
        if ( _selectedUnit < 0 )
        {
            const SRPGUnit* pUnit       = cellUnit.has_value() ? requireField().findUnit( *cellUnit ) : nullptr;
            const bool      bSelectable = pUnit != nullptr && pUnit->_team == kSRPGPlayerTeam && requireField().canAct( *cellUnit );
            if ( bSelectable )
                _selectedUnit = *cellUnit;
            return bSelectable;
        }
        const SRPGUnit* pSelected  = requireField().findUnit( _selectedUnit );
        const SRPGUnit* pTarget    = cellUnit.has_value() ? requireField().findUnit( *cellUnit ) : nullptr;
        bool            bChanged   = false;
        const bool      bBothUnits = pTarget != nullptr && pSelected != nullptr;
        if ( cellUnit == _selectedUnit )
        {
            // 제자리에서 다시 고르면 대기 — 행동을 끝낸다.
            requireField().endUnitAction( _selectedUnit );
            _selectedUnit = constant::invalid_index::kInt32;
            bChanged      = true;
        }
        else if ( bBothUnits && isHostileTeam( pSelected->_team, pTarget->_team ) )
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
        _selectedUnit = constant::invalid_index::kInt32;
        requireField().endPhase();
        settle();
        return true;
    }

    void SRPGGameModeComponent::runAIPhase()
    {
        const int32 team = requireField().getPhaseTeam();
        (void)_ai.runPhase( requireField(), team );
        // 움직일 수 없는 유닛만 남았으면(이동 0 · 칠 적 없음) AI 가 멈춘다 — 페이즈를 넘긴다.
        if ( requireField().getPhaseTeam() == team )
            requireField().endPhase();
    }

    void SRPGGameModeComponent::settle()
    {
        _listEvent.clear();
        requireField().pollEvents( _eventLease, _listEvent );
        fixed_string<constant::buffer::kMax64> cause; // 레벨 오름의 출처 — 같은 이벤트 묶음에서 그 앞의 명중 · 격파다(전장은 경험치를 그 자리에서 준다)
        for ( const SRPGEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._kind] );
            if ( event._kind == SRPGEvent::Kind::Destroyed )
                SW_LOG_INFO_ID( "SRPG.Destroyed", "[SRPG] unit %# destroyed by %#", event._unit.value(), event._other.has_value() ? to_string( *event._other ).c_str() : "nothing" );
            else if ( event._kind == SRPGEvent::Kind::PhaseStarted )
                SW_LOG_INFO_ID( "SRPG.Phase", "[SRPG] turn %# - %# phase", requireField().getTurn(), event._team );
            if ( event._kind == SRPGEvent::Kind::Hit )
                cause.assignFormat( "hit unit %#", event._other.value() );
            else if ( event._kind == SRPGEvent::Kind::Destroyed )
                cause.assignFormat( "destroyed unit %#", event._unit.value() );
            const bool bLevelUp = event._kind == SRPGEvent::Kind::PilotLevelUp || event._kind == SRPGEvent::Kind::UnitLevelUp;
            if ( bLevelUp )
            {
                fixed_string<constant::buffer::kMax32> subject;
                subject.assignFormat( "unit %#", event._unit.value() );
                _growthLog.record( GrowthEventKind::LevelUp, subject.view(), event._kind == SRPGEvent::Kind::PilotLevelUp ? "pilot" : "unit", event._value, cause.view() );
            }
        }
        if ( isMatchEnded() )
            return;
        if ( requireField().countAlive( kSRPGEnemyTeam ) == 0 )
        {
            finishMatch( MatchResult::Win );
            SW_LOG_INFO_ID( "SRPG.Victory", "[SRPG] victory on turn %#", requireField().getTurn() );
            return;
        }
        if ( requireField().countAlive( kSRPGPlayerTeam ) == 0 )
        {
            finishMatch( MatchResult::Lose );
            SW_LOG_INFO_ID( "SRPG.Defeat", "[SRPG] defeat on turn %#", requireField().getTurn() );
        }
    }

    void SRPGGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        (void)frameTime; // 적 페이즈는 한 걸음에 끝난다
        // 아군 페이즈는 명령(`confirmCell` · `endPlayerPhase`)이 진행한다. 디렉터는 적 · 제3세력 페이즈만 스스로 돈다.
        if ( requireField().getPhaseTeam() == kSRPGPlayerTeam )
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
        if ( io.check( _field.has_value() ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( *_field );
        }
        else
        {
            // 같은 카탈로그 · 같은 크기로 새로 지은 전장에 읽고 끝까지 맞을 때만 갈아 끼운다(`StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다).
            // 꺼내기 표는 대입이 옮기지 않아 이 디렉터의 표가 그대로다. 고른 유닛 · 결과는 상태 칸이다(`GameModeComponent::serializeState`).
            optional<SRPGBattlefield> restored;
            restored.emplace( *_pCatalog, _width, _height, _defaultTerrain.key(), _seed );
            io.value( *restored );
            if ( io.isOk() == false || io.check( claimSharedLand( *restored ) ) == false )
                return; // 새로 지은 전장은 땅 바인딩이 없어 다시 얹는다(같은 주인이라 내 셀은 그대로 받는다)
            *_field = std::move( *restored );
        }
        io.end();
    }
} // namespace sw
