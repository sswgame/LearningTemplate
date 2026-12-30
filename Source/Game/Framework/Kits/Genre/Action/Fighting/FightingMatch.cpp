#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct FightingMatchInternal
        {
            static constexpr float32 kMinSeparation = 1.0e-5f;

            static constexpr uint16  kButtonMask    = 0x0F;                     ///< 1바이트 입력에 담는 버튼 4개
            static constexpr float32 kRoundingSlack = MathUtil::kCoarseEpsilon; ///< 0.55 × 10 같은 반올림 경계가 부동소수 오차 때문에 내려가지 않게 하는 여유값

            static bool isGuardDirectionBack( uint8 relativeDirection ) { return relativeDirection == 4 || relativeDirection == 7; }

            static bool isCrouchDirection( uint8 relativeDirection ) { return 1 <= relativeDirection && relativeDirection <= 3; }

            // 넘패드의 윗줄이다(좌우를 뒤집어도 윗줄은 윗줄이다).
            static constexpr uint8 kUpBack    = 7;
            static constexpr uint8 kUp        = 8;
            static constexpr uint8 kUpForward = 9;

            static bool isUpDirection( uint8 direction ) { return kUpBack <= direction && direction <= kUpForward; }

            /** @brief 공중에서 앞뒤로 흐르는 속도를 점프의 것(걸음 @p step: −1 뒤 · 0 제자리 · 1 앞)으로 놓습니다. */
            static void setJumpCarry( FighterInstance& fighter, int32 step )
            {
                const float32 frames = static_cast<float32>( fighter._pDef->_jumpFrames );
                const float32 scale  = static_cast<float32>( step );
                fighter._carryX      = fighter._dirX * fighter._pDef->_jumpDistance / frames * scale;
                fighter._carryZ      = fighter._dirZ * fighter._pDef->_jumpDistance / frames * scale;
            }

            /** @brief 두 캐릭터가 한 대전에 설 수 있는지 봅니다 — 평면 여부가 같고, 연쇄 제한을 켰으면 기술이 마스크 안이어야 합니다. 아니면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool validateFighters( const FighterDef& fighter0, const FighterDef& fighter1, const FightingRules& settings )
            {
                if ( fighter0._bPlanar != fighter1._bPlanar )
                {
                    SW_LOG_ERROR_ID( "FightingMatch.PlanarMismatch", "격투 대전: 캐릭터 '%#' 와 '%#' 의 평면 여부가 다르다 - 대전을 열지 않는다", fighter0._id.c_str(), fighter1._id.c_str() );
                    return false;
                }
                const bool bTooManyMoves = fighter0._listMove.size() > FightingMatch::kChainMoveLimit || fighter1._listMove.size() > FightingMatch::kChainMoveLimit;
                if ( settings._bChainMoveOnce == SW_TRUE && bTooManyMoves )
                {
                    SW_LOG_ERROR_ID( "FightingMatch.ChainMoveLimit", "격투 대전: 연쇄 제한을 켠 대전의 캐릭터 기술은 %# 개까지다('%#' · '%#') - 대전을 열지 않는다",
                                     static_cast<int32>( FightingMatch::kChainMoveLimit ), fighter0._id.c_str(), fighter1._id.c_str() );
                    return false;
                }
                for ( const FighterDef* pFighter : { &fighter0, &fighter1 } )
                {
                    for ( const FighterMove& move : pFighter->_listMove )
                    {
                        if ( move._meterCost <= settings._meterMax )
                            continue;
                        SW_LOG_ERROR_ID( "FightingMatch.MeterCost", "격투 대전: 캐릭터 '%#' 의 기술 '%#' 이 게이지 최대 %# 보다 많이 쓴다 - 대전을 열지 않는다",
                                         pFighter->_id.c_str(), move._id.c_str(), settings._meterMax );
                        return false;
                    }
                }
                return true;
            }

            /** @brief 재생 중인 타임라인에 지금 기술의 정의를 다시 붙입니다. 기술이 없거나 프레임이 그 기술 밖이면 false 이고 타임라인은 그대로입니다. */
            [[nodiscard]] static bool relinkTimeline( FighterInstance& fighter )
            {
                MoveTimeline& timeline = fighter._timeline;
                if ( timeline.isPlaying() == false )
                    return true;
                const FighterMove* pMove = fighter.findCurrentMove();
                return pMove != nullptr &&
                       timeline.restoreState( *pMove, timeline.getFrame(), timeline.getHitStop().getRemaining(), timeline.hasContact(), timeline.wasBlocked() );
            }

            /** @brief 콤보에 맞은 공중 타수(@p airHits)에 따른 피해 · 띄움 배율입니다. 타마다 줄고 바닥(`_juggleMinScale`)에서 멈춘다. */
            static float32 computeJuggleScale( const FightingRules& settings, int32 airHits )
            {
                return MathUtil::max( settings._juggleMinScale, 1.0f - settings._juggleDecayPerHit * static_cast<float32>( airHits ) );
            }

            /**
             * @brief 격투의 라운드 규칙입니다. 라운드 승은 1위가 1점이고(순위 점수 목록은 없다), 둘이 함께 선승 조건에 닿으면 무승부입니다. 시간과 대기가 최소 1프레임인 것은 `FightingRules` 의 범위가 지킨다.
             *        훈련 대전은 라운드 시간이 없다(`RoundSeriesRules::_roundTicks` 의 0).
             */
            static RoundSeriesRules makeSeriesSettings( const FightingRules& settings )
            {
                RoundSeriesRules series;
                series._winScore          = settings._roundsToWin;
                series._roundTicks        = settings._bTraining == SW_TRUE ? 0 : settings._roundFrames;
                series._intermissionTicks = settings._roundOverFrames;
                series._tieRule           = RoundSeriesTieRule::Draw;
                return series;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // FighterInstance
    // ------------------------------------------------------------------------------
    const FighterMove* FighterInstance::findCurrentMove() const
    {
        return _pDef != nullptr ? VectorUtil::findAt( _pDef->_listMove, _moveIndex ) : nullptr;
    }

    // ------------------------------------------------------------------------------
    // FightingMatch
    // ------------------------------------------------------------------------------
    FightingMatch::FightingMatch()
        : _settings{}
        , _eventBuffer{}
        , _listHitboxScratch{}
    {
    }

    bool FightingMatch::initialize( const FighterDef& fighter0, const FighterDef& fighter1, const FightingRules& settings )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "FightingMatch" ) == false )
            return false;
        if ( FightingMatchInternal::validateFighters( fighter0, fighter1, settings ) == false )
            return false;
        if ( _series.initialize( FightingMatchInternal::makeSeriesSettings( settings ) ) == false )
            return false;
        _settings = settings;
        _eventBuffer.clear();
        _frame                                 = 0;
        _lastRoundWinner                       = constant::InvalidIndex::kInt32;
        const FighterDef* arrDef[kPlayerCount] = { &fighter0, &fighter1 };
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            _arrFighter[player]                = FighterInstance{};
            _arrFighter[player]._pDef          = arrDef[player];
            _arrFighter[player]._fighterIDHash = arrDef[player]->_id.getHash();
            _arrFighter[player]._side          = player == 0 ? 1 : -1;
            _arrFighter[player]._inputBuffer.clear();
        }
        (void)_series.start( kPlayerCount ); // 참가자는 둘이라 실패하지 않는다
        startRound();
        return true;
    }

    void FightingMatch::startRound()
    {
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            resetFighter( player );
        }
    }

    void FightingMatch::resetFighter( int32 player )
    {
        FighterInstance& fighter = _arrFighter[player];
        fighter._timeline.cancel();
        const float32 halfDistance = _settings._startDistance * 0.5f;
        fighter._x                 = player == 0 ? -halfDistance : halfDistance;
        fighter._z                 = 0.0f;
        fighter._y                 = 0.0f;
        fighter._dirX              = player == 0 ? 1.0f : -1.0f;
        fighter._dirZ              = 0.0f;
        fighter._velocityY         = 0.0f;
        fighter._gravity           = 0.0f;
        fighter._carryX            = 0.0f;
        fighter._carryZ            = 0.0f;
        fighter._health            = fighter._pDef != nullptr ? fighter._pDef->_health : 1;
        fighter._stateFrames       = 0;
        fighter._hitStop.clear();
        fighter._projectile   = FighterProjectile{};
        fighter._moveIndex    = constant::InvalidIndex::kInt32;
        fighter._bufferedMove = constant::InvalidIndex::kInt32;
        fighter._bufferedAge  = 0;
        fighter._stanceIndex  = constant::InvalidIndex::kInt32;
        fighter._stanceFrames = 0;
        fighter._heatFrames   = 0;
        if ( fighter._pDef == nullptr || fighter._pDef->isStyleFighter() == false )
            fighter._weaponIndex = 0; // 스타일은 대전 앞에서 고른 것이라 라운드가 바뀌어도 그대로다
        fighter._switchCooldownFrames = 0;
        fighter._airJumpsUsed         = 0;
        fighter._airDashesUsed        = 0;
        fighter._airDashFrames        = 0;
        fighter._chainMask            = 0;
        fighter._sidestepSign         = 0;
        fighter._breakButtons         = 0;
        fighter._state                = FighterState::Neutral;
        fighter._posture              = FighterPosture::Standing;
        fighter._guard                = DefenseStance::Standing;
        fighter._bAirborne            = SW_FALSE;
        fighter._bRage                = SW_FALSE;
        fighter._bRageUsed            = SW_FALSE;
        fighter._bHeatUsed            = SW_FALSE;
        fighter._bThrowAttempted      = SW_FALSE;
        resetCombo( player );
    }

    void FightingMatch::advanceFrame( const vector<uint8>& listInput )
    {
        const InputFrame input0 = listInput.empty() ? InputFrame{} : decodeInput( listInput[0] );
        const InputFrame input1 = listInput.size() > 1 ? decodeInput( listInput[1] ) : InputFrame{};
        advanceFrame( input0, input1 );
    }

    void FightingMatch::advanceFrame( const InputFrame& input0, const InputFrame& input1 )
    {
        if ( _series.isRunning() == false )
            return;
        ++_frame;

        const InputFrame arrInput[kPlayerCount]   = { input0, input1 };
        uint16           arrPressed[kPlayerCount] = { 0, 0 };
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            FighterInstance& fighter  = _arrFighter[player];
            const uint16     previous = fighter._inputBuffer.getFrameCount() > 0 ? fighter._inputBuffer.getFrame( 0 )._buttons : 0;
            arrPressed[player]        = static_cast<uint16>( arrInput[player]._buttons & ~previous );
            fighter._inputBuffer.push( arrInput[player] );
        }

        if ( _series.getPhase() == RoundSeriesPhase::Intermission )
        {
            if ( _series.step() == RoundSeriesStepResult::RoundStarted )
                startRound();
            return;
        }

        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            updateProjectile( player ); // 주인이 멈춰 있어도(히트스톱 · K.O.) 날아간다
            updateFighter( player, arrPressed[player] );
        }
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            updateControl( player, arrInput[player] );
        }
        resolveSpacing();
        resolveHits();
        updateRoundRules();
    }

    // ------------------------------------------------------------------------------
    // 상태 기계
    // ------------------------------------------------------------------------------
    void FightingMatch::enterState( int32 player, FighterState state, int32 frames )
    {
        FighterInstance& fighter = _arrFighter[player];
        fighter._state           = state;
        fighter._stateFrames     = frames;
        if ( state != FighterState::Attacking )
        {
            fighter._timeline.cancel();
            fighter._moveIndex = constant::InvalidIndex::kInt32;
        }
        if ( state != FighterState::Neutral && state != FighterState::Blockstun )
            fighter._guard = DefenseStance::None;
        if ( state != FighterState::Jump )
            fighter._airDashFrames = 0; // 공중 대시는 점프(와 그 위의 공중 기술) 동안만 간다. 맞아 뜨면 저글 물리로 떨어진다
    }

    void FightingMatch::resetCombo( int32 player )
    {
        FighterInstance& fighter = _arrFighter[player];
        fighter._comboHits       = 0;
        fighter._airHits         = 0;
        fighter._bScrewUsed      = SW_FALSE;
        fighter._bBoundUsed      = SW_FALSE;
        fighter._bWallSplatUsed  = SW_FALSE;
        if ( _settings._bTraining == SW_TRUE && fighter._pDef != nullptr )
            fighter._health = fighter._pDef->_health; // 훈련: 콤보가 끝나면 체력이 찬다
    }

    void FightingMatch::updateFighter( int32 player, uint16 pressedButtons )
    {
        FighterInstance& fighter  = _arrFighter[player];
        const int32      opponent = 1 - player;
        if ( fighter._state == FighterState::Knockout )
            return;
        if ( fighter._hitStop.consumeFrame() )
            return;
        if ( fighter._heatFrames > 0 )
            --fighter._heatFrames;
        if ( fighter._switchCooldownFrames > 0 )
            --fighter._switchCooldownFrames;

        switch ( fighter._state )
        {
            case FighterState::Neutral:
            {
                if ( fighter._stanceIndex >= 0 )
                {
                    --fighter._stanceFrames;
                    if ( fighter._stanceFrames <= 0 )
                    {
                        fighter._stanceIndex  = constant::InvalidIndex::kInt32;
                        fighter._stanceFrames = 0; // `_stanceFrames` 설정이 0 이면 여기서 −1 이 되어 저장이 범위 밖으로 실패한다
                        fighter._posture      = FighterPosture::Standing;
                    }
                }
                break;
            }
            case FighterState::Attacking:
            {
                updateAttack( player );
                break;
            }
            case FighterState::Sidestep:
            {
                updateSidestep( player );
                break;
            }
            case FighterState::Jump:
            {
                updateAirMotion( player );
                if ( fighter._bAirborne == SW_FALSE )
                    enterState( player, FighterState::Neutral, 0 );
                break;
            }
            case FighterState::Blockstun:
            case FighterState::Hitstun:
            {
                // 경직은 닿은 다음 프레임부터 센다. 0이 된 다음 프레임에 움직일 수 있다(이득 = 경직 − 남은 프레임).
                if ( fighter._stateFrames > 0 )
                {
                    --fighter._stateFrames;
                }
                else
                {
                    enterState( player, FighterState::Neutral, 0 );
                    resetCombo( player );
                }
                break;
            }
            case FighterState::Juggle:
            {
                updateJuggle( player );
                break;
            }
            case FighterState::WallSplat:
            {
                --fighter._stateFrames;
                if ( fighter._stateFrames <= 0 )
                    enterState( player, FighterState::Down, _settings._downFrames );
                break;
            }
            case FighterState::Down:
            {
                --fighter._stateFrames;
                if ( fighter._stateFrames <= 0 )
                    enterState( player, FighterState::Wakeup, _settings._wakeupFrames );
                break;
            }
            case FighterState::Wakeup:
            {
                --fighter._stateFrames;
                if ( fighter._stateFrames <= 0 )
                {
                    enterState( player, FighterState::Neutral, 0 );
                    fighter._guard = DefenseStance::Standing;
                    resetCombo( player );
                }
                break;
            }
            case FighterState::Throwing:
            {
                if ( _arrFighter[opponent]._state != FighterState::ThrowBreak )
                {
                    --fighter._stateFrames;
                    if ( fighter._stateFrames <= 0 )
                        enterState( player, FighterState::Neutral, 0 );
                }
                break;
            }
            case FighterState::ThrowBreak:
            {
                updateThrowBreak( player, pressedButtons );
                break;
            }
            case FighterState::Knockout:
            {
                break;
            }
        }
    }

    void FightingMatch::updateAttack( int32 player )
    {
        FighterInstance& fighter   = _arrFighter[player];
        const bool       bAdvanced = fighter._timeline.advanceFrame();
        if ( fighter._bAirborne == SW_TRUE && fighter._timeline.isInHitStop() == false )
            updateAirMotion( player );
        if ( fighter._timeline.isPlaying() == false )
        {
            finishMove( player );
            return;
        }
        const FighterMove* pMove = fighter.findCurrentMove();
        if ( bAdvanced == false || pMove == nullptr )
            return;
        if ( pMove->_bTracking )
            aimAtOpponent( player );
        // 투사체는 첫 지속 프레임에 들어선 걸음에 한 번 쏜다(발생이 2 프레임 이상인 것은 카탈로그 읽기가 지킨다).
        if ( pMove->isProjectile() && fighter._timeline.getFrame() == pMove->_startup )
            fireProjectile( player, *pMove );
    }

    void FightingMatch::fireProjectile( int32 player, const FighterMove& move )
    {
        FighterInstance& fighter = _arrFighter[player];
        SW_ASSERT( move._listHitbox.empty() == false ); // 카탈로그 읽기가 상자 하나 이상을 지킨다
        if ( move._listHitbox.empty() )
            return;
        const MoveHitbox&  hitbox     = move._listHitbox.front();
        FighterProjectile& projectile = fighter._projectile;
        projectile._x                 = fighter._x + fighter._dirX * hitbox._x;
        projectile._z                 = fighter._z + fighter._dirZ * hitbox._x;
        projectile._y                 = fighter._y + hitbox._y;
        projectile._dirX              = fighter._dirX;
        projectile._dirZ              = fighter._dirZ;
        projectile._framesLeft        = move._projectileFrames;
        projectile._moveIndex         = fighter._moveIndex;
    }

    void FightingMatch::updateProjectile( int32 player )
    {
        FighterInstance&   fighter    = _arrFighter[player];
        FighterProjectile& projectile = fighter._projectile;
        if ( projectile.isActive() == false )
            return;
        const FighterMove& move = fighter._pDef->_listMove[static_cast<size_t>( projectile._moveIndex )];
        projectile._x += projectile._dirX * move._projectileSpeed;
        projectile._z += projectile._dirZ * move._projectileSpeed;
        --projectile._framesLeft;
        const bool bOutside = MathUtil::abs( projectile._x ) > _settings._stageHalfSize || MathUtil::abs( projectile._z ) > _settings._stageHalfSize;
        if ( bOutside || projectile._framesLeft <= 0 )
            projectile = FighterProjectile{}; // 수명이 다했거나 무대를 벗어났다
    }

    void FightingMatch::updateSidestep( int32 player )
    {
        // 상대를 축으로 돈다. 상대의 직선 기술은 시작 방향에 묶여 있어서 옆으로 벌어진 각도만큼 빗나간다.
        FighterInstance&       fighter = _arrFighter[player];
        const FighterInstance& other   = _arrFighter[1 - player];
        const float32          step    = fighter._pDef->_sidestepAngle.radians() / static_cast<float32>( fighter._pDef->_sidestepFrames );
        const float32          angle   = step * static_cast<float32>( fighter._sidestepSign );
        const float32          relX    = fighter._x - other._x;
        const float32          relZ    = fighter._z - other._z;
        const float32          cosA    = MathUtil::cos( angle );
        const float32          sinA    = MathUtil::sin( angle );
        fighter._x                     = other._x + relX * cosA - relZ * sinA;
        fighter._z                     = other._z + relX * sinA + relZ * cosA;
        --fighter._stateFrames;
        if ( fighter._stateFrames <= 0 )
            enterState( player, FighterState::Neutral, 0 );
    }

    void FightingMatch::updateJuggle( int32 player )
    {
        FighterInstance& fighter = _arrFighter[player];
        updateAirMotion( player );
        const float32 limit   = _settings._stageHalfSize - fighter._pDef->_pushRadius;
        const bool    bAtWall = MathUtil::abs( fighter._x ) >= limit || MathUtil::abs( fighter._z ) >= limit;
        if ( fighter._bAirborne == SW_FALSE )
        {
            enterState( player, FighterState::Down, _settings._downFrames );
            return;
        }
        if ( bAtWall == false || fighter._bWallSplatUsed != SW_FALSE )
            return;
        // 저글로 벽까지 밀려왔으므로 벽꽝 상태로 만든다.
        fighter._bWallSplatUsed = SW_TRUE;
        fighter._bAirborne      = SW_FALSE;
        fighter._y              = 0.0f;
        fighter._velocityY      = 0.0f;
        fighter._carryX         = 0.0f;
        fighter._carryZ         = 0.0f;
        enterState( player, FighterState::WallSplat, _settings._wallSplatFrames );
        pushEvent( FightingEvent::Type::WallSplat, 1 - player, 0 );
    }

    void FightingMatch::updateThrowBreak( int32 player, uint16 pressedButtons )
    {
        FighterInstance& fighter  = _arrFighter[player];
        const int32      opponent = 1 - player;
        const uint16     pressed  = static_cast<uint16>( pressedButtons & FightingMatchInternal::kButtonMask );
        if ( pressed != 0 && fighter._bThrowAttempted == SW_FALSE )
        {
            fighter._bThrowAttempted = SW_TRUE; // 첫 시도만 인정한다. 틀린 버튼을 눌렀으면 더 풀 수 없다
            if ( fighter._breakButtons != 0 && pressed == fighter._breakButtons )
            {
                enterState( player, FighterState::Blockstun, _settings._throwBreakRecovery );
                fighter._guard = DefenseStance::Standing;
                enterState( opponent, FighterState::Blockstun, _settings._throwBreakRecovery );
                _arrFighter[opponent]._guard = DefenseStance::Standing;
                fighter._x += _arrFighter[opponent]._dirX * _settings._throwBreakPushDistance;
                fighter._z += _arrFighter[opponent]._dirZ * _settings._throwBreakPushDistance;
                clampToStage( player );
                pushEvent( FightingEvent::Type::ThrowBroken, player, 0 );
                return;
            }
        }
        --fighter._stateFrames;
        if ( fighter._stateFrames <= 0 )
            landThrow( player );
    }

    void FightingMatch::updateAirMotion( int32 player )
    {
        FighterInstance& fighter = _arrFighter[player];
        if ( fighter._bAirborne == SW_FALSE )
            return;
        fighter._x += fighter._carryX;
        fighter._z += fighter._carryZ;
        clampToStage( player );
        if ( fighter._airDashFrames > 0 )
        {
            // 공중 대시 중에는 높이가 그대로다. 끝나면 점프의 앞 속도로 돌아가 떨어진다.
            --fighter._airDashFrames;
            if ( fighter._airDashFrames == 0 )
                FightingMatchInternal::setJumpCarry( fighter, 1 );
            return;
        }
        fighter._y += fighter._velocityY;
        fighter._velocityY -= fighter._gravity;
        if ( fighter._y <= 0.0f && fighter._velocityY < 0.0f )
        {
            fighter._y         = 0.0f;
            fighter._velocityY = 0.0f;
            fighter._carryX    = 0.0f;
            fighter._carryZ    = 0.0f;
            fighter._bAirborne = SW_FALSE;
            if ( fighter._posture == FighterPosture::Airborne )
                fighter._posture = FighterPosture::Standing;
        }
    }

    void FightingMatch::finishMove( int32 player )
    {
        FighterInstance&   fighter = _arrFighter[player];
        const FighterMove* pMove   = fighter.findCurrentMove();
        // 들어갈 자세는 읽기 때 자세 목록에 넣었다(`FighterCatalogInternal::addStance`) — 없으면 결함으로 멈춘다.
        const int32 stanceIndex = pMove != nullptr && pMove->_enterStance.empty() == false ? fighter._pDef->findStanceIndex( pMove->_enterStance ).value() : constant::InvalidIndex::kInt32;
        enterState( player, fighter._bAirborne == SW_TRUE ? FighterState::Jump : FighterState::Neutral, 0 );
        fighter._stanceIndex  = stanceIndex;
        fighter._stanceFrames = stanceIndex >= 0 ? _settings._stanceFrames : 0;
        if ( stanceIndex >= 0 )
            fighter._posture = FighterPosture::Stance;
    }

    // ------------------------------------------------------------------------------
    // 조작
    // ------------------------------------------------------------------------------
    bool FightingMatch::isUpcomingCancelTarget( int32 player, int32 moveIndex ) const
    {
        const FighterInstance& fighter = _arrFighter[player];
        if ( fighter._state != FighterState::Attacking || fighter._timeline.isPlaying() == false )
            return false;
        const FighterMove& move = fighter._pDef->_listMove[static_cast<size_t>( moveIndex )];
        for ( const MoveCancelWindow& window : fighter._timeline.getMove()._listCancel )
        {
            if ( window._toFrame >= fighter._timeline.getFrame() && window.canCancelInto( move ) )
                return true;
        }
        return false;
    }

    bool FightingMatch::isMoveAllowed( int32 player, int32 moveIndex, bool bAsIfFree ) const
    {
        const FighterInstance& fighter = _arrFighter[player];
        const FighterInstance& other   = _arrFighter[1 - player];
        const FighterMove&     move    = fighter._pDef->_listMove[static_cast<size_t>( moveIndex )];

        if ( fighter._state == FighterState::Attacking && bAsIfFree == false )
        {
            // 스트링과 캔슬은 지금 기술의 캔슬 창 안에서만 가능하다.
            if ( fighter._timeline.canCancelInto( move ) == false )
                return false;
            // 연쇄 제한: 이번 연쇄에 이미 낸 기술로는 캔슬하지 못한다(기술 수가 마스크 안인 것은 `initialize` 가 지켰다).
            const bool bUsedInChain = _settings._bChainMoveOnce == SW_TRUE && ( fighter._chainMask & ( 1u << static_cast<uint32>( moveIndex ) ) ) != 0;
            if ( bUsedInChain )
                return false;
        }
        else
        {
            const bool bFree = bAsIfFree || fighter._state == FighterState::Neutral || fighter._state == FighterState::Sidestep ||
                               fighter._state == FighterState::Jump;
            if ( bFree == false )
                return false;
            if ( move._bStringOnly && isUpcomingCancelTarget( player, moveIndex ) == false )
                return false;
            const FighterPosture posture =
                fighter._bAirborne == SW_TRUE ? FighterPosture::Airborne : ( fighter._state == FighterState::Sidestep ? FighterPosture::Standing : fighter._posture );
            if ( move.allowsPosture( posture ) == false )
                return false;
            if ( posture == FighterPosture::Stance )
            {
                const optional<int32> stanceIndex = fighter._pDef->findStanceIndex( move._stance );
                if ( stanceIndex.has_value() == false || *stanceIndex != fighter._stanceIndex )
                    return false;
            }
        }
        if ( fighter._pDef->allowsWeaponMove( fighter._weaponIndex, move, fighter._switchCooldownFrames == 0 ) == false )
            return false;
        if ( move._meterCost > fighter._meter )
            return false; // 선입력한 기술도 실제로 낼 때 다시 본다
        if ( move.isProjectile() && fighter._projectile.isActive() )
            return false; // 캐릭터마다 투사체는 한 발이다
        if ( move._bGroundHit && other._state != FighterState::Down )
            return false;
        if ( move._bNearWall && isNearWall( 1 - player ) == false )
            return false;
        if ( move._bRageArt && fighter._bRage == SW_FALSE )
            return false;
        const bool bHeatUnavailable = _settings._bHeatEnabled == SW_FALSE || fighter._bHeatUsed == SW_TRUE;
        if ( move._bHeatBurst && bHeatUnavailable )
            return false;
        return true;
    }

    optional<int32> FightingMatch::findCompletedMove( int32 player, bool bBufferCandidates ) const
    {
        const FighterInstance& fighter = _arrFighter[player];
        optional<int32>        bestIndex;
        for ( size_t index = 0; index < fighter._pDef->_listMove.size(); ++index )
        {
            const int32        moveIndex = static_cast<int32>( index );
            const FighterMove& move      = fighter._pDef->_listMove[index];
            const bool         bCandidate =
                isMoveAllowed( player, moveIndex, bBufferCandidates );
            if ( bCandidate == false || fighter._inputBuffer.isCompleted( move._command, fighter._side ) == false )
                continue;
            const bool bBetter = bestIndex.has_value() == false || InputCommandBuffer::isHigherPriority( move._command, fighter._pDef->_listMove[static_cast<size_t>( *bestIndex )]._command );
            if ( bBetter )
                bestIndex = moveIndex;
        }
        return bestIndex;
    }

    void FightingMatch::startMove( int32 player, int32 moveIndex )
    {
        FighterInstance&   fighter  = _arrFighter[player];
        const FighterMove& move     = fighter._pDef->_listMove[static_cast<size_t>( moveIndex )];
        const bool         bChained = fighter._state == FighterState::Attacking; // 캔슬로 이어 낸 기술이다
        if ( fighter._timeline.start( move ) == false )
            return;
        if ( _settings._bChainMoveOnce == SW_TRUE )
        {
            // 새 연쇄는 이 기술 하나로 시작하고, 캔슬로 이으면 낸 기술이 쌓인다.
            const uint32 moveBit = 1u << static_cast<uint32>( moveIndex );
            fighter._chainMask   = bChained ? ( fighter._chainMask | moveBit ) : moveBit;
        }
        fighter._meter -= move._meterCost; // 모자라면 `isMoveAllowed` 가 고르지 않는다
        fighter._moveIndex    = moveIndex;
        fighter._state        = FighterState::Attacking;
        fighter._stateFrames  = 0;
        fighter._guard        = DefenseStance::None;
        fighter._bufferedMove = constant::InvalidIndex::kInt32;
        fighter._bufferedAge  = 0;
        fighter._stanceIndex  = constant::InvalidIndex::kInt32;
        fighter._stanceFrames = 0;
        if ( fighter._bAirborne == SW_FALSE )
        {
            fighter._posture = move.allowsPosture( FighterPosture::Crouching ) && fighter._posture == FighterPosture::Crouching ? FighterPosture::Crouching
                                                                                                                                : FighterPosture::Standing;
        }
        aimAtOpponent( player ); // 공격 방향은 여기서 고정한다(추적 기술만 다시 겨눈다)
        pushEvent( FightingEvent::Type::MoveStarted, player, moveIndex, move._id );
        const optional<int32> enteredWeapon = fighter._pDef->findWeaponEnteredBy( move._id );
        if ( enteredWeapon.has_value() )
        {
            const FighterWeaponDef& weapon = fighter._pDef->_listWeapon[static_cast<size_t>( *enteredWeapon )];
            fighter._weaponIndex           = *enteredWeapon;
            fighter._switchCooldownFrames  = weapon._switchCooldownFrames;
            pushEvent( FightingEvent::Type::WeaponSwitched, player, *enteredWeapon, weapon._id );
        }
        if ( move._bRageArt )
        {
            fighter._bRage     = SW_FALSE;
            fighter._bRageUsed = SW_TRUE;
            pushEvent( FightingEvent::Type::RageArt, player, 0, move._id );
        }
        if ( move._bHeatBurst )
        {
            fighter._bHeatUsed  = SW_TRUE;
            fighter._heatFrames = _settings._heatFrames;
            pushEvent( FightingEvent::Type::HeatActivated, player, _settings._heatFrames, move._id );
        }
    }

    void FightingMatch::updateControl( int32 player, const InputFrame& input )
    {
        FighterInstance& fighter = _arrFighter[player];
        if ( fighter._state == FighterState::Knockout || fighter._hitStop.isActive() )
            return;

        // 1) 지금 낼 수 있는 기술을 실행한다. 없으면 움직일 수 없는 동안 입력한 커맨드를 선입력 버퍼에 담는다.
        optional<int32> moveIndex = findCompletedMove( player, false );
        if ( moveIndex.has_value() == false )
        {
            const optional<int32> bufferIndex = findCompletedMove( player, true );
            if ( bufferIndex.has_value() )
            {
                fighter._bufferedMove = *bufferIndex;
                fighter._bufferedAge  = 0;
            }
            else if ( fighter._bufferedMove >= 0 )
            {
                ++fighter._bufferedAge;
                if ( fighter._bufferedAge > _settings._inputBufferFrames )
                    fighter._bufferedMove = constant::InvalidIndex::kInt32;
                else if ( isMoveAllowed( player, fighter._bufferedMove ) )
                    moveIndex = fighter._bufferedMove;
            }
        }
        if ( moveIndex.has_value() )
        {
            startMove( player, *moveIndex );
            return;
        }
        if ( fighter._state == FighterState::Jump )
        {
            updateAirControl( player, input );
            return;
        }
        if ( fighter._state != FighterState::Neutral )
            return;

        // 2) 횡이동과 점프를 처리한다. 평면 대전에는 횡이동이 없다.
        const uint8 relative      = InputCommandBuffer::mirrorDirection( input._direction, fighter._side );
        const bool  bFloor        = fighter._posture != FighterPosture::Airborne;
        const bool  bSidestepFree = bFloor && isPlanar() == false;
        const bool  bSidestepUp   = bSidestepFree && fighter._inputBuffer.isCompleted( fighter._pDef->_sidestepUp, fighter._side );
        const bool  bSidestepDown = bSidestepFree && bSidestepUp == false && fighter._inputBuffer.isCompleted( fighter._pDef->_sidestepDown, fighter._side );
        if ( bSidestepUp || bSidestepDown )
        {
            enterState( player, FighterState::Sidestep, fighter._pDef->_sidestepFrames );
            fighter._sidestepSign = bSidestepUp ? 1 : -1;
            fighter._stanceIndex  = constant::InvalidIndex::kInt32;
            fighter._posture      = FighterPosture::Standing;
            pushEvent( FightingEvent::Type::Sidestep, player, fighter._sidestepSign ); // 값은 옆걸음 방향(-1 · 1)이다
            return;
        }
        const optional<int32> jumpStep = bFloor ? findJumpStep( player, input, false ) : nullopt;
        if ( jumpStep.has_value() )
        {
            enterState( player, FighterState::Jump, 0 );
            fighter._bAirborne     = SW_TRUE;
            fighter._posture       = FighterPosture::Airborne;
            fighter._stanceIndex   = constant::InvalidIndex::kInt32;
            fighter._airJumpsUsed  = 0;
            fighter._airDashesUsed = 0;
            startJump( player, *jumpStep );
            return;
        }

        // 3) 자세, 가드, 걷기를 처리한다.
        if ( FightingMatchInternal::isCrouchDirection( relative ) )
        {
            fighter._posture     = FighterPosture::Crouching;
            fighter._stanceIndex = constant::InvalidIndex::kInt32;
            fighter._guard       = relative == 3 ? DefenseStance::None : DefenseStance::Crouching;
        }
        else
        {
            if ( fighter._stanceIndex < 0 )
                fighter._posture = FighterPosture::Standing;
            const bool bForward = relative == 6 || relative == 9;
            fighter._guard      = bForward || fighter._stanceIndex >= 0 ? DefenseStance::None : DefenseStance::Standing;
            if ( bForward )
            {
                fighter._x += fighter._dirX * fighter._pDef->_walkSpeed;
                fighter._z += fighter._dirZ * fighter._pDef->_walkSpeed;
            }
            else if ( FightingMatchInternal::isGuardDirectionBack( relative ) )
            {
                fighter._x -= fighter._dirX * fighter._pDef->_walkSpeed;
                fighter._z -= fighter._dirZ * fighter._pDef->_walkSpeed;
            }
        }
    }

    optional<int32> FightingMatch::findJumpStep( int32 player, const InputFrame& input, bool bNewPressOnly ) const
    {
        const FighterInstance& fighter = _arrFighter[player];
        if ( isPlanar() == false )
            return fighter._inputBuffer.isCompleted( fighter._pDef->_jump, fighter._side ) ? optional<int32>( 1 ) : nullopt; // 3D 는 앞 점프 하나다
        const uint8 relative = InputCommandBuffer::mirrorDirection( input._direction, fighter._side );
        const bool  bHeld    = FightingMatchInternal::isUpDirection( fighter._inputBuffer.getFrame( 1 )._direction ); // 앞 프레임에도 위를 쥐고 있었다
        const bool  bJump    = FightingMatchInternal::isUpDirection( relative ) && ( bNewPressOnly == false || bHeld == false );
        return bJump ? optional<int32>( static_cast<int32>( relative ) - FightingMatchInternal::kUp ) : nullopt; // 7 뒤(−1) · 8 제자리(0) · 9 앞(1)
    }

    void FightingMatch::startJump( int32 player, int32 step )
    {
        FighterInstance& fighter = _arrFighter[player];
        const float32    frames  = static_cast<float32>( fighter._pDef->_jumpFrames );
        fighter._velocityY       = MathUtil::kUnitArcScale * fighter._pDef->_jumpHeight / frames;
        fighter._gravity         = 2.0f * MathUtil::kUnitArcScale * fighter._pDef->_jumpHeight / ( frames * frames );
        FightingMatchInternal::setJumpCarry( fighter, step );
    }

    void FightingMatch::updateAirControl( int32 player, const InputFrame& input )
    {
        FighterInstance&  fighter = _arrFighter[player];
        const FighterDef& def     = *fighter._pDef;
        // 공중 대시가 먼저다. 대시 커맨드가 끝난 프레임의 방향은 앞이라 위(점프)와 겹치지 않는다.
        const bool bDash = fighter._airDashesUsed < def._airDashes && fighter._inputBuffer.isCompleted( def._airDash, fighter._side );
        if ( bDash )
        {
            const float32 speed = def._airDashDistance / static_cast<float32>( def._airDashFrames );
            ++fighter._airDashesUsed;
            fighter._airDashFrames = def._airDashFrames;
            fighter._velocityY     = 0.0f;
            fighter._carryX        = fighter._dirX * speed;
            fighter._carryZ        = fighter._dirZ * speed;
            return;
        }
        if ( fighter._airJumpsUsed >= def._airJumps )
            return;
        const optional<int32> jumpStep = findJumpStep( player, input, true );
        if ( jumpStep.has_value() == false )
            return;
        ++fighter._airJumpsUsed;
        fighter._airDashFrames = 0;
        startJump( player, *jumpStep );
    }

    // ------------------------------------------------------------------------------
    // 공간
    // ------------------------------------------------------------------------------
    void FightingMatch::aimAtOpponent( int32 player )
    {
        FighterInstance& fighter = _arrFighter[player];
        const float2     facing{ fighter._dirX, fighter._dirZ };
        const float2     direction = ( _arrFighter[1 - player].getGroundPosition() - fighter.getGroundPosition() ).normalizedOr( facing, FightingMatchInternal::kMinSeparation );
        fighter._dirX              = direction._x;
        fighter._dirZ              = direction._y;
    }

    void FightingMatch::clampToStage( int32 player )
    {
        FighterInstance& fighter = _arrFighter[player];
        const float32    radius  = fighter._pDef != nullptr ? fighter._pDef->_pushRadius : 0.0f;
        const float32    limit   = MathUtil::max( 0.0f, _settings._stageHalfSize - radius );
        fighter._x               = MathUtil::clamp( fighter._x, -limit, limit );
        fighter._z               = MathUtil::clamp( fighter._z, -limit, limit );
    }

    void FightingMatch::resolveSpacing()
    {
        FighterInstance& first   = _arrFighter[0];
        FighterInstance& second  = _arrFighter[1];
        const float32    minimum = first._pDef->_pushRadius + second._pDef->_pushRadius;
        const float2     delta   = second.getGroundPosition() - first.getGroundPosition();
        const float32    length  = delta.getLength();
        if ( length < minimum )
        {
            // 한 자리에 겹쳐 서면 x 축으로 벌린다.
            const float2 push = delta.normalizedOr( float2::UnitX, FightingMatchInternal::kMinSeparation ) * ( ( minimum - length ) * 0.5f );
            first._x -= push._x;
            first._z -= push._y;
            second._x += push._x;
            second._z += push._y;
        }
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            clampToStage( player );
            const FighterState state              = _arrFighter[player]._state;
            const bool         bCanTurnToOpponent = state != FighterState::Attacking && state != FighterState::Juggle && state != FighterState::Throwing;
            if ( bCanTurnToOpponent )
                aimAtOpponent( player );
        }
    }

    float32 FightingMatch::computeDistance() const
    {
        return float2::getDistance( _arrFighter[0].getGroundPosition(), _arrFighter[1].getGroundPosition() );
    }

    bool FightingMatch::isNearWall( int32 player ) const
    {
        const FighterInstance& fighter = _arrFighter[player];
        if ( fighter._pDef == nullptr )
            return false;
        const float32 limit = _settings._stageHalfSize - fighter._pDef->_pushRadius;
        const float32 reach = MathUtil::max( MathUtil::abs( fighter._x ), MathUtil::abs( fighter._z ) );
        return limit - reach <= _settings._wallNearDistance;
    }

    void FightingMatch::setFighterPosition( int32 player, float32 x, float32 z )
    {
        if ( player < 0 || player >= kPlayerCount )
            return;
        _arrFighter[player]._x = x;
        _arrFighter[player]._z = isPlanar() ? 0.0f : z;
        clampToStage( player );
        aimAtOpponent( 0 );
        aimAtOpponent( 1 );
    }

    bool FightingMatch::setFighterHealth( int32 player, int32 health )
    {
        const bool bKnownPlayer   = 0 <= player && player < kPlayerCount && _arrFighter[player]._pDef != nullptr;
        const bool bHealthInRange = bKnownPlayer && 0 <= health && health <= _arrFighter[player]._pDef->_health;
        if ( bHealthInRange == false )
        {
            SW_LOG_ERROR_ID( "FightingMatch.FighterHealthOutOfRange", "Fighter %# cannot have health %# - it is outside the definition", player, health );
            return false;
        }
        _arrFighter[player]._health = health;
        return true;
    }

    bool FightingMatch::selectStyle( int32 player, const hashed_string& styleID )
    {
        const bool bKnownPlayer = 0 <= player && player < kPlayerCount && _arrFighter[player]._pDef != nullptr;
        if ( bKnownPlayer == false || _arrFighter[player]._pDef->isStyleFighter() == false )
            return false;
        const optional<int32> styleIndex = VectorUtil::findIndexBy<&FighterWeaponDef::_id, int32>( _arrFighter[player]._pDef->_listWeapon, styleID );
        if ( styleIndex.has_value() == false )
            return false;
        _arrFighter[player]._weaponIndex = *styleIndex;
        return true;
    }

    // ------------------------------------------------------------------------------
    // 판정
    // ------------------------------------------------------------------------------
    bool FightingMatch::testHit( int32 attacker )
    {
        const FighterInstance& fighter    = _arrFighter[attacker];
        const bool             bCannotHit = fighter._state != FighterState::Attacking || fighter._timeline.isInHitStop() || fighter._timeline.hasContact() ||
                                            fighter._timeline.getPhase() != MovePhase::Active;
        if ( bCannotHit )
            return false;
        const FighterMove* pMove = fighter.findCurrentMove();
        // 투사체 기술은 몸의 상자로 때리지 않는다 — 판정은 날아가는 투사체가 한다.
        const bool bBodyHit = pMove != nullptr && pMove->isProjectile() == false && canHitOpponent( attacker, *pMove );
        if ( bBodyHit == false )
            return false;
        const float3 origin{ fighter._x, fighter._y, fighter._z };
        const float2 direction{ fighter._dirX, fighter._dirZ };
        (void)fighter._timeline.collectActiveHitboxes( _listHitboxScratch ); // 모은 수는 목록 크기로 본다
        for ( const MoveHitbox& hitbox : _listHitboxScratch )
        {
            if ( overlapsOpponent( attacker, hitbox, origin, direction ) )
                return true;
        }
        return false;
    }

    bool FightingMatch::testProjectileHit( int32 attacker ) const
    {
        const FighterInstance&   fighter    = _arrFighter[attacker];
        const FighterProjectile& projectile = fighter._projectile;
        if ( projectile.isActive() == false )
            return false;
        const FighterMove& move = fighter._pDef->_listMove[static_cast<size_t>( projectile._moveIndex )];
        if ( canHitOpponent( attacker, move ) == false )
            return false;
        MoveHitbox hitbox = move._listHitbox.front(); // 상자의 크기만 쓴다 — 자리는 투사체가 든다
        hitbox._x         = 0.0f;
        hitbox._y         = 0.0f;
        return overlapsOpponent( attacker, hitbox, float3{ projectile._x, projectile._y, projectile._z }, float2{ projectile._dirX, projectile._dirZ } );
    }

    bool FightingMatch::canHitOpponent( int32 attacker, const FighterMove& move ) const
    {
        const FighterInstance& other = _arrFighter[1 - attacker];
        switch ( other._state )
        {
            case FighterState::Wakeup:
            case FighterState::Throwing:
            case FighterState::ThrowBreak:
            case FighterState::Knockout:
            {
                return false; // 무적
            }
            case FighterState::Down:
            {
                if ( move._bGroundHit == false )
                    return false;
                break;
            }
            default:
            {
                break;
            }
        }
        const bool bOtherInAir = other._bAirborne == SW_TRUE || other._state == FighterState::Juggle;
        return move._height != AttackHeight::Throw || bOtherInAir == false; // 공중에 있는 상대는 잡을 수 없다
    }

    bool FightingMatch::isShieldActive( int32 player ) const
    {
        const FighterInstance& fighter = _arrFighter[player];
        const FighterMove*     pMove   = fighter._state == FighterState::Attacking ? fighter.findCurrentMove() : nullptr;
        return pMove != nullptr && pMove->_bShield && fighter._timeline.getPhase() == MovePhase::Active;
    }

    bool FightingMatch::overlapsOpponent( int32 attacker, const MoveHitbox& hitbox, const float3& origin, const float2& direction ) const
    {
        const FighterInstance& other = _arrFighter[1 - attacker];
        // 허트 캡슐은 바닥 원(반지름)과 높이 구간으로 만든다. 높이는 자세와 상태로 정한다.
        float32 bodyHeight = other._pDef->_standHeight;
        if ( other._state == FighterState::Juggle )
            bodyHeight = _settings._juggleBodyHeight;
        else if ( other._state == FighterState::Down )
            bodyHeight = _settings._downBodyHeight;
        else if ( other._posture == FighterPosture::Crouching )
            bodyHeight = other._pDef->_crouchHeight;
        const float32 bodyBottom = other._y;
        const float32 bodyTop    = other._y + bodyHeight;
        const float32 radius     = other._pDef->_hurtRadius;

        // 공격 방향 기준으로 앞 거리와 옆 거리를 구한다. 옆으로 벌어진 각이 크면 옆 거리가 반지름을 넘는다.
        const float32 relX    = other._x - origin._x;
        const float32 relZ    = other._z - origin._z;
        const float32 forward = relX * direction._x + relZ * direction._y;
        const float32 lateral = MathUtil::abs( relX * direction._y - relZ * direction._x );

        const float32 halfWidth   = hitbox._width * 0.5f;
        const float32 halfHeight  = hitbox._height * 0.5f;
        const float32 thickness   = hitbox._shape == HitboxShape::Capsule ? MathUtil::min( hitbox._width, hitbox._height ) * 0.5f : 0.0f;
        const float32 boxBottom   = origin._y + hitbox._y - halfHeight;
        const float32 boxTop      = origin._y + hitbox._y + halfHeight;
        const bool    bReach      = hitbox._x - halfWidth <= forward + radius && forward - radius <= hitbox._x + halfWidth;
        const bool    bSide       = lateral <= radius + thickness;
        const bool    bHeightBand = boxBottom <= bodyTop && bodyBottom <= boxTop;
        return bReach && bSide && bHeightBand;
    }

    int32 FightingMatch::computeDamage( int32 attacker, float32 baseDamage, bool bComboScaled ) const
    {
        if ( baseDamage <= 0.0f )
            return 0;
        const FighterInstance& fighter  = _arrFighter[attacker];
        const FighterInstance& defender = _arrFighter[1 - attacker];
        float32                scale    = 1.0f;
        if ( bComboScaled )
            scale = FightingMatchInternal::computeJuggleScale( _settings, defender._airHits );
        if ( fighter._bRage == SW_TRUE )
            scale *= _settings._rageDamageScale;
        if ( fighter._heatFrames > 0 )
            scale *= _settings._heatDamageScale;
        return MathUtil::max( 1, static_cast<int32>( baseDamage * scale + 0.5f + FightingMatchInternal::kRoundingSlack ) );
    }

    void FightingMatch::applyDamage( int32 defender, int32 damage )
    {
        FighterInstance& fighter = _arrFighter[defender];
        DepletionUtil::take( fighter._health, damage );
        if ( _settings._bTraining == SW_TRUE && fighter._health < 1 )
            fighter._health = 1; // 훈련: 피해로는 쓰러지지 않는다
    }

    void FightingMatch::gainMeter( int32 player, int32 amount )
    {
        FighterInstance& fighter = _arrFighter[player];
        fighter._meter           = MathUtil::min( _settings._meterMax, fighter._meter + amount );
    }

    void FightingMatch::gainHitMeter( int32 attacker, const FighterMove& move )
    {
        gainMeter( attacker, move._meterGain );
        gainMeter( 1 - attacker, move._meterGain * _settings._meterTakenPercent / constant::ratio::kPercent<int32> ); // 롤백이 같아야 해 정수로만 센다
    }

    void FightingMatch::resolveHits()
    {
        // 두 쪽을 먼저 모두 판정한 뒤 함께 적용한다. 기술은 판정할 때 잡아 둔다 — 맞으면 기술이 끊겨, 적용할 때 지금 기술을 찾으면 뒤쪽 기술이 사라진다(0 번이 늘 이겼다).
        const FighterMove* arrContact[kPlayerCount]    = { nullptr, nullptr };
        bool               arrThrow[kPlayerCount]      = { false, false };
        bool               arrProjectile[kPlayerCount] = { false, false };
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            arrProjectile[player] = testProjectileHit( player );
            if ( testHit( player ) == false )
                continue;
            arrContact[player] = _arrFighter[player].findCurrentMove();
            arrThrow[player]   = arrContact[player]->_height == AttackHeight::Throw;
        }
        // 타격이 먼저다. 둘 다 타격이면 둘 다 맞는다. 닿은 투사체도 타격이다(쏜 기술은 투사체가 기억한다 — 주인의 지금 기술이 아니다).
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            FighterInstance& fighter = _arrFighter[player];
            if ( arrContact[player] != nullptr && arrThrow[player] == false )
                applyHit( player, *arrContact[player], nullptr );
            if ( arrProjectile[player] )
                applyHit( player, fighter._pDef->_listMove[static_cast<size_t>( fighter._projectile._moveIndex )], &fighter._projectile );
        }
        // 잡기는 그다음이다. 타격에 맞아 끊겼으면 들어가지 않고, 잡기끼리는 둘 다 헛친다 — 순서로 정하면 0 번이 늘 잡는다.
        if ( arrThrow[0] && arrThrow[1] )
            return;
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            if ( arrThrow[player] && _arrFighter[player]._state == FighterState::Attacking )
                applyHit( player, *arrContact[player], nullptr );
        }
    }

    void FightingMatch::finishContact( int32 attacker, FighterProjectile* pProjectile, bool bBlocked )
    {
        if ( pProjectile != nullptr )
            *pProjectile = FighterProjectile{};
        else
            _arrFighter[attacker]._timeline.registerContact( bBlocked );
    }

    void FightingMatch::applyHit( int32 attacker, const FighterMove& move, FighterProjectile* pProjectile )
    {
        FighterInstance&     fighter   = _arrFighter[attacker];
        FighterInstance&     other     = _arrFighter[1 - attacker];
        const int32          defender  = 1 - attacker;
        const MoveFrameData& frameData = move;
        // 밀림 · 띄움의 방향은 몸의 타격이면 공격 방향, 투사체면 날아온 방향이다. 투사체는 닿으면 지워지므로 먼저 받아 둔다.
        const float2 direction = pProjectile != nullptr ? float2{ pProjectile->_dirX, pProjectile->_dirZ } : float2{ fighter._dirX, fighter._dirZ };
        const bool   bInCombo  = other._state == FighterState::Juggle || other._state == FighterState::WallSplat || other._state == FighterState::Down;
        const bool   bCanGuard = other._state == FighterState::Neutral || other._state == FighterState::Blockstun;
        const bool   bShield   = isShieldActive( defender );
        // 실드는 가드와 같은 높이 규칙이다 — 선 실드는 상단 · 중단, 앉은 실드는 하단을 받아낸다(공중은 선 것으로 본다).
        const DefenseStance shieldStance = other._posture == FighterPosture::Crouching ? DefenseStance::Crouching : DefenseStance::Standing;
        const DefenseStance guardStance  = bCanGuard ? other._guard : DefenseStance::None;
        const DefenseStance stance       = bShield ? shieldStance : guardStance;
        // 격투의 가드는 자세와 높이만 본다(창 · 게이지 없음 — 규칙 기본값). 칩 피해와 경직은 기술 프레임 데이터가 정한다.
        DefenseState guard;
        guard.setStance( stance );
        DefenseState::Attack attack;
        attack._height            = frameData._height;
        attack._bUnblockable      = frameData._bUnblockable;
        const DefenseType defense = bInCombo ? DefenseType::Hit : guard.resolve( DefenseRules{}, attack, nullptr )._type;
        if ( defense == DefenseType::Evaded )
            return; // 높이가 맞지 않아 헛쳤다(앉은 상대에게 상단 기술이나 잡기). 지속 프레임 동안 다시 판정한다

        const float32 pushX = direction._x * move._pushback;
        const float32 pushZ = direction._y * move._pushback;
        if ( defense == DefenseType::Blocked && bShield )
        {
            // 실드로 받아냈다: 피해 · 경직 · 밀림이 없다. 받아낸 실드 기술은 닿은 것으로 쳐 `onHit` 캔슬 창(반격)을 연다.
            other._timeline.registerContact( false );
            finishContact( attacker, pProjectile, true );
            pushEvent( FightingEvent::Type::Blocked, attacker, 0, frameData._id );
            return;
        }
        if ( defense == DefenseType::Blocked )
        {
            const int32 chip = computeDamage( attacker, frameData._chipDamage, false );
            applyDamage( defender, chip );
            enterState( defender, FighterState::Blockstun, frameData._blockstun );
            other._guard = stance;
            (void)other._hitStop.request( frameData._hitstop );
            other._x += pushX;
            other._z += pushZ;
            clampToStage( defender );
            resetCombo( defender );
            finishContact( attacker, pProjectile, true );
            gainMeter( attacker, move._meterGain );
            pushEvent( FightingEvent::Type::Blocked, attacker, chip, frameData._id );
            return;
        }

        if ( frameData._height == AttackHeight::Throw )
        {
            grabOpponent( attacker, move );
            return;
        }

        const int32 damage = computeDamage( attacker, frameData._damage, bInCombo );
        applyDamage( defender, damage );
        finishContact( attacker, pProjectile, false );
        gainHitMeter( attacker, move );
        (void)other._hitStop.request( frameData._hitstop );
        other._bufferedMove = constant::InvalidIndex::kInt32;
        ++other._comboHits;

        const bool bWallSplat = frameData._bWallSplat == SW_TRUE && isNearWall( defender ) && other._bWallSplatUsed == SW_FALSE;
        if ( other._state == FighterState::Juggle )
        {
            hitAirborneOpponent( attacker, move, direction );
        }
        else if ( other._state == FighterState::WallSplat || other._state == FighterState::Down )
        {
            ++other._airHits; // 벽꽝이나 다운 상태의 추가타도 콤보 감쇠를 이어 간다
        }
        else if ( frameData._bLauncher == SW_TRUE || other._bAirborne == SW_TRUE )
        {
            // 띄우기, 또는 점프 중에 맞아 떨어지는 경우다.
            const bool bLaunch = frameData._bLauncher == SW_TRUE;
            enterState( defender, FighterState::Juggle, 0 );
            other._bAirborne = SW_TRUE;
            other._posture   = FighterPosture::Standing;
            other._velocityY = bLaunch ? _settings._launchVelocity : 0.0f;
            other._gravity   = _settings._gravity;
            other._carryX    = direction._x * _settings._juggleCarrySpeed;
            other._carryZ    = direction._y * _settings._juggleCarrySpeed;
            other._airHits   = 1;
        }
        else if ( bWallSplat )
        {
            other._bWallSplatUsed = SW_TRUE;
            enterState( defender, FighterState::WallSplat, _settings._wallSplatFrames );
            other._airHits = 1;
            pushEvent( FightingEvent::Type::WallSplat, attacker, 0, frameData._id );
        }
        else if ( frameData._bKnockdown == SW_TRUE )
        {
            enterState( defender, FighterState::Down, _settings._downFrames );
        }
        else
        {
            enterState( defender, FighterState::Hitstun, frameData._hitstun );
            other._x += pushX;
            other._z += pushZ;
            clampToStage( defender );
        }
        pushEvent( FightingEvent::Type::Hit, attacker, damage, frameData._id );
    }

    void FightingMatch::grabOpponent( int32 attacker, const FighterMove& move )
    {
        // 잡기에 성공했다. 풀기 입력 창을 열고, 피해는 창이 닫힐 때 준다.
        FighterInstance&     fighter   = _arrFighter[attacker];
        const int32          defender  = 1 - attacker;
        FighterInstance&     other     = _arrFighter[defender];
        const MoveFrameData& frameData = move;
        enterState( defender, FighterState::ThrowBreak, _settings._throwBreakFrames );
        other._breakButtons    = move._breakButtons;
        other._bThrowAttempted = SW_FALSE;
        other._bufferedMove    = constant::InvalidIndex::kInt32;
        fighter._timeline.registerContact( false );
        fighter._state       = FighterState::Throwing;
        fighter._stateFrames = MathUtil::max( 1, frameData._recovery );
        fighter._guard       = DefenseStance::None;
        pushEvent( FightingEvent::Type::ThrowGrab, attacker, 0, frameData._id );
    }

    void FightingMatch::hitAirborneOpponent( int32 attacker, const FighterMove& move, const float2& direction )
    {
        FighterInstance&     other     = _arrFighter[1 - attacker];
        const MoveFrameData& frameData = move;
        if ( move._bScrew && other._bScrewUsed == SW_FALSE )
        {
            // 스크류는 상대를 다시 띄워 멀리 밀어낸다. 한 콤보에 한 번만 쓸 수 있다.
            other._bScrewUsed = SW_TRUE;
            other._velocityY  = _settings._screwVelocity;
            other._carryX     = direction._x * _settings._screwCarrySpeed;
            other._carryZ     = direction._y * _settings._screwCarrySpeed;
            pushEvent( FightingEvent::Type::Screw, attacker, 0, frameData._id );
        }
        else if ( move._bBound && other._bBoundUsed == SW_FALSE )
        {
            other._bBoundUsed = SW_TRUE;
            other._velocityY  = _settings._boundVelocity;
            pushEvent( FightingEvent::Type::Bound, attacker, 0, frameData._id );
        }
        else
        {
            other._velocityY = _settings._juggleHitVelocity * FightingMatchInternal::computeJuggleScale( _settings, other._airHits );
            other._carryX    = direction._x * _settings._juggleCarrySpeed;
            other._carryZ    = direction._y * _settings._juggleCarrySpeed;
        }
        ++other._airHits;
    }

    void FightingMatch::landThrow( int32 defender )
    {
        const int32      attacker = 1 - defender;
        FighterInstance& fighter  = _arrFighter[attacker];
        // 잡은 쪽의 타임라인이 잡은 기술을 들고 있다. 게이지는 잡은 쪽의 지금 기술(`Throwing` 은 기술 인덱스를 버리지 않는다)이 준다.
        const MoveFrameData& frameData = fighter._timeline.getMove();
        const int32          damage    = computeDamage( attacker, frameData._damage, false );
        applyDamage( defender, damage );
        const FighterMove* const pMove = fighter.findCurrentMove();
        if ( pMove != nullptr )
            gainHitMeter( attacker, *pMove );
        enterState( defender, FighterState::Down, _settings._downFrames );
        pushEvent( FightingEvent::Type::ThrowLanded, attacker, damage, frameData._id );
    }

    // ------------------------------------------------------------------------------
    // 라운드
    // ------------------------------------------------------------------------------
    void FightingMatch::updateRoundRules()
    {
        const bool bKo0 = _arrFighter[0]._health <= 0;
        const bool bKo1 = _arrFighter[1]._health <= 0;
        if ( bKo0 || bKo1 )
        {
            if ( bKo0 )
                enterState( 0, FighterState::Knockout, 0 );
            if ( bKo1 )
                enterState( 1, FighterState::Knockout, 0 );
            int32 winner = kDraw;
            if ( bKo0 == false )
                winner = 0;
            else if ( bKo1 == false )
                winner = 1;
            endRound( winner, FightingEvent::Type::Knockout );
            return;
        }

        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            FighterInstance& fighter          = _arrFighter[player];
            const float32    ratio            = static_cast<float32>( fighter._health ) / static_cast<float32>( MathUtil::max( 1, fighter._pDef->_health ) );
            const bool       bShouldEnterRage = fighter._bRage == SW_FALSE && fighter._bRageUsed == SW_FALSE && ratio <= _settings._rageThreshold;
            if ( bShouldEnterRage )
            {
                fighter._bRage = SW_TRUE;
                pushEvent( FightingEvent::Type::RageEntered, player, fighter._health );
            }
        }

        if ( _series.step() != RoundSeriesStepResult::TimeUp )
            return;
        // 시간이 초과되면 체력 비율이 높은 쪽이 이긴다(정수 교차 곱으로 정확히 비교한다).
        const int64 left   = static_cast<int64>( _arrFighter[0]._health ) * MathUtil::max( 1, _arrFighter[1]._pDef->_health );
        const int64 right  = static_cast<int64>( _arrFighter[1]._health ) * MathUtil::max( 1, _arrFighter[0]._pDef->_health );
        int32       winner = kDraw;
        if ( left > right )
            winner = 0;
        else if ( left < right )
            winner = 1;
        endRound( winner, FightingEvent::Type::TimeOut );
    }

    void FightingMatch::endRound( int32 winner, FightingEvent::Type reason )
    {
        pushEvent( reason, winner, 0 );
        _lastRoundWinner = winner;
        // 무승부 라운드는 둘 다 1위라서 둘 다 1승이다. 라운드 중에만 호출되므로 거절되지 않는다.
        const RoundSeriesResult serviceResult = _series.reportRoundWinner( winner == kDraw ? RoundSeries::kNoWinner : winner );
        pushEvent( FightingEvent::Type::RoundEnd, winner, winner );
        if ( serviceResult != RoundSeriesResult::Finished )
            return;
        const int32 matchWinner = getMatchWinner();
        pushEvent( FightingEvent::Type::MatchEnd, matchWinner, matchWinner );
    }

    int32 FightingMatch::getRound() const
    {
        return _series.getPhase() == RoundSeriesPhase::Waiting ? 0 : _series.getRoundIndex() + 1;
    }

    int32 FightingMatch::getMatchWinner() const
    {
        if ( _series.isFinished() == false )
            return constant::InvalidIndex::kInt32;
        return _series.getWinner() == RoundSeries::kNoWinner ? kDraw : _series.getWinner();
    }

    void FightingMatch::pushEvent( FightingEvent::Type type, optional<int32> player, int32 value, const hashed_string& moveID )
    {
        FightingEvent event;
        event._type   = type;
        event._player = player;
        event._value  = value;
        event._moveID = moveID;
        _eventBuffer.push( event );
    }

    void FightingMatch::pollEvents( vector<FightingEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    // ------------------------------------------------------------------------------
    // 롤백 — 입력 1 바이트 · 상태 바이트
    // ------------------------------------------------------------------------------
    uint8 FightingMatch::encodeInput( const InputFrame& frame )
    {
        const uint8 direction = 1 <= frame._direction && frame._direction <= 9 ? frame._direction : 5;
        return static_cast<uint8>( ( frame._buttons & FightingMatchInternal::kButtonMask ) | ( direction << 4 ) );
    }

    InputFrame FightingMatch::decodeInput( uint8 byte )
    {
        InputFrame frame;
        frame._buttons        = static_cast<uint16>( byte & FightingMatchInternal::kButtonMask );
        const uint8 direction = static_cast<uint8>( byte >> 4 );
        frame._direction      = 1 <= direction && direction <= 9 ? direction : 5;
        return frame;
    }

    void FightingMatch::saveState( vector<uint8>& outBuffer ) const
    {
        // 롤백은 프레임마다, 되감아 다시 돌 때마다 상태를 저장한다. 링 슬롯의 버퍼를 이어받아 쓰고 돌려주므로 새로 할당하지 않는다.
        BitWriter  writer{ std::move( outBuffer ) };
        const bool bWritten = LayoutSerializer::write( *this, writer );
        outBuffer           = writer.releaseBytes();
        if ( bWritten == false )
        {
            // 범위 밖 값은 시뮬레이션의 결함이다. 잘라 쓰지 않고, 읽는 쪽이 거절하도록 빈 바이트를 남긴다.
            SW_LOG_ERROR_ID( "FightingMatch.FightingRollbackStateValue", "Fighting rollback state has a value outside its declared range at frame %# - the state is not saved", _frame );
            SW_ASSERT( bWritten );
            outBuffer.clear();
        }
    }

    bool FightingMatch::loadState( const vector<uint8>& buffer )
    {
        const LayoutReadResult result = LayoutSerializer::read( buffer.data(), static_cast<int32>( buffer.size() ), *this );
        if ( result != LayoutReadResult::Ok )
        {
            SW_LOG_WARNING_ID( "FightingMatch.FightingRollbackStateRejected", "Fighting rollback state was rejected (%#) - the match keeps its current state", EnumNameCache::getEnumName( result ) );
            return false;
        }
        completeLoad();
        return true;
    }

    void FightingMatch::serializeState( StateIO& io )
    {
        if ( io.isWriting() )
        {
            // 실패하면 아카이브가 오류 상태가 된다. 세이브를 마무리하는 쪽이 아카이브 상태로 실패를 본다.
            (void)BinarySerializer::serialize( this, *StaticType(), io.getArchive(), SerializeWriteParams::versioned( StaticType()->_metadata->getVersion() ) );
            return;
        }
        // 세이브에 없는 필드(정의 포인터, 설정)는 사본에서 이어진다. 선언된 `Min` · `Max` 와 읽기 검사(이 타입과 값으로 든 고리 버퍼 · 라운드 시리즈의 `ReadValidate`)는
        // 읽기 공통 끝이 본다(`PropertyConstraints::isReadAccepted`).
        if ( io.validate( BinarySerializer::deserialize( this, *StaticType(), io.getArchive(), SerializeReadParams::versioned( StaticType()->_metadata->getVersion(), ReadStrictness::Soft ) ).isRead() ) )
            completeLoad();
    }

    void FightingMatch::validateState( ValidationContext& context ) const
    {
        for ( int32 player = 0; player < kPlayerCount; ++player )
        {
            const FighterInstance& fighter = _arrFighter[player];
            if ( fighter._pDef == nullptr )
            {
                context.addError( "fighter has no definition - initialize the match before loading a state" );
                continue;
            }
            if ( fighter._fighterIDHash != fighter._pDef->_id.getHash() )
                context.addError( "state belongs to another fighter" );
            if ( fighter._health < 0 || fighter._health > fighter._pDef->_health )
                context.addError( "fighter health is outside its definition" );
            if ( MathUtil::abs( fighter._side ) != 1 )
                context.addError( "fighter side is neither left nor right" );
            if ( fighter._state == FighterState::ThrowBreak && _arrFighter[1 - player]._state != FighterState::Throwing )
                context.addError( "a thrown fighter has no thrower" );
            const int32 moveCount   = static_cast<int32>( fighter._pDef->_listMove.size() );
            const int32 stanceCount = static_cast<int32>( fighter._pDef->_listStance.size() );
            const bool  bBadIndex   = fighter._moveIndex >= moveCount || fighter._bufferedMove >= moveCount || fighter._stanceIndex >= stanceCount;
            if ( bBadIndex )
                context.addError( "move or stance index is outside the fighter definition" );
            const int32 weaponCount = static_cast<int32>( fighter._pDef->_listWeapon.size() );
            if ( fighter._weaponIndex >= MathUtil::max( 1, weaponCount ) )
                context.addError( "weapon index is outside the fighter definition" );
            if ( fighter._meter > _settings._meterMax )
                context.addError( "power meter is above the rules" );
            const int32 projectileMove  = fighter._projectile._moveIndex;
            const bool  bProjectileMove = 0 <= projectileMove && projectileMove < moveCount && fighter._pDef->_listMove[static_cast<size_t>( projectileMove )].isProjectile();
            if ( fighter._projectile.isActive() && bProjectileMove == false )
                context.addError( "날아가는 투사체가 그 캐릭터의 투사체 기술을 가리키지 않는다" );
            FighterInstance relinked = fighter; // 붙여 볼 수 있는지만 본다
            if ( FightingMatchInternal::relinkTimeline( relinked ) == false )
                context.addError( "playing timeline does not fit the current move" );
        }
        if ( _series.getParticipantCount() != kPlayerCount )
            context.addError( "round series does not have two participants" );
    }

    void FightingMatch::completeLoad()
    {
        for ( FighterInstance& fighter : _arrFighter )
        {
            [[maybe_unused]] const bool bRelinked = FightingMatchInternal::relinkTimeline( fighter );
            SW_ASSERT( bRelinked ); // validateState 가 같은 함수로 미리 봤다
        }
        _eventBuffer.clear();
    }
} // namespace sw
