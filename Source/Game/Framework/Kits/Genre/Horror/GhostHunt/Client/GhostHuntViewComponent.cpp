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
#include "Game/Framework/Kits/Genre/Horror/GhostHunt/Component/GhostHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GhostHuntGameModeComponent;
    class GhostHuntHUDViewModel;
    class GameObjectManager;

    /**
     * @class GhostHuntHUDViewModel
     * @brief 유령 사냥 HUD 의 뷰모델입니다. `GhostHuntViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서의 번역 키다 — 여기는 수와 보임만 든다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 된다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Ghost Hunt HUD View Model" )
    class GhostHuntHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Dark Rooms" )
        int32 _darkRooms{ 0 }; ///< 불을 켜야 할 남은 방 수입니다
        PROPERTY( DisplayName = "Coins" )
        int32 _coins{ 0 }; ///< 모은 동전입니다
        PROPERTY( DisplayName = "Keys" )
        int32 _keys{ 0 }; ///< 가방의 열쇠 수입니다
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 0.0f }; ///< 체력 비율입니다
        PROPERTY( DisplayName = "Surge Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _surgeRatio{ 0.0f }; ///< 서지 게이지입니다
    };

    /** @brief 유령 상태 하나의 표식입니다(`GhostHuntViewComponent::_arrGhostLook` 의 한 줄). */
    REFLECT()
    struct GhostStateVisual
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Visible", Tooltip = "Draw a marker for a ghost in this state" )
        bool _bVisible{ false };
        PROPERTY( DisplayName = "Color", Tooltip = "Marker colour while visible" )
        SRGBColor _color{};
    };

    /**
     * @class GhostHuntViewComponent
     * @brief 입력 맵 액션을 프레임마다 디렉터 명령으로 넘기고 판을 그리며 HUD 를 채웁니다.
     */
    REFLECT( Category = "GhostHunt", DisplayName = "Ghost Hunt Avatar",
             Tooltip = "Client side of a ghost hunt: sends commands to the Ghost Hunt Game Mode on the same object, draws the game and fills the HUD" )
    class GhostHuntViewComponent : public GameModeViewComponent
    {
    private:
        // 표식의 크기(m)입니다.
        static constexpr float32 kBeamSpacing   = 1.0f; ///< 손전등 빛 표식 사이(m)
        static constexpr int32   kBeamMarkers   = 4;
        static constexpr float3  kDoorSize      = float3( 1.0f, 0.4f, 1.0f );
        static constexpr float3  kFurnitureSize = float3( 1.2f, 1.4f, 0.6f );
        static constexpr float3  kGhostSize     = float3( 0.8f, 1.2f, 0.8f );
        static constexpr float3  kBooSize       = float3( 0.5f, 0.5f, 0.5f );
        static constexpr float3  kPlayerSize    = float3( 0.6f, 1.6f, 0.6f );
        static constexpr float3  kBeamSize      = float3( 0.3f, 0.1f, 0.3f );

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit GhostHuntViewComponent( GameObject& owner );
        ~GhostHuntViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 판을 그리며 HUD 를 채웁니다. */
        void updateAvatar( GameObjectManager& manager, GhostHuntGameModeComponent& director );
        /** @brief 입력 맵을 읽어 디렉터 명령으로 넘깁니다. */
        void submitInput( const GameModeInput& input, GhostHuntGameModeComponent& director ) const;
        /** @brief 판을 표식으로 그립니다. */
        void drawGame( GameObjectManager& manager, const GhostHuntGameModeComponent& director );
        /** @brief HUD 값을 채웁니다. */
        static void fillHUD( GhostHuntHUDViewModel& outViewModel, const GhostHuntGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks the player and pulls against a ghost in the vacuum (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Light Action", Tooltip = "InputMap action held to shine the flashlight (required)" )
        hashed_string _lightAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Strobe Action", Tooltip = "InputMap action held to charge the strobe, released to fire it (required)" )
        hashed_string _strobeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Vacuum Action", Tooltip = "InputMap action held to run the vacuum (required)" )
        hashed_string _vacuumAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action: surge, search furniture (required)" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Look", DisplayName = "Marker Prefab", Tooltip = "Prefab with one mesh, spawned for everything the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Ghost Looks", Tooltip = "Marker per ghost state; a state with Visible off is not drawn (every key must be written)" )
        EnumArray<GhostState, GhostStateVisual> _arrGhostLook{};
        PROPERTY( Required, Category = "Look", DisplayName = "Dark Room Color" )
        SRGBColor _darkRoomColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Lit Room Color" )
        SRGBColor _litRoomColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Locked Door Color" )
        SRGBColor _lockedColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Open Door Color" )
        SRGBColor _openColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Furniture Color" )
        SRGBColor _furnitureColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Searched Furniture Color" )
        SRGBColor _searchedColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Boo Color", Tooltip = "Revealed hiding ghost on top of its furniture" )
        SRGBColor _booColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Beam Color", Tooltip = "Flashlight beam markers" )
        SRGBColor _beamColor{};

        PROPERTY( NoSave )
        PrefabViewPool _markers;
    };

    GhostHuntViewComponent::GhostHuntViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&GhostHuntViewComponent::updateAvatar, &GhostHuntViewComponent::submitInput>() )
        , _markers{ *this }
    {
    }

    GhostHuntViewComponent::~GhostHuntViewComponent() = default;

    void GhostHuntViewComponent::updateAvatar( GameObjectManager& manager, GhostHuntGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &GhostHuntViewComponent::drawGame, manager, director );
        fillHUD( ensureHUDViewModel<GhostHuntHUDViewModel>(), director );
    }

    void GhostHuntViewComponent::submitInput( const GameModeInput& input, GhostHuntGameModeComponent& director ) const
    {
        GhostHuntCommand command;
        command._move          = input.getVector2D( _moveAction );
        command._bLight        = input.isActionDown( _lightAction ) ? SW_TRUE : SW_FALSE;
        command._bStrobe       = input.isActionDown( _strobeAction ) ? SW_TRUE : SW_FALSE;
        command._bVacuum       = input.isActionDown( _vacuumAction ) ? SW_TRUE : SW_FALSE;
        command._bUseTriggered = input.wasActionTriggered( _useAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( command ); // 열린 판인지는 위에서 보았다
    }

    void GhostHuntViewComponent::drawGame( GameObjectManager& manager, const GhostHuntGameModeComponent& director )
    {
        const GhostMansion&       mansion  = director.getMansion();
        const GhostCatalog* const pCatalog = director.findCatalog();
        if ( pCatalog == nullptr )
            return;
        for ( const AreaDef& area : director.getGraph().getAreas() )
        {
            _markers.showAreaFloor( manager, _markerPrefab, area, mansion.isRoomLit( area._id ) ? _litRoomColor : _darkRoomColor );
        }
        for ( const AreaLink& link : director.getGraph().getLinks() )
        {
            _markers.showAreaDoor( manager, _markerPrefab, director.getGraph(), link, kDoorSize, director.isLinkOpen( link ) ? _openColor : _lockedColor );
        }
        for ( const GhostFurnitureDef& furniture : pCatalog->getFurniture() )
        {
            _markers.showStanding( manager, _markerPrefab, AbsolutePosition::fromGround( director.computeFurniturePosition( furniture ) ), kFurnitureSize,
                                   mansion.isSearched( furniture._id ) ? _searchedColor : _furnitureColor );
        }
        for ( const HidingGhostDef& boo : pCatalog->getHidingGhosts() )
        {
            const HidingGhostInstance* const pBoo       = mansion.findHidingGhost( boo._id );
            const GhostFurnitureDef* const   pFurniture = pBoo != nullptr ? pCatalog->findFurniture( pBoo->_furniture ) : nullptr;
            if ( pFurniture == nullptr || pBoo->_state != HidingGhostState::Revealed )
                continue;
            const AbsolutePosition top = AbsolutePosition::fromGround( director.computeFurniturePosition( *pFurniture ) ) + float3{ 0.0f, kFurnitureSize._y, 0.0f };
            _markers.showStanding( manager, _markerPrefab, top, kBooSize, _booColor );
        }
        for ( const GhostInstance& ghost : mansion.getEncounter().getGhosts() )
        {
            const GhostStateVisual& look = _arrGhostLook[ghost._state];
            if ( look._bVisible )
                _markers.showStanding( manager, _markerPrefab, AbsolutePosition{ ghost._position }, kGhostSize, look._color );
        }
        _markers.showStanding( manager, _markerPrefab, director.getPlayerPosition(), kPlayerSize, _playerColor );
        for ( int32 step = 1; director.isLightOn() && step <= kBeamMarkers; ++step )
        {
            _markers.showStanding( manager, _markerPrefab, director.getPlayerPosition() + director.getFacing() * ( static_cast<float32>( step ) * kBeamSpacing ), kBeamSize,
                                   _beamColor );
        }
    }

    void GhostHuntViewComponent::fillHUD( GhostHuntHUDViewModel& outViewModel, const GhostHuntGameModeComponent& director )
    {
        outViewModel.set( outViewModel._darkRooms, director.countRooms() - director.countLitRooms() );
        outViewModel.set( outViewModel._coins, director.getCoins() );
        outViewModel.set( outViewModel._keys, director.getKeyCount() );
        outViewModel.setRatio( outViewModel._healthRatio, director.getHealthRatio() );
        outViewModel.setRatio( outViewModel._surgeRatio, director.getMansion().getEncounter().getSurgeGauge() );
    }
} // namespace sw

#include "GhostHuntViewComponent.cpp.gen.inl"
