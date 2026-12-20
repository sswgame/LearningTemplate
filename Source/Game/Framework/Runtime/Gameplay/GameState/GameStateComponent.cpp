#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 월드 상태(플래그 · 시계 · 날씨 · 땅)를 모든 게임의 상태 스냅샷에 싣습니다 — 공유 상태가 게임의 디렉터보다 먼저 돌아온다. */
        const StatefulComponentRegistrar<GameStateComponent> s_gameStateRegistration{ "GameStateComponent" };
    } // namespace
} // namespace sw

namespace sw
{
    GameStateComponent::GameStateComponent()
        : _weatherSeed{ DeterministicRandom32::kDefaultSeed }
        , _weatherCatalog{}
        , _weather{}
        , _weatherMaterial{}
        , _weatherScene{}
        , _listClockEvent{}
        , _restore{}
        , _bWeather{ SW_FALSE }
        , _bOpenAtBeginPlay{ SW_FALSE }
        , _bRefusedInScene{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    GameStateComponent::~GameStateComponent() = default;

    GameStateInitResult GameStateComponent::initialize( const GameStateDesc& settings )
    {
        if ( _restore.isOpen() )
            return GameStateInitResult::AlreadyInitialized;
        // 값을 범위 안으로 맞춰 열지 않는다. 시계 설정 안까지 보며, 상태를 바꾸기 전에 본다.
        if ( ConfigRangeUtil::acceptRanges( settings, "GameState" ) == false )
            return GameStateInitResult::Refused;
        // 등록에서 거절된 둘째 월드 상태는 열지 않는다(`onRegister`).
        if ( _bRefusedInScene == SW_TRUE )
            return GameStateInitResult::Refused;
        if ( _clock.initialize( settings._clock ) == false )
            return GameStateInitResult::Refused;
        _flags.clear();
        _weatherCatalog.bind( SharedAssetRef<WeatherCatalog>( settings._pWeatherCatalog ) );
        _weatherSeed = settings._weatherSeed;
        _weather.initialize( _weatherCatalog.findBound(), settings._weatherSeed, _clock.getSeasonName() );
        _bWeather = settings._pWeatherCatalog != nullptr ? SW_TRUE : SW_FALSE;
        _weatherMaterial.open( _weatherCatalog.findBound() ); // 강수를 칸으로 적은 카탈로그면 지면 머티리얼이 날씨를 따른다(없으면 열지 않는다)
        _weatherScene.open( _weatherCatalog.findBound() );
        _land.initialize( settings._landWidth, settings._landHeight, settings._landCellSize, AbsolutePosition{ settings._landOrigin } );
        _listClockEvent.clear();
        return _restore.open( *this );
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
        if ( _restore.isOpen() == false )
            return;
        _clock.update( context.getDeltaTime().count() );
        _clock.pollEvents( _listClockEvent ); // 날이 넘어가면 평판 컴포넌트가 이 알림을 읽고 평판을 식힌다(`ReputationComponent::onTick`)
        if ( _bWeather == SW_TRUE && _clock.isPaused() == false )
            (void)_weather.update( context.getDeltaTime().count() * _clock.getTimeScale() * static_cast<float32>( constant::time::kSecondsPerDay ) / _clock.getSettings()._dayLength.toSecondsFloat32(), _clock.getSeasonName() );
        if ( _weatherCatalog.isStale() )
        {
            context.deferPostTickOnComponent( *this, []( GameStateComponent& state )
            { state.relinkWeatherCatalog(); } );
        }
        // 묶음 · 다른 컴포넌트의 배율 · 소리는 게임 스레드만 고친다 — 쓰기는 틱 뒤에 한다(씬에 하나인 컴포넌트라 큐에 일 하나다).
        if ( _weatherMaterial.isOpen() || _weatherScene.isOpen() )
        {
            context.deferPostTickOnComponent( *this, []( GameStateComponent& state, GameObjectManager& manager )
            {
                state._weatherMaterial.apply( state._weather );
                state._weatherScene.apply( manager, state._weather );
            } );
        }
    }

    void GameStateComponent::relinkWeatherCatalog()
    {
        _weatherCatalog.relink( [this]( const WeatherCatalog& catalog )
        {
            _weatherMaterial.close();
            _weatherScene.close( findMutableManager() );
            _restore.rebind( *this, [this, &catalog]()
            { _weather.initialize( &catalog, _weatherSeed, _clock.getSeasonName() ); } );
            _weatherMaterial.open( &catalog );
            _weatherScene.open( &catalog );
        } );
    }

    void GameStateComponent::onEndPlay()
    {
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
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            _listClockEvent.clear();
    }

    GameStateComponent* GameStateComponent::openOnOwner( const Component& component, const GameStateDesc& settings, GameStateInitResult& outResult )
    {
        outResult                  = GameStateInitResult::Refused;
        GameStateComponent* pState = findOnOwner( component );
        if ( pState == nullptr )
        {
            SW_LOG_ERROR_ID( "GameState.MissingOnOwner", "no GameStateComponent in front of the game mode on this object - the game cannot start" );
            return nullptr;
        }
        outResult = pState->initialize( settings );
        return outResult != GameStateInitResult::Refused ? pState : nullptr; // 거절한 까닭은 `initialize` 가 남겼다
    }

    GameStateComponent* GameStateComponent::openOnOwner( const Component& component, const GameStateDesc& settings )
    {
        GameStateInitResult result = GameStateInitResult::Refused;
        return openOnOwner( component, settings, result );
    }

    GameStateComponent* GameStateComponent::findOnOwner( const Component& component )
    {
        return component.findSiblingComponent<GameStateComponent>();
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

    const GameStateComponent* GameStateComponent::findOpenInOwnScene() const
    {
        return findOpen( findManager() );
    }

    optional<float32> GameStateComponent::findOpenHour() const
    {
        const GameStateComponent* const pState = findOpenInOwnScene();
        if ( pState == nullptr )
            return nullopt;
        return pState->getClock().getHour();
    }

    optional<int32> GameStateComponent::findOpenDay() const
    {
        const GameStateComponent* const pState = findOpenInOwnScene();
        if ( pState == nullptr )
            return nullopt;
        return pState->getClock().getDay();
    }

    optional<int32> GameStateComponent::findOpenFlag( string_view flag ) const
    {
        const GameStateComponent* const pState = findOpenInOwnScene();
        const optional<FlagName>        name   = FlagRegistry::find( flag ); // 선언되지 않은 플래그(<pack>/data/flags.xml 에 없음)는 읽지 못한다
        if ( pState == nullptr || name.has_value() == false )
            return nullopt;
        return pState->getFlags().getFlag( *name );
    }

    optional<bool> GameStateComponent::findOpenSoundPlaying( string_view event ) const
    {
        const GameStateComponent* const pState = findOpenInOwnScene();
        if ( pState == nullptr )
            return nullopt;
        return pState->getWeatherScene().isSoundPlaying( hashed_string( event ) );
    }

    optional<float32> GameStateComponent::findOpenSkyOpenness() const
    {
        const GameStateComponent* const pState = findOpenInOwnScene();
        if ( pState == nullptr )
            return nullopt;
        return pState->getWeatherScene().getSkyOpenness();
    }

    GameFlags* GameStateComponent::GameFlagsOwnerPort::findOpenFlags()
    {
        return getPortOwner<GameStateComponent>( *this, offsetof( GameStateComponent, _gameFlagsOwnerPort ) ).findOpenFlags();
    }
} // namespace sw
