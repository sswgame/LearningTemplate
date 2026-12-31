#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kGameStateField{};
        template <>
        constexpr PrivateField<&GameStateComponent::_weatherScene> kGameStateField<struct WeatherScene>{};
        template <>
        constexpr PrivateField<&GameStateComponent::_clock> kGameStateField<struct Clock>{};
        template <>
        constexpr PrivateField<&GameStateComponent::_weather> kGameStateField<struct Weather>{};
        template <>
        constexpr PrivateField<&GameStateComponent::_weatherCatalog> kGameStateField<struct WeatherCatalogValue>{};
    } // namespace

    /**
     * @struct GameStateDevEntries
     * @brief `GameStateComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct GameStateDevEntries final : DevEntryExtension<GameStateDevEntries, GameStateComponent>
    {
        REFLECT_BODY();

        // 감시 값은 이 컴포넌트가 있는 씬의 열린 판 상태(`findOpen`)를 읽는다. 반사가 고른 인스턴스가 거절된 둘째여도 열린 것을 읽고, 열린 것이 없으면 값이 없다.
        FUNCTION( Watch = "Clock.Hour", Tooltip = "Hour of day (0..24, fractional) of the active scene's game clock (GameStateComponent)" )
        optional<float32> findGameHour() const
        {
            const GameStateComponent* const pState = findOpenInOwnScene();
            if ( pState == nullptr )
                return nullopt;
            return pState->getClock().getHour();
        }
        FUNCTION( Watch = "Clock.Day", Tooltip = "Day counted from 0 of the active scene's game clock (GameStateComponent)" )
        optional<int32> findGameDay() const
        {
            const GameStateComponent* const pState = findOpenInOwnScene();
            if ( pState == nullptr )
                return nullopt;
            return pState->getClock().getDay();
        }
        FUNCTION( Watch = "Session.Flag", Tooltip = "Value of the flag named by key in the active scene's shared flags (0 when never set); no value for an undeclared, party or player flag" )
        optional<int32> findGameFlag( string_view flag ) const
        {
            const GameStateComponent* const pState = findOpenInOwnScene();
            if ( pState == nullptr )
                return nullopt;
            return pState->getFlags().findDeclaredFlag( flag );
        }
        FUNCTION( Watch = "Weather.SoundPlaying", Tooltip = "1 while the weather sound event named key plays" )
        optional<bool> findSoundPlaying( string_view event ) const
        {
            const GameStateComponent* const pState = findOpenInOwnScene();
            if ( pState == nullptr )
                return nullopt;
            return kGameStateField<WeatherScene>.read( *pState ).isSoundPlaying( hashed_string( event ) );
        }
        FUNCTION( Watch = "Weather.SkyOpenness", Tooltip = "Share of the sky open above the listener while a weather sound plays (0 indoors, 1 open)" )
        optional<float32> findSkyOpenness() const
        {
            const GameStateComponent* const pState = findOpenInOwnScene();
            if ( pState == nullptr )
                return nullopt;
            return kGameStateField<WeatherScene>.read( *pState ).getSkyOpenness();
        }
        FUNCTION( Watch = "Weather.TintWarmth", Tooltip = "Red minus blue of the hour x weather tint named key (fog, ambient, gain); above 0 is warm, below 0 is cool" )
        optional<float32> findTintWarmth( string_view tint ) const
        {
            const GameStateComponent* const pState   = findOpenInOwnScene();
            const WeatherCatalog* const     pCatalog = pState != nullptr ? kGameStateField<WeatherCatalogValue>.read( *pState ).findBound() : nullptr;
            if ( pCatalog == nullptr )
                return nullopt;
            const WeatherColorKey color = WeatherSceneWriter::computeColor( *pCatalog, kGameStateField<Weather>.read( *pState ), kGameStateField<Clock>.read( *pState ).getHour() );
            if ( tint == "fog" )
                return color._fogTint._r - color._fogTint._b;
            if ( tint == "ambient" )
                return color._ambientTint._r - color._ambientTint._b;
            if ( tint == "gain" )
                return color._gain._x - color._gain._z;
            return nullopt;
        }

    private:
        /** @brief 이 컴포넌트가 있는 씬의 열린 판 상태입니다(`findOpen`). 없으면 nullptr 입니다. */
        const GameStateComponent* findOpenInOwnScene() const { return GameStateComponent::findOpen( getTarget().findManager() ); }
    };
} // namespace sw

#include "GameStateDevEntries.cpp.gen.inl"
