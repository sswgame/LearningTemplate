#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

#include "Core/Base/Constants.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionStageRun.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ActionPlatformerGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "KDAP" };

            static constexpr const utf8* kStartPointID = "start";

            /** @brief 칸 한 변(m)과 원점입니다. 씬의 자리(체크포인트 X · 비밀 · 골)가 이 격자의 월드 좌표다. */
            static constexpr float32 kTileSize = 1.0f;
        };
    } // namespace

    ActionPlatformerGameModeComponent::ActionPlatformerGameModeComponent()
        : _pCatalog{}
        , _map{}
        , _terrain{}
        , _body{}
        , _run{}
        , _respawn{}
        , _listSpawnPoint{}
        , _commandMoveX{ 0.0f }
        , _bJumpHeldLastFrame{ SW_FALSE }
        , _bCommandJumpHeld{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ActionPlatformerGameModeComponent::~ActionPlatformerGameModeComponent() = default;

    bool ActionPlatformerGameModeComponent::populateTerrain()
    {
        if ( _listTerrainRow.empty() )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.NoTerrain", "Action platformer game mode: the scene has no terrain rows - the stage does not open" );
            return false;
        }
        string text;
        for ( const string& row : _listTerrainRow )
        {
            text += row;
            text += '\n';
        }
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
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        ActionStageRun run{ *_pCatalog };
        if ( run.start( _stageID.key() ) == false )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.UnknownStage", "Action platformer game mode: stage '%#' is not in the catalog - the stage does not open", _stageID.c_str() );
            return false;
        }
        if ( validateMarkers( *run.getStage() ) == false || populateTerrain() == false )
            return false;
        // 부활 규칙은 스테이지 데이터다 — 적지 않은 스테이지는 대신 정한 규칙으로 돌지 않고 열리지 않는다.
        if ( _respawn.initialize( run.getStage()->_respawn ) == false )
        {
            SW_LOG_ERROR_ID( "ActionPlatformer.NoRespawnRules", "Action platformer game mode: stage '%#' has no valid <Respawn> rules - the stage does not open", _stageID.c_str() );
            return false;
        }
        RespawnSpawnPoint startPoint;
        startPoint._id       = hashed_string( ActionPlatformerGameModeComponentInternal::kStartPointID );
        startPoint._position = float3{ _startPosition._x, _startPosition._y, 0.0f };
        _listSpawnPoint.clear();
        _listSpawnPoint.push_back( startPoint );
        placeBody( _startPosition );
        _commandMoveX     = 0.0f;
        _bCommandJumpHeld = SW_FALSE;
        _run.emplace( std::move( run ) );
        return true;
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
        // 체크포인트는 순서대로만 지난다(키트가 앞쪽으로 되돌아가지 않게 막는다) — 지금 지난 다음 것만 본다.
        const size_t nextCheckpoint = static_cast<size_t>( run.getCheckpointIndex() ) + 1;
        // 체크포인트의 부활 자리는 그 X 와 시작 높이다(내려앉는다).
        const bool bCheckpointReached = nextCheckpoint < _listCheckpointX.size() && position._x >= _listCheckpointX[nextCheckpoint] &&
                                        run.reachCheckpoint( stage._listCheckpoint[nextCheckpoint], float3{ _listCheckpointX[nextCheckpoint], _startPosition._y, 0.0f } );
        if ( bCheckpointReached )
            SW_LOG_INFO_ID( "ActionPlatformer.Checkpoint", "[ActionPlatformer] checkpoint '%#'", stage._listCheckpoint[nextCheckpoint].c_str() );
        for ( size_t secretIndex = 0; secretIndex < _listSecretPosition.size(); ++secretIndex )
        {
            const bool bInReach  = float2::getDistanceSquared( position, _listSecretPosition[secretIndex] ) <= _pickupRadius * _pickupRadius;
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

    bool ActionPlatformerGameModeComponent::submitPlayerInput( float32 moveX, bool bJumpHeld )
    {
        if ( isAcceptingInput() == false )
            return false;
        _commandMoveX     = moveX;
        _bCommandJumpHeld = bJumpHeld ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool ActionPlatformerGameModeComponent::killPlayer()
    {
        if ( isStarted() == false ) // 열리기 전 개발 명령도 부른다
            return false;
        ActionStageRun& run = requireRun();
        if ( run.getState() != ActionStageState::Playing || _respawn.isDead() )
            return false;
        const float2        position   = _body.getPosition();
        const hashed_string checkpoint = run.die();
        if ( run.getResult() == MatchResult::Lose )
        {
            SW_LOG_INFO_ID( "ActionPlatformer.GameOver", "[ActionPlatformer] game over" );
            finishMatch( MatchResult::Lose );
            return true;
        }
        (void)_respawn.notifyDied( float3{ position._x, position._y, 0.0f }, 0.0f );
        SW_LOG_INFO_ID( "ActionPlatformer.Died", "[ActionPlatformer] died at (%#, %#) - %# lives left, last checkpoint '%#'", position._x, position._y, run.getLives(),
                        checkpoint.empty() ? "start" : checkpoint.c_str() );
        return true;
    }

    void ActionPlatformerGameModeComponent::updateRespawn( GameSeconds frameTime )
    {
        const ActionPlatformerRespawnWorld world( _map, _pCatalog->getMotorSettings()._halfExtents );
        RespawnContext                     context;
        context._pCheckpoints                = &requireRun().getCheckpoints();
        context._pSpawnPoints                = &_listSpawnPoint;
        context._pWorld                      = &world;
        const float3                 death   = _respawn.getDeathPosition();
        const optional<RespawnSpawn> respawn = _respawn.update( frameTime, context );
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
        // 죽어 있는 동안 몸은 멈춘다 — 흐름이 다시 세울 때까지 입력 · 몸을 진행하지 않는다.
        if ( _respawn.isDead() )
        {
            updateRespawn( frameTime );
            return;
        }
        const bool bJumpHeld = _bCommandJumpHeld == SW_TRUE;

        ActionBodyInput input;
        input._motor._move         = float2{ _commandMoveX, 0.0f };
        input._motor._bJumpHeld    = bJumpHeld ? SW_TRUE : SW_FALSE;
        input._motor._bJumpPressed = bJumpHeld && _bJumpHeldLastFrame == SW_FALSE ? SW_TRUE : SW_FALSE;
        _bJumpHeldLastFrame        = bJumpHeld ? SW_TRUE : SW_FALSE;

        _body.update( _map, _terrain, input, frameTime );
        run.update( deltaTime );
        applyMarkers();
    }

    void ActionPlatformerGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( ActionPlatformerGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 지형 · 카탈로그는 씬 데이터에서 `startGame` 이 이미 세웠다. 몸과 진행만 싣는다(진행은 카탈로그를 빌려 id 로 스테이지를 찾는다). 부활 흐름은 읽은 진행의 스테이지 규칙으로 연다.
        // 열리지 않은 판은 진행도 카탈로그도 없어 쓰기 · 읽기 모두 거절이다.
        if ( io.check( _run.has_value() ) == false )
            return;
        const bool bRead = io.valueInitialized( _body, [this]( ActionPlatformerBody& body )
        {
            body.initialize( *_pCatalog );
            return true;
        } ) && io.valueMade( _run, [this]()
        { return optional<ActionStageRun>{ ActionStageRun{ *_pCatalog } }; } ) &&
                           io.valueInitialized( _respawn, [this]( RespawnFlow& respawn )
        { return requireRun().getStage() != nullptr && respawn.initialize( requireRun().getStage()->_respawn ); } ); // 점프 키 깃발 · 부활 셈은 상태 칸이다(`GameModeComponent::serializeState`)
        if ( bRead )
            io.end();
    }
} // namespace sw
