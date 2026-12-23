#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Weather/DecalRainWashSystem.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct WeatherDef;
    class WeatherCatalog;

    /**
     * @class WeatherDirectorComponent
     * @brief 판 상태를 날씨 카탈로그로 열고, 새 판이면 시작 날씨를 곧바로 정합니다(파일 머리말 참고).
     */
    REFLECT( Category = "Environment", DisplayName = "Weather Director", Tooltip = "Opens the session state on this object with a weather catalog (scenes without a kit director)" )
    class WeatherDirectorComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit WeatherDirectorComponent( GameObject& owner );
        ~WeatherDirectorComponent() override;

        /** @brief 카탈로그를 받아 판 상태를 엽니다. 카탈로그를 읽지 못하거나 판 상태가 없으면 오류를 남기고 열지 않습니다. 날씨가 열리면 비가 데칼을 씻는다(`DecalRainWashSystem`). */
        void onBeginPlay() override;
        /** @brief 데칼 비 씻김을 뗍니다. */
        void onEndPlay() override;

    private:
        PROPERTY( Category = "Weather", DisplayName = "Weather Data", Tooltip = "Weather catalog (*.weather.xml)" )
        AssetRef<WeatherCatalog> _weatherDataPath{};
        PROPERTY( Category = "Weather", DisplayName = "Start Weather", Tooltip = "Weather set at once on a fresh game (empty: the catalog picks by season weights)" )
        CatalogKey<WeatherDef> _startWeather{};
        PROPERTY( Category = "Weather", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the weather sequence" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };

        SharedAssetRef<WeatherCatalog> _pCatalog; ///< 판 상태가 빌려 쓴다 — 이 컴포넌트가 쥐고 있어야 한다
    };

    WeatherDirectorComponent::WeatherDirectorComponent( GameObject& owner )
        : Component{ owner }
        , _pCatalog{}
    {
        setCanEverTick( false );
    }

    WeatherDirectorComponent::~WeatherDirectorComponent() = default;

    void WeatherDirectorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 강수를 가진 쪽이 비 씻김도 붙인다 — 데칼(엔진)은 날씨를 모른다. `onEndPlay` 의 `release` 와 짝이라 아래의 이른 반환보다 앞에 둔다
        // (날씨를 열지 못하면 강수가 0 이라 씻김은 아무 일도 하지 않는다).
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            (void)DecalRainWashSystem::acquire( *pManager );
        const utf8* pOwnerName = getOwnerName().c_str();
        _pCatalog              = _weatherDataPath.acquire();
        if ( _pCatalog == nullptr ) // 읽기 실패 검사다(카탈로그가 선택 값인 것이 아니다 — 못 읽으면 판 상태를 열지 않고 멈춘다)
        {
            SW_LOG_ERROR_ID( "WeatherDirector.CatalogMissing", "'%#': weather catalog '%#' could not be read - the scene has no weather", pOwnerName, _weatherDataPath.path().c_str() );
            return;
        }
        GameStateDesc settings{};
        settings._pWeatherCatalog      = _pCatalog.snapshot();
        settings._weatherSeed          = _seed;
        GameStateComponent* pState     = GameStateComponent::openOnOwner( *this, settings );
        const bool          bFreshGame = pState != nullptr && pState->isFreshGame();
        if ( bFreshGame == false || _startWeather.empty() )
            return; // 열지 못한 까닭은 판 상태가 남겼다. 복원한 판은 날씨도 복원했다
        pState->getWeather().forceWeather( _startWeather.key(), Duration::zero(), true );
        if ( pState->getWeather().getCurrent() != _startWeather.key() )
            SW_LOG_ERROR_ID( "WeatherDirector.StartWeatherUnknown", "'%#': start weather '%#' is not in '%#'", pOwnerName, _startWeather.c_str(), _weatherDataPath.path().c_str() );
    }

    void WeatherDirectorComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            DecalRainWashSystem::release( *pManager );
        Component::onEndPlay();
    }
} // namespace sw

#include "WeatherDirectorComponent.cpp.gen.inl"
