#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatchSet.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoomLook.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/Component/ActionCombatGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Health/RuleHealthViewComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ActionCombatAvatarComponent
     * @brief `Move` 축 · 공격 · 대시 액션을 프레임마다 디렉터 입력 명령으로 넘기고 판을 그립니다.
     */
    REFLECT( Category = "ActionCombat", DisplayName = "Action Combat Avatar",
             Tooltip = "Client side of an ActionCombat run: sends input commands to the Action Combat Game Mode on the same object, draws the room and player and feeds the HP bar" )
    class ActionCombatAvatarComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit ActionCombatAvatarComponent( GameObject& owner );
        ~ActionCombatAvatarComponent() override;

        void onBeginPlay() override;

    protected:
        /** @brief 세운 모습을 지웁니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 HP 바 · 그리기를 합니다. */
        void updateAvatar( GameObjectManager& manager, ActionCombatGameModeComponent& director );
        void submitInput( const GameModeInput& input, ActionCombatGameModeComponent& director );
        /** @brief 지금 플레이어 HP 를 뷰 오브젝트의 체력 뷰에 넣습니다. 칸이 비었으면 할 일이 없고, 가리킨 오브젝트에 체력 뷰가 없으면 한 번 오류를 남깁니다. */
        void pushPlayerHealthView( GameObjectManager& manager, const ActionCombatGameModeComponent& director );
        /** @brief 룸과 플레이어를 보입니다. 룸의 자리는 절대 자리다. */
        void showRoom( const ActionCombatGameModeComponent& director, GameObjectManager& manager );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks the player (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action", Tooltip = "InputMap action that strikes (required)" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dash Action", Tooltip = "InputMap action that dashes (required)" )
        hashed_string _dashAction{};
        PROPERTY( Category = "Input", DisplayName = "Swap Action", Tooltip = "InputMap action that swaps weapons; empty = none" )
        hashed_string _swapAction{};
        PROPERTY( Category = "View", DisplayName = "Player View", Tooltip = "Object whose RuleHealthViewComponent shows the player's rule HP (health bar); empty = no bar" )
        GameObjectHandle _playerView{};
        PROPERTY( Category = "View", DisplayName = "Sphere Prefab", Required, Tooltip = "1 m diameter sphere scaled to the actors, projectiles and the player" )
        AssetRef<PrefabAsset> _spherePrefab{};
        PROPERTY( Category = "View", DisplayName = "Room Look" )
        ActionCombatRoomLook _roomLook{};
        PROPERTY( Category = "View", DisplayName = "Player Height", Tooltip = "Height of the player's center above the floor", Units = m )
        float32 _playerHeight{ 0.5f };
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Invulnerable Color", Tooltip = "Player color while a dash makes it invulnerable" )
        SRGBColor _invulnerableColor{};

        PROPERTY( Transient )
        PrefabViewBatchSet _sphereViews; ///< 공통 공 프리팹과 종마다의 프리팹(`MonsterDef::_prefab`)을 프리팹마다 따로 보인다
        PROPERTY( Transient )
        uint8 _bViewReset : 1; ///< 이 판에서 HP 바 스냅숏을 연출 없이 다시 두었다
        PROPERTY( Transient )
        uint8                  _bPlayerViewMissing : 1; ///< 가리킨 뷰 오브젝트에 체력 뷰가 없다고 이미 알렸다(매 프레임 되풀이하지 않는다)
        [[maybe_unused]] uint8 _reserved           : 6;
    };

    ActionCombatAvatarComponent::ActionCombatAvatarComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ActionCombatAvatarComponent::updateAvatar, &ActionCombatAvatarComponent::submitInput>() )
        , _sphereViews{}
        , _bViewReset{ SW_FALSE }
        , _bPlayerViewMissing{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ActionCombatAvatarComponent::~ActionCombatAvatarComponent() = default;

    void ActionCombatAvatarComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _bViewReset         = SW_FALSE;
        _bPlayerViewMissing = SW_FALSE;
    }

    void ActionCombatAvatarComponent::destroyViews( GameObjectManager& manager )
    {
        _sphereViews.destroyAll( manager );
    }

    void ActionCombatAvatarComponent::updateAvatar( GameObjectManager& manager, ActionCombatGameModeComponent& director )
    {
        dispatchInput( manager, director );
        pushPlayerHealthView( manager, director ); // 시간이 멈춘 프레임 · 복원 직후에도 넣는다
        drawFrame( std::tie( _sphereViews ), manager, &ActionCombatAvatarComponent::showRoom, director, manager );
    }

    void ActionCombatAvatarComponent::submitInput( const GameModeInput& input, ActionCombatGameModeComponent& director )
    {
        // 판이 끝났으면 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        (void)director.submitPlayerInput( input.getVector2D( _moveAction ), input.wasActionTriggered( _attackAction ), input.wasActionTriggered( _dashAction ) );
        if ( _swapAction.empty() == false && input.wasActionTriggered( _swapAction ) )
            (void)director.submitWeaponSwap();
    }

    void ActionCombatAvatarComponent::pushPlayerHealthView( GameObjectManager& manager, const ActionCombatGameModeComponent& director )
    {
        if ( _playerView.isValid() == false )
            return;
        GameObject* const              pViewObject = manager.resolveGameObject( _playerView );
        RuleHealthViewComponent* const pView       = pViewObject != nullptr ? pViewObject->getComponent<RuleHealthViewComponent>() : nullptr;
        if ( pView == nullptr )
        {
            if ( _bPlayerViewMissing == SW_FALSE )
                SW_LOG_ERROR_ID( "ActionCombat.PlayerViewMissing", "Action combat avatar: the Player View object has no RuleHealthViewComponent - the player HP bar does not move" );
            _bPlayerViewMissing = SW_TRUE;
            return;
        }
        if ( _bViewReset == SW_FALSE )
        {
            pView->resetSnapshot(); // 새 판의 HP 는 앞 판에서 이어지지 않는다 — 연출 없이 다시 둔다
            _bViewReset = SW_TRUE;
        }
        pView->applySnapshot( static_cast<float32>( director.getPlayerHP() ), static_cast<float32>( director.getPlayerMaxHP() ) );
    }

    void ActionCombatAvatarComponent::showRoom( const ActionCombatGameModeComponent& director, GameObjectManager& manager )
    {
        const ActionCombatRoom& room  = director.getRoom();
        const ActionCombatPhase phase = director.getCombatPhase();
        (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( director.getPlayerPosition(), _playerHeight ), float3{ room.getSettings()._playerRadius * 2.0f }, 0.0f,
                                 room.isPlayerInvulnerable() ? _invulnerableColor : _playerColor );
        if ( phase == ActionCombatPhase::Hall || phase == ActionCombatPhase::Boss )
            _roomLook.showSpheres( room, _sphereViews, manager, _spherePrefab );
    }
} // namespace sw

#include "ActionCombatAvatarComponent.cpp.gen.inl"
