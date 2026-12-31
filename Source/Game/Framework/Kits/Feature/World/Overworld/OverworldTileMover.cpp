#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Overworld/OverworldTileMover.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Feature/World/Overworld/TileMap.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw
{
    namespace
    {
        /**
         * @brief 이동 설정이 정하는 조우 규칙입니다(기반 `StepEncounterCounter::Rule`). 오버월드는 난수 없는 주기 판정, 유예 0 입니다.
         * @details 확률 + 유예 판정(클래식 JRPG · 몬스터 수집)은 장르 키트가 지역 표와 자기 난수로 같은 `StepEncounterCounter` 를 돌린다.
         */
        StepEncounterCounter::Rule makeEncounterRule( const OverworldTileMoverRules& settings )
        {
            StepEncounterCounter::Rule rule;
            rule._mode       = StepEncounterMode::Period;
            rule._rate       = settings._encounterRate;
            rule._graceSteps = 0;
            return rule;
        }
    } // namespace

    OverworldTileMover::OverworldTileMover()
        : _pTileMap{ nullptr }
        , _settings{}
        , _bMoved{ SW_FALSE }
        , _bWarpPending{ SW_FALSE }
        , _bEncounterPending{ SW_FALSE }
        , _bInteractPending{ SW_FALSE }
        , _bInputEnabled{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    void OverworldTileMover::setPosition( int32 x, int32 y )
    {
        _tile._x = x;
        _tile._y = y;
    }

    void OverworldTileMover::update( GameSeconds frameTime, const ControlIntent& intent, optional<int32> interactButton )
    {
        // 걸음과 상호작용이 끝났는지는 로코모션 한 곳에서만 판정한다. 여기에 쿨다운을 따로 두거나
        // 걸음을 시작하자마자 `notifyStepFinished()` 로 끝내면 `Walk` 상태가 관측되지 않는다.
        _loco.update( frameTime );

        if ( _bInputEnabled == SW_FALSE )
            return;
        if ( _loco.canAcceptMoveInput() == false )
            return;

        if ( intent.wasTriggered( interactButton ) )
        {
            _loco.beginInteract();
            _bInteractPending = SW_TRUE;
            return;
        }

        int32         deltaX{ 0 };
        int32         deltaY{ 0 };
        const float2  moveVector = intent._move;
        const float32 deadZone   = _settings._moveDeadZone;
        if ( moveVector._y > deadZone )
            deltaY = -1;
        else if ( moveVector._y < -deadZone )
            deltaY = 1;
        else if ( moveVector._x < -deadZone )
            deltaX = -1;
        else if ( moveVector._x > deadZone )
            deltaX = 1;

        if ( deltaX == 0 && deltaY == 0 )
            return;

        // 걸음이 시작됐으면 그대로 둔다. `_loco.update` 가 `_settings._step` 뒤에 끝낸다.
        if ( tryStep( deltaX, deltaY ) == false )
            _loco.setFacingFromDelta( deltaX, deltaY );
    }

    bool OverworldTileMover::consumeMovedFlag()
    {
        const bool bV = _bMoved != SW_FALSE;
        _bMoved       = SW_FALSE;
        return bV;
    }

    bool OverworldTileMover::consumeWarpRequest( string& outMapPath, int32& outSpawnX, int32& outSpawnY )
    {
        if ( _bWarpPending == SW_FALSE )
            return false;
        outMapPath = _pendingWarpMap;
        outSpawnX  = _pendingWarpSpawn._x;
        outSpawnY  = _pendingWarpSpawn._y;
        _pendingWarpMap.clear();
        _bWarpPending = SW_FALSE;
        return true;
    }

    bool OverworldTileMover::consumeEncounterRequest()
    {
        const bool bV      = _bEncounterPending != SW_FALSE;
        _bEncounterPending = SW_FALSE;
        return bV;
    }

    bool OverworldTileMover::consumeInteractRequest()
    {
        const bool bV     = _bInteractPending != SW_FALSE;
        _bInteractPending = SW_FALSE;
        return bV;
    }

    void OverworldTileMover::getFacingTile( int32& outX, int32& outY ) const
    {
        outX = _tile._x + FacingDirectionInfo::getStepX( _loco.getFacing() );
        outY = _tile._y + FacingDirectionInfo::getStepY( _loco.getFacing() );
    }

    void OverworldTileMover::serializeState( StateIO& io )
    {
        // 워프 맵 이름, 이동 FSM, 타일 · 워프 도착 좌표, 조우 셈(범위는 그 칸의 Min · Max), 깃발 다섯(비트필드). 칸 사이 검사는 `validateRead`
        io.reflected( *this );
    }

    void OverworldTileMover::validateRead( ValidationContext& context ) const
    {
        if ( _bWarpPending == SW_FALSE || _pendingWarpMap.empty() == false )
            return;
        context.addError( "OverworldTileMover.WarpWithoutMap", "a warp is pending but its map is empty - the game would travel to an empty path" );
    }

    bool OverworldTileMover::tryStep( int32 deltaX, int32 deltaY )
    {
        const int32 nextX = _tile._x + deltaX;
        const int32 nextY = _tile._y + deltaY;
        if ( _pTileMap == nullptr || _pTileMap->isWalkable( nextX, nextY ) == false )
            return false;

        _loco.setFacingFromDelta( deltaX, deltaY );
        _loco.notifyStepStarted( _settings._step );
        _tile._x = nextX;
        _tile._y = nextY;
        _bMoved  = SW_TRUE;

        const TileWarp* pWarp = _pTileMap->findWarp( _tile._x, _tile._y );
        if ( pWarp != nullptr )
        {
            _pendingWarpMap      = pWarp->_targetMap.path();
            _pendingWarpSpawn._x = pWarp->_targetTileX;
            _pendingWarpSpawn._y = pWarp->_targetTileY;
            _bWarpPending        = SW_TRUE;
            SW_LOG_TRACE_ID( "OverworldTileMover.WarpTrigger", "Warp trigger → %# @ (%#,%#)", _pendingWarpMap, _pendingWarpSpawn._x, _pendingWarpSpawn._y );
        }
        else if ( _pTileMap->isEncounterTile( _tile._x, _tile._y ) )
        {
            _encounterSteps.advance();
            if ( _encounterSteps.roll( makeEncounterRule( _settings ), nullptr ) )
            {
                _encounterSteps.markEncounter();
                _bEncounterPending = SW_TRUE;
                SW_LOG_TRACE_ID( "OverworldTileMover.WildEncounter", "Wild encounter at (%#,%#)", _tile._x, _tile._y );
            }
        }
        return true;
    }

    TileStepLocomotion::TileStepLocomotion() = default;

    void TileStepLocomotion::setState( LocomotionState state )
    {
        _state = state;
        _stateTimer.clear();
    }

    void TileStepLocomotion::update( GameSeconds frameTime )
    {
        if ( _stateTimer.isActive() == false )
            return;
        if ( _stateTimer.update( frameTime ) == false )
            return;

        if ( _state == LocomotionState::Walk || _state == LocomotionState::Interact )
            _state = LocomotionState::Idle;
    }

    void TileStepLocomotion::notifyStepStarted( Duration stepSeconds )
    {
        // 시간이 0 이하면 타이머가 서지 않아 Walk 에 갇힌다 - 그 자리에서 끝난 걸음이다.
        _stateTimer.start( stepSeconds );
        _state = _stateTimer.isActive() ? LocomotionState::Walk : LocomotionState::Idle;
    }

    void TileStepLocomotion::beginInteract( Duration durationSeconds )
    {
        _stateTimer.start( durationSeconds );
        _state = _stateTimer.isActive() ? LocomotionState::Interact : LocomotionState::Idle;
    }

    void TileStepLocomotion::setFacingFromDelta( int32 dx, int32 dy )
    {
        if ( dy < 0 )
            _facing = FacingDirection::Up;
        else if ( dy > 0 )
            _facing = FacingDirection::Down;
        else if ( dx < 0 )
            _facing = FacingDirection::Left;
        else if ( dx > 0 )
            _facing = FacingDirection::Right;
    }

    bool TileStepLocomotion::canAcceptMoveInput() const
    {
        return _state == LocomotionState::Idle;
    }

    void TileStepLocomotion::validateRead( ValidationContext& context ) const
    {
        if ( _state == LocomotionState::Idle || _stateTimer.isActive() )
            return;
        context.addError( "TileStepLocomotion.BusyWithoutTimer", "locomotion state %# has no time left - it would never go back to Idle", static_cast<int32>( _state ) );
    }
} // namespace sw
