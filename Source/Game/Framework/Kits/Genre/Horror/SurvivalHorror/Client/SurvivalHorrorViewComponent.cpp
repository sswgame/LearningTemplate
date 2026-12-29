#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/Component/SurvivalHorrorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SurvivalHorrorGameModeComponent;
    class SurvivalHorrorHUDViewModel;
    class GameObjectManager;

    /**
     * @class SurvivalHorrorHUDViewModel
     * @brief 생존 공포 HUD 의 뷰모델입니다. `SurvivalHorrorViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서의 번역 키다 — 여기는 수와 보임만 든다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 된다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Survival Horror HUD View Model" )
    class SurvivalHorrorHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Items" )
        int32 _items{ 0 }; ///< 가방에 든 물건 수입니다
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 0.0f }; ///< 체력 비율입니다
        PROPERTY( DisplayName = "Sanity Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _sanityRatio{ 0.0f }; ///< 정신력 비율입니다
        PROPERTY( DisplayName = "Battery Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _batteryRatio{ 0.0f }; ///< 손전등 배터리 비율입니다
        PROPERTY( DisplayName = "Dark Visibility" )
        WidgetVisibility _darkVisibility{ WidgetVisibility::Collapsed }; ///< 빛 없이 어둠에 있는 안내를 보입니다
        PROPERTY( DisplayName = "Hallucination Visibility" )
        WidgetVisibility _hallucinationVisibility{ WidgetVisibility::Collapsed }; ///< 환각의 글을 보입니다
        PROPERTY( DisplayName = "Fight Visibility" )
        WidgetVisibility _fightVisibility{ WidgetVisibility::Collapsed }; ///< 전투 중의 글을 보입니다
    };

    /** @brief 자리 종류 하나의 표식입니다(`SurvivalHorrorViewComponent::_arrSpotLook` 의 한 줄). */
    REFLECT()
    struct SurvivalHorrorInteractionPointVisual
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Color" )
        SRGBColor _color{};
        PROPERTY( DisplayName = "Size", Tooltip = "Marker size in metres" )
        float3 _size{};
    };

    /**
     * @class SurvivalHorrorViewComponent
     * @brief 입력 맵 액션을 프레임마다 디렉터 명령으로 넘기고 판을 그리며 HUD 를 채웁니다.
     */
    REFLECT( Category = "SurvivalHorror", DisplayName = "Survival Horror Avatar",
             Tooltip = "Client side of a survival horror game: sends commands to the Survival Horror Game Mode on the same object, draws the game and fills the HUD" )
    class SurvivalHorrorViewComponent : public GameModeViewComponent
    {
    private:
        // 표식의 크기(m)입니다.
        static constexpr float3 kDoorSize   = float3( 0.8f, 0.4f, 0.8f );
        static constexpr float3 kPlayerSize = float3( 0.6f, 1.7f, 0.6f );

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit SurvivalHorrorViewComponent( GameObject& owner );
        ~SurvivalHorrorViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 판을 그리며 HUD 를 채웁니다. */
        void updateAvatar( GameObjectManager& manager, SurvivalHorrorGameModeComponent& director );
        /** @brief 입력 맵을 읽어 디렉터 명령으로 넘깁니다. */
        void submitInput( const GameModeInput& input, SurvivalHorrorGameModeComponent& director ) const;
        /** @brief 판을 표식으로 그립니다. */
        void drawGame( GameObjectManager& manager, const SurvivalHorrorGameModeComponent& director );
        /** @brief HUD 값을 채웁니다. */
        static void fillHUD( SurvivalHorrorHUDViewModel& outViewModel, const SurvivalHorrorGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks the player (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action: use the nearest spot (required)" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Light Action", Tooltip = "InputMap action that turns the flashlight on and off (required)" )
        hashed_string _lightAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Heal Action", Tooltip = "InputMap action: use a healing item or mix two items (required)" )
        hashed_string _healAction{};
        PROPERTY( Required, Category = "Look", DisplayName = "Marker Prefab", Tooltip = "Prefab with one mesh, spawned for everything the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Spot Looks", Tooltip = "Marker per spot type (every key must be written)" )
        EnumArray<SurvivalHorrorInteractionPointType, SurvivalHorrorInteractionPointVisual> _arrSpotLook{};
        PROPERTY( Required, Category = "Look", DisplayName = "Room Color" )
        SRGBColor _roomColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Dark Room Color", Tooltip = "Rooms of the stage's dark region" )
        SRGBColor _darkColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Open Door Color" )
        SRGBColor _openColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Locked Door Color" )
        SRGBColor _lockedColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Player Color" )
        SRGBColor _playerColor{};

        PROPERTY( NoSave )
        PrefabViewPool _markers;
    };

    SurvivalHorrorViewComponent::SurvivalHorrorViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&SurvivalHorrorViewComponent::updateAvatar, &SurvivalHorrorViewComponent::submitInput>() )
        , _markers{ *this }
    {
    }

    SurvivalHorrorViewComponent::~SurvivalHorrorViewComponent() = default;

    void SurvivalHorrorViewComponent::updateAvatar( GameObjectManager& manager, SurvivalHorrorGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &SurvivalHorrorViewComponent::drawGame, manager, director );
        fillHUD( ensureHUDViewModel<SurvivalHorrorHUDViewModel>(), director );
    }

    void SurvivalHorrorViewComponent::submitInput( const GameModeInput& input, SurvivalHorrorGameModeComponent& director ) const
    {
        SurvivalHorrorCommand command;
        command._move            = input.getVector2D( _moveAction );
        command._bUseTriggered   = input.wasActionTriggered( _useAction ) ? SW_TRUE : SW_FALSE;
        command._bLightTriggered = input.wasActionTriggered( _lightAction ) ? SW_TRUE : SW_FALSE;
        command._bHealTriggered  = input.wasActionTriggered( _healAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( command ); // 열린 판인지는 위에서 보았다
    }

    void SurvivalHorrorViewComponent::drawGame( GameObjectManager& manager, const SurvivalHorrorGameModeComponent& director )
    {
        const SurvivalHorrorMapLayout& stage = director.getStage();
        for ( const AreaDef& area : director.getGraph().getAreas() )
        {
            _markers.showAreaFloor( manager, _markerPrefab, area, stage.isDarkArea( area ) ? _darkColor : _roomColor );
        }
        for ( const AreaLink& link : director.getGraph().getLinks() )
        {
            _markers.showAreaDoor( manager, _markerPrefab, director.getGraph(), link, kDoorSize, director.isLinkOpen( link ) ? _openColor : _lockedColor );
        }
        for ( size_t index = 0; index < stage._listSpot.size(); ++index )
        {
            const SurvivalHorrorInteractionPoint& spot = stage._listSpot[index];
            if ( director.isSpotUsed( index ) == false )
                _markers.showStanding( manager, _markerPrefab, AbsolutePosition::fromGround( spot._position ), _arrSpotLook[spot._type]._size, _arrSpotLook[spot._type]._color );
        }
        _markers.showStanding( manager, _markerPrefab, director.getPlayerPosition(), kPlayerSize, _playerColor );
    }

    void SurvivalHorrorViewComponent::fillHUD( SurvivalHorrorHUDViewModel& outViewModel, const SurvivalHorrorGameModeComponent& director )
    {
        outViewModel.set( outViewModel._items, director.getItemCount() );
        outViewModel.setRatio( outViewModel._healthRatio, director.getHealthRatio() );
        outViewModel.setRatio( outViewModel._sanityRatio, director.getSanityRatio() );
        outViewModel.setRatio( outViewModel._batteryRatio, director.getBatteryRatio() );
        outViewModel.setShown( outViewModel._darkVisibility, director.isAcceptingInput() && director.isInDarkness() && director.isFlashlightOn() == false );
        outViewModel.setShown( outViewModel._hallucinationVisibility, director.getSession().isHallucinating() );
        outViewModel.setShown( outViewModel._fightVisibility, director.isFighting() );
    }
} // namespace sw

#include "SurvivalHorrorViewComponent.cpp.gen.inl"
