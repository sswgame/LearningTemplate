#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Component/ConquestGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"

namespace sw
{
    namespace
    {
        struct ConquestGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "CQGM" };

            static constexpr int32   kStartBuilding = 0;    ///< 시작 건물의 번호 — 판을 열며 처음 짓는다
            static constexpr float32 kAutoPlayAxis  = 1.0f; ///< 자동 플레이의 지휘관 이동 축(오른쪽 — 적 쪽)
        };
    } // namespace

    ConquestGameModeComponent::ConquestGameModeComponent()
        : _pCatalog{}
        , _world{}
        , _eventLease{}
        , _listEvent{}
        , _cameraFocusPort{}
    {
    }

    ConquestGameModeComponent::~ConquestGameModeComponent() = default;

    AbsolutePosition ConquestGameModeComponent::makePosition( float32 x )
    {
        return AbsolutePosition{
            float3{ x, 0.0f, 0.0f }
        };
    }

    bool ConquestGameModeComponent::validateLayout() const
    {
        const ConquestBuildingDef* const pBuilding   = _pCatalog->findBuilding( _startBuilding.key() );
        const bool                       bTrainable  = pBuilding != nullptr && VectorUtil::contains( pBuilding->_listTrainable, _trainUnit.key() );
        const bool                       bStartKnown = _pCatalog->findSite( _startSite.key() ) != nullptr && _pCatalog->findUnit( _trainUnit.key() ) != nullptr;
        const bool                       bBuildKnown = _pCatalog->findBuilding( _buildBuilding.key() ) != nullptr;
        const bool                       bUsable     = bTrainable && bStartKnown && bBuildKnown;
        if ( bUsable )
            return true;
        SW_LOG_ERROR_ID( "Conquest.LayoutUnusable",
                         "Conquest game mode: building '%#', site '%#', unit '%#' and build building '%#' must be in the catalog and the building must train the unit - the match does not open",
                         _startBuilding.c_str(), _startSite.c_str(), _trainUnit.c_str(), _buildBuilding.c_str() );
        return false;
    }

    bool ConquestGameModeComponent::startGame()
    {
        _world.reset(); // 다시 여는 판이 앞 판을 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        if ( acquireBoundCatalog( _pCatalog ) == false || validateLayout() == false )
            return false;
        _world = ConquestSimulation::make( *_pCatalog );
        if ( _world.has_value() == false )
            return false; // 까닭은 판이 남겼다
        const ConquestResult placed = _world->placeBuilding( _startBuilding.key(), _startSite.key() );
        if ( placed != ConquestResult::Ok )
        {
            SW_LOG_ERROR_ID( "Conquest.StartBuildingRefused", "Conquest game mode: building '%#' cannot stand at '%#' (result %#) - the match does not open", _startBuilding.c_str(), _startSite.c_str(),
                             static_cast<int32>( placed ) );
            _world.reset();
            return false;
        }
        if ( _world->acquireEventPoller().claim( _eventLease ) == false )
            return false; // 이 디렉터의 표뿐이라 일어날 수 없다 — 둘째 소비자가 생기면 게이트가 어서션을 남긴다
        _listEvent.clear();
        return true;
    }

    void ConquestGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Conquest.Started", "[Conquest] %# of %# sites held - the commander waits for commands (move, order, train)", getTerritory(), requireWorld().getSites().size() );
    }

    bool ConquestGameModeComponent::isAwaitingCommand() const
    {
        return isMatchInProgress() && isAutoPlayOn() == false;
    }

    bool ConquestGameModeComponent::submitCommanderMove( float32 axis )
    {
        if ( isAwaitingCommand() == false )
            return false;
        requireWorld().setCommanderMove( axis );
        return true;
    }

    bool ConquestGameModeComponent::submitOrder( ConquestOrder order )
    {
        if ( isAwaitingCommand() == false )
            return false;
        requireWorld().issueOrder( order );
        getSoundQueue().queueEvent( _orderSound );
        SW_LOG_INFO_ID( "Conquest.Order", "[Conquest] order %# to a squad of %#", static_cast<int32>( order ), requireWorld().getSquadSize() );
        return true;
    }

    ConquestResult ConquestGameModeComponent::trainAtBestBuilding()
    {
        const optional<int32> trainer = requireWorld().findTrainerIndex( _trainUnit.key() );
        return trainer.has_value() ? requireWorld().trainUnit( *trainer, _trainUnit.key() ) : ConquestResult::CannotTrainHere;
    }

    ConquestResult ConquestGameModeComponent::submitBuild()
    {
        if ( isAwaitingCommand() == false )
            return ConquestResult::InvalidBuilding;
        ConquestSimulation&       world  = requireWorld();
        const ConquestSite* const pSite  = world.findNearestOwnedSite( getCommanderX() );
        const ConquestResult      result = pSite != nullptr ? world.placeBuilding( _buildBuilding.key(), pSite->_pDef->_id ) : ConquestResult::SiteNotOwned;
        if ( result == ConquestResult::Ok )
        {
            SW_LOG_INFO_ID( "Conquest.Built", "[Conquest] '%#' built at '%#' (%# buildings)", _buildBuilding.c_str(), pSite->_pDef->_id.c_str(), world.getBuildings().size() );
            return result;
        }
        getSoundQueue().queueEvent( _refusedSound );
        SW_LOG_INFO_ID( "Conquest.BuildRefused", "[Conquest] '%#' is not built now (result %#)", _buildBuilding.c_str(), static_cast<int32>( result ) );
        return result;
    }

    ConquestResult ConquestGameModeComponent::submitTrain()
    {
        if ( isAwaitingCommand() == false )
            return ConquestResult::InvalidBuilding;
        const ConquestResult result = trainAtBestBuilding();
        if ( result != ConquestResult::Ok )
        {
            getSoundQueue().queueEvent( _refusedSound );
            SW_LOG_INFO_ID( "Conquest.TrainingRefused", "[Conquest] '%#' is not trained now (result %#)", _trainUnit.c_str(), static_cast<int32>( result ) );
        }
        return result;
    }

    optional<int32> ConquestGameModeComponent::findStartWorkers() const
    {
        const ConquestBuilding* const pStart = _world.has_value() ? VectorUtil::findAt( _world->getBuildings(), ConquestGameModeComponentInternal::kStartBuilding ) : nullptr;
        return pStart != nullptr ? optional<int32>( pStart->_workers ) : nullopt;
    }

    ConquestResult ConquestGameModeComponent::submitAssignWorkers( int32 delta )
    {
        const optional<int32> workers = findStartWorkers();
        if ( isAwaitingCommand() == false || workers.has_value() == false )
            return ConquestResult::InvalidBuilding;
        const ConquestResult result = requireWorld().assignWorkers( ConquestGameModeComponentInternal::kStartBuilding, *workers + delta );
        if ( result == ConquestResult::Ok )
        {
            SW_LOG_INFO_ID( "Conquest.WorkersAssigned", "[Conquest] %# workers on the start building (%# free)", requireWorld().getBuildings().front()._workers, requireWorld().computeFreeWorkers() );
            return result;
        }
        getSoundQueue().queueEvent( _refusedSound );
        SW_LOG_INFO_ID( "Conquest.WorkersRefused", "[Conquest] workers are not changed by %# (result %#)", delta, static_cast<int32>( result ) );
        return result;
    }

    bool ConquestGameModeComponent::CameraFocusPort::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return getPortOwner<const ConquestGameModeComponent>( *this, offsetof( ConquestGameModeComponent, _cameraFocusPort ) ).readCameraFocus( outFocusObject, outFocusPosition );
    }

    bool ConquestGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        if ( _world.has_value() == false )
            return false; // 열리기 전에는 비출 곳이 없다
        return answerCameraFocus( makePosition( getCommanderX() )._value, outFocusObject, outFocusPosition );
    }

    void ConquestGameModeComponent::stepAutoPlay()
    {
        (void)trainAtBestBuilding(); // 자원 · 인구가 모자라면 다음 걸음에 다시 해 본다
        requireWorld().issueOrder( ConquestOrder::Charge );
        requireWorld().setCommanderMove( ConquestGameModeComponentInternal::kAutoPlayAxis );
    }

    void ConquestGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        requireWorld().acquireEventPoller().moveAllTo( _eventLease, _listEvent );
        for ( const ConquestEvent& event : _listEvent )
        {
            const hashed_string* pSound = &_arrEventSound[event._kind];
            if ( event._kind == ConquestEvent::Kind::SiteCaptured )
                pSound = event._team == kConquestPlayerTeam ? &_siteTakenSound : &_siteLostSound;
            getSoundQueue().queueEvent( *pSound );
            if ( event._kind == ConquestEvent::Kind::SiteCaptured )
                SW_LOG_INFO_ID( "Conquest.SiteCaptured", "[Conquest] site '%#' taken by team %#", event._id.c_str(), event._team );
            else if ( event._kind == ConquestEvent::Kind::GateBroken )
                SW_LOG_INFO_ID( "Conquest.GateBroken", "[Conquest] the gate of '%#' is broken", event._id.c_str() );
            else if ( event._kind == ConquestEvent::Kind::UnitTrained )
                SW_LOG_INFO_ID( "Conquest.UnitTrained", "[Conquest] '%#' trained", event._id.c_str() );
            else if ( event._kind == ConquestEvent::Kind::Victory )
                SW_LOG_INFO_ID( "Conquest.Won", "[Conquest] victory after %# s", requireWorld().getElapsed() );
            else if ( event._kind == ConquestEvent::Kind::Defeat )
                SW_LOG_INFO_ID( "Conquest.Lost", "[Conquest] defeat after %# s", requireWorld().getElapsed() );
        }
    }

    void ConquestGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isAutoPlayOn() )
            stepAutoPlay();
        requireWorld().update( frameTime );
        reportEvents();
        if ( requireWorld().getResult() != MatchResult::Ongoing )
            finishMatch( requireWorld().getResult() );
    }

    void ConquestGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( ConquestGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_world`)만 쓰고 읽는다. 열리지 않은 판은 규칙 상태도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _world ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( *_world );
        }
        else
        {
            // 같은 카탈로그로 새로 연 판에 읽고 끝까지 맞을 때만 갈아 끼운다(`StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다). 꺼내기 표는 대입이 옮기지 않아 이 디렉터의 표가 그대로다.
            optional<ConquestSimulation> restored = ConquestSimulation::make( *_pCatalog );
            if ( io.check( restored.has_value() ) == false )
                return;
            io.value( *restored );
            if ( io.isOk() == false )
                return;
            *_world = std::move( *restored );
        }
        io.end();
    }
} // namespace sw
