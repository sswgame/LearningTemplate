#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatchSet.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoomLook.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/Velmora/VelmoraEncounterGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VelmoraEncounterViewComponent
     * @brief 공격 · 대시 누름을 프레임마다 전투 입력 명령으로 넘기고 열린 룸을 그립니다.
     */
    REFLECT( Category = "Velmora", DisplayName = "Velmora Encounter View",
             Tooltip = "Client side of the Velmora region fights: sends attack and dash to the Velmora Encounter Game Mode on the same object and draws its room" )
    class VelmoraEncounterViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        VelmoraEncounterViewComponent();
        ~VelmoraEncounterViewComponent() override;

    protected:
        /** @brief 세운 모습을 지웁니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 룸을 그립니다. */
        void updateView( GameObjectManager& manager, VelmoraEncounterGameModeComponent& director );
        void submitInput( const GameModeInput& input, VelmoraEncounterGameModeComponent& director );
        /** @brief 싸움이 열려 있으면 룸의 적 · 탄과 무적인 플레이어를 감싸는 공을 보입니다. 룸의 자리는 절대 자리다. */
        void showRoom( const VelmoraEncounterGameModeComponent& encounter, GameObjectManager& manager );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action", Tooltip = "InputMap action that strikes (required)" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dash Action", Tooltip = "InputMap action that dashes (required)" )
        hashed_string _dashAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Target Action", Tooltip = "InputMap action held to lock on to the nearest enemy (required)" )
        hashed_string _targetAction{};
        PROPERTY( Category = "View", DisplayName = "Sphere Prefab", Required, Tooltip = "1 m diameter sphere scaled to the actors, projectiles and the invulnerable player" )
        AssetRef<PrefabAsset> _spherePrefab{};
        PROPERTY( Category = "View", DisplayName = "Room Look" )
        ActionCombatRoomLook _roomLook{};
        PROPERTY( Category = "View", DisplayName = "Invulnerable Radius", Tooltip = "Sphere around the invulnerable player; a little larger than the player sphere of the kit", Min = 0.01, Units = m )
        float32 _invulnerableRadius{ 0.34f };
        PROPERTY( Category = "View", DisplayName = "Invulnerable Height", Tooltip = "Height of that sphere's center above the floor", Units = m )
        float32 _invulnerableHeight{ 0.5f };
        PROPERTY( Category = "View", DisplayName = "Invulnerable Color" )
        SRGBColor _invulnerableColor{ 0.6f, 0.9f, 1.0f, 1.0f };
        PROPERTY( Category = "View", DisplayName = "Target Marker Radius", Tooltip = "Sphere above the locked-on enemy", Min = 0.01, Units = m )
        float32 _targetMarkerRadius{ 0.15f };
        PROPERTY( Category = "View", DisplayName = "Target Marker Height", Tooltip = "Height of that sphere's center above the floor", Units = m )
        float32 _targetMarkerHeight{ 1.4f };
        PROPERTY( Category = "View", DisplayName = "Target Marker Color" )
        SRGBColor _targetMarkerColor{ 1.0f, 0.95f, 0.3f, 1.0f };

        PROPERTY( Transient )
        PrefabViewBatchSet _sphereViews; ///< 공통 공 프리팹과 종마다의 프리팹(`MonsterDef::_prefab`)을 프리팹마다 따로 보인다
    };

    VelmoraEncounterViewComponent::VelmoraEncounterViewComponent()
        : GameModeViewComponent( GameModeViewBinding::of<&VelmoraEncounterViewComponent::updateView, &VelmoraEncounterViewComponent::submitInput>() )
        , _sphereViews{}
    {
    }

    VelmoraEncounterViewComponent::~VelmoraEncounterViewComponent() = default;

    void VelmoraEncounterViewComponent::destroyViews( GameObjectManager& manager )
    {
        _sphereViews.destroyAll( manager );
    }

    void VelmoraEncounterViewComponent::updateView( GameObjectManager& manager, VelmoraEncounterGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( std::tie( _sphereViews ), manager, &VelmoraEncounterViewComponent::showRoom, director, manager );
    }

    void VelmoraEncounterViewComponent::submitInput( const GameModeInput& input, VelmoraEncounterGameModeComponent& director )
    {
        (void)director.submitCombatInput( input.wasActionTriggered( _attackAction ), input.wasActionTriggered( _dashAction ), input.isActionDown( _targetAction ) ); // 열린 판인지는 위에서 보았다
    }

    void VelmoraEncounterViewComponent::showRoom( const VelmoraEncounterGameModeComponent& encounter, GameObjectManager& manager )
    {
        if ( encounter.isFighting() )
        {
            _roomLook.forEachSphere( encounter.getRoom(), [this, &manager]( const AbsolutePosition& position, float32 radius, const SRGBColor& color, const AssetRef<PrefabAsset>& prefab )
            { (void)_sphereViews.show( manager, prefab.empty() ? _spherePrefab : prefab, position, float3{ radius * 2.0f }, 0.0f, color ); } );
            const AdventureGameModeComponent* const pDirector = encounter.getRoom().isPlayerInvulnerable() ? findSiblingComponent<AdventureGameModeComponent>() : nullptr;
            if ( pDirector != nullptr )
            {
                (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( pDirector->getPlayerPosition(), _invulnerableHeight ), float3{ _invulnerableRadius * 2.0f }, 0.0f,
                                         _invulnerableColor );
            }
            const AdventureTargeting& targeting = encounter.getTargeting();
            if ( targeting.hasTarget() )
            {
                const float3& target = targeting.getTargetPosition(); // 룸 평면 (x, y) 를 (x, 0, y) 로 둔 자리다
                (void)_sphereViews.show( manager, _spherePrefab, AbsolutePosition::fromGround( float2{ target._x, target._z }, _targetMarkerHeight ), float3{ _targetMarkerRadius * 2.0f }, 0.0f,
                                         _targetMarkerColor );
            }
        }
    }
} // namespace sw

#include "VelmoraEncounterViewComponent.cpp.gen.inl"
