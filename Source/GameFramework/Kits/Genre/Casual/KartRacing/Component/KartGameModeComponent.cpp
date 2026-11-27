#include "pch.h"

#include "GameFramework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Runtime/World/Spline/SplineComponent.h"
#include "GameFramework/Runtime/World/Spline/SplineRoadComponent.h"

namespace sw
{
    namespace
    {
        struct KartGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "KRGM" };

            static constexpr int32 kFirstPlace = 1;

            // 사운드 이벤트 이름 — 클립 · 범위 · 상한은 게임의 사운드 이벤트 데이터(audioevents.xml)가 정한다.
            static constexpr const utf8* kEventGo            = "KartRacingGo";
            static constexpr const utf8* kEventLap           = "KartRacingLap";
            static constexpr const utf8* kEventFinalLap      = "KartRacingFinalLap";
            static constexpr const utf8* kEventItemBox       = "KartRacingItemBox";
            static constexpr const utf8* kEventItemUsed      = "KartRacingItemUsed";
            static constexpr const utf8* kEventHit           = "KartRacingHit";
            static constexpr const utf8* kEventBlocked       = "KartRacingBlocked";
            static constexpr const utf8* kEventBoost         = "KartRacingBoost";
            static constexpr const utf8* kEventWrongWay      = "KartRacingWrongWay";
            static constexpr const utf8* kEventWon           = "KartRacingWon";
            static constexpr const utf8* kEventLost          = "KartRacingLost";
            static constexpr const utf8* kEventLapLost       = "KartRacingLapLost";
            static constexpr const utf8* kEventBestLap       = "KartRacingBestLap";
            static constexpr const utf8* kEventPlaceChanged  = "KartRacingPlaceChanged";
            static constexpr const utf8* kEventDrift         = "KartRacingDrift";
            static constexpr const utf8* kEventVehicleLanded = "KartRacingLanded";

            /** @brief 플레이어 차의 알림 @p kind 에 낼 소리입니다. 소리가 없는 알림이면 nullptr 입니다(결승은 순위가, 거꾸로 달림은 시작인지가 정한다). */
            static const utf8* findSound( KartRaceEvent::Kind kind )
            {
                switch ( kind )
                {
                    case KartRaceEvent::Kind::LapCompleted:
                    {
                        return kEventLap;
                    }
                    case KartRaceEvent::Kind::FinalLap:
                    {
                        return kEventFinalLap;
                    }
                    case KartRaceEvent::Kind::ItemBoxTaken:
                    {
                        return kEventItemBox;
                    }
                    case KartRaceEvent::Kind::ItemUsed:
                    {
                        return kEventItemUsed;
                    }
                    case KartRaceEvent::Kind::Hit:
                    {
                        return kEventHit;
                    }
                    case KartRaceEvent::Kind::ShieldBlocked:
                    {
                        return kEventBlocked;
                    }
                    case KartRaceEvent::Kind::BoostPad:
                    {
                        return kEventBoost;
                    }
                    case KartRaceEvent::Kind::CheckpointMissed:
                    case KartRaceEvent::Kind::LapRevoked:
                    {
                        return kEventLapLost;
                    }
                    case KartRaceEvent::Kind::NewBestLap:
                    {
                        return kEventBestLap;
                    }
                    case KartRaceEvent::Kind::PlaceChanged:
                    {
                        return kEventPlaceChanged;
                    }
                    case KartRaceEvent::Kind::DriftCharged:
                    {
                        return kEventDrift;
                    }
                    case KartRaceEvent::Kind::Landed:
                    {
                        return kEventVehicleLanded;
                    }
                    case KartRaceEvent::Kind::MiniTurbo:
                    {
                        return kEventBoost;
                    }
                    case KartRaceEvent::Kind::RaceStarted: // 경기 전체의 알림이라 차의 소리가 아니다
                    case KartRaceEvent::Kind::RaceEnded:
                    case KartRaceEvent::Kind::Finished: // 순위 · 시작인지가 정한다(`queuePlayerSound`)
                    case KartRaceEvent::Kind::WrongWay:
                    {
                        break;
                    }
                }
                return nullptr;
            }
        };
    } // namespace

    KartGameModeComponent::KartGameModeComponent()
        : _trackID{}
        , _bSceneSpline{ false }
        , _itemCatalog{}
        , _vehicleSettings{}
        , _botCount{ 3 }
        , _raceSettings{}
        , _firstReward{ 0 }
        , _rewardStep{ 0 }
        , _pTrackCatalog{}
        , _pItemCatalog{}
        , _pProjectileCatalog{}
        , _pVehicle{}
        , _track{}
        , _race{}
        , _listEvent{}
    {
    }

    KartGameModeComponent::~KartGameModeComponent() = default;

    bool KartGameModeComponent::isRoadDrawnByScene() const
    {
        const GameObject* const pOwner = getOwner();
        return _bSceneSpline && pOwner != nullptr && pOwner->getComponent<SplineRoadComponent>() != nullptr;
    }

    bool KartGameModeComponent::openTrack( const KartTrackDef& def )
    {
        const GameObject* const          pOwner = getOwner();
        const SplineRoadComponent* const pRoad  = _bSceneSpline && pOwner != nullptr ? pOwner->getComponent<SplineRoadComponent>() : nullptr;
        // 씬 길이 있으면 폭과 표면 구간의 거리 범위는 길의 값이다(그린 길과 달리는 길을 한 곳에서 정한다).
        KartTrackDef resolvedDef = def;
        if ( pRoad != nullptr )
            resolvedDef._width = pRoad->getShape()._profile._width;
        for ( KartSurfaceZoneDef& zone : resolvedDef._listSurfaceZone )
        {
            if ( zone._section.empty() )
                continue;
            const SplineRoadSection* const pSection = pRoad != nullptr ? pRoad->getShape().findSection( zone._section ) : nullptr;
            if ( pSection == nullptr )
            {
                SW_LOG_ERROR_ID( "KartRacing.RoadSectionMissing", "Kart race game mode: surface zone reads road section '%#' but Scene Spline is off or the SplineRoadComponent on this object has no such section",
                                 zone._section.c_str() );
                return false;
            }
            zone._from = pSection->_from;
            zone._to   = pSection->_to;
        }
        if ( _bSceneSpline == false )
            return _track.initialize( resolvedDef );
        const SplineComponent* const pSpline = pOwner != nullptr ? pOwner->getComponent<SplineComponent>() : nullptr;
        if ( pSpline == nullptr )
        {
            SW_LOG_ERROR_ID( "KartRacing.SplineMissing", "Kart race game mode: Scene Spline is on but this object has no SplineComponent" );
            return false;
        }
        // 트랙은 절대 자리다. 월드 곡선을 원점만큼 옮겨 다시 세운다(평행 이동이라 호 길이 표는 그대로다).
        const SplinePath&              worldPath = pSpline->getWorldPath();
        const GameObjectManager* const pManager  = getObjectManager();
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

    bool KartGameModeComponent::openRace( KartRace& outRace )
    {
        const KartTrackDef* const pDef = _pTrackCatalog->find( _trackID );
        if ( pDef == nullptr || openTrack( *pDef ) == false )
        {
            SW_LOG_ERROR_ID( "KartRacing.TrackUnusable", "Kart race game mode: track '%#' is not in the catalog or has no usable centre line - the race does not open", _trackID.c_str() );
            return false;
        }
        if ( outRace.initialize( _raceSettings, _track, _pItemCatalog.get(), _pProjectileCatalog.get() ) == false )
            return false; // 까닭은 경기가 남겼다
        const bool bAutoPlay = isAutoPlayOn();
        for ( int32 racer = 0; racer <= _botCount; ++racer )
        {
            const expected<int32> added = outRace.addRacer( *_pVehicle, racer != kPlayerRacer || bAutoPlay );
            if ( added.has_value() == false )
            {
                SW_LOG_ERROR_ID( "KartRacing.RacerRefused", "Kart race game mode: kart %# could not enter the race (%#)", racer, added.error().message() );
                return false;
            }
        }
        return true;
    }

    bool KartGameModeComponent::startGame()
    {
        if ( acquireBoundCatalog( _pTrackCatalog ) == false || acquireRequired( _vehicleSettings, _pVehicle ) == false )
            return false;
        if ( _raceSettings._bItems && ( acquireRequired( _itemCatalog, _pItemCatalog ) == false || acquireBoundCatalog( _pProjectileCatalog ) == false ) )
            return false;
        if ( openRace( _race ) == false )
            return false;
        _race.start();
        return true;
    }

    void KartGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "KartRacing.Started", "[KartRacing] track '%#', %# laps, %# karts - the player kart drives by commands (throttle, steer, drift, item)", _trackID.c_str(), _track.getLapCount(),
                        _race.getRacerCount() );
    }

    bool KartGameModeComponent::isAcceptingInput() const
    {
        const KartRacer* const pPlayer = _race.findRacer( kPlayerRacer );
        return isStarted() && pPlayer != nullptr && pPlayer->_bAI == SW_FALSE && pPlayer->_finishPlace == 0;
    }

    bool KartGameModeComponent::submitDriverInput( const KartRacerInput& input )
    {
        if ( isAcceptingInput() == false )
            return false;
        _race.setInput( kPlayerRacer, input );
        return true;
    }

    AbsolutePosition KartGameModeComponent::getRacerPosition( int32 racer ) const
    {
        const KartRacer* const pRacer = _race.findRacer( racer );
        return AbsolutePosition{ pRacer != nullptr ? pRacer->_motor.getPosition() : float3{} };
    }

    int32 KartGameModeComponent::getPlayerPlace() const
    {
        const KartRacer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? pPlayer->_place : 0;
    }

    int32 KartGameModeComponent::getPlayerFinishPlace() const
    {
        const KartRacer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? pPlayer->_finishPlace : 0;
    }

    float32 KartGameModeComponent::getPlayerSpeed() const
    {
        const KartRacer* const pPlayer = _race.findRacer( kPlayerRacer );
        return pPlayer != nullptr ? pPlayer->_motor.getForwardSpeed() : 0.0f;
    }

    int32 KartGameModeComponent::getFinishedCount() const
    {
        int32 finishedCount = 0;
        for ( int32 racer = 0; racer < _race.getRacerCount(); ++racer )
        {
            finishedCount += _race.findRacer( racer )->_finishPlace > 0 ? 1 : 0;
        }
        return finishedCount;
    }

    bool KartGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        const GameObjectManager* const pManager = getObjectManager();
        outFocusObject                          = GameObjectHandle{};
        if ( isStarted() == false || pManager == nullptr )
            return false;
        outFocusPosition = pManager->getWorldOrigin().toLocal( getRacerPosition( kPlayerRacer ) );
        return true;
    }

    void KartGameModeComponent::queuePlayerSound( const KartRaceEvent& event )
    {
        using Internal     = KartGameModeComponentInternal;
        const utf8* pSound = Internal::findSound( event._kind );
        if ( event._kind == KartRaceEvent::Kind::Finished )
            pSound = event._value == Internal::kFirstPlace ? Internal::kEventWon : Internal::kEventLost;
        else if ( event._kind == KartRaceEvent::Kind::WrongWay && event._value != 0 )
            pSound = Internal::kEventWrongWay;
        if ( pSound != nullptr )
            getSoundQueue().queueEvent( pSound );
    }

    void KartGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        _race.pollEvents( _listEvent );
        for ( const KartRaceEvent& event : _listEvent )
        {
            if ( event._racer == optional<int32>{ kPlayerRacer } )
                queuePlayerSound( event );
            if ( event._kind == KartRaceEvent::Kind::RaceStarted )
            {
                getSoundQueue().queueEvent( KartGameModeComponentInternal::kEventGo );
                SW_LOG_INFO_ID( "KartRacing.Go", "[KartRacing] go" );
            }
            else if ( event._kind == KartRaceEvent::Kind::LapCompleted && event._racer.has_value() )
                SW_LOG_INFO_ID( "KartRacing.Lap", "[KartRacing] kart %# finished lap %# in %# s", *event._racer, event._value, event._time );
            else if ( event._kind == KartRaceEvent::Kind::Finished && event._racer.has_value() )
                SW_LOG_INFO_ID( "KartRacing.Finished", "[KartRacing] kart %# took place %# in %# s", *event._racer, event._value, event._time );
            else if ( event._kind == KartRaceEvent::Kind::RaceEnded )
                SW_LOG_INFO_ID( "KartRacing.Ended", "[KartRacing] race over - the player took place %#", getPlayerFinishPlace() );
        }
    }

    void KartGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        (void)_race.update( frameTime ); // 걸음 수는 쓰지 않는다
        reportEvents();
        if ( _race.getPhase() != MatchPhase::Ended )
            return;
        const bool bWon = getPlayerFinishPlace() == KartGameModeComponentInternal::kFirstPlace;
        endMatch( hashed_string( bWon ? kWinResult : kLoseResult ) );
    }

    void KartGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        const int32 placesBehind = getPlayerFinishPlace() - KartGameModeComponentInternal::kFirstPlace;
        if ( placesBehind >= 0 ) // 순위가 정해지지 않았으면 음수다
            addMoneyResult( outListValue, _firstReward - _rewardStep * placesBehind );
    }

    void KartGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( KartGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 경기는 같은 트랙 · 같은 차 수로 연 뒤에 읽는다(키트 계약).
        if ( io.valueOpened( _race, [this]( KartRace& race )
        { return _pTrackCatalog != nullptr && _pVehicle != nullptr && openRace( race ); } ) )
            io.end();
    }
} // namespace sw
