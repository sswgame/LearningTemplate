#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/Component/PartyGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class PartyGameModeComponent;
    class PartyHUDViewModel;

    /**
     * @class PartyHUDViewModel
     * @brief 파티 아레나 HUD 의 뷰모델입니다. `PartyArenaViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "PartyArena HUD View Model" )
    class PartyHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Round" )
        int32 _round{ 0 }; ///< 지금 라운드입니다(1 부터)
        PROPERTY( DisplayName = "Time Left" )
        int32 _timeLeft{ 0 }; ///< 라운드의 남은 초입니다(올림, 제한이 없으면 0)
        PROPERTY( DisplayName = "Round Score" )
        int32 _roundScore{ 0 }; ///< 내 라운드 점수입니다
        PROPERTY( DisplayName = "Total" )
        int32 _total{ 0 }; ///< 내 순위 점수 합입니다
        PROPERTY( DisplayName = "Win Score" )
        int32 _winScore{ 0 }; ///< 우승 점수입니다
        PROPERTY( DisplayName = "Combo" )
        int32 _combo{ 0 }; ///< 튕김 콤보입니다
    };

    /**
     * @class PartyArenaViewComponent
     * @brief `Move` 축은 공중 이동, 점프 · 공격 · 찍기 액션은 눌린 순간을 디렉터에 넘깁니다.
     */
    REFLECT( Category = "PartyArena", DisplayName = "Party Arena View", Tooltip = "Client side of a party arena: moves the local player from input, shows the arena, players and items and fills the HUD" )
    class PartyArenaViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kFloorThickness = 0.2f; ///< 무대 원판의 두께(m) — 윗면이 높이 0 에 온다

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit PartyArenaViewComponent( GameObject& owner );
        ~PartyArenaViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, PartyGameModeComponent& director );
        /** @brief 이번 프레임의 조작 입력을 디렉터에 냅니다. */
        void submitInput( const GameModeInput& input, PartyGameModeComponent& director ) const;
        /** @brief 무대 · 사람 · 아이템을 지금 자리에 보입니다. */
        void showArena( GameObjectManager& manager, const PartyGameModeComponent& director );
        /** @brief HUD 뷰모델을 채웁니다. HUD 가 없는 씬이면 값만 듭니다. */
        void updateHUD( const PartyGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that moves the player in the air (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action", Tooltip = "InputMap action timed with the landing to bounce higher (required)" )
        hashed_string _jumpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action", Tooltip = "InputMap action that dashes into a rival (required)" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Pound Action", Tooltip = "InputMap action that pounds the trampoline (required)" )
        hashed_string _poundAction{};
        PROPERTY( Category = "View", DisplayName = "Floor Prefab", Required, Tooltip = "Unit disc stretched to the arena radius" )
        AssetRef<PrefabAsset> _floorPrefab{};
        PROPERTY( Category = "View", DisplayName = "Player Prefab", Required )
        AssetRef<PrefabAsset> _playerPrefab{};
        PROPERTY( Category = "View", DisplayName = "Item Prefab", Required )
        AssetRef<PrefabAsset> _itemPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Floor Color" )
        SRGBColor _floorColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Opponent Color" )
        SRGBColor _opponentColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Item Color" )
        SRGBColor _itemColor{};

        PROPERTY( NoSave )
        PrefabViewPool _floorViews;
        PROPERTY( NoSave )
        PrefabViewPool _playerViews;
        PROPERTY( NoSave )
        PrefabViewPool _itemViews;
    };

    PartyArenaViewComponent::PartyArenaViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&PartyArenaViewComponent::updateView, &PartyArenaViewComponent::submitInput>() )
        , _floorViews{ *this }
        , _playerViews{ *this }
        , _itemViews{ *this }
    {
    }

    PartyArenaViewComponent::~PartyArenaViewComponent() = default;

    void PartyArenaViewComponent::updateView( GameObjectManager& manager, PartyGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &PartyArenaViewComponent::showArena, manager, director );
        updateHUD( director );
    }

    void PartyArenaViewComponent::submitInput( const GameModeInput& input, PartyGameModeComponent& director ) const
    {
        const float2    axis = input.getVector2D( _moveAction );
        TrampolineInput player;
        player._moveX          = axis._x;
        player._moveZ          = axis._y;
        player._bJumpPressed   = input.wasActionTriggered( _jumpAction ) ? SW_TRUE : SW_FALSE;
        player._bAttackPressed = input.wasActionTriggered( _attackAction ) ? SW_TRUE : SW_FALSE;
        player._bPoundPressed  = input.wasActionTriggered( _poundAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( player ); // 받는지는 부른 쪽이 보았다
    }

    void PartyArenaViewComponent::showArena( GameObjectManager& manager, const PartyGameModeComponent& director )
    {
        const TrampolineArena& arena    = director.getArena();
        const float32          diameter = arena.getSettings()._arenaRadius * 2.0f;
        const float32          body     = arena.getSettings()._bodyRadius * 2.0f;
        (void)_floorViews.show( manager, _floorPrefab, AbsolutePosition{
                                                           float3{ 0.0f, -kFloorThickness * 0.5f, 0.0f }
        },
                                float3{ diameter, kFloorThickness, diameter }, 0.0f, _floorColor );

        for ( int32 player = 0; player < arena.getPlayerCount(); ++player )
        {
            const TrampolineArena::Player& person = *arena.findPlayer( player );
            if ( person._state == TrampolinePlayerState::Respawning )
                continue;
            const float32 yaw = OrientationUtil::computeYaw( person._facing );
            (void)_playerViews.show( manager, _playerPrefab, director.getPlayerPosition( player ), float3{ body, body, body }, yaw, player == PartyGameModeComponent::kLocalPlayer ? _playerColor : _opponentColor );
        }

        // 아이템 자리는 무대 좌표다 — 무대 가운데가 절대 원점이라 그대로 절대 자리다(`PartyGameModeComponent`).
        const PartyItemSpawnState* const pItemSpawner = arena.findItemSpawner(); // 아이템 없는 판이면 놓인 것이 없다
        if ( pItemSpawner != nullptr )
        {
            for ( const PartyItemSpawnState::Instance& item : pItemSpawner->getInstances() )
            {
                (void)_itemViews.show( manager, _itemPrefab, AbsolutePosition{ item._position }, float3{ 1.0f, 1.0f, 1.0f }, 0.0f, _itemColor );
            }
        }
    }

    void PartyArenaViewComponent::updateHUD( const PartyGameModeComponent& director )
    {
        PartyHUDViewModel&                   hud     = ensureHUDViewModel<PartyHUDViewModel>();
        const TrampolineArena::Player* const pPlayer = director.getArena().findPlayer( PartyGameModeComponent::kLocalPlayer );
        const MatchState&                    match   = director.getArena().getMatch();
        hud.set( hud._round, director.getRound() + 1 );
        hud.setCeil( hud._timeLeft, match.getRemaining() );
        hud.set( hud._roundScore, director.getPlayerRoundScore() );
        hud.set( hud._total, director.getPlayerTotal() );
        hud.set( hud._winScore, director.getSeries().getWinScore() );
        hud.set( hud._combo, pPlayer != nullptr ? pPlayer->_combo : 0 );
    }
} // namespace sw

#include "PartyArenaViewComponent.cpp.gen.inl"
