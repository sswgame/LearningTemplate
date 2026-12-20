#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplineRoadComponent.h"

namespace sw
{
    namespace
    {
        struct KartGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "KRGM" };

            static constexpr int32 kFirstPlace = 1;
        };
    } // namespace

    KartGameModeComponent::KartGameModeComponent()
        : _bSceneSpline{ SW_FALSE }
        , _pTrackCatalog{}
        , _pItemCatalog{}
        , _pRankTableCatalog{}
        , _pProjectileCatalog{}
        , _pVehicle{}
        , _track{}
        , _race{}
        , _listEvent{}
        , _cameraFocusPort{}
    {
    }

    KartGameModeComponent::~KartGameModeComponent() = default;

    bool KartGameModeComponent::isRoadDrawnByScene() const
    {
        return _bSceneSpline && findSiblingComponent<SplineRoadComponent>() != nullptr;
    }

    bool KartGameModeComponent::initializeTrack( const KartTrackDef& def )
    {
        const SplineRoadComponent* const pRoad       = _bSceneSpline ? findSiblingComponent<SplineRoadComponent>() : nullptr;
        KartTrackDef                     resolvedDef = def;
        if ( resolvedDef.applyRoad( pRoad != nullptr ? &pRoad->getShape() : nullptr ) == false )
            return false; // 까닭은 정의가 남겼다
        if ( _bSceneSpline == false )
            return _track.initialize( resolvedDef );
        const SplineComponent* const pSpline = findSiblingComponent<SplineComponent>();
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
        const bool bAutoPlay = isAutoPlayOn();
        for ( int32 racer = 0; racer <= _botCount; ++racer )
        {
            const expected<int32> added = outRace.addRacer( *_pVehicle, racer != kPlayerRacer || bAutoPlay );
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
        if ( acquireBoundCatalog( _pTrackCatalog ) == false || acquireRequired( _vehicleSettings, _pVehicle ) == false )
            return false;
        const bool bItemDataBound =
            _raceSettings._bItems == false || ( acquireRequired( _itemCatalog, _pRankTableCatalog ) && acquireBoundCatalog( _pItemCatalog ) && acquireBoundCatalog( _pProjectileCatalog ) );
        if ( bItemDataBound == false )
            return false;
        if ( initializeRace( _race ) == false )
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
        return _race.getFinishedCount();
    }

    bool KartGameModeComponent::CameraFocusPort::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return getPortOwner<const KartGameModeComponent>( *this, offsetof( KartGameModeComponent, _cameraFocusPort ) ).readCameraFocus( outFocusObject, outFocusPosition );
    }

    bool KartGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return answerCameraFocus( getRacerPosition( kPlayerRacer )._value, outFocusObject, outFocusPosition );
    }

    void KartGameModeComponent::queuePlayerSound( const KartRaceEvent& event )
    {
        using Internal              = KartGameModeComponentInternal;
        const hashed_string* pSound = &_arrEventSound[event._kind];
        if ( event._kind == KartRaceEvent::Kind::Finished )
            pSound = event._value == Internal::kFirstPlace ? &_finishFirstSound : &_finishBehindSound;
        else if ( event._kind == KartRaceEvent::Kind::WrongWay && event._value != 0 )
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
                queuePlayerSound( event );
            if ( event._kind == KartRaceEvent::Kind::RaceStarted )
            {
                getSoundQueue().queueEvent( _goSound );
                SW_LOG_INFO_ID( "KartRacing.Go", "[KartRacing] go" );
            }
            else if ( event._kind == KartRaceEvent::Kind::LapCompleted && event._racer.has_value() )
            {
                SW_LOG_INFO_ID( "KartRacing.Lap", "[KartRacing] kart %# finished lap %# in %# s", *event._racer, event._value, event._time );
            }
            else if ( event._kind == KartRaceEvent::Kind::Finished && event._racer.has_value() )
            {
                SW_LOG_INFO_ID( "KartRacing.Finished", "[KartRacing] kart %# took place %# in %# s", *event._racer, event._value, event._time );
            }
            else if ( event._kind == KartRaceEvent::Kind::RaceEnded )
            {
                SW_LOG_INFO_ID( "KartRacing.Ended", "[KartRacing] race over - the player took place %#", getPlayerFinishPlace() );
            }
        }
    }

    void KartGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        (void)_race.update( frameTime ); // 걸음 수는 쓰지 않는다
        reportEvents();
        if ( _race.getPhase() != MatchPhase::Ended )
            return;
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
        if ( io.check( isStarted() ) == false )
            return;
        // 경기는 같은 트랙 · 같은 차 수로 연 뒤에 읽는다(키트 계약).
        if ( io.valueInitialized( _race, [this]( KartRace& race )
        { return initializeRace( race ); } ) )
            io.end();
    }
} // namespace sw
