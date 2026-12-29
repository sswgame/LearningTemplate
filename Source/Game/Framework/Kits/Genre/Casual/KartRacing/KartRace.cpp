#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartRace.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartTrack.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct KartRaceInternal
        {
            static constexpr float32 kLaneOffsetRatio   = 0.25f;
            static constexpr int32   kAxisQuantizeLimit = 127; ///< 입력 축을 int8 범위로 적는다

            static constexpr float32 kAheadPriority = 100.0f; ///< 빨간 껍질은 바로 앞 순위의 차를 먼저 잡는다

            /** @brief 차 한 대입니다. 경기 걸음 @p raceStep 보다 뒤인 걸음은 거절한다(`getElapsedSince` 가 멈추는 값이다). */
            static void serializeRacer( StateIO& io, int32 racerCount, const KartTrack* pTrack, KartStepCount raceStep, KartRacer& kart )
            {
                int32 driftSide = kart._ai.getDriftSide();
                io.value( kart._motor );
                io.value( driftSide );
                io.value( kart._input._vehicle._throttle );
                io.value( kart._input._vehicle._steer );
                io.flag( kart._input._vehicle._bDriftHeld );
                io.flag( kart._input._vehicle._bBoostPressed );
                io.flag( kart._input._vehicle._bJumpPressed );
                io.flag( kart._input._bUseItem );
                io.flag( kart._input._bGuardItem );
                if ( io.validate( MathUtil::abs( driftSide ) <= 1 ) == false )
                    return;
                if ( io.isReading() )
                    kart._ai.setDriftSide( driftSide );
                io.list( kart._listLapStepCount );
                io.value( kart._itemID );
                io.value( kart._previousPosition );
                io.value( kart._distance );
                io.value( kart._progress );
                io.value( kart._lapStartStep );
                io.value( kart._bestLapTime );
                io.value( kart._finishTime );
                io.value( kart._spinTime );
                io.value( kart._shieldTime );
                io.value( kart._wrongWaySince );
                io.value( kart._itemTakenStep );
                io.value( kart._speedScale );
                io.value( kart._draftTime );
                io.value( kart._throttleTime );
                io.value( kart._slipstreamCount );
                io.value( kart._startBoostCount );
                io.value( kart._spinBoostCount );
                io.value( kart._coinScale );
                io.value( kart._coinCount );
                io.value( kart._lastCoin );
                io.value( kart._guardCount );
                io.value( kart._lap );
                io.value( kart._nextCheckpoint );
                io.value( kart._place );
                io.value( kart._finishPlace );
                io.value( kart._balloonCount );
                io.value( kart._lastBoostPad );
                io.flag( kart._bFinished );
                io.flag( kart._bWrongWay );
                io.flag( kart._bEliminated );
                if ( io.isWriting() )
                    return;
                io.validate( 0 <= kart._place && kart._place <= racerCount && 0 <= kart._finishPlace && kart._finishPlace <= racerCount && 0 <= kart._balloonCount );
                // 체크포인트 수는 문 번호로 바로 쓰인다(`computeProgress`). 트랙 데이터가 바뀐 세이브면 문 밖을 읽는다.
                io.validate( 0 <= kart._nextCheckpoint && kart._nextCheckpoint <= pTrack->getCheckpointCount() && 0 <= kart._lap && kart._lap <= pTrack->getLapCount() + 1 );
                // 비교는 NaN 에서 거짓이다. 기록이 NaN 이면 최고 기록이 줄줄이 깨진다.
                const auto isRecord = []( const optional<float32>& record )
                { return record.has_value() == false || 0.0f <= *record; };
                const auto isReached = [raceStep]( const optional<KartStepCount>& step )
                { return step.has_value() == false || *step <= raceStep; };
                io.validate( isRecord( kart._bestLapTime ) && isRecord( kart._finishTime ) && kart._speedScale > 0.0f );
                io.validate( kart._lapStartStep <= raceStep && isReached( kart._wrongWaySince ) && isReached( kart._itemTakenStep ) );
                // 바퀴를 뒤로 지우면 이번 바퀴 시작에서 마친 바퀴의 걸음을 뺀다. 합이 시작 걸음을 넘으면 0 아래로 돈다.
                uint64 remaining = kart._lapStartStep.getTicks();
                for ( const uint64 lapStepCount : kart._listLapStepCount )
                {
                    if ( io.validate( lapStepCount <= remaining ) == false )
                        return;
                    remaining -= lapStepCount;
                }
            }

            static constexpr float32 kAxisScale    = 127.0f;
            static constexpr int32   kButtonBits   = 4;
            static constexpr int32   kMinBoostBits = 16; ///< 부스트 하나는 가변 길이 수 둘이라 적어도 2 바이트다

            static int8 encodeAxis( float32 value )
            {
                const float32 clamped = MathUtil::clamp( value, -1.0f, 1.0f );
                return MathUtil::roundToInt<int8>( clamped * kAxisScale );
            }

            static float32 decodeAxis( int8 value ) { return static_cast<float32>( value ) / kAxisScale; }

            /** @brief 기록이 없거나 @p lapTime 이 더 빠르면 @p inoutBest 를 바꾸고 true 입니다. */
            static bool keepFaster( optional<float32>& inoutBest, float32 lapTime )
            {
                if ( inoutBest.has_value() && *inoutBest <= lapTime )
                    return false;
                inoutBest = lapTime;
                return true;
            }
        };
    } // namespace

    /**
     * @class KartProjectileQuery
     * @brief 경기의 아이템이 묻는 세계입니다. 유도 대상은 그 차의 자리이고, 맞는 것은 선분 끝에서 수평 거리가 (아이템 반지름 + 차 반지름) 안인 첫 차입니다.
     * @details 들어온 차, 쏜 차의 유예 시간, 1 등 공격의 대상이 아닌 차는 맞지 않는다. 벽은 없다(트랙 밖 판정은 차의 일이다).
     */
    class KartProjectileQuery : public IProjectileWorld
    {
    public:
        explicit KartProjectileQuery( const KartRace& race )
            : _race{ race }
        {
        }

        bool tryGetTargetPoint( const ProjectileState& projectile, float3& outPoint ) const override
        {
            if ( VectorUtil::isValidIndex( _race._listRacer, projectile._target.toIndex() ) == false )
                return false;
            outPoint = _race._listRacer[static_cast<size_t>( projectile._target._value )]._motor.getPosition();
            return true;
        }

        bool sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const override
        {
            // 수평 거리로 끝점만 본다(껍질은 차보다 느리지 않아 끝점이면 충분하다). 선분은 법선이 몸을 정면으로 지났을 때만 쓴다.
            const KartItemFragment* pItem = _race.findKartItem( projectile._defID );
            if ( pItem == nullptr )
                return false;
            const float32 reach = projectile._radius + _race._settings._kartRadius;
            for ( size_t racerIndex = 0; racerIndex < _race._listRacer.size(); ++racerIndex )
            {
                const int32              racer         = static_cast<int32>( racerIndex );
                const ProjectileTargetID racerID       = ProjectileTargetID::fromIndex( racer );
                const KartRacer&         kart          = _race._listRacer[racerIndex];
                const bool               bOwnerGrace   = racerID == projectile._owner && projectile._age < _race._settings._ownerGrace.toSecondsFloat32();
                const bool               bNotTarget    = pItem->_type == KartItemType::LeaderShell && racerID != projectile._target;
                const bool               bSkipHitCheck = kart._bFinished == SW_TRUE || bOwnerGrace || bNotTarget || projectile.hasHit( racerID );
                if ( bSkipHitCheck )
                    continue;
                if ( float3::getHorizontalDistanceSquared( kart._motor.getPosition(), to ) > reach * reach )
                    continue;
                outHit._position = to;
                outHit._normal   = ProjectileHit::makeBodyNormal( to, kart._motor.getPosition(), to - from );
                outHit._other    = racerID;
                outHit._type     = ProjectileHitType::Target;
                return true;
            }
            return false;
        }

    private:
        const KartRace& _race;
    };

    KartRace::KartRace()
        : _listRacer{}
        , _eventBuffer{}
        , _listVehicleEvent{}
        , _settings{}
        , _pTrack{ nullptr }
        , _items{}
        , _pGhost{ nullptr }
        , _ghostRacer{ constant::invalid_index::kInt32 }
    {
    }

    bool KartRace::initialize( const KartRaceRules& settings, const KartTrack& track, const ItemCatalog* pItemCatalog, const KartItemCatalog* pRankTableCatalog,
                               const ProjectileCatalog* pProjectileCatalog )
    {
        const bool bCatalogsGiven = pItemCatalog != nullptr && pRankTableCatalog != nullptr && pProjectileCatalog != nullptr;
        if ( settings._bItems && bCatalogsGiven == false )
        {
            SW_LOG_ERROR_ID( "KartRace.ItemCatalogMissing", "KartRace: refused - items are on but the item catalog (%#), the rank tables (%#) or the projectile catalog (%#) is missing",
                             pItemCatalog != nullptr ? "given" : "missing", pRankTableCatalog != nullptr ? "given" : "missing", pProjectileCatalog != nullptr ? "given" : "missing" );
            return false;
        }
        if ( settings._ai.isSet() == false )
        {
            SW_LOG_ERROR_ID( "KartRace.AISettingsMissing", "KartRace: refused - the AI driving values are not all written" );
            return false;
        }
        const bool bBattleIncomplete = settings._balloonCount > 0 && ( settings._battleTime <= Duration::zero() || settings._bItems == false );
        if ( bBattleIncomplete )
        {
            SW_LOG_ERROR_ID( "KartRace.BattleUnplayable", "KartRace: refused - a battle needs a time limit and items" );
            return false;
        }
        _settings = settings;
        _pTrack   = &track;
        _items.reset();
        if ( bCatalogsGiven )
            _items = ItemSources{ pItemCatalog, pRankTableCatalog, pProjectileCatalog };
        _random.setSeed( settings._seed );
        _timer = FixedStepTimer{ settings._step, constant::time::kDefaultMaxFrameSeconds };
        _listRacer.clear();
        _projectiles = ProjectileSimulation{};
        _projectiles.setPlaneNormal( float3{ 0.0f, 1.0f, 0.0f } ); // 아이템은 수평으로 날고 높이는 트랙을 따른다
        _eventBuffer.clear();
        _listPlaceOrder.clear();
        _listItemBoxTimer.clear();
        _listItemBoxTimer.resize( track.getItemBoxPositions().size() );
        _pGhost     = nullptr;
        _ghostRacer = constant::invalid_index::kInt32;
        _raceStep   = KartStepCount{};
        _countdown.clear();
        _bestLapTime.reset();
        _firstFinishStep.reset();
        _finishedCount   = 0;
        _eliminatedCount = 0;
        _knockoutPerCut  = 0;
        _knockoutStage   = 0;
        _phase           = MatchPhase::Waiting;
        if ( _items.has_value() == false )
            return true;
        // 뽑기 표와 아이템은 다른 파일이라 여기서 대조한다. 날거나 놓이는 아이템은 탄 정의가 운동을 정한다. 없는 탄은 여기서 한 번 알리고, 그 아이템은 써도 나가지 않는다(`useItem`).
        bool bComplete = true;
        for ( const hashed_string& itemID : _items->_pRankTable->getItemIDs() )
        {
            const KartItemFragment* pItem = findKartItem( itemID );
            if ( pItem == nullptr )
            {
                SW_LOG_ERROR_ID( "KartRace.RankTableItemMissing", "Kart rank table names item '%#' that has no <KartItem> fragment in the item catalog - the box never gives it", itemID.c_str() );
                bComplete = false;
                continue;
            }
            if ( pItem->isProjectile() == false || findItemProjectile( *pItem ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "KartRace.ItemProjectileMissing", "Kart item '%#' points at projectile '%#' that is not in the projectile catalog - the item does nothing", itemID.c_str(),
                             pItem->_projectileID.c_str() );
            bComplete = false;
        }
        return bComplete;
    }

    const KartItemFragment* KartRace::findKartItem( const hashed_string& itemID ) const
    {
        return _items.has_value() && itemID.empty() == false ? _items->_pItems->findFragment<KartItemFragment>( itemID ) : nullptr;
    }

    const ProjectileDef* KartRace::findItemProjectile( const KartItemFragment& item ) const
    {
        return item.isProjectile() ? _items->_pProjectiles->find( item._projectileID ) : nullptr;
    }

    expected<int32> KartRace::addRacer( const KinematicVehicleSettings& vehicleSettings, bool bAI )
    {
        const bool bCannotAddRacer = _phase != MatchPhase::Waiting || _pTrack == nullptr || _pTrack->isValid() == false;
        if ( bCannotAddRacer )
            return unexpected( Error{ ErrorType::InvalidArgument, "the race is not waiting or the track is missing" } );
        _listRacer.emplace_back();
        KartRacer& kart    = _listRacer.back();
        kart._baseSettings = vehicleSettings;
        kart._bAI          = bAI ? SW_TRUE : SW_FALSE;
        kart._motor.setSettings( vehicleSettings );
        kart._motor.setGround( _pTrack );
        kart._ai.setSettings( _settings._ai );
        return static_cast<int32>( _listRacer.size() ) - 1;
    }

    void KartRace::setRacerAI( int32 racer, const KartAIRules& settings )
    {
        if ( VectorUtil::isValidIndex( _listRacer, racer ) )
            _listRacer[static_cast<size_t>( racer )]._ai.setSettings( settings );
    }

    void KartRace::setRacerAIControlled( int32 racer, bool bAI )
    {
        if ( VectorUtil::isValidIndex( _listRacer, racer ) == false )
            return;
        KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        if ( ( kart._bAI != SW_FALSE ) == bAI )
            return;
        kart._bAI = bAI ? SW_TRUE : SW_FALSE;
        if ( bAI )
            kart._input = KartRacerInput{}; // 사람이 누르던 값이 남으면 손에 돌려줬을 때 그대로 밟힌다
        else
            kart._ai.reset();
    }

    void KartRace::start()
    {
        const bool bCannotStartRace = _phase != MatchPhase::Waiting || _listRacer.empty() || _pTrack == nullptr;
        if ( bCannotStartRace )
            return;
        // 격자: 결승선 뒤로 두 줄씩, 왼쪽과 오른쪽을 번갈아 세운다.
        const float32 laneOffset = _pTrack->getWidth() * KartRaceInternal::kLaneOffsetRatio;
        for ( size_t racerIndex = 0; racerIndex < _listRacer.size(); ++racerIndex )
        {
            KartRacer&           kart     = _listRacer[racerIndex];
            const int32          row      = static_cast<int32>( racerIndex / 2 );
            const float32        side     = ( racerIndex % 2 ) == 0 ? -laneOffset : laneOffset;
            const float32        distance = -( _settings._gridFirstDistance + _settings._gridRowSpacing * static_cast<float32>( row ) );
            const KartTrackFrame frame    = _pTrack->sample( distance );
            const float3         position = frame.makePoint( side );
            kart._motor.reset( position, OrientationUtil::computeYaw( frame._tangent ) );
            kart._previousPosition = position;
            kart._distance         = _pTrack->project( position )._distance;
            kart._lap              = 0;
            kart._balloonCount     = _settings._balloonCount;
            kart._nextCheckpoint   = _pTrack->getCheckpointCount(); // 출발선 전에는 "체크포인트를 다 지난" 것으로 본다
            kart._ai.reset();
            kart._progress = computeProgress( kart );
        }
        // 격자에 서기 전에 기록을 걸었으면 출발 위치가 틀려 재생이 다른 길로 간다 — 선 자리로 다시 시작한다.
        if ( _pGhost != nullptr )
            startGhostRecording( _ghostRacer, *_pGhost );
        _phase = MatchPhase::Warmup;
        _countdown.start( _settings._countdown );
        _raceStep = KartStepCount{};
        updatePlaces();
        if ( _countdown.isActive() == false )
        {
            _phase = MatchPhase::InProgress;
            pushEvent( KartRaceEvent::Type::RaceStarted, nullopt, nullopt, 0, 0.0f );
        }
    }

    void KartRace::setInput( int32 racer, const KartRacerInput& input )
    {
        if ( VectorUtil::isValidIndex( _listRacer, racer ) == false )
            return;
        // 눌림은 다음 걸음까지 남긴다(프레임 안에 걸음이 없어도 사라지지 않게 하려는 것이다).
        KartRacerInput& stored         = _listRacer[static_cast<size_t>( racer )]._input;
        const uint8     bBoostPressed  = stored._vehicle._bBoostPressed;
        const uint8     bJumpPressed   = stored._vehicle._bJumpPressed;
        const uint8     bUseItem       = stored._bUseItem;
        stored                         = input;
        stored._vehicle._bBoostPressed = input._vehicle._bBoostPressed != SW_FALSE || bBoostPressed != SW_FALSE ? SW_TRUE : SW_FALSE;
        stored._vehicle._bJumpPressed  = input._vehicle._bJumpPressed != SW_FALSE || bJumpPressed != SW_FALSE ? SW_TRUE : SW_FALSE;
        stored._bUseItem               = input._bUseItem != SW_FALSE || bUseItem != SW_FALSE ? SW_TRUE : SW_FALSE;
    }

    int32 KartRace::update( GameSeconds frameTime )
    {
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            step();
        }
        return stepCount;
    }

    void KartRace::step()
    {
        const StepSeconds step{ _settings._step };
        const float32     deltaTime = step.count();
        if ( _phase == MatchPhase::Warmup )
        {
            updateThrottleTime( step );
            _countdown.update( step );
            if ( _countdown.isActive() == false )
            {
                _phase = MatchPhase::InProgress;
                applyStartBoost();
                pushEvent( KartRaceEvent::Type::RaceStarted, nullopt, nullopt, 0, 0.0f );
            }
            return;
        }
        if ( _phase != MatchPhase::InProgress && _phase != MatchPhase::Ended )
            return;
        if ( _phase == MatchPhase::InProgress )
            _raceStep.advance();

        // 1) 차: 입력, 아이템, 러버밴딩, 걸음, 부스트 패드, 진행 순서로 처리한다.
        const int32 racerCount = static_cast<int32>( _listRacer.size() );
        for ( int32 racer = 0; racer < racerCount; ++racer )
        {
            KartRacer&                  kart     = _listRacer[static_cast<size_t>( racer )];
            bool                        bUseItem = false;
            const KinematicVehicleInput input    = resolveInput( racer, bUseItem );
            const bool                  bRecord  = _pGhost != nullptr && racer == _ghostRacer && kart._bFinished == SW_FALSE;
            if ( bUseItem )
                (void)useItem( racer );
            updateRubberBand( racer );
            if ( bRecord )
                _pGhost->record( input, bUseItem ); // 이 걸음에 앞서 건 아이템 부스트가 이 프레임에 적히도록 움직이기 직전에 기록한다

            kart._previousPosition = kart._motor.getPosition();
            kart._motor.update( input, step );
            if ( _pTrack->applyBoostPad( kart._motor, kart._lastBoostPad ) )
                pushEvent( KartRaceEvent::Type::BoostPad, racer, nullopt, kart._lastBoostPad, getRaceTime() );
            if ( const optional<float32> coinScale = _pTrack->collectCoin( kart._motor.getPosition(), kart._lastCoin, kart._coinCount ) )
            {
                kart._coinScale = *coinScale;
                kart.applySpeedScale();
            }
            pushVehicleEvents( racer );

            kart._spinTime.update( step );
            kart._shieldTime.update( step );
            updateProgress( racer );
        }

        // 2) 맞닿음, 상자, 아이템, 순위, 종료 순서로 처리한다.
        updateSpinBoost();
        updateSlipstream( step );
        updateItemBoxes( step );
        updateProjectiles( deltaTime );
        updatePlaces();
        resolveRaceEnd();
    }

    void KartRace::updateThrottleTime( StepSeconds step )
    {
        for ( KartRacer& kart : _listRacer )
        {
            const bool bHeld   = kart._bAI == SW_FALSE && kart._input._vehicle._throttle > 0.5f;
            kart._throttleTime = bHeld ? kart._throttleTime + step.count() : 0.0f;
        }
    }

    void KartRace::applyStartBoost()
    {
        const float32 window = _settings._startWindow.toSecondsFloat32();
        for ( KartRacer& kart : _listRacer )
        {
            const bool bTimed = 0.0f < kart._throttleTime && kart._throttleTime <= window;
            if ( bTimed == false )
                continue;
            boostKart( kart, _settings._startBoost );
            ++kart._startBoostCount;
        }
    }

    void KartRace::updateSlipstream( StepSeconds step )
    {
        constexpr float32 kLineCosine = 0.95f; // 진행 방향에서 약 18 도 안이 "같은 줄" 이다
        const float32     reach       = _settings._slipstreamDistance;
        if ( reach <= 0.0f )
            return;
        for ( KartRacer& kart : _listRacer )
        {
            const float3  position = kart._motor.getPosition();
            const float32 moveX    = position._x - kart._previousPosition._x;
            const float32 moveZ    = position._z - kart._previousPosition._z;
            const float32 moveSq   = moveX * moveX + moveZ * moveZ;
            bool          bDraft   = false;
            for ( const KartRacer& other : _listRacer )
            {
                const float32 gapX   = other._motor.getPosition()._x - position._x;
                const float32 gapZ   = other._motor.getPosition()._z - position._z;
                const float32 gapSq  = gapX * gapX + gapZ * gapZ;
                const float32 along  = gapX * moveX + gapZ * moveZ;
                const bool    bNear  = &other != &kart && gapSq <= reach * reach;
                const bool    bAhead = along > 0.0f && along * along >= kLineCosine * kLineCosine * gapSq * moveSq;
                bDraft               = bDraft || ( bNear && bAhead );
            }
            const bool bRacing = kart._bFinished == SW_FALSE && kart._spinTime.isActive() == false;
            kart._draftTime    = bDraft && bRacing ? kart._draftTime + step.count() : 0.0f;
            if ( kart._draftTime <= 0.0f || kart._draftTime < _settings._slipstreamTime.toSecondsFloat32() )
                continue;
            kart._draftTime = 0.0f;
            boostKart( kart, _settings._slipstreamBoost );
            ++kart._slipstreamCount;
        }
    }

    void KartRace::pushVehicleEvents( int32 racer )
    {
        using VehicleType = KinematicVehicleEvent::Type;
        _listVehicleEvent.clear();
        _listRacer[static_cast<size_t>( racer )]._motor.pollEvents( _listVehicleEvent );
        for ( const KinematicVehicleEvent& event : _listVehicleEvent )
        {
            switch ( event._type )
            {
                case VehicleType::DriftTierReached:
                {
                    pushEvent( KartRaceEvent::Type::DriftCharged, racer, nullopt, event._value, getRaceTime() );
                    break;
                }
                case VehicleType::MiniTurbo:
                {
                    pushEvent( KartRaceEvent::Type::MiniTurbo, racer, nullopt, event._value, getRaceTime() );
                    break;
                }
                case VehicleType::Landed:
                {
                    pushEvent( KartRaceEvent::Type::Landed, racer, nullopt, 0, getRaceTime() );
                    break;
                }
                default: // 드리프트의 시작 · 끝과 부스트 상태는 차(`getMotor`)가 들고, 부스트 패드 · 아이템 · 미니터보는 저마다 알린다. 경기 트랙에는 레일이 없다
                {
                    break;
                }
            }
        }
    }

    KinematicVehicleInput KartRace::resolveInput( int32 racer, bool& bOutUseItem )
    {
        KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        bOutUseItem     = false;
        const bool bOut = isBattle() && kart._bFinished == SW_TRUE; // 빠진 차는 선다
        if ( bOut || kart._spinTime.isActive() )
        {
            kart._input = KartRacerInput{}; // 도는 동안의 눌림은 버린다
            return KinematicVehicleInput{};
        }
        if ( kart._bAI != SW_FALSE )
        {
            KartAIContext context;
            context._bHasItem             = kart._itemID.empty() ? SW_FALSE : SW_TRUE;
            context._itemHeldTime         = kart._itemTakenStep.has_value() ? _raceStep.getElapsedSince( *kart._itemTakenStep, StepSeconds{ _settings._step } ).count() : 0.0f;
            context._bShielded            = kart._shieldTime.isActive() ? SW_TRUE : SW_FALSE;
            const KartItemFragment* pItem = findKartItem( kart._itemID );
            if ( pItem != nullptr )
                context._itemType = pItem->_type;
            const optional<int32> ahead  = findRacerAtPlace( kart._place - 1 );
            const optional<int32> behind = findRacerAtPlace( kart._place + 1 );
            if ( ahead.has_value() )
                context._gapAhead = _listRacer[static_cast<size_t>( *ahead )]._progress - kart._progress;
            if ( behind.has_value() )
                context._gapBehind = kart._progress - _listRacer[static_cast<size_t>( *behind )]._progress;
            bOutUseItem = kart._ai.shouldUseItem( context );
            return kart._ai.updateInput( *_pTrack, kart._motor, kart._distance );
        }
        // 사람은 양자화한 입력으로 달린다(고스트와 락스텝이 같은 경로를 내게 하려는 것이다).
        const KinematicVehicleInput input   = KartGhost::quantizeInput( kart._input._vehicle );
        bOutUseItem                         = kart._input._bUseItem != SW_FALSE;
        kart._input._vehicle._bBoostPressed = SW_FALSE;
        kart._input._vehicle._bJumpPressed  = SW_FALSE;
        kart._input._bUseItem               = SW_FALSE;
        return input;
    }

    void KartRace::updateProgress( int32 racer )
    {
        KartRacer&                kart       = _listRacer[static_cast<size_t>( racer )];
        const float3&             position   = kart._motor.getPosition();
        const KartTrackProjection projection = _pTrack->project( position, kart._distance, _settings._projectionRange );
        kart._distance                       = projection._distance;

        // 문: 다음 체크포인트(앞), 지난 체크포인트(뒤), 결승선 순서로 확인한다.
        const int32 checkpointCount = _pTrack->getCheckpointCount();
        // 한 걸음에 여러 문을 지날 수 있다(가까이 놓인 문, 같은 자리의 문). 하나만 세면 뒤의 문은 다시 지날 길이 없어 그 바퀴를 끝낼 수 없다.
        bool       bPassedForward  = false;
        const auto passCheckpoints = [&]
        {
            while ( kart._nextCheckpoint < checkpointCount && _pTrack->computeGateCrossing( kart._nextCheckpoint + 1, kart._previousPosition, position ) > 0 )
            {
                ++kart._nextCheckpoint;
                bPassedForward = true;
            }
        };
        passCheckpoints();
        if ( bPassedForward == false ) // 뒤로 세는 반복은 이 값을 바꾸지 않는다
        {
            while ( kart._nextCheckpoint > 0 && _pTrack->computeGateCrossing( kart._nextCheckpoint, kart._previousPosition, position ) < 0 )
            {
                --kart._nextCheckpoint;
            }
        }
        const int32 finishCrossing         = _pTrack->computeGateCrossing( 0, kart._previousPosition, position );
        const bool  bCrossedFinishBackward = finishCrossing < 0 && kart._nextCheckpoint == 0 && kart._lap > 0 && kart._bFinished == SW_FALSE;
        if ( finishCrossing > 0 )
        {
            if ( kart._nextCheckpoint >= checkpointCount )
            {
                finishLap( racer );
                passCheckpoints(); // 결승선 바로 뒤의 문도 같은 걸음에 지난다
            }
            else
            {
                pushEvent( KartRaceEvent::Type::CheckpointMissed, racer, nullopt, kart._nextCheckpoint, getRaceTime() );
            }
        }
        else if ( bCrossedFinishBackward )
        {
            // 결승선을 뒤로 넘었다. 바퀴를 되돌리고 그 바퀴 기록을 지운다.
            --kart._lap;
            kart._nextCheckpoint = checkpointCount;
            if ( kart._listLapStepCount.empty() == false && kart._lap >= 1 )
            {
                // 지운 바퀴의 시작으로 돌아간다. 마친 바퀴들의 걸음 합은 그 바퀴를 연 걸음을 넘지 않는다.
                kart._lapStartStep = KartStepCount{ kart._lapStartStep.getTicks() - kart._listLapStepCount.back() };
                kart._listLapStepCount.pop_back();
                kart._bestLapTime.reset();
                for ( const uint64 lapStepCount : kart._listLapStepCount )
                {
                    (void)KartRaceInternal::keepFaster( kart._bestLapTime, toSeconds( lapStepCount ) );
                }
                // 경기 최고 기록도 다시 센다. 지운 바퀴가 최고 기록으로 남으면 차 기록과 어긋난다.
                _bestLapTime.reset();
                for ( const KartRacer& other : _listRacer )
                {
                    if ( other._bestLapTime.has_value() )
                        (void)KartRaceInternal::keepFaster( _bestLapTime, *other._bestLapTime );
                }
            }
            pushEvent( KartRaceEvent::Type::LapRevoked, racer, nullopt, kart._lap, getRaceTime() );
        }

        // 역주행: 트랙 방향 속도가 계속 음수이면 역주행이다.
        const float3& velocity   = kart._motor.getVelocity();
        const float32 alongSpeed = velocity._x * projection._tangent._x + velocity._z * projection._tangent._z;
        if ( alongSpeed < -_settings._wrongWaySpeed && kart._spinTime.isActive() == false )
        {
            if ( kart._wrongWaySince.has_value() == false )
                kart._wrongWaySince = _raceStep;
            const GameSeconds wrongWayTime = _raceStep.getElapsedSince( *kart._wrongWaySince, StepSeconds{ _settings._step } );
            if ( kart._bWrongWay == SW_FALSE && wrongWayTime.count() >= _settings._wrongWayDelay.toSecondsFloat32() )
            {
                kart._bWrongWay = SW_TRUE;
                pushEvent( KartRaceEvent::Type::WrongWay, racer, nullopt, 1, getRaceTime() );
            }
        }
        else
        {
            kart._wrongWaySince.reset(); // 이어서 거꾸로 달린 시간이다 - 벽에 튕겨 잠깐씩 뒤로 밀린 것이 쌓이면 안 된다
            if ( alongSpeed > _settings._wrongWaySpeed && kart._bWrongWay == SW_TRUE )
            {
                kart._bWrongWay = SW_FALSE;
                pushEvent( KartRaceEvent::Type::WrongWay, racer, nullopt, 0, getRaceTime() );
            }
        }
        kart._progress = computeProgress( kart );
        // 진행값을 갱신한 뒤에 정한다(뒤 차를 진행값으로 가른다). 바퀴 · 체크포인트를 방금 넘지 않았으면 같은 단계라 아무 일도 없다.
        applyKnockout( computeKnockoutStage( kart ) );
    }

    int32 KartRace::computeKnockoutStage( const KartRacer& kart ) const
    {
        if ( _pTrack->getDef()._bCheckpointKnockout == false )
            return kart._lap - 1;
        return ( kart._lap - 1 ) * ( _pTrack->getCheckpointCount() + 1 ) + kart._nextCheckpoint;
    }

    void KartRace::finishLap( int32 racer )
    {
        KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        if ( kart._bFinished == SW_TRUE )
            return;
        if ( kart._lap >= 1 )
        {
            const uint64  lapStepCount = _raceStep.getStepsSince( kart._lapStartStep );
            const float32 lapTime      = toSeconds( lapStepCount );
            kart._listLapStepCount.push_back( lapStepCount );
            (void)KartRaceInternal::keepFaster( kart._bestLapTime, lapTime );
            pushEvent( KartRaceEvent::Type::LapCompleted, racer, nullopt, kart._lap, lapTime );
            if ( KartRaceInternal::keepFaster( _bestLapTime, lapTime ) )
                pushEvent( KartRaceEvent::Type::NewBestLap, racer, nullopt, kart._lap, lapTime );
        }
        ++kart._lap;
        kart._nextCheckpoint = 0;
        kart._lapStartStep   = _raceStep;
        if ( kart._lap > _pTrack->getLapCount() && isBattle() == false ) // 배틀은 바퀴로 끝나지 않는다
        {
            finishRacer( racer );
            return;
        }
        if ( kart._lap == _pTrack->getLapCount() )
            pushEvent( KartRaceEvent::Type::FinalLap, racer, nullopt, kart._lap, getRaceTime() );
    }

    bool KartRace::setKnockoutPerCut( int32 countPerCut )
    {
        const bool bBeforeStart = _phase == MatchPhase::Waiting || _phase == MatchPhase::Warmup;
        const bool bRefused     = countPerCut < 0 || isBattle(); // 배틀의 탈락은 풍선이 정한다
        if ( bBeforeStart == false || bRefused )
            return false;
        _knockoutPerCut = countPerCut;
        return true;
    }

    void KartRace::applyKnockout( int32 completedStage )
    {
        const int32 stagesPerLap = _pTrack->getDef()._bCheckpointKnockout ? _pTrack->getCheckpointCount() + 1 : 1;
        // 마지막 단계(결승)는 탈락이 아니라 순위로 끝낸다.
        const bool bNewStage = _knockoutStage < completedStage && completedStage < _pTrack->getLapCount() * stagesPerLap;
        if ( _knockoutPerCut <= 0 || bNewStage == false )
            return;
        const int32 racerCount = static_cast<int32>( _listRacer.size() );
        const int32 survivors  = MathUtil::max( 1, racerCount - _knockoutPerCut * completedStage );
        int32       passed     = 0;
        for ( const KartRacer& kart : _listRacer )
        {
            if ( kart._bEliminated == SW_FALSE && computeKnockoutStage( kart ) >= completedStage )
                ++passed;
        }
        if ( passed < survivors )
            return;
        _knockoutStage = completedStage;
        // 처진 차를 뒤부터 꼴찌 순위에 채운다. 진행값이 같으면 번호가 큰 차가 뒤다(결정적).
        for ( ;; )
        {
            optional<int32> last;
            for ( int32 racer = 0; racer < racerCount; ++racer )
            {
                const KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
                if ( kart._bFinished == SW_TRUE || computeKnockoutStage( kart ) >= completedStage )
                    continue;
                if ( last.has_value() == false || kart._progress <= _listRacer[static_cast<size_t>( *last )]._progress )
                    last = racer;
            }
            if ( last.has_value() == false )
                break;
            eliminateRacer( *last );
        }
    }

    void KartRace::finishRacer( int32 racer )
    {
        KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        if ( kart._bFinished == SW_TRUE )
            return;
        kart._bFinished   = SW_TRUE;
        kart._finishPlace = ++_finishedCount;
        kart._finishTime  = getRaceTime();
        if ( _firstFinishStep.has_value() == false )
            _firstFinishStep = _raceStep;
        if ( _pGhost != nullptr && racer == _ghostRacer )
            _pGhost->setFinishTime( getRaceTime() );
        pushEvent( KartRaceEvent::Type::Finished, racer, nullopt, kart._finishPlace, getRaceTime() );
    }

    void KartRace::eliminateRacer( int32 racer )
    {
        KartRacer& kart   = _listRacer[static_cast<size_t>( racer )];
        kart._bFinished   = SW_TRUE;
        kart._bEliminated = SW_TRUE;
        kart._finishPlace = static_cast<int32>( _listRacer.size() ) - _eliminatedCount;
        ++_eliminatedCount;
        pushEvent( KartRaceEvent::Type::Finished, racer, nullopt, kart._finishPlace, getRaceTime() );
    }

    float32 KartRace::computeProgress( const KartRacer& kart ) const
    {
        const float32 length          = _pTrack->getLength();
        const int32   checkpointCount = _pTrack->getCheckpointCount();
        // 지금 있어야 할 두 문 사이로 자른다. 문을 건너뛴 차는 다음 문보다 앞설 수 없다.
        const float32 lower = kart._nextCheckpoint <= 0 ? 0.0f : _pTrack->getGate( kart._nextCheckpoint )._distance;
        const float32 upper = kart._nextCheckpoint >= checkpointCount ? length : _pTrack->getGate( kart._nextCheckpoint + 1 )._distance;
        const float32 along = MathUtil::clamp( kart._distance, lower, upper );
        return static_cast<float32>( kart._lap - 1 ) * length + along;
    }

    void KartRace::boostKart( KartRacer& kart, Duration duration )
    {
        kart._motor.startBoost( duration );
        const bool bRecord = _pGhost != nullptr && &kart - _listRacer.data() == _ghostRacer && kart._bFinished == SW_FALSE;
        if ( bRecord )
            _pGhost->recordBoost( duration );
    }

    void KartRace::updateSpinBoost()
    {
        const float32 reach = _settings._kartRadius * 2.0f;
        for ( size_t first = 0; first < _listRacer.size(); ++first )
        {
            for ( size_t second = first + 1; second < _listRacer.size(); ++second )
            {
                KartRacer& left  = _listRacer[first];
                KartRacer& right = _listRacer[second];
                if ( left._bFinished == SW_TRUE || right._bFinished == SW_TRUE )
                    continue;
                if ( float3::getDistance( left._motor.getPosition(), right._motor.getPosition() ) > reach )
                    continue;
                for ( KartRacer* const pKart : { &left, &right } )
                {
                    const KartSurfaceZoneDef* const pZone = _pTrack->findZoneAt( pKart->_motor.getPosition(), KartZoneType::AntiGravity );
                    if ( pZone == nullptr || pKart->_motor.isBoosting() )
                        continue;
                    boostKart( *pKart, pZone->_spinBoost );
                    ++pKart->_spinBoostCount;
                }
            }
        }
    }

    void KartRace::updateItemBoxes( StepSeconds step )
    {
        const vector<float3>& listBox = _pTrack->getItemBoxPositions();
        for ( size_t boxIndex = 0; boxIndex < _listItemBoxTimer.size(); ++boxIndex )
        {
            if ( _listItemBoxTimer[boxIndex].isActive() )
            {
                _listItemBoxTimer[boxIndex].update( step );
                continue;
            }
            if ( _settings._bItems == false )
                continue;
            const float32 reach = _settings._itemBoxRadius + _settings._kartRadius;
            for ( size_t racerIndex = 0; racerIndex < _listRacer.size(); ++racerIndex )
            {
                KartRacer& kart = _listRacer[racerIndex];
                if ( kart._bFinished == SW_TRUE || float3::getHorizontalDistanceSquared( kart._motor.getPosition(), listBox[boxIndex] ) > reach * reach )
                    continue;
                // 상자는 들고 있어도 깨진다. 빈 손이면 순위 테이블로 뽑는다.
                _listItemBoxTimer[boxIndex].start( _settings._itemBoxRespawn );
                hashed_string itemID;
                if ( kart._itemID.empty() )
                {
                    const hashed_string rolled = _items->_pRankTable->rollItem( kart._place, static_cast<int32>( _listRacer.size() ), _random );
                    if ( findKartItem( rolled ) != nullptr )
                    {
                        kart._itemID        = rolled;
                        kart._itemTakenStep = _raceStep;
                        itemID              = rolled;
                    }
                }
                pushEvent( KartRaceEvent::Type::ItemBoxTaken, static_cast<int32>( racerIndex ), nullopt, static_cast<int32>( boxIndex ), getRaceTime() );
                _eventBuffer.getLast()._itemID = itemID;
                break;
            }
        }
    }

    void KartRace::giveItem( int32 racer, const hashed_string& itemID )
    {
        if ( VectorUtil::isValidIndex( _listRacer, racer ) == false )
            return;
        KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        kart._itemID    = itemID;
        kart._itemTakenStep.reset();
        if ( itemID.empty() == false )
            kart._itemTakenStep = _raceStep;
    }

    bool KartRace::useItem( int32 racer )
    {
        const bool bItemUser = VectorUtil::isValidIndex( _listRacer, racer ) && _items.has_value();
        if ( bItemUser == false || _phase != MatchPhase::InProgress )
            return false;
        KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        if ( kart._bFinished == SW_TRUE ) // 들어온 차는 경기 밖이다 — 남은 차를 맞히지 않는다
            return false;
        const KartItemFragment* pItem = findKartItem( kart._itemID );
        if ( pItem == nullptr )
            return false;
        const ProjectileDef* pProjectile = findItemProjectile( *pItem );
        if ( pItem->isProjectile() && pProjectile == nullptr )
            return false; // 없는 탄은 `initialize` 가 알렸다. 아이템은 그대로 든다
        const hashed_string itemID = kart._itemID;
        kart._itemID               = hashed_string{};
        kart._itemTakenStep.reset();
        pushEvent( KartRaceEvent::Type::ItemUsed, racer, nullopt, static_cast<int32>( pItem->_type ), getRaceTime() );
        _eventBuffer.getLast()._itemID = itemID;

        // 아이템은 공통 발사체다. 운동(속력 · 유도 · 반지름 · 수명 · 폭발 반지름)은 아이템의 탄 정의이고, 정의 id 는 반응을 찾는 아이템 id 다.
        // 수정자가 없어 탄 값 그대로라 쓸 때 푼다. 평면(법선 Y)에 묶여 −Y 중력은 의미가 없으므로 넘기지 않는다.
        const float3    forward    = kart._motor.computeForward();
        const float3&   position   = kart._motor.getPosition();
        const float3    flat       = float3{ forward._x, 0.0f, forward._z };
        ProjectileState projectile = pProjectile != nullptr ? ProjectileState::launch( ResolvedShot::resolve( *pProjectile, {}, {} ), position, flat, 0.0f ) : ProjectileState{};
        projectile._defID          = itemID;
        projectile._owner          = ProjectileTargetID::fromIndex( racer );
        const float32 launch       = _settings._kartRadius + projectile._radius + 0.5f;
        projectile._position       = float3{ position._x + forward._x * launch, position._y, position._z + forward._z * launch };
        switch ( pItem->_type )
        {
            case KartItemType::Banana:
            {
                projectile._velocity = float3{};
                projectile._turnRate = 0.0f;
                projectile._position = float3{ position._x - forward._x * _settings._dropBehindDistance, position._y,
                                               position._z - forward._z * _settings._dropBehindDistance };
                (void)_projectiles.spawn( projectile ); // 탄 id 는 쓰지 않는다
                break;
            }
            case KartItemType::GreenShell:
            {
                (void)_projectiles.spawn( projectile );
                break;
            }
            case KartItemType::RedShell:
            {
                projectile._target = ProjectileTargetID::fromIndex( pickHomingShellTarget( racer ) ); // 못 고르면 곧게 나간다
                (void)_projectiles.spawn( projectile );
                break;
            }
            case KartItemType::LeaderShell:
            {
                projectile._target = ProjectileTargetID::fromIndex( findLeaderInRace() );
                (void)_projectiles.spawn( projectile );
                break;
            }
            case KartItemType::Booster:
            {
                boostKart( kart, pItem->_boostTime );
                break;
            }
            case KartItemType::Shield:
            {
                kart._shieldTime.start( pItem->_shieldTime );
                break;
            }
        }
        return true;
    }

    optional<int32> KartRace::findLeaderInRace() const
    {
        // 들어온 차는 맞지 않는다(`applyHit`). 1 등을 그대로 쫓으면 첫 결승 뒤의 공격은 아무도 맞히지 못하고 떠돈다.
        for ( const int32 racer : _listPlaceOrder )
        {
            if ( _listRacer[static_cast<size_t>( racer )]._bFinished == SW_FALSE )
                return racer;
        }
        return nullopt;
    }

    optional<int32> KartRace::pickHomingShellTarget( int32 owner ) const
    {
        // 기반 록온: 앞쪽 원뿔 안의 차를 고르되, 바로 앞 순위의 차에 큰 우선도를 준다(없으면 원뿔 안에서 가장 좋은 차, 그것도 없으면 곧게 나간다).
        const KartRacer&        shooter = _listRacer[static_cast<size_t>( owner )];
        const optional<int32>   ahead   = findRacerAtPlace( shooter._place - 1 );
        vector<LockOnCandidate> listCandidate;
        for ( size_t racerIndex = 0; racerIndex < _listRacer.size(); ++racerIndex )
        {
            if ( static_cast<int32>( racerIndex ) == owner || _listRacer[racerIndex]._bFinished == SW_TRUE )
                continue;
            LockOnCandidate candidate;
            candidate._position = _listRacer[racerIndex]._motor.getPosition();
            candidate._id       = static_cast<uint64>( racerIndex ) + 1;
            candidate._priority = ahead == static_cast<int32>( racerIndex ) ? KartRaceInternal::kAheadPriority : 0.0f;
            listCandidate.push_back( candidate );
        }
        LockOnRules lockSettings;
        lockSettings._maxDistance   = _settings._redShellLockDistance;
        lockSettings._breakDistance = _settings._redShellLockDistance;
        lockSettings._maxAngle      = _settings._redShellLockAngle;
        LockOnSelector selector;
        selector.setSettings( lockSettings );
        const uint64 picked = selector.pickBest( shooter._motor.getPosition(), shooter._motor.computeForward(), listCandidate );
        return picked == 0 ? nullopt : optional<int32>( static_cast<int32>( picked - 1 ) );
    }

    void KartRace::updateProjectiles( float32 deltaTime )
    {
        if ( _items.has_value() == false )
            return;
        // 걸음 전: 카탈로그에서 빠진 아이템은 끝내고, 1등 공격은 항상 지금의 1등을 쫓는다.
        for ( ProjectileState& projectile : _projectiles.getMutableProjectiles() )
        {
            const KartItemFragment* pItem = findKartItem( projectile._defID );
            if ( pItem == nullptr )
                projectile._bAlive = SW_FALSE;
            else if ( pItem->_type == KartItemType::LeaderShell )
                projectile._target = ProjectileTargetID::fromIndex( findLeaderInRace() );
        }
        _projectiles.removeDead();

        // 걸음: 수명 · 유도 · 이동 · 맞음(쏜 차의 유예 · 1등 공격의 대상만)은 공통 시뮬레이션이 한다.
        const KartProjectileQuery      query( *this );
        const vector<ProjectileEvent>& listEvent = _projectiles.step( deltaTime, query );

        // 걸음 뒤: 날아가는 아이템은 트랙 높이를 따르고(바나나는 놓인 자리), 맞은 아이템은 효과를 준다.
        for ( ProjectileState& projectile : _projectiles.getMutableProjectiles() )
        {
            if ( projectile._velocity.getLengthSquared() > 0.0f )
                projectile._position._y = _pTrack->sampleHeight( projectile._position._x, projectile._position._z );
        }
        for ( const ProjectileEvent& event : listEvent )
        {
            const KartItemFragment* pItem = findKartItem( event._projectile._defID );
            if ( event._type != ProjectileEvent::Type::Hit || pItem == nullptr )
                continue;
            if ( pItem->_type == KartItemType::LeaderShell )
                explode( event._projectile, *pItem );
            else
                (void)applyHit( event._hit._other.toIndex(), event._projectile._owner.toIndex(), event._projectile._defID, *pItem ); // 방어막이 막으면 false 이며, 맞지 않았을 뿐이다
        }
    }

    void KartRace::explode( const ProjectileState& projectile, const KartItemFragment& item )
    {
        const float32 reach = projectile._blastRadius + _settings._kartRadius;
        for ( size_t racerIndex = 0; racerIndex < _listRacer.size(); ++racerIndex )
        {
            const int32 racer    = static_cast<int32>( racerIndex );
            const bool  bTarget  = ProjectileTargetID::fromIndex( racer ) == projectile._target;
            const bool  bInBlast = float3::getHorizontalDistanceSquared( _listRacer[racerIndex]._motor.getPosition(), projectile._position ) <= reach * reach;
            if ( bTarget || bInBlast )
                (void)applyHit( racer, projectile._owner.toIndex(), projectile._defID, item ); // 방어막이 막으면 false 이며, 맞지 않았을 뿐이다
        }
    }

    bool KartRace::isGuarding( const KartRacer& kart ) const
    {
        const KartItemFragment* pItem    = findKartItem( kart._itemID );
        const bool              bHolding = kart._bAI == SW_FALSE && kart._input._bGuardItem != SW_FALSE;
        if ( pItem == nullptr || bHolding == false )
            return false;
        const bool bShell = pItem->_type == KartItemType::GreenShell || pItem->_type == KartItemType::RedShell;
        return bShell || pItem->_type == KartItemType::Banana;
    }

    bool KartRace::applyHit( int32 victim, int32 attacker, const hashed_string& itemID, const KartItemFragment& def )
    {
        if ( VectorUtil::isValidIndex( _listRacer, victim ) == false )
            return false;
        KartRacer& kart = _listRacer[static_cast<size_t>( victim )];
        if ( kart._bFinished == SW_TRUE )
            return false;
        if ( kart._shieldTime.isActive() && def._bIgnoresShield == SW_FALSE )
        {
            kart._shieldTime.clear();
            pushEvent( KartRaceEvent::Type::ShieldBlocked, victim, attacker, 0, getRaceTime() );
            _eventBuffer.getLast()._itemID = itemID;
            return false;
        }
        if ( isGuarding( kart ) && def._bIgnoresShield == SW_FALSE )
        {
            kart._itemID = hashed_string{};
            kart._itemTakenStep.reset();
            ++kart._guardCount;
            pushEvent( KartRaceEvent::Type::ShieldBlocked, victim, attacker, 0, getRaceTime() );
            _eventBuffer.getLast()._itemID = itemID;
            return false;
        }
        // 감속은 충격으로 처리하므로 차의 드리프트가 보상 없이 끊긴다.
        const float3& velocity = kart._motor.getVelocity();
        const float32 cut      = 1.0f - MathUtil::saturate( def._hitSpeedScale );
        kart._motor.addImpulse( float3{ -velocity._x * cut, 0.0f, -velocity._z * cut } );
        kart._spinTime.extendTo( def._spinTime );
        pushEvent( KartRaceEvent::Type::Hit, victim, attacker, static_cast<int32>( def._type ), getRaceTime() );
        _eventBuffer.getLast()._itemID = itemID;
        if ( isBattle() && --kart._balloonCount <= 0 )
            eliminateRacer( victim );
        return true;
    }

    void KartRace::updatePlaces()
    {
        const int32 racerCount = static_cast<int32>( _listRacer.size() );
        _listPlaceOrder.resize( static_cast<size_t>( racerCount ) );
        for ( int32 racer = 0; racer < racerCount; ++racer )
        {
            _listPlaceOrder[static_cast<size_t>( racer )] = racer;
        }
        // 들어온 차는 들어온 순서로, 나머지는 진행값 순으로 정렬한다. 같으면 번호 순이다(결정적).
        VectorUtil::sort<SortStability::Stable>( _listPlaceOrder, [this]( int32 lhs, int32 rhs )
        {
            const KartRacer& left  = _listRacer[static_cast<size_t>( lhs )];
            const KartRacer& right = _listRacer[static_cast<size_t>( rhs )];
            // 탈락한 차는 달리는 차 뒤다(순위는 이미 꼴찌부터 정해졌다).
            if ( left._bEliminated != right._bEliminated )
                return right._bEliminated == SW_TRUE;
            if ( left._balloonCount != right._balloonCount )
                return left._balloonCount > right._balloonCount; // 레이스는 모두 0 이다
            if ( left._finishPlace > 0 || right._finishPlace > 0 )
            {
                if ( left._finishPlace > 0 && right._finishPlace > 0 )
                    return left._finishPlace < right._finishPlace;
                return left._finishPlace > 0;
            }
            return left._progress > right._progress;
        } );
        for ( int32 place = 0; place < racerCount; ++place )
        {
            KartRacer&  kart     = _listRacer[static_cast<size_t>( _listPlaceOrder[static_cast<size_t>( place )] )];
            const int32 newPlace = place + 1;
            if ( kart._place != newPlace )
            {
                const bool bAnnounce = kart._place != 0 && _phase == MatchPhase::InProgress;
                kart._place          = newPlace;
                if ( bAnnounce )
                    pushEvent( KartRaceEvent::Type::PlaceChanged, _listPlaceOrder[static_cast<size_t>( place )], nullopt, newPlace, getRaceTime() );
            }
        }
    }

    float32 KartRace::computeRubberBandScale( int32 racer ) const
    {
        const bool bRubberBandDisabled = VectorUtil::isValidIndex( _listRacer, racer ) == false || _settings._bRubberBand == false || _settings._rubberBandDistance <= 0.0f;
        if ( bRubberBandDisabled )
            return 1.0f;
        const KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        if ( kart._bAI == SW_FALSE || kart._bFinished == SW_TRUE )
            return 1.0f;
        float32 leaderProgress    = kart._progress;
        float32 bestHumanProgress = MathUtil::kMinFloat;
        for ( const KartRacer& other : _listRacer )
        {
            leaderProgress = MathUtil::max( leaderProgress, other._progress );
            if ( other._bAI == SW_FALSE )
                bestHumanProgress = MathUtil::max( bestHumanProgress, other._progress );
        }
        // 뒤처진 AI 는 1등과 벌어진 만큼 빨라지고, 사람보다 앞선 AI 1등은 조금 느려진다.
        const float32 behind = leaderProgress - kart._progress;
        if ( behind > 0.0f )
            return 1.0f + _settings._rubberBandMaxBonus * MathUtil::saturate( behind / _settings._rubberBandDistance );
        const bool bHumanBehind = MathUtil::kMinFloat < bestHumanProgress && bestHumanProgress < kart._progress;
        if ( bHumanBehind )
            return 1.0f - _settings._rubberBandLeadPenalty * MathUtil::saturate( ( kart._progress - bestHumanProgress ) / _settings._rubberBandDistance );
        return 1.0f;
    }

    void KartRace::updateRubberBand( int32 racer )
    {
        KartRacer&    kart  = _listRacer[static_cast<size_t>( racer )];
        const float32 scale = computeRubberBandScale( racer );
        if ( scale == kart._speedScale )
            return;
        kart._speedScale = scale;
        kart.applySpeedScale();
    }

    void KartRace::resolveRaceEnd()
    {
        if ( _phase != MatchPhase::InProgress )
            return;
        const int32 racerCount = static_cast<int32>( _listRacer.size() );
        const bool  bBattle    = isBattle();
        // 배틀은 혼자 남거나 시간이 다 되면 끝난다. 레이스는 모두 들어오거나 1등 뒤 시한이 지나면 끝난다.
        const bool bDecided  = getFinishedCount() >= ( bBattle ? racerCount - 1 : racerCount );
        const bool bTimedOut = bBattle ? getRaceTime() >= _settings._battleTime.toSecondsFloat32()
                                       : _firstFinishStep.has_value() && _raceStep.getElapsedSince( *_firstFinishStep, StepSeconds{ _settings._step } ).count() >= _settings._finishTimeout.toSecondsFloat32();
        if ( bDecided == false && bTimedOut == false )
            return;
        // 남은 차는 지금 순위대로 확정한다(기록 없음). 탈락한 차는 뒤 순위를 이미 받았다.
        for ( const int32 racer : _listPlaceOrder )
        {
            KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
            if ( kart._finishPlace > 0 )
                continue;
            kart._bFinished   = SW_TRUE;
            kart._finishPlace = ++_finishedCount;
            pushEvent( KartRaceEvent::Type::Finished, racer, nullopt, kart._finishPlace, 0.0f );
        }
        _phase = MatchPhase::Ended;
        updatePlaces();
        pushEvent( KartRaceEvent::Type::RaceEnded, findRacerAtPlace( 1 ), nullopt, 0, getRaceTime() );
    }

    const KartRacer* KartRace::findRacer( int32 racer ) const
    {
        return VectorUtil::findAt( _listRacer, racer );
    }

    optional<int32> KartRace::findRacerAtPlace( int32 place ) const
    {
        if ( place < 1 || place > static_cast<int32>( _listPlaceOrder.size() ) )
            return nullopt;
        return _listPlaceOrder[static_cast<size_t>( place - 1 )];
    }

    bool KartRace::isItemBoxActive( int32 boxIndex ) const
    {
        const Countdown* const pTimer = VectorUtil::findAt( _listItemBoxTimer, boxIndex );
        return pTimer != nullptr && pTimer->isActive() == false;
    }

    void KartRace::placeRacer( int32 racer, const float3& position, float32 yaw )
    {
        if ( VectorUtil::isValidIndex( _listRacer, racer ) == false )
            return;
        KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        // 남은 속도를 충격으로 지워 드리프트를 보상 없이 끊는다.
        const float3& velocity = kart._motor.getVelocity();
        kart._motor.addImpulse( float3{ -velocity._x, -velocity._y, -velocity._z } );
        kart._motor.setPosition( position );
        kart._motor.setYaw( yaw );
        kart._previousPosition = position;
        kart._distance         = _pTrack->project( position )._distance;
        kart._progress         = computeProgress( kart );
    }

    void KartRace::startGhostRecording( int32 racer, KartGhost& ghost )
    {
        if ( VectorUtil::isValidIndex( _listRacer, racer ) == false )
            return;
        const KartRacer& kart = _listRacer[static_cast<size_t>( racer )];
        _pGhost               = &ghost;
        _ghostRacer           = racer;
        ghost.begin( kart._motor.getPosition(), kart._motor.getYaw(), _settings._step );
    }

    void KartRace::pollEvents( vector<KartRaceEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void KartRace::serializeState( StateIO& io )
    {
        const size_t savedBoxCount = _listItemBoxTimer.size(); // 상자 수는 트랙이 정한다
        // 경기 걸음 수 · 들어온 수 · 최고 기록(Min 이 NaN 도 거절한다) · 첫 결승 · 상자 시간 · 순위 · 난수 · 걸음 타이머 · 카운트다운 · 단계 · 탄
        io.reflected( *this );
        const int32 racerCount = static_cast<int32>( _listRacer.size() ); // 차 수는 설정이 정해 읽어도 그대로다(아래 expect)
        if ( io.isReading() && io.isOk() )
        {
            // 첫 결승이 경기 걸음보다 뒤면 시한 셈이 멈춘다. 순위 · 들어온 수의 상한은 차 수가 정한다.
            io.validate( _listItemBoxTimer.size() == savedBoxCount && ( _listPlaceOrder.empty() || _listPlaceOrder.size() == static_cast<size_t>( racerCount ) ) &&
                         ( _firstFinishStep.has_value() == false || *_firstFinishStep <= _raceStep ) && getFinishedCount() <= racerCount );
            for ( const int32 racer : _listPlaceOrder )
            {
                io.validate( racer < racerCount );
            }
            for ( const ProjectileState& projectile : _projectiles.getProjectiles() )
            {
                // 아이템 종류는 정의 id 가 정한다(빈 id 는 아이템이 아니다).
                io.validate( projectile._defID.empty() == false && isKnownItem( projectile._defID ) && constant::invalid_index::kInt32 <= projectile._owner.toIndex() && projectile._owner.toIndex() < racerCount && constant::invalid_index::kInt32 <= projectile._target.toIndex() &&
                             projectile._target.toIndex() < racerCount );
            }
        }
        io.expect( static_cast<uint32>( _listRacer.size() ) );
        if ( io.isOk() == false )
            return;
        for ( KartRacer& kart : _listRacer )
        {
            KartRaceInternal::serializeRacer( io, racerCount, _pTrack, _raceStep, kart );
            if ( io.isWriting() )
                continue;
            if ( io.isOk() == false || io.validate( isKnownItem( kart._itemID ) ) == false )
                return;
            // 러버밴딩 배율이 바꾼 최고 속도를 기본 설정에서 다시 계산한다.
            kart.applySpeedScale();
        }
        if ( io.isReading() )
            _eventBuffer.clear();
    }

    bool KartRace::isKnownItem( const hashed_string& itemID ) const
    {
        return itemID.empty() || findKartItem( itemID ) != nullptr;
    }

    void KartRace::pushEvent( KartRaceEvent::Type type, optional<int32> racer, optional<int32> other, int32 value, float32 time )
    {
        KartRaceEvent event;
        event._type  = type;
        event._racer = racer;
        event._other = other;
        event._value = value;
        event._time  = time;
        _eventBuffer.push( event );
    }

    KartGhost::KartGhost()
        : _listFrame{}
        , _listBoost{}
        , _startPosition{}
        , _startYaw{ 0.0f }
        , _step{ constant::time::kDefaultFixedStepSeconds }
        , _finishTime{ 0.0f }
    {
    }

    KartGhostFrame KartGhost::encodeInput( const KinematicVehicleInput& input, bool bUseItem )
    {
        KartGhostFrame frame;
        frame._throttle = KartRaceInternal::encodeAxis( input._throttle );
        frame._steer    = KartRaceInternal::encodeAxis( input._steer );
        if ( input._bDriftHeld != SW_FALSE )
            frame._buttons = EnumUtil::setFlag( frame._buttons, KartGhostButton::Drift );
        if ( input._bBoostPressed != SW_FALSE )
            frame._buttons = EnumUtil::setFlag( frame._buttons, KartGhostButton::Boost );
        if ( input._bJumpPressed != SW_FALSE )
            frame._buttons = EnumUtil::setFlag( frame._buttons, KartGhostButton::Jump );
        if ( bUseItem )
            frame._buttons = EnumUtil::setFlag( frame._buttons, KartGhostButton::UseItem );
        return frame;
    }

    KinematicVehicleInput KartGhost::decodeInput( const KartGhostFrame& frame )
    {
        KinematicVehicleInput input;
        input._throttle      = KartRaceInternal::decodeAxis( frame._throttle );
        input._steer         = KartRaceInternal::decodeAxis( frame._steer );
        input._bDriftHeld    = EnumUtil::hasAnyFlag( frame._buttons, KartGhostButton::Drift ) ? SW_TRUE : SW_FALSE;
        input._bBoostPressed = EnumUtil::hasAnyFlag( frame._buttons, KartGhostButton::Boost ) ? SW_TRUE : SW_FALSE;
        input._bJumpPressed  = EnumUtil::hasAnyFlag( frame._buttons, KartGhostButton::Jump ) ? SW_TRUE : SW_FALSE;
        return input;
    }

    bool KartGhost::writeFrame( BitWriter& writer, const KartGhostFrame& frame )
    {
        const bool bAxesWritten = writer.writeInt( frame._throttle, -KartRaceInternal::kAxisQuantizeLimit, KartRaceInternal::kAxisQuantizeLimit ) && writer.writeInt( frame._steer, -KartRaceInternal::kAxisQuantizeLimit, KartRaceInternal::kAxisQuantizeLimit );
        if ( bAxesWritten == false )
            return false;
        writer.writeBits( static_cast<uint8>( frame._buttons ), KartRaceInternal::kButtonBits );
        return true;
    }

    bool KartGhost::readFrame( BitReader& reader, KartGhostFrame& outFrame )
    {
        int32 throttle{ 0 };
        int32 steer{ 0 };
        throttle = reader.readInt( -KartRaceInternal::kAxisQuantizeLimit, KartRaceInternal::kAxisQuantizeLimit );
        steer    = reader.readInt( -KartRaceInternal::kAxisQuantizeLimit, KartRaceInternal::kAxisQuantizeLimit );
        if ( reader.hasFailed() )
            return false;
        const KartGhostButton buttons = static_cast<KartGhostButton>( reader.readBits( KartRaceInternal::kButtonBits ) );
        if ( reader.hasFailed() )
            return false;
        outFrame._throttle = static_cast<int8>( throttle );
        outFrame._steer    = static_cast<int8>( steer );
        outFrame._buttons  = buttons;
        return true;
    }

    void KartGhost::begin( const float3& startPosition, float32 startYaw, float32 step )
    {
        _listFrame.clear();
        _listBoost.clear();
        _startPosition = startPosition;
        _startYaw      = startYaw;
        _step          = step > 0.0f ? step : constant::time::kDefaultFixedStepSeconds;
        _finishTime    = 0.0f;
    }

    void KartGhost::record( const KinematicVehicleInput& input, bool bUseItem )
    {
        _listFrame.push_back( encodeInput( input, bUseItem ) );
    }

    void KartGhost::recordBoost( Duration duration )
    {
        _listBoost.push_back( KartGhostBoost{ getFrameCount(), duration } );
    }

    bool KartGhost::serialize( vector<uint8>& outBuffer ) const
    {
        BitWriter writer{ std::move( outBuffer ) };
        kFormat.write( writer );
        writer.writeFloat3( _startPosition );
        writer.writeFloat( _startYaw );
        writer.writeFloat( _step );
        writer.writeFloat( _finishTime );
        writer.writeVarUint( static_cast<uint64>( _listFrame.size() ) );
        bool bFramesWritten = true;
        for ( const KartGhostFrame& frame : _listFrame )
        {
            bFramesWritten = bFramesWritten && writeFrame( writer, frame );
        }
        writer.writeVarUint( static_cast<uint64>( _listBoost.size() ) );
        for ( const KartGhostBoost& boost : _listBoost )
        {
            writer.writeVarUint( static_cast<uint64>( boost._frame ) );
            writer.writeVarUint( static_cast<uint64>( boost._duration.toNanoseconds() ) );
        }
        outBuffer = writer.releaseBytes();
        return bFramesWritten;
    }

    bool KartGhost::deserialize( const uint8* pData, int32 byteCount )
    {
        if ( pData == nullptr || byteCount <= 0 )
            return false;
        BitReader reader( pData, byteCount );
        if ( kFormat.check( reader ).has_value() == false )
            return false;
        // NaN 간격은 아래 크기 비교를 빠져나가므로 유한한 값만 받는다. 순위표에서 받은 바이트라 0 에 가까운 양수 걸음도 거절한다(`kMinStep`).
        const float3  startPosition = reader.readFiniteFloat3();
        const float32 startYaw      = reader.readFiniteFloat();
        const float32 step          = reader.readFiniteFloat();
        const float32 finishTime    = reader.readFiniteFloat();
        const bool    bFinite       = reader.hasFailed() == false;
        if ( bFinite == false )
            return false;
        const uint64 frameCount        = reader.readVarUint();
        const int32  frameBits         = 8 + 8 + KartRaceInternal::kButtonBits;
        const bool   bCountFits        = frameCount <= static_cast<uint64>( reader.getBitsRemaining() / frameBits );
        const bool   bInvalidGhostData = reader.hasFailed() || bCountFits == false || step < kMinStep || finishTime < 0.0f;
        if ( bInvalidGhostData )
            return false;
        vector<KartGhostFrame> listFrame;
        listFrame.reserve( static_cast<size_t>( frameCount ) );
        for ( uint64 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
        {
            KartGhostFrame frame;
            if ( readFrame( reader, frame ) == false )
                return false;
            listFrame.push_back( frame );
        }
        const uint64 boostCount = reader.readVarUint();
        const bool   bBoostFits = reader.hasFailed() == false && boostCount <= static_cast<uint64>( reader.getBitsRemaining() / KartRaceInternal::kMinBoostBits );
        if ( bBoostFits == false )
            return false;
        vector<KartGhostBoost> listBoost;
        listBoost.reserve( static_cast<size_t>( boostCount ) );
        uint64 previousFrame = 0;
        for ( uint64 boostIndex = 0; boostIndex < boostCount; ++boostIndex )
        {
            const uint64 frame       = reader.readVarUint();
            const uint64 nanoseconds = reader.readVarUint();
            Duration     duration;
            const bool   bOrdered = previousFrame <= frame && frame <= frameCount;
            const bool   bValid   = reader.hasFailed() == false && bOrdered && Duration::fromKeyUnit( nanoseconds, 1, duration );
            if ( bValid == false )
                return false;
            previousFrame = frame;
            listBoost.push_back( KartGhostBoost{ static_cast<int32>( frame ), duration } );
        }
        _listFrame.swap( listFrame );
        _listBoost.swap( listBoost );
        _startPosition = startPosition;
        _startYaw      = startYaw;
        _step          = step;
        _finishTime    = finishTime;
        return true;
    }

    // ------------------------------------------------------------------------------
    // KartGhostPlayer
    // ------------------------------------------------------------------------------
    KartGhostPlayer::KartGhostPlayer()
        : _motor{}
        , _timer{}
        , _pGhost{ nullptr }
        , _pTrack{ nullptr }
        , _frameIndex{ 0 }
        , _boostIndex{ 0 }
        , _lastBoostPad{ constant::invalid_index::kInt32 }
        , _baseSettings{}
        , _coinCount{ 0 }
        , _lastCoin{ constant::invalid_index::kInt32 }
    {
    }

    void KartGhostPlayer::initialize( const KartGhost& ghost, const KinematicVehicleSettings& settings, const KartTrack& track )
    {
        _pGhost       = &ghost;
        _pTrack       = &track;
        _frameIndex   = 0;
        _boostIndex   = 0;
        _lastBoostPad = constant::invalid_index::kInt32;
        _baseSettings = settings;
        _coinCount    = 0;
        _lastCoin     = constant::invalid_index::kInt32;
        _motor.setSettings( settings );
        _motor.setGround( &track );
        _motor.reset( ghost.getStartPosition(), ghost.getStartYaw() );
        _timer = FixedStepTimer{ ghost.getStep(), constant::time::kDefaultMaxFrameSeconds };
    }

    bool KartGhostPlayer::step()
    {
        if ( isFinished() )
            return false;
        const KartGhostFrame&         frame     = _pGhost->getFrames()[static_cast<size_t>( _frameIndex )];
        const vector<KartGhostBoost>& listBoost = _pGhost->getBoostList();
        for ( ; _boostIndex < static_cast<int32>( listBoost.size() ) && listBoost[static_cast<size_t>( _boostIndex )]._frame <= _frameIndex; ++_boostIndex )
        {
            _motor.startBoost( listBoost[static_cast<size_t>( _boostIndex )]._duration );
        }
        _motor.update( KartGhost::decodeInput( frame ), StepSeconds{ _pGhost->getStep() } );
        (void)_pTrack->applyBoostPad( _motor, _lastBoostPad ); // 걸었는지는 쓰지 않는다. 모터가 상태를 가지고 있다
        if ( const optional<float32> coinScale = _pTrack->collectCoin( _motor.getPosition(), _lastCoin, _coinCount ) )
        {
            KinematicVehicleSettings settings = _baseSettings;
            settings._maxSpeed *= *coinScale;
            _motor.setSettings( settings );
        }
        ++_frameIndex;
        return true;
    }

    int32 KartGhostPlayer::advance( GameSeconds frameTime )
    {
        const int32 stepCount = _timer.consume( frameTime ).getCount();
        int32       stepped   = 0;
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            if ( step() == false )
                break;
            ++stepped;
        }
        return stepped;
    }

    bool KartGhostPlayer::isFinished() const
    {
        return _pGhost == nullptr || _frameIndex >= _pGhost->getFrameCount();
    }
} // namespace sw
