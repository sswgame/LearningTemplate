#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"

#include "Core/Delegate/Delegate.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplineRoadComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct KartGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "KRGM" };

            static constexpr int32 kFirstPlace = 1;

            static constexpr LocalStoreSeal kGhostSeal = LocalStoreSeal::None; ///< 읽을 때 `KartGhost::deserialize` 가 범위를 검사한다 — 사람이 열어 볼 기록이라 CRC 만

            /** @brief 트랙 @p pTrackID 의 최고 기록 슬롯 이름(`ghost/kart_<트랙>` — 트랙마다 하나)입니다. 슬롯 이름 규칙(`ILocalStore::isValidSlotName`)을 어기면(트랙 id 가 대문자 · 긴 이름) 오류를 남기고 비어 있습니다. */
            [[nodiscard]] static optional<string> makeGhostSlot( const utf8* pTrackID )
            {
                StringBuilder<constant::buffer::kMax256> slotBuilder;
                slotBuilder.appendFormat( "ghost/kart_%#", pTrackID );
                string slot = slotBuilder.toString();
                if ( ILocalStore::isValidSlotName( slot ) == false )
                {
                    SW_LOG_ERROR_ID( "KartRacing.GhostSlotInvalid", "Kart race game mode: track '%#' makes the ghost slot '%#' which breaks the local store slot name rule - no ghost this race", pTrackID, slot.c_str() );
                    return nullopt;
                }
                return optional<string>{ std::move( slot ) };
            }

            /** @brief @p race 의 카트 가운데 @p predicate 가 참인 수입니다. */
            template <typename TPredicate>
            static int32 countRacerIf( const KartRace& race, TPredicate predicate )
            {
                int32 count = 0;
                for ( int32 racer = 0; racer < race.getRacerCount(); ++racer )
                {
                    const KartRace::Racer* const pRacer = race.findRacer( racer );
                    if ( pRacer != nullptr && predicate( *pRacer ) )
                        ++count;
                }
                return count;
            }
        };
    } // namespace

    KartGameModeComponent::KartGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _bSceneSpline{ SW_FALSE }
        , _bGhostRacing{ SW_FALSE }
        , _pTrackCatalog{}
        , _pItemCatalog{}
        , _pRankTableCatalog{}
        , _pProjectileCatalog{}
        , _pVehicle{}
        , _track{}
        , _race{}
        , _recordedGhost{}
        , _bestGhost{}
        , _ghostPlayer{}
        , _ghostReadRequest{}
        , _ghostWriteRequest{}
        , _listEvent{}
    {
    }

    KartGameModeComponent::~KartGameModeComponent() = default;

    bool KartGameModeComponent::isRoadDrawnByScene() const
    {
        return _bSceneSpline && getOwner().getComponent<SplineRoadComponent>() != nullptr;
    }

    bool KartGameModeComponent::initializeTrack( const KartTrackDef& def )
    {
        const SplineRoadComponent* const pRoad       = _bSceneSpline ? getOwner().getComponent<SplineRoadComponent>() : nullptr;
        KartTrackDef                     resolvedDef = def;
        if ( resolvedDef.applyRoad( pRoad != nullptr ? &pRoad->getShape() : nullptr ) == false )
            return false; // 까닭은 정의가 남겼다
        if ( _bSceneSpline == false )
            return _track.initialize( resolvedDef );
        const SplineComponent* const pSpline = getOwner().getComponent<SplineComponent>();
        if ( pSpline == nullptr )
        {
            SW_LOG_ERROR_ID( "KartRacing.SplineMissing", "Kart race game mode: Scene Spline is on but this object has no SplineComponent" );
            return false;
        }
        // 트랙은 절대 자리다. 월드 곡선을 원점만큼 옮겨 다시 세운다(평행 이동이라 호 길이 표는 그대로다).
        const SplinePath&              worldPath = pSpline->getWorldPath();
        const GameObjectManager* const pManager  = findManager();
        vector<float3>                 listPoint;
        listPoint.reserve( worldPath.getControlPoints().size() );
        for ( const float3& point : worldPath.getControlPoints() )
        {
            listPoint.push_back( pManager != nullptr ? pManager->getWorldOrigin().toAbsolute( point ) : point );
        }
        SplinePath absolutePath;
        if ( absolutePath.initialize( listPoint, worldPath.getType(), worldPath.isClosed(), pSpline->getSamplesPerSegment() ) == false )
            absolutePath.clear(); // 빈 곡선은 트랙이 거절하고 까닭을 남긴다
        return _track.initialize( resolvedDef, absolutePath );
    }

    bool KartGameModeComponent::initializeRace( KartRace& outRace )
    {
        const KartTrackDef* const pDef = _pTrackCatalog->find( _trackID );
        if ( pDef == nullptr || initializeTrack( *pDef ) == false )
        {
            SW_LOG_ERROR_ID( "KartRacing.TrackUnusable", "Kart race game mode: track '%#' is not in the catalog or has no usable centre line - the race does not open", _trackID.c_str() );
            return false;
        }
        if ( outRace.initialize( _raceSettings, _track, _pItemCatalog.get(), _pRankTableCatalog.get(), _pProjectileCatalog.get() ) == false )
            return false; // 까닭은 경기가 남겼다
        if ( pDef->_bCheckpointKnockout && outRace.setKnockoutPerCut( _knockoutCount ) == false )
            return false; // 녹아웃 투어 코스는 고르지 않아도 탈락 경주다
        for ( int32 racer = 0; racer <= _botCount; ++racer )
        {
            const expected<int32> added = outRace.addRacer( *_pVehicle, racer >= _playerCount ); // 자동 플레이는 걸음마다 `applyAutoPlay` 가 적는다
            if ( added.has_value() == false )
            {
                SW_LOG_ERROR_ID( "KartRacing.RacerRefused", "Kart race game mode: kart %# could not enter the race - %#", racer, added.error() );
                return false;
            }
        }
        return true;
    }

    bool KartGameModeComponent::startGame()
    {
        if ( followBoundCatalog( _pTrackCatalog ) == false || loadRequired( _vehicleSettings, _pVehicle ) == false )
            return false;
        const bool bItemDataBound =
            _raceSettings._bItems == false || ( loadRequired( _itemCatalog, _pRankTableCatalog ) && followBoundCatalog( _pItemCatalog ) && followBoundCatalog( _pProjectileCatalog ) );
        if ( bItemDataBound == false )
            return false;
        if ( initializeRace( _race ) == false )
            return false;
        _race.start();
        startGhost();
        return true;
    }

    void KartGameModeComponent::startGhost()
    {
        _bGhostRacing = SW_FALSE;
        _bestGhost    = KartGhost{};
        if ( _race.isBattle() )
            return;                                                // 배틀에는 시간 기록이 없다
        _race.startGhostRecording( kPlayerRacer, _recordedGhost ); // 격자에 선 뒤라 출발 자리를 그대로 적는다
        LocalStoreSubsystem* const pStore = GameInstanceSubsystem::findSubsystem<LocalStoreSubsystem>();
        if ( pStore == nullptr )
        {
            SW_LOG_WARNING_ID( "KartRacing.GhostNoLocalStore", "Kart race game mode: there is no local store in this game - the race has no ghost and its record is not kept" );
            return;
        }
        const optional<string> slot = KartGameModeComponentInternal::makeGhostSlot( _trackID.c_str() );
        if ( slot.has_value() == false )
            return;
        _ghostReadRequest = pStore->submitRead( *slot, KartGameModeComponentInternal::kGhostSeal, SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &KartGameModeComponent::onBestGhostRead, this ) );
    }

    void KartGameModeComponent::onBestGhostRead( const LocalStoreCompletion& completion )
    {
        if ( completion._result == LocalStoreResult::NotFound )
            return; // 이 트랙을 처음 달린다
        if ( completion._result != LocalStoreResult::Ok )
        {
            SW_LOG_WARNING_ID( "KartRacing.GhostNotRead", "Kart race game mode: the ghost slot '%#' could not be read (local store result %#) - the race has no ghost", completion._slot.c_str(), static_cast<int32>( completion._result ) );
            return;
        }
        if ( _race.getPhase() != MatchPhase::Warmup )
            return; // 출발한 뒤에 온 고스트는 출발선에서 늦게 떠난다
        if ( _bestGhost.deserialize( completion._bytes.data(), static_cast<int32>( completion._bytes.size() ) ) == false )
        {
            SW_LOG_ERROR_ID( "KartRacing.GhostUnreadable", "Kart race game mode: the ghost slot '%#' holds a broken record - the race has no ghost and its record replaces it", completion._slot.c_str() );
            return;
        }
        // shortcut: 고스트는 입력과 부스트만 되살리고 피격(스핀)을 모른다 — 맞은 판의 기록이 길을 벗어나면 기록에 피격을 싣는 것으로 올린다
        _ghostPlayer.initialize( _bestGhost, *_pVehicle, _track );
        _bGhostRacing = SW_TRUE;
    }

    void KartGameModeComponent::saveGhostIfBest()
    {
        LocalStoreSubsystem* const pStore    = GameInstanceSubsystem::findSubsystem<LocalStoreSubsystem>();
        const bool                 bFinished = _recordedGhost.getFinishTime() > 0.0f;
        const bool                 bBetter   = _bestGhost.getFrameCount() == 0 || _recordedGhost.getFinishTime() < _bestGhost.getFinishTime();
        const bool                 bSkip     = bFinished == false || bBetter == false;
        if ( bSkip || pStore == nullptr )
            return;
        const optional<string> slot = KartGameModeComponentInternal::makeGhostSlot( _trackID.c_str() );
        vector<uint8>          bytes;
        if ( slot.has_value() == false || _recordedGhost.serialize( bytes ) == false )
            return; // 까닭은 슬롯 · 기록이 남겼다
        LocalStoreWriteParams params{};
        params._seal       = KartGameModeComponentInternal::kGhostSeal;
        _ghostWriteRequest = pStore->submitWrite( *slot, std::move( bytes ), params, SW_DELEGATE_METHOD( LocalStoreSubsystem::CompletionFunction, &KartGameModeComponent::onBestGhostWritten, this ) );
    }

    void KartGameModeComponent::onBestGhostWritten( const LocalStoreCompletion& completion )
    {
        if ( completion._result != LocalStoreResult::Ok )
        {
            SW_LOG_WARNING_ID( "KartRacing.GhostNotSaved", "Kart race game mode: the ghost slot '%#' could not be written (local store result %#) - the record is lost", completion._slot.c_str(), static_cast<int32>( completion._result ) );
            return;
        }
        SW_LOG_INFO_ID( "KartRacing.GhostSaved", "[KartRacing] new best run of %# s kept in '%#'", _recordedGhost.getFinishTime(), completion._slot.c_str() );
    }

    void KartGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "KartRacing.Started", "[KartRacing] track '%#', %# laps, %# karts - the player kart drives by commands (throttle, steer, drift, item)", _trackID.c_str(), _track.getLapCount(),
                        _race.getRacerCount() );
    }

    int32 KartGameModeComponent::getGuardHeldCount() const
    {
        return KartGameModeComponentInternal::countRacerIf( _race, []( const KartRace::Racer& racer )
        { return racer._input._bGuardItem != SW_FALSE; } );
    }

    bool KartGameModeComponent::isDriving( int32 player ) const
    {
        const KartRace::Racer* const pPlayer = player < _playerCount ? _race.findRacer( player ) : nullptr;
        return isStarted() && isAutoPlayOn() == false && pPlayer != nullptr && pPlayer->_finishPlace == 0;
    }

    bool KartGameModeComponent::isAcceptingInput() const
    {
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            if ( isDriving( player ) )
                return true;
        }
        return false;
    }

    bool KartGameModeComponent::submitDriverInput( int32 player, const KartRacerInput& input )
    {
        if ( isDriving( player ) == false )
            return false;
        _race.setInput( player, input );
        return true;
    }

    bool KartGameModeComponent::chooseKnockout()
    {
        if ( _race.setKnockoutPerCut( _knockoutCount ) == false )
            return false;
        SW_LOG_INFO_ID( "KartRacing.Knockout", "[KartRacing] knockout race - %# karts drop out at each cut", _knockoutCount );
        return true;
    }

    int32 KartGameModeComponent::getEliminatedCount() const
    {
        return _race.getEliminatedCount();
    }

    AbsolutePosition KartGameModeComponent::getRacerPosition( int32 racer ) const
    {
        const KartRace::Racer* const pRacer = _race.findRacer( racer );
        return AbsolutePosition{ pRacer != nullptr ? pRacer->_motor.getPosition() : float3{} };
    }

    int32 KartGameModeComponent::getPlayerFinishPlace() const
    {
        const KartRace::Racer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? pPlayer->_finishPlace : 0;
    }

    float32 KartGameModeComponent::getPlayerSpeed() const
    {
        const KartRace::Racer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? pPlayer->_motor.getForwardSpeed() : 0.0f;
    }

    int32 KartGameModeComponent::getFinishedCount() const
    {
        return _race.getFinishedCount();
    }

    int32 KartGameModeComponent::getAirborneCount() const
    {
        return KartGameModeComponentInternal::countRacerIf( _race, []( const KartRace::Racer& racer )
        { return racer._motor.isAirborne(); } );
    }

    int32 KartGameModeComponent::sumByRacer( int32 KartRace::Racer::* pCount ) const
    {
        int32 sum = 0;
        for ( int32 racer = 0; racer < _race.getRacerCount(); ++racer )
        {
            const KartRace::Racer* const pRacer = _race.findRacer( racer );
            sum += pRacer != nullptr ? pRacer->*pCount : 0;
        }
        return sum;
    }

    float32 KartGameModeComponent::getTopSpeedScale() const
    {
        float32 topScale = 0.0f;
        for ( int32 racer = 0; racer < _race.getRacerCount(); ++racer )
        {
            topScale = MathUtil::max( topScale, _race.findRacer( racer )->_speedScale );
        }
        return topScale;
    }

    optional<hashed_string> KartGameModeComponent::findPlayerItem() const
    {
        const KartRace::Racer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? optional<hashed_string>{ pPlayer->_itemID } : nullopt; // 빈손은 빈 이름이다
    }

    bool KartGameModeComponent::isPlayerSpinning() const
    {
        const KartRace::Racer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr && pPlayer->_spinTime.isActive();
    }

    int32 KartGameModeComponent::getPlayerLap() const
    {
        const KartRace::Racer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? pPlayer->_lap : 0;
    }

    optional<float32> KartGameModeComponent::findPlayerBestLap() const
    {
        const KartRace::Racer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? pPlayer->_bestLapTime : nullopt;
    }

    optional<int32> KartGameModeComponent::findPlayerEventCount( const hashed_string& typeName ) const
    {
        const optional<KartRaceEventType> type = EnumNameCache::tryParseEnum<KartRaceEventType>( typeName.c_str() );
        return type.has_value() && *type != KartRaceEventType::Count ? optional<int32>{ _arrPlayerEventCount[*type] } : nullopt;
    }

    bool KartGameModeComponent::giveRacerItem( int32 racer, const hashed_string& itemID )
    {
        const bool bKnownItem = _pItemCatalog.get() != nullptr && _pItemCatalog->findFragment<KartItemFragment>( itemID ) != nullptr;
        if ( bKnownItem == false || _race.findRacer( racer ) == nullptr )
            return false;
        _race.giveItem( racer, itemID );
        return true;
    }

    bool KartGameModeComponent::placeRacerOnTrack( int32 racer, float32 trackRatio, float32 offset, int32 facing )
    {
        const bool bFacingValid = MathUtil::abs( facing ) == 1;
        if ( bFacingValid == false || _race.findRacer( racer ) == nullptr )
            return false;
        const KartTrack::Frame frame = _track.sample( trackRatio * _track.getLength() );
        _race.placeRacer( racer, frame.makePoint( offset ), OrientationUtil::computeYaw( frame._tangent * static_cast<float32>( facing ) ) );
        return true;
    }

    int32 KartGameModeComponent::getBalloonLostCount() const
    {
        int32 lost = 0;
        for ( int32 racer = 0; racer < _race.getRacerCount(); ++racer )
        {
            const KartRace::Racer* const pRacer = _race.findRacer( racer );
            if ( pRacer != nullptr && _race.isBattle() )
                lost += _raceSettings._balloonCount - pRacer->_balloonCount;
        }
        return lost;
    }

    int32 KartGameModeComponent::countByZone( KartZoneType type ) const
    {
        return KartGameModeComponentInternal::countRacerIf( _race, [this, type]( const KartRace::Racer& racer )
        { return _track.findZoneAt( racer._motor.getPosition(), type ) != nullptr; } );
    }

    bool KartGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( getRacerPosition( kPlayerRacer )._value, outFocusObject, outFocusPosition );
    }

    void KartGameModeComponent::queuePlayerSound( const KartRaceEvent& event )
    {
        using Internal              = KartGameModeComponentInternal;
        const hashed_string* pSound = &_arrEventSound[event._type];
        if ( event._type == KartRaceEvent::Type::Finished )
            pSound = event._value == Internal::kFirstPlace ? &_finishFirstSound : &_finishBehindSound;
        else if ( event._type == KartRaceEvent::Type::WrongWay && event._value != 0 )
            pSound = &_wrongWaySound;
        getSoundQueue().queueEvent( *pSound );
    }

    void KartGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        _race.pollEvents( _listEvent );
        for ( const KartRaceEvent& event : _listEvent )
        {
            if ( event._racer == optional<int32>{ kPlayerRacer } )
            {
                queuePlayerSound( event );
                ++_arrPlayerEventCount[event._type];
            }
            if ( event._type == KartRaceEvent::Type::RaceStarted )
            {
                getSoundQueue().queueEvent( _goSound );
                SW_LOG_INFO_ID( "KartRacing.Go", "[KartRacing] go" );
            }
            else if ( event._type == KartRaceEvent::Type::LapCompleted && event._racer.has_value() )
            {
                SW_LOG_INFO_ID( "KartRacing.Lap", "[KartRacing] kart %# finished lap %# in %# s", *event._racer, event._value, event._time );
            }
            else if ( event._type == KartRaceEvent::Type::Finished && event._racer.has_value() )
            {
                SW_LOG_INFO_ID( "KartRacing.Finished", "[KartRacing] kart %# took place %# in %# s", *event._racer, event._value, event._time );
            }
            else if ( event._type == KartRaceEvent::Type::Hit && event._racer.has_value() )
            {
                SW_LOG_INFO_ID( "KartRacing.Hit", "[KartRacing] kart %# was hit by kart %# with '%#'", *event._racer, event._other.value_or( constant::invalid_index::kInt32 ), event._itemID.c_str() );
            }
            else if ( event._type == KartRaceEvent::Type::RaceEnded )
            {
                SW_LOG_INFO_ID( "KartRacing.Ended", "[KartRacing] race over - the player took place %#", getPlayerFinishPlace() );
            }
        }
    }

    void KartGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        for ( int32 player = 0; player < _playerCount; ++player )
        {
            _race.setRacerAIControlled( player, bAutoPlay );
        }
    }

    void KartGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        (void)_race.update( frameTime ); // 걸음 수는 쓰지 않는다
        if ( _bGhostRacing != SW_FALSE && _race.getPhase() == MatchPhase::InProgress )
            (void)_ghostPlayer.advance( frameTime );
        reportEvents();
        if ( _race.getPhase() != MatchPhase::Ended )
            return;
        saveGhostIfBest();
        const bool bWon = getPlayerFinishPlace() == KartGameModeComponentInternal::kFirstPlace;
        finishMatch( bWon ? MatchResult::Win : MatchResult::Lose );
    }

    void KartGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        const int32 placesBehind = getPlayerFinishPlace() - KartGameModeComponentInternal::kFirstPlace;
        if ( placesBehind >= 0 ) // 순위가 정해지지 않았으면 음수다
            MinigameResultValue::addMoney( outListValue, _firstReward - _rewardStep * placesBehind );
    }

    void KartGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( KartGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판만 쓰고 읽는다. 열리지 않은 판은 트랙 카탈로그도 차 설정도 없어(`startGame` 이 받는다) 어느 쪽이든 거절이다.
        if ( io.validate( isStarted() ) == false )
            return;
        // 경기는 같은 트랙 · 같은 차 수로 연 뒤에 읽는다(키트 계약).
        if ( io.valueInitialized( _race, [this]( KartRace& race )
        { return initializeRace( race ); } ) )
            io.end();
    }
} // namespace sw
