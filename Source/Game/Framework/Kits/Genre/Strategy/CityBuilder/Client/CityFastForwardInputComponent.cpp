#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/SharedCityGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SharedCityGameModeComponent;
    class GameObjectManager;

    /**
     * @class CityFastForwardInputComponent
     * @brief 빨리 감기 액션 하나를 디렉터 명령(`submitFastForward`)으로 바꿉니다. 멈춘 프레임에는 넘기지 않습니다.
     */
    REFLECT( Category = "CityBuilder", DisplayName = "City Fast Forward Input", Tooltip = "Sends the fast forward input to the City Game Mode on the same object" )
    class CityFastForwardInputComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit CityFastForwardInputComponent( GameObject& owner );
        ~CityFastForwardInputComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 빨리 감기 입력을 넘깁니다. */
        void updateInput( GameObjectManager& manager, SharedCityGameModeComponent& director );
        void submitInput( const GameModeInput& input, SharedCityGameModeComponent& director );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Fast Forward Action", Tooltip = "InputMap action held to fast-forward the city (required)" )
        hashed_string _fastForwardAction{};
    };

    CityFastForwardInputComponent::CityFastForwardInputComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&CityFastForwardInputComponent::updateInput, &CityFastForwardInputComponent::submitInput>() )
    {
    }

    CityFastForwardInputComponent::~CityFastForwardInputComponent() = default;

    void CityFastForwardInputComponent::updateInput( GameObjectManager& manager, SharedCityGameModeComponent& director )
    {
        dispatchInput( manager, director );
    }

    void CityFastForwardInputComponent::submitInput( const GameModeInput& input, SharedCityGameModeComponent& director )
    {
        (void)director.submitFastForward( input.isActionDown( _fastForwardAction ) ); // 열린 판인지는 베이스가 보았다
    }
} // namespace sw

#include "CityFastForwardInputComponent.cpp.gen.inl"
