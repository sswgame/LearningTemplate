#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Component/ConquestGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"

namespace sw
{
    namespace
    {
        struct ConquestGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "CQGM" };

            static constexpr int32   kStartBuilding = 0;    ///< 시작 건물의 번호 — 판을 열며 처음 짓는다
            static constexpr float32 kAutoPlayAxis  = 1.0f; ///< 자동 플레이의 지휘관 이동 축(오른쪽 — 적 쪽)
        };
    } // namespace

    ConquestGameModeComponent::ConquestGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _simulation{}
        , _eventToken{}
        , _listEvent{}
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
        _simulation.reset(); // 다시 여는 판이 앞 판을 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        if ( acquireBoundCatalog( _pCatalog ) == false || validateLayout() == false )
            return false;
        _simulation = ConquestSimulation::make( *_pCatalog );
        if ( _simulation.has_value() == false )
            return false; // 까닭은 판이 남겼다
        const ConquestActionResult placed = _simulation->placeBuilding( _startBuilding.key(), _startSite.key() );
        if ( placed != ConquestActionResult::Ok )
        {
            SW_LOG_ERROR_ID( "Conquest.StartBuildingRefused", "Conquest game mode: building '%#' cannot stand at '%#' (result %#) - the match does not open", _startBuilding.c_str(), _startSite.c_str(),
                             static_cast<int32>( placed ) );
            _simulation.reset();
            return false;
        }
        if ( _simulation->makeEventPoller().claim( _eventToken ) == false )
            return false; // 이 디렉터의 표뿐이라 일어날 수 없다 — 둘째 소비자가 생기면 게이트가 어서션을 남긴다
        _listEvent.clear();
        return true;
    }

    void ConquestGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Conquest.Started", "[Conquest] %# of %# sites held - the commander waits for commands (move, order, train)", getTerritory(), requireSimulation().getSites().size() );
    }

    bool ConquestGameModeComponent::isAwaitingCommand() const
    {
        return isMatchInProgress() && isAutoPlayOn() == false;
    }

    bool ConquestGameModeComponent::submitCommanderMove( float32 axis )
    {
        if ( isAwaitingCommand() == false )
            return false;
        requireSimulation().setCommanderMove( axis );
        return true;
    }

    bool ConquestGameModeComponent::submitOrder( ConquestOrder order )
    {
        if ( isAwaitingCommand() == false )
            return false;
        requireSimulation().issueOrder( order );
        getSoundQueue().queueEvent( _orderSound );
        SW_LOG_INFO_ID( "Conquest.Order", "[Conquest] order %# to a squad of %#", static_cast<int32>( order ), requireSimulation().getSquadSize() );
        return true;
    }

    ConquestActionResult ConquestGameModeComponent::trainAtBestBuilding()
    {
        const optional<int32> trainer = requireSimulation().findTrainerIndex( _trainUnit.key() );
        return trainer.has_value() ? requireSimulation().trainUnit( *trainer, _trainUnit.key() ) : ConquestActionResult::CannotTrainHere;
    }

    ConquestActionResult ConquestGameModeComponent::submitBuild()
    {
        if ( isAwaitingCommand() == false )
            return ConquestActionResult::InvalidBuilding;
        ConquestSimulation&        world  = requireSimulation();
        const ConquestSite* const  pSite  = world.findNearestOwnedSite( getCommanderX() );
        const ConquestActionResult result = pSite != nullptr ? world.placeBuilding( _buildBuilding.key(), pSite->_pDef->_id ) : ConquestActionResult::SiteNotOwned;
        if ( result == ConquestActionResult::Ok )
        {
            SW_LOG_INFO_ID( "Conquest.Built", "[Conquest] '%#' built at '%#' (%# buildings)", _buildBuilding.c_str(), pSite->_pDef->_id.c_str(), world.getBuildings().size() );
            return result;
        }
        getSoundQueue().queueEvent( _refusedSound );
        SW_LOG_INFO_ID( "Conquest.BuildRefused", "[Conquest] '%#' is not built now (result %#)", _buildBuilding.c_str(), static_cast<int32>( result ) );
        return result;
    }

    ConquestActionResult ConquestGameModeComponent::submitTrain()
    {
        if ( isAwaitingCommand() == false )
            return ConquestActionResult::InvalidBuilding;
        const ConquestActionResult result = trainAtBestBuilding();
        if ( result != ConquestActionResult::Ok )
        {
            getSoundQueue().queueEvent( _refusedSound );
            SW_LOG_INFO_ID( "Conquest.TrainingRefused", "[Conquest] '%#' is not trained now (result %#)", _trainUnit.c_str(), static_cast<int32>( result ) );
        }
        return result;
    }

    optional<int32> ConquestGameModeComponent::findStartWorkers() const
    {
        const ConquestBuilding* const pStart = _simulation.has_value() ? VectorUtil::findAt( _simulation->getBuildings(), ConquestGameModeComponentInternal::kStartBuilding ) : nullptr;
        return pStart != nullptr ? optional<int32>( pStart->_workers ) : nullopt;
    }

    ConquestActionResult ConquestGameModeComponent::submitAssignWorkers( int32 delta )
    {
        const optional<int32> workers = findStartWorkers();
        if ( isAwaitingCommand() == false || workers.has_value() == false )
            return ConquestActionResult::InvalidBuilding;
        const ConquestActionResult result = requireSimulation().assignWorkers( ConquestGameModeComponentInternal::kStartBuilding, *workers + delta );
        if ( result == ConquestActionResult::Ok )
        {
            SW_LOG_INFO_ID( "Conquest.WorkersAssigned", "[Conquest] %# workers on the start building (%# free)", requireSimulation().getBuildings().front()._workers, requireSimulation().computeFreeWorkers() );
            return result;
        }
        getSoundQueue().queueEvent( _refusedSound );
        SW_LOG_INFO_ID( "Conquest.WorkersRefused", "[Conquest] workers are not changed by %# (result %#)", delta, static_cast<int32>( result ) );
        return result;
    }

    bool ConquestGameModeComponent::spawnUnits( const hashed_string& unitID, int32 team, int32 count, float32 x )
    {
        if ( isMatchInProgress() == false )
            return false;
        const ConquestOrder order = team == kConquestEnemyTeam ? ConquestOrder::Charge : ConquestOrder::Follow;
        for ( int32 index = 0; index < count; ++index )
        {
            if ( requireSimulation().spawnUnit( unitID, team, x, order ).has_value() == false )
                return false;
        }
        return true;
    }

    int32 ConquestGameModeComponent::removeUnits( int32 team, int32 count )
    {
        return isMatchInProgress() ? requireSimulation().removeUnits( team, count ) : 0;
    }

    bool ConquestGameModeComponent::spawnWave()
    {
        return isMatchInProgress() && requireSimulation().spawnWave();
    }

    bool ConquestGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        if ( _simulation.has_value() == false )
            return false; // 열리기 전에는 비출 곳이 없다
        return tryMakeCameraFocus( makePosition( getCommanderX() )._value, outFocusObject, outFocusPosition );
    }

    void ConquestGameModeComponent::stepAutoPlay()
    {
        (void)trainAtBestBuilding(); // 자원 · 인구가 모자라면 다음 걸음에 다시 해 본다
        requireSimulation().issueOrder( ConquestOrder::Charge );
        requireSimulation().setCommanderMove( ConquestGameModeComponentInternal::kAutoPlayAxis );
    }

    void ConquestGameModeComponent::reportEvents()
    {
        _listEvent.clear();
        requireSimulation().makeEventPoller().takeAll( _eventToken, _listEvent );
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
                SW_LOG_INFO_ID( "Conquest.Won", "[Conquest] victory after %# s", requireSimulation().getElapsed() );
            else if ( event._kind == ConquestEvent::Kind::Defeat )
                SW_LOG_INFO_ID( "Conquest.Lost", "[Conquest] defeat after %# s", requireSimulation().getElapsed() );
        }
    }

    void ConquestGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isAutoPlayOn() )
            stepAutoPlay();
        requireSimulation().update( frameTime );
        reportEvents();
        if ( requireSimulation().getResult() != MatchResult::Ongoing )
            finishMatch( requireSimulation().getResult() );
    }

    void ConquestGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( ConquestGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_simulation`)만 쓰고 읽는다. 열리지 않은 판은 규칙 상태도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _simulation ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( *_simulation );
        }
        else
        {
            // 같은 카탈로그로 새로 연 판에 읽고 끝까지 맞을 때만 갈아 끼운다(`StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다). 꺼내기 표는 대입이 옮기지 않아 이 디렉터의 표가 그대로다.
            optional<ConquestSimulation> restored = ConquestSimulation::make( *_pCatalog );
            if ( io.validate( restored.has_value() ) == false )
                return;
            io.value( *restored );
            if ( io.isOk() == false )
                return;
            *_simulation = std::move( *restored );
        }
        io.end();
    }
} // namespace sw
