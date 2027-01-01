#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/WorldCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kTravelSaveBlockReason = "world.travel"; ///< 옮기는 동안 쥐는 저장 막기의 까닭
    } // namespace

    /**
     * @class WorldSubsystem::TransitionController
     * @brief 전환 하나의 흐름입니다 — 나가는 연출 → 덮기 → 이동(`WorldSubsystem::beginTravel`) → 드러내기. 옮기는 일의 실패 · 되돌리기는 이동이 알려 주는 끝 하나(`onArrived`)로 받는다.
     */
    class WorldSubsystem::TransitionController
    {
    public:
        explicit TransitionController( WorldSubsystem& worlds )
            : _worlds{ worlds }
            , _route{}
            , _traveler{}
            , _exitSequence{}
            , _sceneSerial{ 0 }
            , _step{ TransitionStep::None }
        {
        }

        /** @brief 이동을 걸기 전이면 true 입니다. 건 뒤에는 `_travel` 이 말한다. */
        bool isLeaving() const { return _step == TransitionStep::Requested || _step == TransitionStep::Leaving || _step == TransitionStep::Covering; }

        /** @brief 전환을 겁니다. 일은 `update` 가 한다(틱 도중에 불린다). 앞 전환이 아직 드러내기 전이면 덮인 채로 잇는다. */
        void begin( TransitionRoute route, const Scene& scene, const GameObject* pTraveler )
        {
            _route        = std::move( route );
            _traveler     = pTraveler != nullptr ? pTraveler->getHandle() : GameObjectHandle{};
            _exitSequence = GameObjectHandle{};
            _sceneSerial  = scene.getHandleSerial();
            _step         = TransitionStep::Requested;
        }

        /** @brief 한 프레임을 넘깁니다. @p pScene 은 활성 씬입니다. */
        void update( const Scene* pScene )
        {
            if ( _step == TransitionStep::Revealing )
                updateRevealing( pScene );
            else if ( isLeaving() )
                updateLeaving( pScene );
        }

        /** @brief 하던 전환을 버립니다 — 붙든 카메라를 놓고 덮은 화면을 드러낸다. */
        void cancel()
        {
            if ( isLeaving() )
                _worlds._owner.holdView( nullptr, CatalogKey<CameraPresetDef>{} );
            finish();
        }

    private:
        void updateLeaving( const Scene* pScene )
        {
            GameSceneSubsystem& scenes        = _worlds._gameScope.get<GameSceneSubsystem>();
            const bool          bElsewhere    = pScene == nullptr || pScene->getHandleSerial() != _sceneSerial || scenes.isTraveling();
            const bool          bTravelerGone = bElsewhere == false && _traveler.isValid() && findTraveler( *pScene ) == nullptr;
            const bool          bCannotLeave  = bTravelerGone || _worlds.isInMinigame();
            if ( bElsewhere || bCannotLeave )
            {
                SW_LOG_INFO_ID( "WorldSubsystem.TransitionSuperseded", "전환 '%#' 을 버립니다 - %#", _route._transition._id.c_str(), bTravelerGone ? "가던 플레이어가 사라졌습니다" : "다른 이동이 먼저 씬을 바꿨습니다" );
                cancel();
                return;
            }
            if ( needsSceneLoad( _route._target, *pScene ) )
                (void)GameInstanceSubsystem::getSubsystem<SceneSubsystem>().preloadScene( _route._target._map.get() ); // 도착 시퀀스의 에셋도 그 씬의 목록에 있다. 자리가 없거나 목록이 없으면 들어갈 때 읽는다
            if ( _step == TransitionStep::Requested )
            {
                beginExit( *pScene );
                _step = TransitionStep::Leaving;
            }
            if ( _step == TransitionStep::Leaving )
            {
                if ( isExitPlaying( *pScene ) || beginCover( *pScene ) == false )
                    return;
                _step = TransitionStep::Covering;
            }
            if ( scenes.getScreenTransition().getPhase() == FadePhase::FadingOut )
                return;
            const GameObject* const pTraveler = findTraveler( *pScene );
            _worlds._owner.holdView( pTraveler, CatalogKey<CameraPresetDef>{} );
            _step = TransitionStep::Traveling;
            _worlds.beginTravel( _route._target, _route._entrance, pTraveler, _route.getTeleport(), SW_DELEGATE_LAMBDA( ArrivedFunction, [this]( Scene* pArrived )
            { onArrived( pArrived ); } ) );
        }

        void updateRevealing( const Scene* pScene )
        {
            const bool bHere = pScene != nullptr && pScene->getHandleSerial() == _sceneSerial;
            if ( bHere && _worlds._gameScope.get<GameSceneSubsystem>().isShowingLoadingScreen() )
                return;
            if ( bHere )
                playArriveSequence( _route, *pScene );
            finish();
        }

        void beginExit( const Scene& scene )
        {
            const optional<WorldTransitionStepDef>& exit = _route._transition._exit;
            if ( exit.has_value() && exit->_cameraPreset.empty() == false )
                _worlds._owner.holdView( findTraveler( scene ), exit->_cameraPreset );
            if ( _route._exitSequence.empty() == false )
                _exitSequence = playSequence( scene, _route._exitSequence );
        }

        bool isExitPlaying( const Scene& scene ) const
        {
            const GameObject* const              pOwner  = scene.getObjectManager()->resolveGameObject( _exitSequence );
            const SequencePlayerComponent* const pPlayer = pOwner != nullptr ? pOwner->getComponent<SequencePlayerComponent>() : nullptr;
            return pPlayer != nullptr && pPlayer->isActiveInHierarchy() && pPlayer->isPlaying(); // 꺼진 플레이어는 진행하지 않는다 — 기다리면 영영 떠나지 못한다
        }

        /** @brief 떠날 수 있으면 화면을 덮기 시작합니다. 아직이면 false 이고 다음 프레임에 다시 부른다. */
        bool beginCover( const Scene& scene )
        {
            const expected<CatalogList> listCatalog = _worlds.loadCatalogs();
            const bool                  bWaiting    = listCatalog.has_value() && needsSceneLoad( _route._target, scene ) && _worlds.isWaitingForSave( *listCatalog, scene );
            if ( bWaiting )
            {
                _worlds.logSaveWait( _route._target._id, _route._bWaitLogged ); // 덮고 기다리면 검은 화면에 갇힌 것으로 보인다
                return false;
            }
            if ( _worlds._gameScope.get<GameSceneSubsystem>().getScreenTransition().beginCover( _route._transition.getCoverEffect() ).has_value() == false )
                return false; // 다른 전환이 덮는 중이다
            if ( _route._transition._bKeepMusic == false )
                GameSound::stopMusic();
            return true;
        }

        void onArrived( Scene* pScene )
        {
            if ( _step != TransitionStep::Traveling )
                return; // 세이브 불러오기가 전환을 먼저 버렸다
            if ( pScene == nullptr )
            {
                finish();
                return;
            }
            const bool              bNewScene = pScene->getHandleSerial() != _sceneSerial;
            const GameObject* const pTraveler = bNewScene ? nullptr : findTraveler( *pScene ); // 씬을 바꾼 이동은 모두 함께 왔다
            const bool              bGone     = bNewScene == false && _traveler.isValid() && pTraveler == nullptr;
            _sceneSerial                      = pScene->getHandleSerial();
            _step                             = TransitionStep::Revealing;
            if ( bGone == false )
                _worlds.applyArriveView( _route, pTraveler );
        }

        void finish()
        {
            const bool bCovered = _step == TransitionStep::Covering || _step == TransitionStep::Traveling || _step == TransitionStep::Revealing;
            _step               = TransitionStep::None;
            if ( bCovered )
                _worlds._gameScope.get<GameSceneSubsystem>().getScreenTransition().reveal( _route._transition.getRevealEffect() );
        }

        /** @brief 씬 @p scene 에서 이동하는 사람입니다. 모두 가는 전환이거나 사라졌으면 nullptr 입니다. */
        const GameObject* findTraveler( const Scene& scene ) const { return scene.getObjectManager()->resolveGameObject( _traveler ); }

    private:
        WorldSubsystem&  _worlds;
        TransitionRoute  _route;
        GameObjectHandle _traveler;     ///< 이동하는 사람. 무효면 모두
        GameObjectHandle _exitSequence; ///< 나가는 시퀀스를 튼 오브젝트
        uint64           _sceneSerial;  ///< 떠나는 씬, 도착한 뒤에는 도착한 씬
        TransitionStep   _step;
    };

    TeleportType WorldSubsystem::TransitionRoute::getTeleport() const
    {
        return _transition._bKeepVelocity ? TeleportType::TeleportPhysics : TeleportType::ResetPhysics;
    }

    void WorldSubsystem::WorldRecord::serializeState( StateIO& io )
    {
        io.value( _world );
        io.value( _leftDay );
        io.value( _run );
        io.flag( _bSubLevel );
        io.validate( _world.empty() == false );
        if ( _bSubLevel == SW_TRUE )
            SuspendedScene::serializeScenePath( io, _scene._scenePath );
        else
            _scene.serializeSaved( io );
        io.end();
    }

    void WorldSubsystem::SavedState::serializeState( StateIO& io )
    {
        io.value( _runSerial );
        io.value( _sceneRun );
        io.value( _added._world );
        if ( _added._world.empty() == false )
        {
            SuspendedScene::serializeScenePath( io, _added._scenePath );
            io.value( _added._run );
        }
        // 기록은 저마다 구간 하나다 — 업데이트가 지운 씬의 기록 하나 때문에 들른 곳이 모두 든 세이브를 거절하지 않는다.
        vector<vector<uint8>> listSection;
        if ( io.isWriting() )
        {
            for ( const WorldRecord& record : _listRecord )
            {
                io.validate( StateIO::writeBytes( record, listSection.emplace_back() ) );
            }
        }
        io.list( listSection, sizeof( uint32 ), [&io]( vector<uint8>& section )
        {
            if ( io.isWriting() )
                io.getArchive().writeSection( section.data(), section.size() );
            else
                io.validate( io.getArchive().readSection( section ) );
        } );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        _listRecord.clear();
        for ( const vector<uint8>& section : listSection )
        {
            WorldRecord record;
            if ( StateIO::readBytes( section.data(), section.size(), record ) )
                _listRecord.push_back( std::move( record ) );
            else
                SW_LOG_WARNING_ID( "WorldSubsystem.RecordNotRead", "세이브에 실린 월드 하나를 읽지 못했습니다(씬이 없어졌거나 옛 판) - 그곳은 처음 상태로 시작합니다" );
        }
    }

    WorldSubsystem::WorldSubsystem( SubsystemCollection& gameScope, const GamePack& gamePack, IGameStateHost& owner )
        : _gameScope{ gameScope }
        , _gamePack{ gamePack }
        , _owner{ owner }
        , _state{}
        , _travel{}
        , _pTransition{ make_unique<TransitionController>( *this ) }
        , _listNeighborScene{}
        , _neighborAdded{}
        , _neighborSceneSerial{ 0 }
        , _sceneSerial{ 0 }
        , _lastTravelSerial{ 0 }
    {
    }

    WorldSubsystem::~WorldSubsystem() = default;

    span<const utf8* const> WorldSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { GameSceneSubsystem::kSubsystemName, SaveGameSubsystem::kSubsystemName, MinigameSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult WorldSubsystem::initializeSubsystem()
    {
        return SubsystemInitResult::Succeeded;
    }

    void WorldSubsystem::shutdownSubsystem()
    {
        _pTransition = make_unique<TransitionController>( *this );
        _travel      = nullopt;
        _state       = SavedState{};
    }

    expected<WorldSubsystem::CatalogList> WorldSubsystem::loadCatalogs() const
    {
        if ( _gamePack._packRoot.isSet() == false )
            return CatalogList{};
        return WorldCatalog::loadCatalogs( _gamePack._packRoot.get() );
    }

    bool WorldSubsystem::requestTravel( const hashed_string& worldID, const hashed_string& entrance, const GameObject* pTraveler, const ArrivedFunction& onArrived )
    {
        expected<WorldDef> target = findTravelTarget( worldID, entrance, pTraveler );
        if ( target.has_value() )
        {
            beginTravel( std::move( *target ), entrance, pTraveler, TeleportType::ResetPhysics, onArrived );
            return true;
        }
        logRefusal( worldID, target.error() );
        return false;
    }

    void WorldSubsystem::logRefusal( const hashed_string& id, const Error& error )
    {
        const Error::Type type = error.type();
        if ( type == Error::Type::NotFound || type == Error::Type::InvalidArgument )
            SW_LOG_ERROR_ID( "WorldSubsystem.TravelInvalid", "'%#' 로 갈 수 없습니다: %#", id.c_str(), error );
        else
            SW_LOG_INFO_ID( "WorldSubsystem.TravelRefused", "'%#' 로 가지 않습니다: %#", id.c_str(), error );
    }

    bool WorldSubsystem::requestTravelToMap( string_view scenePath, const ArrivedFunction& onArrived )
    {
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.WorldsNotListed", "팩 '%#' 의 월드 목록을 읽지 못했습니다: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
            return false;
        }
        const WorldDef* const pWorld = WorldCatalog::findWorldOfScene( *listCatalog, scenePath );
        if ( pWorld == nullptr )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.SceneWithoutWorld", "씬 '%#' 을 여는 월드가 없습니다 - 팩의 *.worlds.xml 에 한 줄을 더하십시오", scenePath );
            return false;
        }
        return requestTravel( pWorld->_id, hashed_string{}, nullptr, onArrived );
    }

    bool WorldSubsystem::requestTransition( const hashed_string& transitionID, const GameObject* pTraveler )
    {
        expected<TransitionRoute> route = findLoadingRoute( transitionID, pTraveler );
        if ( route.has_value() == false )
        {
            logRefusal( transitionID, route.error() );
            return false;
        }
        if ( pTraveler != nullptr && _owner.isRemotePlayer( *pTraveler ) )
            beginTravel( route->_target, route->_entrance, pTraveler, route->getTeleport(), ArrivedFunction{} );
        else
            _pTransition->begin( std::move( *route ), *MinigameSubsystem::findActivePlayScene(), pTraveler );
        return true;
    }

    expected<WorldSubsystem::TransitionRoute> WorldSubsystem::findLoadingRoute( const hashed_string& transitionID, const GameObject* pTraveler ) const
    {
        const expected<const Scene*> scene = findSceneToLeave();
        if ( scene.has_value() == false )
            return unexpected( scene.error() );
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( listCatalog.has_value() == false )
            return unexpected( listCatalog.error() );
        const WorldDef* const     pCurrent    = findCurrentWorld( *listCatalog, **scene );
        const WorldDef* const     pSceneWorld = WorldCatalog::findWorldOfScene( *listCatalog, ( *scene )->getSourcePath() );
        expected<TransitionRoute> route       = findRoute( *listCatalog, transitionID, pCurrent != nullptr ? pCurrent->_id : hashed_string{}, pSceneWorld != nullptr ? pSceneWorld->_id : hashed_string{} );
        if ( route.has_value() == false )
            return route;
        const WorldTransitionDef& transition = route->_transition;
        if ( transition._seamless.has_value() )
            return unexpected( Error{ Error::Type::InvalidArgument, "it has <Seamless> - put it on a teleport trigger with a Scene Link and walk through" } );
        const expected<WorldDef> target = findTravelTarget( route->_target._id, route->_entrance, pTraveler );
        if ( target.has_value() == false )
            return unexpected( target.error() );
        const expected<void> condition = route->_bReturning ? expected<void>{} : validateCondition( transition._when, transition._condition, **scene );
        if ( condition.has_value() == false )
            return unexpected( condition.error() );
        return route;
    }

    expected<WorldSubsystem::TransitionRoute> WorldSubsystem::findRoute( const CatalogList& listCatalog, const hashed_string& transitionID, const hashed_string& currentID, const hashed_string& sceneID )
    {
        const WorldTransitionDef* const pTransition = WorldCatalog::findTransition( listCatalog, transitionID );
        if ( pTransition == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "no *.worlds.xml of the game has this transition" } );
        const hashed_string& from       = pTransition->_from.key();
        const bool           bReturning = pTransition->_bTwoWay && currentID == pTransition->_to.key();
        const bool           bAtStart   = from.empty() || from == currentID || from == sceneID;
        if ( bReturning == false && bAtStart == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the transition starts in another world", from.view() } );
        const WorldDef* const pFrom   = WorldCatalog::findWorld( listCatalog, from );
        const WorldDef* const pTarget = bReturning ? pFrom : WorldCatalog::findWorld( listCatalog, pTransition->_to.key() );
        if ( pTarget == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "no *.worlds.xml of the game has the world it leads to" } );
        TransitionRoute route;
        route._transition = *pTransition;
        route._target     = *pTarget;
        route._entrance   = bReturning ? pTransition->_fromEntrance : pTransition->_entrance;
        route._bReturning = bReturning;
        // 시퀀스는 한 방향 전환에만 있다(`WorldTransitionDef::validateProperties`) — 되돌아가는 길에서는 둘 다 비었다.
        const bool bExitSequence = pTransition->_exit.has_value() && pTransition->_exit->_sequence.empty() == false;
        if ( pFrom != nullptr && bExitSequence )
            route._exitSequence = pFrom->makeObjectName( pTransition->_exit->_sequence );
        if ( pTransition->_arrive.has_value() && pTransition->_arrive->_sequence.empty() == false )
            route._arriveSequence = pTarget->makeObjectName( pTransition->_arrive->_sequence );
        return route;
    }

    expected<WorldSubsystem::TransitionRoute> WorldSubsystem::findSeamlessRoute( const hashed_string& transitionID, const GameObject& linkOwner ) const
    {
        const Scene* const pScene = MinigameSubsystem::findActivePlayScene();
        if ( pScene == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "there is no active scene to walk from" } );
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( listCatalog.has_value() == false )
            return unexpected( listCatalog.error() );
        const WorldTransitionDef* const pTransition = WorldCatalog::findTransition( *listCatalog, transitionID );
        const WorldDef* const           pSceneWorld = WorldCatalog::findWorldOfScene( *listCatalog, pScene->getSourcePath() );
        const hashed_string             sceneID     = pSceneWorld != nullptr ? pSceneWorld->_id : hashed_string{};
        // 링크가 선 하위 레벨은 주인 이름의 머리말로 안다 — 링크가 올린 하위 레벨은 `_state._added` 에 없다.
        const WorldDef* const pTo         = pTransition != nullptr ? WorldCatalog::findWorld( *listCatalog, pTransition->_to.key() ) : nullptr;
        const WorldDef* const pFrom       = pTransition != nullptr ? WorldCatalog::findWorld( *listCatalog, pTransition->_from.key() ) : nullptr;
        hashed_string         linkWorldID = sceneID;
        for ( const WorldDef* const pWorld : { pTo, pFrom } )
        {
            const bool bSubLevel = pWorld != nullptr && pWorld->_entry == SceneEntryMode::SubLevel;
            if ( bSubLevel && StringUtil::startsWith( linkOwner.getName().view(), pWorld->makeObjectName( hashed_string{} ).view() ) )
                linkWorldID = pWorld->_id;
        }
        expected<TransitionRoute> route = findRoute( *listCatalog, transitionID, linkWorldID, sceneID );
        if ( route.has_value() && route->_transition._seamless.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "a Scene Link needs a transition with <Seamless> - remove the link to use the loading screen" } );
        return route;
    }

    bool WorldSubsystem::connectSeamlessLink( const hashed_string& transitionID, SceneLinkComponent& link ) const
    {
        const expected<TransitionRoute> route = findSeamlessRoute( transitionID, link.getOwner() );
        if ( route.has_value() == false )
        {
            logRefusal( transitionID, route.error() );
            return false;
        }
        const WorldDef&               target    = route->_target;
        const WorldEntranceDef* const pEntrance = target.findEntrance( route->_entrance );
        if ( pEntrance == nullptr )
        {
            logRefusal( transitionID, Error{ Error::Type::NotFound, "the world has no such entrance", route->_entrance.view() } );
            return false;
        }
        SceneLinkComponent::OtherSide otherSide;
        if ( target._entry == SceneEntryMode::SubLevel )
        {
            otherSide._worldName     = target.makeSubLevelName();
            otherSide._worldScene    = target._map;
            otherSide._worldPosition = target._position;
            otherSide._worldRotation = target._rotation;
        }
        otherSide._exitName        = pEntrance->_object.c_str();
        otherSide._preloadDistance = route->_transition._seamless->_preloadDistance;
        otherSide._bSeeThrough     = route->_transition._seamless->_bSeeThrough;
        link.connectSeamless( otherSide );
        return true;
    }

    bool WorldSubsystem::crossSeamless( const hashed_string& transitionID, SceneLinkComponent& link, GameObject& traveler )
    {
        const expected<TransitionRoute> route = findSeamlessRoute( transitionID, link.getOwner() );
        if ( route.has_value() == false )
        {
            logRefusal( transitionID, route.error() );
            return false;
        }
        const Scene&         scene     = *MinigameSubsystem::findActivePlayScene();
        const expected<void> condition = route->_bReturning ? expected<void>{} : validateCondition( route->_transition._when, route->_transition._condition, scene );
        if ( condition.has_value() == false )
        {
            logRefusal( transitionID, condition.error() );
            return false;
        }
        if ( link.traverse( traveler ) == false )
        {
            logRefusal( transitionID, Error{ Error::Type::NotFound, "the entrance object is not loaded behind the link", route->_entrance.view() } );
            return false;
        }
        if ( _owner.isRemotePlayer( traveler ) )
            return true; // 그 플레이어의 화면은 이 기계에 없다
        applyArriveView( *route, &traveler );
        playArriveSequence( *route, scene );
        return true;
    }

    void WorldSubsystem::applyArriveView( const TransitionRoute& route, const GameObject* pTraveler )
    {
        const optional<WorldTransitionStepDef>& arrive = route._transition._arrive;
        if ( arrive.has_value() && arrive->_cameraPreset.empty() == false )
            _owner.selectView( pTraveler, arrive->_cameraPreset );
    }

    void WorldSubsystem::playArriveSequence( const TransitionRoute& route, const Scene& scene )
    {
        if ( route._arriveSequence.empty() )
            return;
        const FlagName&  once   = route._transition._once;
        GameFlags* const pFlags = once.isValid() ? IGameFlagsOwner::findWritableWorldFlags( scene.getObjectManager() ) : nullptr;
        if ( once.isValid() && pFlags == nullptr )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.OnceWithoutFlags", "전환 '%#' 의 once 를 적을 판 상태가 도착한 씬에 없어 도착 시퀀스를 틀지 않습니다", route._transition._id.c_str() );
            return;
        }
        if ( pFlags != nullptr && pFlags->hasFlag( once ) )
            return;
        const bool bPlayed = playSequence( scene, route._arriveSequence ).isValid();
        if ( bPlayed && pFlags != nullptr )
            pFlags->setFlag( once );
    }

    GameObjectHandle WorldSubsystem::playSequence( const Scene& scene, const hashed_string& objectName )
    {
        GameObject* const              pOwner  = scene.getObjectManager()->findGameObjectByName( objectName );
        SequencePlayerComponent* const pPlayer = pOwner != nullptr ? pOwner->getComponent<SequencePlayerComponent>() : nullptr;
        if ( pPlayer == nullptr )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.SequenceNotLoaded", "전환이 틀 시퀀스 오브젝트 '%#' 이 씬에 없거나 Sequence Player 를 들지 않았습니다", objectName.c_str() );
            return {};
        }
        pPlayer->setLoopMode( LoopMode::Once ); // 반복하는 시퀀스는 끝나지 않아 전환이 나아가지 못한다
        pPlayer->play();
        return pOwner->getHandle();
    }

    bool WorldSubsystem::isTraveling() const
    {
        return _travel.has_value() || _pTransition->isLeaving();
    }

    bool WorldSubsystem::isInMinigame() const
    {
        const MinigameSubsystem& minigame = _gameScope.get<MinigameSubsystem>();
        return minigame.getStack().isEmpty() == false || minigame.isEntering() || minigame.isLeaving() || minigame.isObserving();
    }

    expected<const Scene*> WorldSubsystem::findSceneToLeave() const
    {
        const Scene* const pScene = MinigameSubsystem::findActivePlayScene();
        if ( pScene == nullptr )
            return unexpected( Error{ Error::Type::Conflict, "there is no active scene to leave" } );
        if ( isTraveling() || _gameScope.get<GameSceneSubsystem>().isTraveling() )
            return unexpected( Error{ Error::Type::Conflict, "another travel has not finished" } );
        if ( isInMinigame() )
            return unexpected( Error{ Error::Type::Conflict, "a minigame is open - its scene to return to is the one to leave" } );
        if ( _owner.isInServerWorld() )
            return unexpected( Error{ Error::Type::AccessDenied, "this is the server's world" } );
        return pScene;
    }

    expected<void> WorldSubsystem::validateCondition( const string& when, const ConditionExpr& condition, const Scene& scene )
    {
        if ( when.empty() )
            return {};
        IGameFlagsOwner* const pOwner = IGameFlagsOwner::findOpenOwner( scene.getObjectManager() );
        const GameFlags* const pFlags = pOwner != nullptr ? pOwner->findOpenFlags( FlagScope::World, nullptr ) : nullptr; // `when` 은 월드 플래그만 받는다(`GameFlags::makeNameResolver`)
        if ( pFlags == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "it has 'when' but the scene to leave has no open game state to check it on" } );
        if ( pFlags->evaluate( condition ) == false )
            return unexpected( Error{ Error::Type::AccessDenied, "its 'when' is not met", when } );
        return {};
    }

    expected<WorldDef> WorldSubsystem::findTravelTarget( const hashed_string& worldID, const hashed_string& entrance, const GameObject* pTraveler ) const
    {
        const expected<const Scene*> scene = findSceneToLeave();
        if ( scene.has_value() == false )
            return unexpected( scene.error() );
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( listCatalog.has_value() == false )
            return unexpected( listCatalog.error() );
        const WorldDef* const pWorld = WorldCatalog::findWorld( *listCatalog, worldID );
        if ( pWorld == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "no *.worlds.xml of the game has this world" } );
        if ( entrance.empty() == false && pWorld->findEntrance( entrance ) == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "the world has no such entrance", entrance.view() } );
        const expected<void> condition = validateCondition( pWorld->_when, pWorld->_condition, **scene );
        if ( condition.has_value() == false )
            return unexpected( condition.error() );
        // 엔진에 서버 이동(클라이언트가 서버의 씬 전환을 따르는 길)이 없다 — 한 피어만 씬이 바뀌면 복제 대상이 갈린다(`MinigameSubsystem::validateEntry` 와 같은 규칙).
        const NetSessionSubsystem* const pNetSession = GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>();
        const bool                       bSession    = pNetSession != nullptr && pNetSession->isActive();
        if ( bSession && findCurrentWorld( *listCatalog, **scene ) != pWorld )
            return unexpected( Error{ Error::Type::Unsupported, "a net session is open - its peers do not follow a change of scene" } );
        const bool bEveryonePlaced = entrance.empty() == false && pTraveler == nullptr;
        if ( bSession && bEveryonePlaced )
            return unexpected( Error{ Error::Type::Unsupported, "a net session is open and the travel does not say who goes - it would move every player" } );
        return *pWorld;
    }

    void WorldSubsystem::beginTravel( WorldDef target, const hashed_string& entrance, const GameObject* pTraveler, TeleportType teleport, const ArrivedFunction& onArrived )
    {
        Travel travel;
        travel._target      = std::move( target );
        travel._entrance    = entrance;
        travel._onArrived   = onArrived;
        travel._traveler    = pTraveler != nullptr ? pTraveler->getHandle() : GameObjectHandle{};
        travel._sceneSerial = MinigameSubsystem::findActivePlayScene()->getHandleSerial();
        travel._serial      = ++_lastTravelSerial;
        travel._teleport    = teleport;
        _travel             = std::move( travel );
    }

    hashed_string WorldSubsystem::findCurrentWorldID() const
    {
        const Scene* const          pScene      = MinigameSubsystem::findActivePlayScene();
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( pScene == nullptr || listCatalog.has_value() == false )
            return {};
        const WorldDef* const pWorld = findCurrentWorld( *listCatalog, *pScene );
        return pWorld != nullptr ? pWorld->_id : hashed_string{};
    }

    bool WorldSubsystem::endRun()
    {
        // 얹을 진행이 실려 있으면 지운 플래그가 도착하며 되살아난다. 아직 뜨지 않은 이동은 끝낸 뒤의 진행을 데려간다.
        const bool  bCarrying = _travel.has_value() && ( _travel->_step == TravelStep::LoadingScene || _travel->_bNewScene );
        const utf8* pRefusal  = nullptr;
        if ( isInMinigame() )
            pRefusal = "미니게임이 열려 있습니다(미니게임의 한 판은 게임의 판이 아닙니다)";
        else if ( bCarrying )
            pRefusal = "데려가는 진행이 아직 도착하지 않았습니다";
        else if ( _owner.isInServerWorld() )
            pRefusal = "서버의 월드입니다";
        if ( pRefusal != nullptr )
        {
            SW_LOG_INFO_ID( "WorldSubsystem.RunNotEnded", "게임의 판을 끝내지 않습니다: %#", pRefusal );
            return false;
        }
        if ( const Scene* const pScene = MinigameSubsystem::findActivePlayScene() )
            endRunFlags( *pScene );
        ++_state._runSerial;
        // 만료된 씬의 봉투를 다시 들를 때까지 들고 있지 않는다. 하위 레벨의 기록은 바탕 씬이 떠 둔 상태를 버리는 데 쓰므로(`openInScene`) 남긴다.
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( listCatalog.has_value() == false )
            return true; // 못 읽은 까닭은 다음 이동이 알린다. 기록은 그때 만료로 버린다
        VectorUtil::removeIf( _state._listRecord, [this, &listCatalog]( const WorldRecord& record )
        {
            const WorldDef* const pWorld = WorldCatalog::findWorld( *listCatalog, record._world );
            return pWorld != nullptr && record._bSubLevel == SW_FALSE && isRunEnded( *pWorld, record._run );
        } );
        return true;
    }

    void WorldSubsystem::endRunFlags( const Scene& scene )
    {
        IGameFlagsOwner* const pOwner = IGameFlagsOwner::findWritableOwner( scene.getObjectManager() );
        if ( pOwner == nullptr )
            return; // 판 상태를 열지 않은 씬이다
        vector<GameFlags*> listFlags;
        pOwner->collectOpenFlags( listFlags );
        for ( GameFlags* const pFlags : listFlags )
        {
            pFlags->endRun( OwnerKey<WorldSubsystem>{} );
        }
    }

    void WorldSubsystem::update()
    {
        const Scene* pScene = MinigameSubsystem::findActivePlayScene();
        // 미니게임의 씬은 월드가 아니다 — 덮인 씬에 들어올 때의 판 번호를 그대로 들고 있다가 되살린 씬에 돌려준다.
        const bool bNewScene = pScene != nullptr && pScene->getHandleSerial() != _sceneSerial;
        if ( bNewScene && isInMinigame() == false )
        {
            _sceneSerial = pScene->getHandleSerial();
            if ( _sceneSerial != _gameScope.get<MinigameSubsystem>().getRestoredSceneSerial() )
                _state._sceneRun = _state._runSerial;
        }
        _pTransition->update( pScene );
        while ( _travel.has_value() && advanceTravel() )
        {
        }
        if ( pScene != nullptr && isTraveling() == false )
            preloadNeighbors( *pScene );
    }

    bool WorldSubsystem::advanceTravel()
    {
        if ( _travel->_step == TravelStep::LoadingScene )
            return false; // `onSceneLoaded` 가 넘긴다
        Scene* const pScene = MinigameSubsystem::findActivePlayScene();
        if ( _travel->_step == TravelStep::Ending )
            return completeTravel( pScene );
        const bool bElsewhere = pScene == nullptr || pScene->getHandleSerial() != _travel->_sceneSerial || _gameScope.get<GameSceneSubsystem>().isTraveling();
        if ( bElsewhere || isInMinigame() )
        {
            SW_LOG_INFO_ID( "WorldSubsystem.TravelSuperseded", "월드 '%#' 로 가던 이동을 버립니다 - 다른 이동이 먼저 씬을 바꿨습니다", _travel->_target._id.c_str() );
            endTravel( false );
            return true;
        }
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.WorldsNotListed", "팩 '%#' 의 월드 목록을 읽지 못했습니다: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
            endTravel( false );
            return true;
        }
        switch ( _travel->_step )
        {
            case TravelStep::Requested:
                return closeAddedWorld( *listCatalog, *pScene );
            case TravelStep::Closing:
                return needsSceneLoad( _travel->_target, *pScene ) ? leaveScene( *listCatalog, *pScene ) : openInScene( *listCatalog, *pScene );
            case TravelStep::Opening:
                return finishOpening( *pScene );
            case TravelStep::LoadingScene:
            case TravelStep::Ending:
                break;
        }
        return false;
    }

    bool WorldSubsystem::closeAddedWorld( const CatalogList& listCatalog, Scene& scene )
    {
        if ( needsSceneLoad( _travel->_target, scene ) && isWaitingForSave( listCatalog, scene ) )
        {
            logSaveWait( _travel->_target._id, _travel->_bWaitLogged ); // 연출 · 대화가 저장을 막은 동안 떠나면 이곳의 진행이 세이브에서 빠진다
            return false;
        }
        _travel->_saveBlock          = _owner.getSaveBlockList().block( hashed_string( kTravelSaveBlockReason ) );
        _travel->_step               = TravelStep::Closing;
        const WorldDef* const pAdded = findAddedWorld( listCatalog, scene );
        if ( pAdded == nullptr || pAdded->_id == _travel->_target._id )
            return true;
        bool bClosed = false;
        if ( pAdded->_entry == SceneEntryMode::DataLayer )
        {
            bClosed = scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().setLayerActive( pAdded->_layer, false );
        }
        else
        {
            SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
            const string            name      = pAdded->makeSubLevelName();
            const bool              bKeep     = pAdded->shouldKeepState() && isRunEnded( *pAdded, _state._added._run ) == false;
            bClosed                           = bKeep ? subLevels.stashSubLevel( name, 1.0f, pAdded->shouldSaveState() ) : subLevels.removeSubLevel( name );
            if ( bKeep )
            {
                WorldRecord record;
                record._world            = pAdded->_id;
                record._leftDay          = _owner.findGameDay();
                record._run              = _state._runSerial;
                record._scene._scenePath = scene.getSourcePath();
                record._bSubLevel        = SW_TRUE;
                setRecord( std::move( record ) );
            }
        }
        if ( bClosed == false )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.NotClosed", "월드 '%#' 을 닫지 못해 떠나지 않습니다", pAdded->_id.c_str() );
            endTravel( false );
            return true;
        }
        _travel->_closed = *pAdded;
        _state._added    = AddedWorld{};
        return false; // 다음 `DestroyPost` 가 내린다. 빼는 중인 하위 레벨은 스냅숏에 실리지 않으므로 다 내려간 뒤에 씬을 찍는다
    }

    bool WorldSubsystem::leaveScene( const CatalogList& listCatalog, Scene& scene )
    {
        Travel&       travel = *_travel;
        SubLevelState closing{};
        if ( travel._closed.has_value() && scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>().tryGetSubLevelState( travel._closed->makeSubLevelName(), closing ) )
            return false;
        SaveBlockList& saveBlockList = _owner.getSaveBlockList();
        travel._saveBlock.reset(); // 막힌 동안에는 세이브 본문을 찍을 수 없다
        const bool bWaiting = isWaitingForSave( listCatalog, scene );
        if ( bWaiting )
            logSaveWait( travel._target._id, travel._bWaitLogged ); // 하위 레벨을 내리는 사이 저장이 막혔다
        if ( const WorldDef* const pKept = bWaiting ? nullptr : findKeptWorld( listCatalog, scene ) )
        {
            WorldRecord record;
            record._world   = pKept->_id;
            record._leftDay = _owner.findGameDay();
            record._run     = _state._runSerial;
            SaveBody      body;
            const float64 playTime = _gameScope.get<SaveGameSubsystem>().getPlayTime();
            if ( record._scene.capture( _owner, scene, playTime, pKept->shouldSaveState() ? &body : nullptr ) == false )
            {
                SW_LOG_ERROR_ID( "WorldSubsystem.SceneNotCaptured", "월드 '%#' 의 씬을 찍지 못해 떠나지 않습니다", pKept->_id.c_str() );
                endTravel( false );
                return true;
            }
            travel._left = std::move( record );
        }
        travel._saveBlock = saveBlockList.block( hashed_string( kTravelSaveBlockReason ) );
        if ( bWaiting )
            return false;

        // 데려가지 않는 월드는 드나들 때 모두 제 것을 쓴다 — 나올 때만 옮기면 그 안의 진행이 바깥 진행을 덮는다.
        const WorldDef&       target    = travel._target;
        const WorldDef* const pLeaving  = WorldCatalog::findWorldOfScene( listCatalog, scene.getSourcePath() );
        const bool            bProgress = target._bCarryProgress && ( pLeaving == nullptr || pLeaving->_bCarryProgress );
        const bool            bPlayer   = target._bCarryPlayer && ( pLeaving == nullptr || pLeaving->_bCarryPlayer );
        if ( _owner.captureCarried( bProgress, bPlayer ) == false )
        {
            endTravel( false );
            return true;
        }
        const string&         scenePath    = target._map.get();
        const WorldDef* const pDestination = WorldCatalog::findWorldOfScene( listCatalog, scenePath );
        travel._destination                = pDestination != nullptr ? pDestination->_id : hashed_string{};
        const WorldRecord* const pRecord   = pDestination != nullptr ? findRecord( pDestination->_id, scenePath ) : nullptr;
        if ( pRecord != nullptr && isExpired( *pDestination, *pRecord ) )
            removeRecord( pDestination->_id, scenePath );

        const uint32                                     serial      = travel._serial;
        const GameSceneSubsystem::SceneLoadedFunction    onLoaded    = SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneLoadedFunction, [this, serial]( Scene* pScene )
        { onSceneLoaded( pScene, serial ); } );
        const GameSceneSubsystem::SceneActivatedFunction onActivated = SW_DELEGATE_LAMBDA( GameSceneSubsystem::SceneActivatedFunction, [this, serial]( Scene& /*scene*/, const FrameTimeBudget& budget )
        { return restoreScene( serial, budget ); } );
        travel._step                                                 = TravelStep::LoadingScene;
        if ( _gameScope.get<GameSceneSubsystem>().requestSceneLoad( scenePath, onLoaded, GameSceneSubsystem::kGameplayTravel, onActivated ) == false )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.SceneNotRequested", "월드 '%#' 의 씬 '%#' 을 요청하지 못했습니다", target._id.c_str(), scenePath );
            endTravel( false );
            return true;
        }
        return false;
    }

    bool WorldSubsystem::restoreScene( uint32 serial, const FrameTimeBudget& budget )
    {
        // 하던 되살리기를 먼저 잇는다 — 나누는 사이 다른 이동에 밀렸어도 반쯤 선 씬으로 두지 않는다.
        StateRestoreProgress progress = _owner.advanceRestore( budget );
        const bool           bCurrent = _travel.has_value() && _travel->_serial == serial;
        if ( progress == StateRestoreProgress::None )
        {
            const WorldRecord* const pRecord = bCurrent && _travel->_destination.empty() == false ? findRecord( _travel->_destination, _travel->_target._map.get() ) : nullptr;
            if ( pRecord == nullptr )
                return true; // 처음 들어가는 곳이다 — 문서 그대로 선다
            pRecord->_scene.beginRestore( _owner );
            progress = _owner.advanceRestore( budget );
        }
        if ( progress == StateRestoreProgress::InProgress )
            return false;
        if ( bCurrent )
            _travel->_bRestoreFailed = progress != StateRestoreProgress::Restored;
        return true;
    }

    void WorldSubsystem::onSceneLoaded( Scene* pScene, uint32 serial )
    {
        if ( _travel.has_value() == false || _travel->_serial != serial )
            return; // 세이브 · 새 게임이 이 이동을 버렸다
        const hashed_string worldID = _travel->_target._id;
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.SceneNotOpened", "월드 '%#' 의 씬이 열리지 않았습니다(실패했거나 다른 이동에 밀렸습니다)", worldID.c_str() );
            endTravel( false );
            return;
        }
        if ( _travel->_left.has_value() )
            setRecord( std::move( *_travel->_left ) );
        _travel->_left                   = nullopt;
        const WorldRecord* const pRecord = findRecord( _travel->_destination, _travel->_target._map.get() );
        _travel->_bRunEnded              = pRecord != nullptr && pRecord->_run != _state._runSerial;
        removeRecord( _travel->_destination, _travel->_target._map.get() ); // 이제 활성 씬이 그 상태다
        // 여기부터는 이 씬이 진행을 든다 — 아래에서 지든 나중에 지든 데려온 것을 얹고 끝낸다.
        _travel->_closed      = nullopt; // 떠난 씬의 것이라 다시 열 곳이 없다
        _travel->_sceneSerial = pScene->getHandleSerial();
        _travel->_bNewScene   = true;
        _travel->_step        = TravelStep::Closing; // 데이터 레이어 월드는 이 씬에서 레이어를 켠다
        if ( _travel->_bRestoreFailed )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.SceneNotRestored", "월드 '%#' 의 떠날 때 상태를 되살리지 못했습니다(까닭은 위 메시지)", worldID.c_str() );
            endTravel( false );
        }
    }

    bool WorldSubsystem::openInScene( const CatalogList& listCatalog, Scene& scene )
    {
        Travel&         travel = *_travel;
        const WorldDef& target = travel._target;
        travel._step           = TravelStep::Opening;
        const WorldDef* pAdded = findAddedWorld( listCatalog, scene );
        const bool      bOpen  = target.isPrimaryScene() || ( pAdded != nullptr && pAdded->_id == target._id );
        if ( bOpen )
            return true;
        bool bOpened = false;
        if ( target._entry == SceneEntryMode::DataLayer )
        {
            bOpened = scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().setLayerActive( target._layer, true );
        }
        else
        {
            SceneSubLevelSubsystem&  subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
            const string             name      = target.makeSubLevelName();
            const WorldRecord* const pRecord   = findRecord( target._id, scene.getSourcePath() );
            if ( pRecord != nullptr && isExpired( target, *pRecord ) )
                subLevels.discardHeldState( name );
            removeRecord( target._id, scene.getSourcePath() );
            bOpened = subLevels.addSubLevel( scene, name, target._map.get(), SceneSubLevelSubsystem::Placement{ target._position, target._rotation } );
        }
        if ( bOpened == false )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.NotOpened", "월드 '%#' 을 열지 못했습니다(까닭은 위 메시지)", target._id.c_str() );
            endTravel( false );
            return true;
        }
        _state._added = AddedWorld{ target._id, scene.getSourcePath(), _state._runSerial };
        return false; // 다음 `DestroyPost` 부터 짓는다
    }

    bool WorldSubsystem::finishOpening( Scene& scene )
    {
        const WorldDef& target = _travel->_target;
        if ( target._entry == SceneEntryMode::DataLayer && scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().isApplyPending() )
            return false; // 입구가 켠 레이어에 있을 수 있다 — 멈춘 게임도 씬의 `DestroyPost` 는 돈다
        if ( target._entry == SceneEntryMode::SubLevel )
        {
            SceneSubLevelSubsystem& subLevels = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
            const string            name      = target.makeSubLevelName();
            SubLevelState           state{ SubLevelState::Failed };
            const bool              bListed = subLevels.tryGetSubLevelState( name, state );
            const bool              bFailed = bListed == false || state == SubLevelState::Failed;
            if ( bFailed == false && state != SubLevelState::Loaded )
                return false;
            if ( bFailed )
            {
                SW_LOG_ERROR_ID( "WorldSubsystem.SubLevelFailed", "월드 '%#' 의 하위 레벨이 서지 못했습니다(까닭은 위 메시지)", target._id.c_str() );
                if ( bListed )
                    (void)subLevels.removeSubLevel( name );
                _state._added = AddedWorld{};
                endTravel( false );
                return true;
            }
        }
        endTravel( true );
        return true;
    }

    void WorldSubsystem::endTravel( bool bArrived )
    {
        _travel->_bArrived = bArrived;
        _travel->_step     = TravelStep::Ending;
    }

    bool WorldSubsystem::completeTravel( Scene* pScene )
    {
        const bool                  bHere         = pScene != nullptr && pScene->getHandleSerial() == _travel->_sceneSerial;
        const SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        const bool                  bStarting     = pSceneManager != nullptr && pSceneManager->isStartingActiveScene();
        if ( bHere && bStarting )
            return false; // 아직 시작하지 않아 상태를 얹을 조종자가 없다
        if ( bHere && _travel->_bNewScene )
        {
            if ( _travel->_bRunEnded )
                endRunFlags( *pScene );
            (void)_owner.applyCarried( _travel->_teleport ); // 얹지 못한 것마다 오류를 남긴다. 씬은 이미 섰으므로 끝은 그대로다
        }
        const bool bArrived = bHere && _travel->_bArrived;
        if ( bArrived )
            placeAtEntrance( *pScene );
        closeTravel( bArrived ? pScene : nullptr, bHere && bArrived == false );
        return false;
    }

    void WorldSubsystem::placeAtEntrance( const Scene& scene )
    {
        const WorldDef&               target    = _travel->_target;
        const WorldEntranceDef* const pEntrance = _travel->_entrance.empty() ? nullptr : target.findEntrance( _travel->_entrance );
        if ( pEntrance == nullptr )
            return;
        const GameObjectManager& manager = *scene.getObjectManager();
        const GameObject* const  pObject = manager.findGameObjectByName( target.makeObjectName( pEntrance->_object ) );
        if ( pObject == nullptr )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.EntranceNotLoaded", "월드 '%#' 의 입구 '%#' 오브젝트 '%#' 이 씬에 올라 있지 않아 자리를 옮기지 못했습니다 - 스트리밍 셀에 들지 않게 늘 올려 두십시오", target._id.c_str(),
                             pEntrance->_id.c_str(), pEntrance->_object.c_str() );
            return;
        }
        const bool              bEveryone = _travel->_bNewScene || _travel->_traveler.isValid() == false; // 떠난 씬의 오브젝트는 이 씬에 없다
        const GameObject* const pTraveler = bEveryone ? nullptr : manager.resolveGameObject( _travel->_traveler );
        if ( bEveryone || pTraveler != nullptr )
            (void)_owner.placePlayersAt( *pObject, pTraveler, _travel->_teleport ); // 까닭은 부른 쪽이 남긴다
        else
            SW_LOG_INFO_ID( "WorldSubsystem.TravelerGone", "월드 '%#' 로 가던 플레이어가 그 사이 사라져 입구에 세우지 않습니다", target._id.c_str() );
    }

    void WorldSubsystem::closeTravel( Scene* pArrived, bool bReopen )
    {
        const ArrivedFunction onArrived = _travel->_onArrived;
        optional<WorldDef>    closed    = std::move( _travel->_closed );
        _travel                         = nullopt; // 받는 쪽이 다음 이동을 걸 수 있게 먼저 비운다
        if ( bReopen && closed.has_value() )
            beginTravel( std::move( *closed ), hashed_string{}, nullptr, TeleportType::ResetPhysics, ArrivedFunction{} ); // 닫은 것이 없는 이동이라 또 져도 여기서 끝난다
        if ( onArrived.isBound() )
            onArrived( pArrived );
    }

    void WorldSubsystem::logSaveWait( const hashed_string& worldID, bool& inoutLogged )
    {
        if ( inoutLogged )
            return;
        inoutLogged = true;
        SW_LOG_INFO_ID( "WorldSubsystem.WaitingForSave", "월드 '%#' 로 가기를 미룹니다 - 저장이 막혀 있어('%#') 떠나는 곳을 세이브에 실을 수 없습니다", worldID.c_str(),
                        _owner.getSaveBlockList().findBlockReason()->c_str() );
    }

    const WorldDef* WorldSubsystem::findAddedWorld( const CatalogList& listCatalog, const Scene& scene ) const
    {
        const AddedWorld& added = _state._added;
        if ( added._world.empty() || PathUtil::isSameAssetID( added._scenePath, scene.getSourcePath() ) == false )
            return nullptr;
        const WorldDef* const pWorld = WorldCatalog::findWorld( listCatalog, added._world );
        if ( pWorld == nullptr )
            return nullptr;
        if ( pWorld->_entry == SceneEntryMode::DataLayer )
            return scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().isLayerActive( pWorld->_layer ) ? pWorld : nullptr;
        SubLevelState state{ SubLevelState::Removing };
        const bool    bListed = scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>().tryGetSubLevelState( pWorld->makeSubLevelName(), state );
        return bListed && state != SubLevelState::Removing ? pWorld : nullptr;
    }

    const WorldDef* WorldSubsystem::findCurrentWorld( const CatalogList& listCatalog, const Scene& scene ) const
    {
        const WorldDef* const pAdded = findAddedWorld( listCatalog, scene );
        return pAdded != nullptr ? pAdded : WorldCatalog::findWorldOfScene( listCatalog, scene.getSourcePath() );
    }

    const WorldDef* WorldSubsystem::findKeptWorld( const CatalogList& listCatalog, const Scene& scene ) const
    {
        const WorldDef* const pWorld = WorldCatalog::findWorldOfScene( listCatalog, scene.getSourcePath() );
        const bool            bKeep  = pWorld != nullptr && pWorld->shouldKeepState() && isRunEnded( *pWorld, _state._sceneRun ) == false;
        return bKeep ? pWorld : nullptr;
    }

    bool WorldSubsystem::isWaitingForSave( const CatalogList& listCatalog, const Scene& scene ) const
    {
        const WorldDef* const pKept = findKeptWorld( listCatalog, scene );
        return pKept != nullptr && pKept->shouldSaveState() && _owner.getSaveBlockList().isBlocked();
    }

    bool WorldSubsystem::needsSceneLoad( const WorldDef& target, const Scene& scene )
    {
        return target._entry != SceneEntryMode::SubLevel && PathUtil::isSameAssetID( target._map.get(), scene.getSourcePath() ) == false;
    }

    WorldSubsystem::WorldRecord* WorldSubsystem::findRecord( const hashed_string& worldID, string_view scenePath )
    {
        return VectorUtil::findIf( _state._listRecord, [&worldID, scenePath]( const WorldRecord& record )
        { return record._world == worldID && PathUtil::isSameAssetID( record._scene._scenePath, scenePath ); } );
    }

    void WorldSubsystem::removeRecord( const hashed_string& worldID, string_view scenePath )
    {
        VectorUtil::removeIf( _state._listRecord, [&worldID, scenePath]( const WorldRecord& record )
        { return record._world == worldID && PathUtil::isSameAssetID( record._scene._scenePath, scenePath ); } );
    }

    void WorldSubsystem::setRecord( WorldRecord record )
    {
        if ( WorldRecord* const pRecord = findRecord( record._world, record._scene._scenePath ) )
            *pRecord = std::move( record );
        else
            _state._listRecord.push_back( std::move( record ) );
    }

    bool WorldSubsystem::isExpired( const WorldDef& world, const WorldRecord& record ) const
    {
        if ( isRunEnded( world, record._run ) )
            return true;
        if ( world._reset != WorldReset::GameDay || record._leftDay.has_value() == false )
            return false;
        const optional<int32> today = _owner.findGameDay(); // 시계가 없는 곳에서 오면 날짜를 모른다 — 되돌리지 않는다
        return today.has_value() && *today != *record._leftDay;
    }

    void WorldSubsystem::preloadNeighbors( const Scene& scene )
    {
        if ( _neighborSceneSerial != scene.getHandleSerial() || _neighborAdded != _state._added._world )
        {
            _neighborSceneSerial = scene.getHandleSerial();
            _neighborAdded       = _state._added._world;
            _listNeighborScene.clear();
            const expected<CatalogList> listCatalog = loadCatalogs();
            if ( listCatalog.has_value() == false )
            {
                SW_LOG_ERROR_ID( "WorldSubsystem.WorldsNotListed", "팩 '%#' 의 월드 목록을 읽지 못했습니다: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
                return;
            }
            const WorldDef* const pWorld = findCurrentWorld( *listCatalog, scene );
            if ( pWorld == nullptr )
                return;
            for ( const CatalogKey<WorldDef>& neighbor : pWorld->_listNeighbor )
            {
                const WorldDef* const pNeighbor = WorldCatalog::findWorld( *listCatalog, neighbor.key() );
                if ( pNeighbor == nullptr )
                    SW_LOG_ERROR_ID( "WorldSubsystem.NeighborMissing", "월드 '%#' 의 이웃 '%#' 이 없습니다", pWorld->_id.c_str(), neighbor.c_str() );
                else if ( PathUtil::isSameAssetID( pNeighbor->_map.get(), scene.getSourcePath() ) == false )
                    VectorUtil::addUnique( _listNeighborScene, pNeighbor->_map.get() );
            }
        }
        for ( const string& scenePath : _listNeighborScene )
        {
            (void)GameInstanceSubsystem::getSubsystem<SceneSubsystem>().preloadScene( scenePath ); // 자리가 없거나 목록이 없으면 들어갈 때 읽는다
        }
    }

    bool WorldSubsystem::writeSaveState( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        const bool bNoRun   = _state._runSerial == 0 && _state._sceneRun == 0;
        const bool bNoWorld = _state._added._world.empty() && _state._listRecord.empty();
        if ( bNoRun && bNoWorld )
            return true;
        const expected<CatalogList> listCatalog = loadCatalogs();
        if ( listCatalog.has_value() == false )
        {
            SW_LOG_ERROR_ID( "WorldSubsystem.WorldsNotListed", "팩 '%#' 의 월드 목록을 읽지 못했습니다: %#", _gamePack._packRoot.c_str(), listCatalog.error() );
            return false;
        }
        SavedState saved;
        saved._runSerial = _state._runSerial;
        saved._sceneRun  = _state._sceneRun;
        saved._added     = _state._added;
        for ( const WorldRecord& record : _state._listRecord )
        {
            const WorldDef* const pWorld = WorldCatalog::findWorld( *listCatalog, record._world );
            if ( pWorld == nullptr || pWorld->shouldSaveState() == false )
                continue;
            // 하위 레벨의 상태는 바탕 씬의 세이브에 남아 있다 — 되돌릴 때가 지난 기록도 실어야 불러온 뒤 버린다.
            const bool bSkipped = record._bSubLevel == SW_FALSE && ( record._scene._saveSnapshot.empty() || isExpired( *pWorld, record ) );
            if ( bSkipped == false )
                saved._listRecord.push_back( WorldRecord{ record._world, record._leftDay, record._run, record._scene.makeSaved(), record._bSubLevel } );
        }
        return StateIO::writeBytes( saved, outBytes );
    }

    bool WorldSubsystem::readSaveState( const vector<uint8>& bytes, SavedState& outState )
    {
        SavedState state;
        if ( bytes.empty() == false )
        {
            Archive arch( bytes.data(), bytes.size() );
            if ( state.readState( arch ) == false )
            {
                SW_LOG_ERROR_ID( "WorldSubsystem.SaveStateNotRead", "세이브에 실린 월드 상태를 읽지 못했습니다 - 이 세이브를 쓰지 않습니다" );
                return false;
            }
        }
        outState = std::move( state );
        return true;
    }

    void WorldSubsystem::applySavedState( SavedState state )
    {
        _pTransition->cancel(); // 이동의 끝 알림보다 먼저 버려야 그 알림을 도착으로 읽지 않는다
        if ( _travel.has_value() )
            closeTravel( nullptr, false ); // 얹을 진행도 세이브의 것이 대신한다
        _state                    = std::move( state );
        const Scene* const pScene = MinigameSubsystem::findActivePlayScene();
        _sceneSerial              = pScene != nullptr ? pScene->getHandleSerial() : 0; // 되살린 씬은 세이브의 판 번호(`_sceneRun`)로 이어 간다
        _neighborSceneSerial      = 0;
    }
} // namespace sw
