#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Overworld/Component/OverworldGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Visual/2D/SpriteFlashComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/TileMap/TileMapComponent.h"
#include "Engine/World/TileMap/TileMapData.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/WorldSubsystem.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

#include <utility>

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kGameModeStateFormat{ "TOWN" }; // 게임에서 키트로 옮기기 전 태그 그대로(바꿀 까닭이 없다)

        /** @brief 워프로 연 씬 @p pScene 의 오버월드에 주인공을 세웁니다. 씬을 열지 못했거나 오버월드가 없으면 알립니다. */
        void arriveInScene( Scene* pScene, const string& mapPath, const int2& tile )
        {
            GameObjectManager* const          pManager   = Scene::findObjectManager( pScene );
            OverworldGameModeComponent* const pOverworld = pManager != nullptr ? pManager->getComponentRegistry().findUnique<OverworldGameModeComponent>() : nullptr;
            if ( pOverworld == nullptr )
            {
                SW_LOG_ERROR_ID( "OverworldGameMode.WarpSceneNoOverworld", "[Overworld] the warp to map '%#' %# - the hero is not placed", mapPath,
                                 pScene == nullptr ? "could not open its scene" : "opened a scene with no Overworld Game Mode" );
                return;
            }
            (void)pOverworld->arriveAt( mapPath, tile ); // 맞지 않는 도착은 `arriveAt` 이 알린다
        }
    } // namespace

    OverworldGameModeComponent::OverworldGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _tileMap{}
        , _listVillager{}
        , _mapOrigin{ 0.0f, 0.0f, 0.0f }
        , _heroPosition{ 0.0f, 0.0f, 0.0f }
        , _talkTarget{}
        , _pendingTarget{}
        , _pendingTalk{ TalkRequest::None }
        , _pendingTravel{ TravelRequest::None }
        , _tileSize{ 1.0f }
        , _pendingWarpTile{ 0, 0 }
        , _pendingWarpMap{}
    {
    }

    OverworldGameModeComponent::~OverworldGameModeComponent() = default;

    // ------------------------------------------------------------------------------
    // 데이터
    // ------------------------------------------------------------------------------
    bool OverworldGameModeComponent::startGame()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return false;
        const TileMapComponent* pGround = findLayer( _ground, "ground" );
        if ( pGround == nullptr )
            return false;
        if ( _tileMap.assign( pGround->getTileMap(), pGround->getTileSet() ) == false )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.GroundLayerCannotBecome", "[Overworld] the ground layer '%#' cannot become a walk grid", pGround->getTileMap()._sourcePath );
            return false;
        }
        if ( _props.isValid() )
        {
            const TileMapComponent* pProps = findLayer( _props, "props" );
            if ( pProps == nullptr || _tileMap.addSolidLayer( pProps->getTileMap(), pProps->getTileSet() ) == false )
                return false;
        }
        const GameObject*     pGroundObject = pManager->resolveGameObject( _ground );
        const SceneComponent* pGroundScene  = pGroundObject->getPrimarySceneComponent();
        if ( pGroundScene == nullptr )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.GroundObjectNoScene", "[Overworld] the ground object has no scene component - the map has no place in the world" );
            return false;
        }
        _mapOrigin = pGroundScene->getWorldPosition();
        _tileSize  = pGround->getTileSet().getTileSize();
        if ( findHeroPawn() == nullptr )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.HeroObjectNoPawnComponent", "[Overworld] the hero object has no PawnComponent - the overworld cannot start" );
            return false;
        }
        if ( findHeroPawn()->findButton( _interactButton ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.HeroPawnNoButton", "[Overworld] the hero pawn has no button '%#' (Interact Button)", _interactButton.c_str() );
            return false;
        }
        if ( collectVillagers( *pManager ) == false )
            return false;
        if ( _moverSettings._encounterRate > 0.0f && _encounterMinigame.empty() )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.EncounterNoMinigame", "[Overworld] the mover has encounter rate %# but no Encounter Minigame - a wild encounter would have no battle to enter",
                             _moverSettings._encounterRate );
            return false;
        }

        _mover = OverworldTileMover{};
        _mover.setSettings( _moverSettings );
        _mover.setTileMap( &_tileMap );
        _mover.setPosition( _tileMap.getSpawnX(), _tileMap.getSpawnY() );
        _stepFromTile  = int2{ _tileMap.getSpawnX(), _tileMap.getSpawnY() };
        _stepElapsed   = _moverSettings._step.toSecondsFloat32();
        _talkTarget    = GameObjectHandle{};
        _pendingTarget = GameObjectHandle{};
        _pendingTalk   = TalkRequest::None;
        _pendingTravel = TravelRequest::None;
        _pendingWarpMap.clear();
        _shownLineCount    = 0;
        _finishedTalkCount = 0;
        updateHeroPosition();
        return true;
    }

    const TileMapComponent* OverworldGameModeComponent::findLayer( GameObjectHandle layer, const utf8* pRole ) const
    {
        const GameObjectManager* pManager  = findManager();
        const GameObject*        pObject   = pManager != nullptr ? pManager->resolveGameObject( layer ) : nullptr;
        const TileMapComponent*  pRenderer = pObject != nullptr ? pObject->getComponent<TileMapComponent>() : nullptr;
        if ( pRenderer == nullptr || pRenderer->getTileMap()._width <= 0 )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.LayerObjectNoLoaded", "[Overworld] the %# layer object has no loaded TileMapComponent", pRole );
            return nullptr;
        }
        return pRenderer;
    }

    bool OverworldGameModeComponent::collectVillagers( GameObjectManager& manager )
    {
        _listVillager.clear();
        bool bAllPlaced = true;
        for ( const DialogueRunnerComponent* pRunner : manager.getComponentRegistry().getAll<DialogueRunnerComponent>() )
        {
            const GameObject&     owner  = pRunner->getOwner();
            const SceneComponent* pScene = pRunner->findOwnerScene();
            if ( pScene == nullptr )
                continue;
            const int2 tile          = computeTile( pScene->getWorldPosition() );
            const bool bInsideTheMap = 0 <= tile._x && tile._x < _tileMap.getWidth() && 0 <= tile._y && tile._y < _tileMap.getHeight();
            if ( bInsideTheMap == false )
            {
                SW_LOG_ERROR_ID( "OverworldGameMode.VillagerStandsOutsideX", "[Overworld] villager '%#' stands outside the %#x%# map (tile %#,%#)", owner.getName().c_str(), _tileMap.getWidth(), _tileMap.getHeight(),
                                 tile._x, tile._y );
                bAllPlaced = false;
                continue;
            }
            _tileMap.setWalkable( tile._x, tile._y, false ); // 주민이 선 칸은 걸어 들어갈 수 없다
            _listVillager.push_back( Villager{ tile, owner.getHandle() } );
        }
        // 때리는 표적(허수아비) — 대화 러너 없이 타격 번쩍임만 단 스프라이트도 상호작용 상대다.
        for ( const SpriteFlashComponent* pFlash : manager.getComponentRegistry().getAll<SpriteFlashComponent>() )
        {
            const GameObject&     owner  = pFlash->getOwner();
            const SceneComponent* pScene = owner.getPrimarySceneComponent();
            if ( pScene == nullptr || owner.getComponent<DialogueRunnerComponent>() != nullptr )
                continue;
            const int2 tile = computeTile( pScene->getWorldPosition() );
            _tileMap.setWalkable( tile._x, tile._y, false );
            _listVillager.push_back( Villager{ tile, owner.getHandle() } );
        }
        return bAllPlaced;
    }

    int2 OverworldGameModeComponent::computeTile( const float3& worldPosition ) const
    {
        const float32 column = ( worldPosition._x - _mapOrigin._x ) / _tileSize;
        const float32 row    = ( _mapOrigin._y - worldPosition._y ) / _tileSize;
        return int2{ GridTopology::floorToCoordinate( column ), GridTopology::floorToCoordinate( row ) };
    }

    float3 OverworldGameModeComponent::computeTileCenter( int32 x, int32 y ) const
    {
        // 렌더러와 같은 배치 — 열은 +X, 행은 -Y 로 자란다(`TileMapComponent`).
        return float3{ _mapOrigin._x + ( static_cast<float32>( x ) + 0.5f ) * _tileSize, _mapOrigin._y - ( static_cast<float32>( y ) + 0.5f ) * _tileSize, _mapOrigin._z };
    }

    const OverworldGameModeComponent::Villager* OverworldGameModeComponent::findVillager( const int2& tile ) const
    {
        return VectorUtil::findBy<&Villager::_tile>( _listVillager, tile );
    }

    const PawnComponent* OverworldGameModeComponent::findHeroPawn() const
    {
        return findOn<PawnComponent>( _hero );
    }

    // ------------------------------------------------------------------------------
    // 상태
    // ------------------------------------------------------------------------------
    void OverworldGameModeComponent::onWorldOriginShifted( const float3& delta )
    {
        _mapOrigin += delta;
        _heroPosition += delta;
    }

    void OverworldGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kGameModeStateFormat );
        if ( io.isOk() == false )
            return;
        // 이동기, 걷는 중인 걸음(출발 칸 · 지난 시간)과 대화 수는 상태 칸이다(`GameModeComponent::serializeState`, 아래 끝 0 은 칸의 `Min`).
        if ( io.isReading() )
            _stepElapsed = MathUtil::min( _stepElapsed, _moverSettings._step.toSecondsFloat32() ); // 걸음 시간을 줄인 씬에서 읽어도 걸음이 끝난 자리를 넘지 않는다
        io.end();
        if ( io.isReading() && io.isOk() )
        {
            _mover.setTileMap( &_tileMap );
            _mover.setInputEnabled( true ); // 대화 중 걸음은 `isTalking` 이 막는다(이동기 입력 깃발은 쓰지 않는다)
        }
    }

    void OverworldGameModeComponent::onStateRestored( bool /*bRestored*/ )
    {
        // 대화 진행은 러너가 싣는다. 앞 판의 대화 상대는 버리고 러너가 다 들어온 뒤(첫 규칙 걸음) 다시 잇는다.
        _talkTarget    = GameObjectHandle{};
        _pendingTarget = GameObjectHandle{};
        _pendingTalk   = TalkRequest::Relink;
        _pendingTravel = TravelRequest::None; // 앞 판에서 받은 이동이다 — 되살린 판은 그 걸음 뒤의 자리에 있다
        updateHeroPosition();
    }

    bool OverworldGameModeComponent::arriveAt( string_view mapPath, const int2& tile )
    {
        if ( isStarted() == false || string_view( _tileMap.getSourcePath() ) != mapPath )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.ArrivalMapMismatch", "[Overworld] a warp to map '%#' arrived in a scene whose overworld %# - the hero stays at the spawn", mapPath,
                             isStarted() ? "walks another map" : "did not start" );
            return false;
        }
        return placeHero( tile );
    }

    bool OverworldGameModeComponent::placeHero( const int2& tile )
    {
        if ( _tileMap.isWalkable( tile._x, tile._y ) == false )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.WarpTargetNotWalkable", "[Overworld] the warp target tile %#,%# on map '%#' cannot be walked on - the hero stays", tile._x, tile._y,
                             _tileMap.getSourcePath() );
            return false;
        }
        _mover.setPosition( tile._x, tile._y );
        _stepFromTile = tile;
        _stepElapsed  = _moverSettings._step.toSecondsFloat32();
        updateHeroPosition();
        return true;
    }

    void OverworldGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "OverworldGameMode.TownReadyWASDArrows", "[Overworld] town is ready - WASD / arrows walk one tile, Space / E talk to the villager you face (%# villager(s))",
                        static_cast<uint32>( _listVillager.size() ) );
    }

    // ------------------------------------------------------------------------------
    // 규칙(PrePhysics, 워커)
    // ------------------------------------------------------------------------------
    void OverworldGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const float32        deltaTime = frameTime.count();
        const PawnComponent* pHero     = findHeroPawn();
        if ( pHero == nullptr )
            return;
        const GameSceneSubsystem* const pSceneFlow = GameInstanceSubsystem::findSubsystem<GameSceneSubsystem>();
        const WorldSubsystem* const     pWorlds    = GameInstanceSubsystem::findSubsystem<WorldSubsystem>();
        const bool                      bLeaving   = ( pSceneFlow != nullptr && pSceneFlow->hasPendingSceneLoad() ) || ( pWorlds != nullptr && pWorlds->isTraveling() );
        if ( bLeaving )
            return; // 맵 · 전투 씬으로 옮겨 가는 중이다 — 내려갈 씬에서 걷거나 다른 이동을 겹쳐 걸지 않는다
        if ( _pendingTalk == TalkRequest::Relink )
            relinkOpenTalk();
        const ControlIntent&  intent         = pHero->getIntent();
        const optional<int32> interactButton = pHero->findButton( _interactButton );
        if ( isTalking() )
        {
            // 대화 중에는 걷지 않는다. 상호작용 버튼은 다음 줄이다.
            // 말을 건 상호작용 잠금은 대화 중에 풀어야 대화를 닫은 직후의 다음 누름이 버려지지 않는다.
            _mover.advanceTime( frameTime );
            // 선택 화면이나 선택 제한 시간이 대화를 끝낼 수 있다 — 러너는 플러시(게임 스레드)에서만 바뀌어 여기서 읽어도 된다.
            const DialogueRunnerComponent* const pRunner = findOn<DialogueRunnerComponent>( _talkTarget );
            if ( pRunner == nullptr || pRunner->isWaiting() == false )
            {
                _talkTarget = GameObjectHandle{};
                ++_finishedTalkCount;
                return;
            }
            if ( intent.wasTriggered( interactButton ) )
                _pendingTalk = TalkRequest::Advance;
            return;
        }

        const int2 tileBefore{ _mover.getTileX(), _mover.getTileY() };
        _mover.update( frameTime, intent, interactButton );
        if ( _mover.consumeMovedFlag() )
        {
            _stepFromTile = tileBefore;
            _stepElapsed  = 0.0f;
        }
        else
        {
            _stepElapsed = MathUtil::min( _stepElapsed + deltaTime, _moverSettings._step.toSecondsFloat32() );
        }
        if ( _mover.consumeInteractRequest() )
        {
            int2 facingTile{};
            _mover.getFacingTile( facingTile._x, facingTile._y );
            const Villager* pVillager = findVillager( facingTile );
            if ( pVillager != nullptr )
            {
                _pendingTalk   = TalkRequest::Start;
                _pendingTarget = pVillager->_object;
            }
        }
        consumeTravelRequests();
        updateHeroPosition();
    }

    void OverworldGameModeComponent::consumeTravelRequests()
    {
        // 요청은 걸음을 시작할 때 선다. 걸음이 끝나기를 기다리면 누른 채 걷는 주인공이 같은 갱신에서 다음 칸으로 떠나 요청이 쌓인 채 세이브에 실린다.
        string mapPath;
        int2   tile{};
        if ( _mover.consumeWarpRequest( mapPath, tile._x, tile._y ) )
        {
            if ( mapPath.empty() || mapPath == _tileMap.getSourcePath() ) // 빈 대상은 같은 맵이다(`TileWarpParams::_targetMap`)
            {
                (void)placeHero( tile ); // 걸을 수 없는 도착 칸은 `placeHero` 가 알리고 주인공은 워프 칸에 남는다
                return;
            }
            _pendingTravel   = TravelRequest::Warp;
            _pendingWarpMap  = std::move( mapPath );
            _pendingWarpTile = tile;
            return;
        }
        if ( _mover.consumeEncounterRequest() )
            _pendingTravel = TravelRequest::Encounter;
    }

    void OverworldGameModeComponent::relinkOpenTalk()
    {
        _pendingTalk = TalkRequest::None;
        for ( const Villager& villager : _listVillager )
        {
            // 러너는 플러시(게임 스레드)에서만 바뀐다 — 규칙 걸음이 읽어도 쓰는 쪽과 겹치지 않는다(주인공 의도를 읽는 것과 같다).
            const DialogueRunnerComponent* pRunner = findOn<DialogueRunnerComponent>( villager._object );
            if ( pRunner != nullptr && pRunner->isWaiting() )
            {
                _talkTarget = villager._object;
                return;
            }
        }
    }

    void OverworldGameModeComponent::updateHeroPosition()
    {
        const float3  to          = computeTileCenter( _mover.getTileX(), _mover.getTileY() );
        const float3  from        = computeTileCenter( _stepFromTile._x, _stepFromTile._y );
        const float32 stepSeconds = _moverSettings._step.toSecondsFloat32();
        const float32 progress    = stepSeconds > 0.0f ? MathUtil::clamp( _stepElapsed / stepSeconds, 0.0f, 1.0f ) : 1.0f;
        _heroPosition             = from + ( to - from ) * progress;
    }

    // ------------------------------------------------------------------------------
    // 대화(틱이 끝난 뒤, 게임 스레드)
    // ------------------------------------------------------------------------------
    void OverworldGameModeComponent::onFlush( GameObjectManager& manager, bool /*bRespawnViews*/ )
    {
        // 세우는 런타임 오브젝트가 없다 — 모습은 모두 씬에 있다
        processTalk( manager );
        processTravel( manager );
    }

    void OverworldGameModeComponent::processTravel( GameObjectManager& manager )
    {
        const TravelRequest request = _pendingTravel;
        _pendingTravel              = TravelRequest::None;
        switch ( request )
        {
            case TravelRequest::None:
            {
                break;
            }
            case TravelRequest::Warp:
            {
                travelToWarpMap();
                break;
            }
            case TravelRequest::Encounter:
            {
                enterEncounter( manager );
                break;
            }
        }
    }

    void OverworldGameModeComponent::travelToWarpMap()
    {
        const string mapPath = std::move( _pendingWarpMap );
        _pendingWarpMap.clear();
        const shared_ptr<const TileMapData> pTarget = SharedAssetCache<TileMapData>::load( mapPath ).snapshot();
        if ( pTarget == nullptr || pTarget->_scenePath.empty() )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.WarpMapNoScene", "[Overworld] the warp target map '%#' %# - the hero stays", mapPath, pTarget != nullptr ? "names no scene" : "cannot be read" );
            return;
        }
        WorldSubsystem* const pWorlds = GameInstanceSubsystem::findSubsystem<WorldSubsystem>();
        if ( pWorlds == nullptr )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.WarpNoSceneFlow", "[Overworld] the warp to map '%#' has no game to travel in - the hero stays", mapPath );
            return;
        }
        // 떠나는 판의 상태를 남길지는 월드 줄이 정한다. 도착은 맵과 칸만 들고 새 씬의 오버월드가 한다(언리얼 OpenLevel 의 ?Portal= 옵션 자리).
        // 맵 경로(글)를 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 공유 사본으로 넘긴다.
        const shared_ptr<const string>        pMapPath  = sw::make_shared<const string>( mapPath );
        const int2                            tile      = _pendingWarpTile;
        const WorldSubsystem::ArrivedFunction onArrived = SW_DELEGATE_LAMBDA( WorldSubsystem::ArrivedFunction, [pMapPath, tile]( Scene* pScene )
        { arriveInScene( pScene, *pMapPath, tile ); } );
        if ( pWorlds->requestTravelToMap( pTarget->_scenePath, onArrived ) == false )
            SW_LOG_ERROR_ID( "OverworldGameMode.WarpSceneRefused", "[Overworld] the scene '%#' of warp target map '%#' could not be requested - the hero stays", pTarget->_scenePath, mapPath );
    }

    void OverworldGameModeComponent::enterEncounter( const GameObjectManager& manager ) const
    {
        MinigameSubsystem* const pFlow = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        if ( pFlow == nullptr )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.EncounterNoMinigameFlow", "[Overworld] a wild encounter has no game to enter '%#' in - the encounter is dropped", _encounterMinigame.c_str() );
            return;
        }
        // 하위 레벨 전투는 주인공 자리에 얹는다(입구 볼륨 `MinigameTriggerComponent` 와 같다). 씬 전환 전투는 자리를 보지 않는다.
        optional<SubLevelPlacement> placement = nullopt;
        if ( const GameObject* const pHero = manager.resolveGameObject( _hero ) )
            placement = MinigameSubsystem::makeAnchorPlacement( *pHero );
        pFlow->requestEnter( _encounterMinigame.view(), placement );
    }

    void OverworldGameModeComponent::processTalk( GameObjectManager& manager )
    {
        const TalkRequest request = _pendingTalk;
        if ( request == TalkRequest::None || request == TalkRequest::Relink )
            return; // 다시 잇기는 규칙 걸음이 한다 — 복원 직후 플러시에서는 러너가 아직 상태를 받지 않았을 수 있다
        _pendingTalk                       = TalkRequest::None;
        const GameObjectHandle   target    = request == TalkRequest::Start ? _pendingTarget : _talkTarget;
        GameObject*              pObject   = manager.resolveGameObject( target );
        DialogueRunnerComponent* pRunner   = pObject != nullptr ? pObject->getComponent<DialogueRunnerComponent>() : nullptr;
        _pendingTarget                     = GameObjectHandle{};
        SpriteFlashComponent* const pFlash = pRunner == nullptr && pObject != nullptr ? pObject->getComponent<SpriteFlashComponent>() : nullptr;
        if ( pFlash != nullptr )
        {
            pFlash->flash(); // 말 상대가 아닌 표적을 친다
            return;
        }
        if ( pRunner == nullptr )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.VillagerTalkGoneTalk", "[Overworld] the villager to talk to is gone - the talk is closed" );
            _talkTarget = GameObjectHandle{};
            return;
        }
        pRunner->setListener( _hero ); // 대화의 호감 조건 · 동작은 말을 거는 주인공의 것이다
        const bool bStepped = request == TalkRequest::Start ? pRunner->startDialogue() : pRunner->advance();
        if ( bStepped == false && request == TalkRequest::Start )
        {
            SW_LOG_ERROR_ID( "OverworldGameMode.VillagerNoDialogueStart", "[Overworld] villager '%#' has no dialogue to start (empty or unreadable graph)", pObject->getName().c_str() );
            return;
        }
        switch ( pRunner->getState() )
        {
            case DialogueRunnerState::ShowingDialogue:
            {
                _talkTarget = target;
                ++_shownLineCount;
                break;
            }
            case DialogueRunnerState::WaitingForChoice:
            {
                if ( pRunner->hasChoiceView() )
                {
                    _talkTarget = target; // 고르기는 선택 화면이 러너에 넘기고, 끝난 대화는 규칙 걸음이 닫는다
                    if ( bStepped )
                        ++_shownLineCount; // 고르는 중의 상호작용 누름은 러너가 거절한다 — 새로 보인 줄이 아니다
                    break;
                }
                // 고를 수 없는 대화를 열어 두면 주인공이 멈춘다. 데이터 오류로 알리고 닫는다.
                SW_LOG_ERROR_ID( "OverworldGameMode.VillagerAsksChoiceBut", "[Overworld] villager '%#' asks a choice, but has no Dialogue Choice Panel - the talk is closed", pObject->getName().c_str() );
                pRunner->stopDialogue();
                _talkTarget = GameObjectHandle{};
                break;
            }
            case DialogueRunnerState::Idle:
            case DialogueRunnerState::Finished:
            {
                _talkTarget = GameObjectHandle{};
                ++_finishedTalkCount;
                break;
            }
        }
    }
} // namespace sw
