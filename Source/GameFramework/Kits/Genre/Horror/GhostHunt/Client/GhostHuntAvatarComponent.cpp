#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Input/Map/CommonInputActions.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/Client/View/GameModeViewComponent.h"
#include "GameFramework/Client/View/PrefabViewBatch.h"
#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Kits/Genre/Horror/GhostHunt/Client/GhostHuntHUDViewModel.h"
#include "GameFramework/Kits/Genre/Horror/GhostHunt/Component/GhostHuntGameModeComponent.h"
#include "GameFramework/Runtime/Foundation/Presentation/IHUDViewModelBinder.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    class GhostHuntGameModeComponent;
    class GhostHuntHUDViewModel;
    class GameObjectManager;

    /** @brief 유령 상태 하나의 표식입니다(`GhostHuntAvatarComponent::_arrGhostLook` 의 한 줄). */
    REFLECT()
    struct GhostStateLook
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Visible", Tooltip = "Draw a marker for a ghost in this state" )
        bool _bVisible{ false };
        PROPERTY( DisplayName = "Color", Meta = "Color", Tooltip = "Marker colour while visible" )
        float4 _color{};
    };

    /**
     * @class GhostHuntAvatarComponent
     * @brief 입력 맵 액션을 프레임마다 디렉터 명령으로 넘기고 판을 그리며 HUD 를 채웁니다.
     */
    REFLECT( Category = "GhostHunt", DisplayName = "Ghost Hunt Avatar",
             Tooltip = "Client side of a ghost hunt: sends commands to the Ghost Hunt Game Mode on the same object, draws the game and fills the HUD" )
    class GhostHuntAvatarComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        GhostHuntAvatarComponent();
        virtual ~GhostHuntAvatarComponent() override;

        /** @brief 세운 표식을 지웁니다. */
        void onEndPlay() override;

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
        hashed_string _moveAction;
        PROPERTY( Required, Category = "Input", DisplayName = "Light Action", Tooltip = "InputMap action held to shine the flashlight (required)" )
        hashed_string _lightAction;
        PROPERTY( Required, Category = "Input", DisplayName = "Strobe Action", Tooltip = "InputMap action held to charge the strobe, released to fire it (required)" )
        hashed_string _strobeAction;
        PROPERTY( Required, Category = "Input", DisplayName = "Vacuum Action", Tooltip = "InputMap action held to run the vacuum (required)" )
        hashed_string _vacuumAction;
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action: surge, search furniture (required)" )
        hashed_string _useAction;
        PROPERTY( Required, Category = "Look", DisplayName = "Marker Prefab", Tooltip = "Prefab with one mesh, spawned for everything the view shows" )
        AssetRef<PrefabAsset> _markerPrefab;
        PROPERTY( Required, Category = "Look", DisplayName = "Ghost Looks", Tooltip = "Marker per ghost state; a state with Visible off is not drawn (every key must be written)" )
        EnumArray<GhostState, GhostStateLook> _arrGhostLook;
        PROPERTY( Required, Category = "Look", DisplayName = "Dark Room Color", Meta = "Color" )
        float4 _darkRoomColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Lit Room Color", Meta = "Color" )
        float4 _litRoomColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Locked Door Color", Meta = "Color" )
        float4 _lockedColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Open Door Color", Meta = "Color" )
        float4 _openColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Furniture Color", Meta = "Color" )
        float4 _furnitureColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Searched Furniture Color", Meta = "Color" )
        float4 _searchedColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Boo Color", Meta = "Color", Tooltip = "Revealed hiding ghost on top of its furniture" )
        float4 _booColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Player Color", Meta = "Color" )
        float4 _playerColor;
        PROPERTY( Required, Category = "Look", DisplayName = "Beam Color", Meta = "Color", Tooltip = "Flashlight beam markers" )
        float4 _beamColor;

        SW_TRANSIENT PrefabViewBatch _markers;
        SW_TRANSIENT unique_ptr<GhostHuntHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다 — 먼저 지워지면 HUD 가 스스로 뗀다)
    };

    namespace
    {
        /** @brief 표식의 크기(m)입니다. */
        struct GhostHuntAvatarComponentInternal
        {
            static constexpr float32 kFloorHeight   = 0.1f;
            static constexpr float32 kFloorInset    = 0.2f; ///< 방 바닥 사이의 틈(m)
            static constexpr float32 kBeamSpacing   = 1.0f; ///< 손전등 빛 표식 사이(m)
            static constexpr int32   kBeamMarkers   = 4;
            static constexpr float3  kDoorSize      = float3( 1.0f, 0.4f, 1.0f );
            static constexpr float3  kFurnitureSize = float3( 1.2f, 1.4f, 0.6f );
            static constexpr float3  kGhostSize     = float3( 0.8f, 1.2f, 0.8f );
            static constexpr float3  kBooSize       = float3( 0.5f, 0.5f, 0.5f );
            static constexpr float3  kPlayerSize    = float3( 0.6f, 1.6f, 0.6f );
            static constexpr float3  kBeamSize      = float3( 0.3f, 0.1f, 0.3f );
        };
    } // namespace

    GhostHuntAvatarComponent::GhostHuntAvatarComponent()
        : GameModeViewComponent( GameModeViewBinding::of<&GhostHuntAvatarComponent::updateAvatar, &GhostHuntAvatarComponent::submitInput>() )
        , _moveAction{ CommonInputActions::kMove }
        , _lightAction{}
        , _strobeAction{}
        , _vacuumAction{}
        , _useAction{}
        , _markerPrefab{}
        , _arrGhostLook{}
        , _darkRoomColor{}
        , _litRoomColor{}
        , _lockedColor{}
        , _openColor{}
        , _furnitureColor{}
        , _searchedColor{}
        , _booColor{}
        , _playerColor{}
        , _beamColor{}
        , _markers{}
        , _hudViewModel{}
    {
        setCanEverTick( true );
    }

    GhostHuntAvatarComponent::~GhostHuntAvatarComponent() = default;

    void GhostHuntAvatarComponent::onEndPlay()
    {
        GameObject* const        pOwner   = getOwner();
        GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager != nullptr )
            _markers.destroyAll( *pManager );
        GameModeViewComponent::onEndPlay();
    }

    void GhostHuntAvatarComponent::updateAvatar( GameObjectManager& manager, GhostHuntGameModeComponent& director )
    {
        GameObject* const pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        dispatchInput( manager, director );
        _markers.begin();
        drawGame( manager, director );
        _markers.end( manager );
        if ( _hudViewModel == nullptr )
            _hudViewModel = make_unique<GhostHuntHUDViewModel>();
        // 같은 뷰모델이면 거는 일은 아무것도 하지 않는다. HUD 가 없는 씬이면 값만 들고 보일 곳이 없다.
        if ( IHUDViewModelBinder* const pBinder = game::findSubsystem<IHUDViewModelBinder>() )
            (void)pBinder->bindHUDViewModel( *pOwner, _hudViewModel.get() );
        fillHUD( *_hudViewModel, director );
    }

    void GhostHuntAvatarComponent::submitInput( const GameModeInput& input, GhostHuntGameModeComponent& director ) const
    {
        GhostHuntCommand command;
        command._move          = input.getVector2D( _moveAction );
        command._bLight        = input.isActionDown( _lightAction ) ? SW_TRUE : SW_FALSE;
        command._bStrobe       = input.isActionDown( _strobeAction ) ? SW_TRUE : SW_FALSE;
        command._bVacuum       = input.isActionDown( _vacuumAction ) ? SW_TRUE : SW_FALSE;
        command._bUseTriggered = input.wasActionTriggered( _useAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( command ); // 열린 판인지는 위에서 보았다
    }

    void GhostHuntAvatarComponent::drawGame( GameObjectManager& manager, const GhostHuntGameModeComponent& director )
    {
        using Internal                     = GhostHuntAvatarComponentInternal;
        using Director                     = GhostHuntGameModeComponent;
        const GhostMansion&       mansion  = director.getMansion();
        const GhostCatalog* const pCatalog = director.findCatalog();
        if ( pCatalog == nullptr )
            return;
        for ( const AreaDef& area : director.getGraph().getAreas() )
        {
            const float3 size{ area._width - Internal::kFloorInset, Internal::kFloorHeight, area._height - Internal::kFloorInset };
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( area.getCenter() ), size, mansion.isRoomLit( area._id ) ? _litRoomColor : _darkRoomColor );
        }
        for ( const AreaLink& link : director.getGraph().getLinks() )
        {
            const AreaDef* const pFrom = director.getGraph().findArea( link._from );
            const AreaDef* const pTo   = director.getGraph().findArea( link._to );
            if ( pFrom == nullptr || pTo == nullptr )
                continue;
            const float2 middle = ( pFrom->getCenter() + pTo->getCenter() ) * 0.5f;
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( middle ), Internal::kDoorSize, director.isLinkOpen( link ) ? _openColor : _lockedColor );
        }
        for ( const GhostFurnitureDef& furniture : pCatalog->getFurniture() )
        {
            _markers.showStanding( manager, _markerPrefab, Director::toAbsolute( director.computeFurniturePosition( furniture ) ), Internal::kFurnitureSize,
                                   mansion.isSearched( furniture._id ) ? _searchedColor : _furnitureColor );
        }
        for ( const HidingGhostDef& boo : pCatalog->getBoos() )
        {
            const HidingGhostRuntime* const pBoo       = mansion.findBoo( boo._id );
            const GhostFurnitureDef* const  pFurniture = pBoo != nullptr ? pCatalog->findFurniture( pBoo->_furniture ) : nullptr;
            if ( pFurniture == nullptr || pBoo->_state != HidingGhostState::Revealed )
                continue;
            const AbsolutePosition top = Director::toAbsolute( director.computeFurniturePosition( *pFurniture ) ) + float3{ 0.0f, Internal::kFurnitureSize._y, 0.0f };
            _markers.showStanding( manager, _markerPrefab, top, Internal::kBooSize, _booColor );
        }
        for ( const GhostInstance& ghost : mansion.getEncounter().getGhosts() )
        {
            const GhostStateLook& look = _arrGhostLook[ghost._state];
            if ( look._bVisible )
                _markers.showStanding( manager, _markerPrefab, AbsolutePosition{ ghost._position }, Internal::kGhostSize, look._color );
        }
        _markers.showStanding( manager, _markerPrefab, director.getPlayerPosition(), Internal::kPlayerSize, _playerColor );
        for ( int32 step = 1; director.isLightOn() && step <= Internal::kBeamMarkers; ++step )
        {
            _markers.showStanding( manager, _markerPrefab, director.getPlayerPosition() + director.getFacing() * ( static_cast<float32>( step ) * Internal::kBeamSpacing ), Internal::kBeamSize,
                                   _beamColor );
        }
    }

    void GhostHuntAvatarComponent::fillHUD( GhostHuntHUDViewModel& outViewModel, const GhostHuntGameModeComponent& director )
    {
        outViewModel.setDarkRooms( director.countRooms() - director.countLitRooms() );
        outViewModel.setCoins( director.getCoins() );
        outViewModel.setKeys( director.getKeyCount() );
        outViewModel.setHealthRatio( director.getHealthRatio() );
        outViewModel.setSurgeRatio( director.getMansion().getEncounter().getSurgeGauge() );
        outViewModel.setWinShown( director.getHuntResult() == GhostHuntResult::Win );
        outViewModel.setLoseShown( director.getHuntResult() == GhostHuntResult::Lose );
    }
} // namespace sw

#include "GhostHuntAvatarComponent.cpp.gen.inl"
