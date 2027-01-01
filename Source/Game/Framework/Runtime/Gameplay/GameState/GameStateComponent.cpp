#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameFlagsReplication.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    /** @brief 월드 상태(플래그 · 시계 · 날씨 · 땅)를 모든 게임의 상태 스냅샷에 싣습니다 — 공유 상태가 게임의 디렉터보다 먼저 돌아온다. */
    SW_COMPONENT_STATE_CODEC( GameStateComponent )

    GameStateComponent::GameStateComponent( GameObject& owner )
        : Component{ owner }
        , _partyFlagsMutex{}
        , _pFlagsReplication{}
        , _weatherCatalog{}
        , _weather{}
        , _weatherMaterial{}
        , _weatherScene{}
        , _listClockEvent{}
        , _restore{}
        , _bOpenAtBeginPlay{ SW_FALSE }
        , _bRefusedInScene{ SW_FALSE }
        , _reserved{ 0 }
        , _weatherSeed{ DeterministicRandom32::kDefaultSeed }
    {
    }

    GameStateComponent::~GameStateComponent() = default;

    GameStateInitResult GameStateComponent::initialize( const GameStateDesc& settings )
    {
        if ( _restore.isOpen() )
            return GameStateInitResult::AlreadyInitialized;
        // 값을 범위 안으로 맞춰 열지 않는다. 시계 설정 안까지 보며, 상태를 바꾸기 전에 본다.
        if ( ConfigRangeUtil::validateRanges( settings, "GameState" ) == false )
            return GameStateInitResult::Refused;
        // 등록에서 거절된 둘째 월드 상태는 열지 않는다(`onRegister`).
        if ( _bRefusedInScene == SW_TRUE )
            return GameStateInitResult::Refused;
        if ( _clock.initialize( settings._clock ) == false )
            return GameStateInitResult::Refused;
        _flags.clear();
        clearPartyFlags();
        _weatherCatalog.bind( SharedAssetRef<WeatherCatalog>( settings._pWeatherCatalog ) );
        _weatherSeed = settings._weatherSeed;
        _weather.initialize( _weatherCatalog.findBound(), settings._weatherSeed, _clock.getSeasonName() );
        _weatherMaterial.open( _weatherCatalog.findBound() ); // 강수를 칸으로 적은 카탈로그면 지면 머티리얼이 날씨를 따른다(없으면 열지 않는다)
        _weatherScene.open( _weatherCatalog.findBound() );
        _land.initialize( settings._landWidth, settings._landHeight, settings._landCellSize, AbsolutePosition{ settings._landOrigin } );
        _listClockEvent.clear();
        return _restore.open( *this );
    }

    GameFlags* GameStateComponent::findOpenFlags( FlagScope scope, const GameObject* pSubject )
    {
        if ( isInitialized() == false )
            return nullptr;
        if ( scope == FlagScope::World )
            return &_flags;
        const GameObjectManager* const pManager = findManager();
        if ( pSubject == nullptr || pManager == nullptr )
            return nullptr;
        const GameObject* const pController = PawnComponent::findControllerObject( *pManager, *pSubject );
        const GameObject&       player      = pController != nullptr ? *pController : *pSubject; // 폰이 아니면 주체가 곧 플레이어 오브젝트다
        if ( scope == FlagScope::Party )
        {
            const CoopGroupComponent* const pGroup = CoopGroupComponent::findGroupOf( *pManager, player );
            if ( pGroup != nullptr )
                return &getOrCreatePartyFlags( pGroup->getOwner().getObjectID() );
        }
        PlayerStateComponent* const pState = player.getComponent<PlayerStateComponent>();
        return pState != nullptr ? &pState->getProgressFlags() : nullptr;
    }

    void GameStateComponent::collectOpenFlags( vector<GameFlags*>& outListFlags )
    {
        if ( isInitialized() == false )
            return;
        outListFlags.push_back( &_flags );
        {
            scoped_lock<mutex> lock{ _partyFlagsMutex };
            for ( auto& [partyID, pFlags] : _mapPartyFlags )
            {
                outListFlags.push_back( pFlags.get() );
            }
        }
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        for ( PlayerStateComponent* const pPlayer : pManager->getComponentRegistry().getAll<PlayerStateComponent>() )
        {
            if ( pPlayer != nullptr )
                outListFlags.push_back( &pPlayer->getProgressFlags() );
        }
    }

    GameFlags& GameStateComponent::getOrCreatePartyFlags( uint64 partyID )
    {
        scoped_lock<mutex>     lock{ _partyFlagsMutex };
        unique_ptr<GameFlags>& pFlags = _mapPartyFlags[partyID];
        if ( pFlags == nullptr )
            pFlags = make_unique<GameFlags>( FlagScope::Party );
        return *pFlags;
    }

    void GameStateComponent::clearPartyFlags()
    {
        scoped_lock<mutex> lock{ _partyFlagsMutex };
        for ( auto& [partyID, pFlags] : _mapPartyFlags )
        {
            pFlags->clear();
        }
    }

    void GameStateComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        // 월드 상태는 씬에 하나다 — 둘째를 들이면 시계 · 날씨를 읽는 쪽(`findOpen`)이 등록 순서에 따라 다른 판을 본다(하위 레벨 미니게임이 바탕 씬에 판 상태를 둔 경우).
        // 열 때가 아니라 등록에서 거절한다: 둘째는 `initialize` 를 거절해 열리지 않는다(언리얼은 월드에 AGameState 하나를 GameMode 가 만든다). 거절한 것은 첫째가 아니다.
        for ( const GameStateComponent* pRegistered : manager.getComponentRegistry().getAll<GameStateComponent>() )
        {
            if ( pRegistered == this || pRegistered->_bRefusedInScene == SW_TRUE )
                continue;
            SW_LOG_ERROR_ID( "GameState.SecondInScene", "GameState: refused to register on '%#' - '%#' already holds the world state of this scene (one per scene)",
                             getOwnerName().c_str(), pRegistered->getOwnerName().c_str() );
            _bRefusedInScene = SW_TRUE;
            return;
        }
        _bRefusedInScene = SW_FALSE;
    }

    void GameStateComponent::onUnregister( GameObjectManager& manager )
    {
        _bRefusedInScene = SW_FALSE;
        Component::onUnregister( manager );
    }

    void GameStateComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 디렉터가 열지 않는 씬(시연 · 테스트 · 땅만 차지하는 키트)만 데이터로 연다 — 디렉터가 여는 씬은 그 설정으로 디렉터가 연다.
        if ( _bOpenAtBeginPlay == SW_FALSE )
            return;
        // 땅 원점은 이 오브젝트 기준이다 — 하위 레벨로 얹은 미니게임(놀이공원처럼 땅을 절대 자리로 차지하는 키트)이 앵커를 따라간다.
        GameStateDesc               settings = _openSettings;
        const SceneComponent* const pOrigin  = findOwnerScene();
        const GameObjectManager*    pManager = findManager();
        if ( pOrigin != nullptr && pManager != nullptr )
            settings._landOrigin = settings._landOrigin + pManager->getWorldOrigin().toAbsolute( pOrigin->getWorldPosition() );
        if ( initialize( settings ) == GameStateInitResult::Refused )
            SW_LOG_ERROR_ID( "GameState.OpenAtBeginPlayRefused", "GameState: could not open with the open settings at begin play" );
    }

    void GameStateComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _listClockEvent.clear();
        // 열리기 전에도 건다 — 서버의 판이 먼저 열려 보낸 플래그를 받을 처리기가 있어야 한다
        const bool bLinked = _bRefusedInScene == SW_FALSE && SceneNetContextSubsystem::findBoundFor( *this ) != nullptr;
        if ( bLinked )
        {
            context.deferPostTickOnComponent( *this, []( GameStateComponent& state, GameObjectManager& manager )
            {
                if ( state._pFlagsReplication == nullptr )
                    state._pFlagsReplication = make_unique<GameFlagsReplication>();
                state._pFlagsReplication->update( state, manager );
            } );
        }
        if ( _restore.isOpen() == false )
            return;
        // 콘텐츠 규칙(마인크래프트 doDaylightCycle · doWeatherCycle 자리): 0 이면 시각 · 날씨가 바뀌지 않는다
        static const hashed_string     s_timeRule( "world.timeCycle" );
        static const hashed_string     s_weatherRule( "world.weatherCycle" );
        const GameObjectManager* const pRuleWorld = getOwner().getManager();
        if ( ContentRulesComponent::isRuleOn( pRuleWorld, s_timeRule ) )
            _clock.update( context.getDeltaTime().count() );
        _clock.pollEvents( _listClockEvent ); // 날이 넘어가면 평판 컴포넌트가 이 알림을 읽고 평판을 식힌다(`ReputationComponent::onTick`)
        if ( findWeather() != nullptr && _clock.isPaused() == false )
        {
            const float32 gameSeconds  = context.getDeltaTime().count() * _clock.getTimeScale() * static_cast<float32>( constant::time::kSecondsPerDay ) / _clock.getSettings()._dayLength.toSecondsFloat32();
            const bool    bHoldWeather = ContentRulesComponent::isRuleOn( pRuleWorld, s_weatherRule ) == false;
            (void)_weather.update( gameSeconds, _clock.getSeasonName(), bHoldWeather );
        }
        _weatherCatalog.deferRelinkWhenStale<&GameStateComponent::relinkWeatherCatalog>( context, *this );
        // 묶음 · 다른 컴포넌트의 배율 · 소리는 게임 스레드만 고친다 — 쓰기는 틱 뒤에 한다(씬에 하나인 컴포넌트라 큐에 일 하나다).
        if ( _weatherMaterial.isOpen() || _weatherScene.isOpen() )
        {
            context.deferPostTickOnComponent( *this, []( GameStateComponent& state, GameObjectManager& manager )
            {
                state._weatherMaterial.apply( state._weather );
                state._weatherScene.apply( manager, state._weather, state._clock.getHour() );
            } );
        }
    }

    int32 GameStateComponent::readDay( const GameObjectManager* pManager )
    {
        const GameStateComponent* const pWorld = findOpen( pManager );
        return pWorld != nullptr ? pWorld->getClock().getDay() : 0;
    }

    void GameStateComponent::relinkWeatherCatalog()
    {
        _weatherCatalog.relink( [this]( const WeatherCatalog& catalog )
        {
            _weatherMaterial.close();
            _weatherScene.close( findMutableManager() );
            _restore.rebind( *this, [this, &catalog]
            { _weather.initialize( &catalog, _weatherSeed, _clock.getSeasonName() ); } );
            _weatherMaterial.open( &catalog );
            _weatherScene.open( &catalog );
        } );
    }

    void GameStateComponent::onEndPlay()
    {
        _pFlagsReplication.reset();
        _weatherMaterial.close();
        _weatherScene.close( findMutableManager() );
        Component::onEndPlay();
    }

    void GameStateComponent::serializeState( StateIO& io )
    {
        if ( _restore.writeBeforeOpen( io ) )
            return;
        io.reflected( *this );
        io.value( _weather ); // 날씨 정의는 id 로 싣고 지금 카탈로그에서 다시 찾는다 — 반사는 리플렉션 구조체의 안쪽 칸만 싣는다
        serializePartyFlags( io );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            _listClockEvent.clear();
    }

    void GameStateComponent::serializePartyFlags( StateIO& io )
    {
        vector<uint64> listPartyID;
        if ( io.isReading() )
        {
            clearPartyFlags();
        }
        else
        {
            scoped_lock<mutex> lock{ _partyFlagsMutex };
            for ( const auto& [partyID, pFlags] : _mapPartyFlags )
            {
                if ( pFlags->getCount() > 0 )
                    listPartyID.push_back( partyID );
            }
            VectorUtil::sort( listPartyID );
        }
        io.list( listPartyID, [this]( StateIO& entryIO, uint64& partyID )
        {
            entryIO.objectID( partyID );
            GameFlags dropped{ FlagScope::Party }; // 이 판에 없는 파티(옮길 id 가 없어 0)의 몫은 읽고 버린다
            entryIO.value( partyID != 0 ? getOrCreatePartyFlags( partyID ) : dropped );
        } );
    }

    GameStateComponent* GameStateComponent::openOnOwner( const Component& component, const GameStateDesc& settings )
    {
        GameStateComponent* pState = findOnOwner( component );
        if ( pState == nullptr )
        {
            SW_LOG_ERROR_ID( "GameState.MissingOnOwner", "no GameStateComponent in front of the game mode on this object - the game cannot start" );
            return nullptr;
        }
        return pState->initialize( settings ) != GameStateInitResult::Refused ? pState : nullptr; // 거절한 까닭은 `initialize` 가 남겼다
    }

    GameStateComponent* GameStateComponent::findOnOwner( const Component& component )
    {
        return component.getOwner().getComponent<GameStateComponent>();
    }

    GameStateComponent* GameStateComponent::findOpen( const GameObjectManager* pManager )
    {
        if ( pManager == nullptr )
            return nullptr;
        for ( GameStateComponent* pState : pManager->getComponentRegistry().getAll<GameStateComponent>() )
        {
            if ( pState->isInitialized() )
                return pState; // 씬에 하나다(`onRegister` 가 둘째를 거절한다)
        }
        return nullptr;
    }

    float32 GameStateComponent::readWeather( const GameObjectManager& manager, const hashed_string& valueName )
    {
        const GameStateComponent* pState = findOpen( &manager );
        return pState != nullptr ? pState->getWeather().computeValue( valueName ) : 0.0f;
    }
} // namespace sw
