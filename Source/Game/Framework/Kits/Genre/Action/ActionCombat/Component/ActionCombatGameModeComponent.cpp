#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/Component/ActionCombatGameModeComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    namespace
    {
        struct ActionCombatGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "KDAC" };

            static constexpr const utf8* kHealValue = "heal"; ///< 승리 결과 값 이름 — 허브 캐릭터의 보상 표(`MinigameRewardComponent`)가 같은 이름을 적는다

            // 커맨드 표기의 버튼 번호(1, 2, 3)에 해당하는 비트
            static constexpr uint16 kAttackButton = 1;
            static constexpr uint16 kDashButton   = 2;
            static constexpr uint16 kSwapButton   = 4;
        };
    } // namespace

    ActionCombatGameModeComponent::ActionCombatGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _room{}
        , _commandMove{ 0.0f, 0.0f }
        , _bAttackQueued{ SW_FALSE }
        , _bDashQueued{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ActionCombatGameModeComponent::~ActionCombatGameModeComponent() = default;

    bool ActionCombatGameModeComponent::startGame()
    {
        configureRoom( _room );
        // 종이 카탈로그에 없으면 룸이 오류를 남기고 그 적을 세우지 않는다 — 시나리오의 첫 Alive 판정이 진다
        if ( _listEntranceSpawn.empty() )
        {
            _room.startHall();
            _phase = ActionCombatPhase::Hall;
        }
        else
        {
            _room.startEntrance();
            _phase = ActionCombatPhase::Entrance;
        }
        _facing         = FacingDirection::Right;
        _playerHP       = _playerMaxHP;
        _playerHitCount = 0;
        _bossDelay.clear();
        _commandMove   = float2{ 0.0f, 0.0f };
        _bAttackQueued = SW_FALSE;
        _bDashQueued   = SW_FALSE;
        _awakening.reset();
        _moveTimer.reset();
        _pendingButtons = 0;
        _weaponIndex    = 0;
        return bindCommandMoves();
    }

    bool ActionCombatGameModeComponent::bindCommandMoves()
    {
        _moveRunner = CommandMoveRunner{};
        if ( _moveDataPath.empty() )
            return true;
        if ( loadRequired( _moveDataPath, _pMoves ) == false || _moveRunner.setMoves( *_pMoves ) == false )
            return false;
        for ( int32 index = 0; index < _moveRunner.getMoveCount(); ++index )
        {
            const CommandMoveDef& move            = _moveRunner.getMove( index );
            const bool            bNoSecondWeapon = move._effect == CommandMoveEffect::SwapWeapon && _listWeaponDamageScale.size() < 2;
            if ( bNoSecondWeapon )
            {
                SW_LOG_ERROR_ID( "ActionCombat.NoWeaponToSwap", "[ActionCombat] move '%#' swaps weapons but Weapon Damage Scales has fewer than 2 entries", move._id.c_str() );
                return false;
            }
        }
        return true;
    }

    void ActionCombatGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "ActionCombat.Started", "[ActionCombat] %# with %# enemies - the player input arrives as commands (move, attack, dash)", _phase == ActionCombatPhase::Entrance ? "entrance" : "hall",
                        _room.getAliveEnemyCount() );
    }

    bool ActionCombatGameModeComponent::submitPlayerInput( float2 move, bool bAttackPressed, bool bDashPressed )
    {
        if ( isAcceptingInput() == false )
            return false;
        _commandMove = move;
        if ( bAttackPressed )
            _bAttackQueued = SW_TRUE;
        if ( bDashPressed )
            _bDashQueued = SW_TRUE;
        return true;
    }

    bool ActionCombatGameModeComponent::submitWeaponSwap()
    {
        if ( isAcceptingInput() == false )
            return false;
        _pendingButtons = static_cast<uint16>( _pendingButtons | ActionCombatGameModeComponentInternal::kSwapButton );
        return true;
    }

    ActionCombatRoomFrameInput ActionCombatGameModeComponent::consumeInput( float32 deltaTime )
    {
        _playerPosition += _commandMove * _playerSpeed * deltaTime; // (이동 * 속도) * dt 차례를 지킨다 — 축마다 쓰던 셈과 비트가 같아 리플레이 · 되감기 키가 그대로다
        FacingDirectionInfo::turnByAxisX( _facing, _commandMove._x );

        ActionCombatRoomFrameInput input;
        input._playerPosition = _playerPosition;
        input._facing         = _facing;
        input._bAttackPressed = _bAttackQueued;
        input._bDashPressed   = _bDashQueued;
        _bAttackQueued        = SW_FALSE;
        _bDashQueued          = SW_FALSE;
        return input;
    }

    void ActionCombatGameModeComponent::applyCommandMoves( GameSeconds frameTime, ActionCombatRoomFrameInput& inoutInput )
    {
        _awakening.update( frameTime );
        if ( _moveRunner.hasMoves() == false )
            return;
        if ( inoutInput._bAttackPressed == SW_TRUE )
            _pendingButtons = static_cast<uint16>( _pendingButtons | ActionCombatGameModeComponentInternal::kAttackButton );
        if ( inoutInput._bDashPressed == SW_TRUE )
            _pendingButtons = static_cast<uint16>( _pendingButtons | ActionCombatGameModeComponentInternal::kDashButton );
        inoutInput._bAttackPressed = SW_FALSE;

        InputFrame frame;
        if ( _commandMove._x > 0.5f )
            frame._direction = 6;
        else if ( _commandMove._x < -0.5f )
            frame._direction = 4;
        const int32 facing    = _facing == FacingDirection::Left ? -1 : 1;
        const int32 stepCount = _moveTimer.consume( frameTime ).getCount();
        for ( int32 step = 0; step < stepCount; ++step )
        {
            frame._buttons                  = _pendingButtons;
            _pendingButtons                 = 0;
            const optional<int32> startedAt = _moveRunner.step( frame, facing );
            if ( startedAt.has_value() == false )
                continue;
            const CommandMoveDef& move = _moveRunner.getMove( *startedAt );
            if ( move._effect == CommandMoveEffect::Awaken )
            {
                if ( _awakening.tryActivate( _awakeningRules ) )
                    SW_LOG_INFO_ID( "ActionCombat.Awakened", "[ActionCombat] awakened for %# s", _awakeningRules._duration.toSeconds() );
                continue;
            }
            if ( move._effect == CommandMoveEffect::SwapWeapon )
            {
                _weaponIndex = ( _weaponIndex + 1 ) % static_cast<int32>( _listWeaponDamageScale.size() );
                continue;
            }
            const float32 weaponScale = _listWeaponDamageScale.empty() ? 1.0f : _listWeaponDamageScale[static_cast<size_t>( _weaponIndex )];
            _room.clearAttackCooldown(); // 시간은 기술의 프레임이 정한다
            inoutInput._bAttackPressed = SW_TRUE;
            inoutInput._attackDamage   = _roomSettings._playerAttackDamage * move._damageScale * weaponScale * _awakening.getDamageScale( _awakeningRules );
        }
    }

    void ActionCombatGameModeComponent::applyResult( const ActionCombatRoomFrameResult& result )
    {
        _awakening.addHits( _awakeningRules, result._hitCount );
        _awakening.addDamageTaken( _awakeningRules, result._damageToPlayer );
        if ( result._damageToPlayer > 0 )
            ++_playerHitCount;
        if ( DepletionUtil::take( _playerHP, result._damageToPlayer )._bDepleted == SW_TRUE )
        {
            _room.onPlayerDefeated();
            finishMatch( MatchResult::Lose );
            SW_LOG_INFO_ID( "ActionCombat.Defeat", "[ActionCombat] the player fell" );
            return;
        }
        if ( result._bClearedThisFrame == SW_FALSE )
            return;
        if ( _phase == ActionCombatPhase::Entrance )
        {
            _room.startHall();
            _phase = ActionCombatPhase::Hall;
            SW_LOG_INFO_ID( "ActionCombat.EntranceCleared", "[ActionCombat] entrance cleared, hall with %# enemies", _room.getAliveEnemyCount() );
            return;
        }
        if ( _phase == ActionCombatPhase::Hall )
        {
            _phase = ActionCombatPhase::BossWait;
            _bossDelay.start( _bossDelayDuration );
            SW_LOG_INFO_ID( "ActionCombat.HallCleared", "[ActionCombat] hall cleared, boss in %# s", _bossDelayDuration.toSeconds() );
            return;
        }
        finishMatch( MatchResult::Win );
        SW_LOG_INFO_ID( "ActionCombat.Victory", "[ActionCombat] boss defeated (%#) with %# HP left", result._bBossDefeated == SW_TRUE ? "boss" : "room", _playerHP );
    }

    void ActionCombatGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32              deltaTime = frameTime.count();
        ActionCombatRoomFrameInput input     = consumeInput( deltaTime );
        applyCommandMoves( frameTime, input );
        if ( _phase == ActionCombatPhase::BossWait )
        {
            if ( _bossDelay.update( frameTime ) )
            {
                _room.startBoss();
                _phase = ActionCombatPhase::Boss;
                SW_LOG_INFO_ID( "ActionCombat.BossStarted", "[ActionCombat] boss fight with %# enemies", _room.getAliveEnemyCount() );
            }
            return;
        }
        applyResult( _room.update( frameTime, input ) );
    }

    void ActionCombatGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        if ( getMatchResult() != MatchResult::Win || _victoryHeal <= 0 )
            return;
        outListValue.push_back( MinigameResultValue{ hashed_string( ActionCombatGameModeComponentInternal::kHealValue ), _victoryHeal } );
    }

    void ActionCombatGameModeComponent::configureRoom( ActionCombatRoom& room ) const
    {
        ActionCombatRoomLayout layout;
        layout._listEntranceSpawn = _listEntranceSpawn;
        layout._listHallSpawn     = _listHallSpawn;
        layout._listBossSpawn     = _listBossSpawn;
        room.setSite( ActionCombatRoomSite{ _mapPath, _zoneID, _returnMapPath } );
        room.setSettings( _roomSettings );
        room.setLayout( layout );
    }

    void ActionCombatGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( ActionCombatGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        const bool bRoom = io.valueInitialized( _room, [this]( ActionCombatRoom& room )
        {
            configureRoom( room );
            return true;
        } );
        if ( bRoom == false )
            return;
        // 새로 만든 컴포넌트가 상태를 읽는 길에도 기술 목록이 있어야 옛 단일 공격으로 돌아가지 않는다
        if ( io.isReading() && bindCommandMoves() == false )
            return;
        // 보스 지연 · 자리 · 방향 · HP · 단계는 상태 칸이다(`GameModeComponent::serializeState`). 손 본문은 룸만.
        io.end();
    }
} // namespace sw
