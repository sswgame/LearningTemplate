#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/Component/ActionCombatGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kActionCombatField{};
        template <>
        constexpr PrivateField<&ActionCombatGameModeComponent::_moveRunner> kActionCombatField<struct MoveRunner>{};
        template <>
        constexpr PrivateField<&ActionCombatGameModeComponent::_awakening> kActionCombatField<struct Awakening>{};
        template <>
        constexpr PrivateField<&ActionCombatGameModeComponent::_awakeningRules> kActionCombatField<struct AwakeningRulesValue>{};
    } // namespace

    /**
     * @struct ActionCombatGameModeDevEntries
     * @brief `ActionCombatGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ActionCombatGameModeDevEntries final : DevEntryExtension<ActionCombatGameModeDevEntries, ActionCombatGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "ActionCombat.Phase", Tooltip = "ActionCombatPhase name of the action combat game" )
        ActionCombatPhase getPhase() const { return getTarget().getCombatPhase(); }
        FUNCTION( Watch = "ActionCombat.Alive", Tooltip = "Living enemies in the action combat room" )
        int32 getAliveEnemyCount() const { return getTarget().getRoom().getAliveEnemyCount(); }
        FUNCTION( Watch = "ActionCombat.Projectiles", Tooltip = "Enemy projectiles in flight in the action combat room" )
        int32 getProjectileCount() const { return static_cast<int32>( getTarget().getRoom().getProjectiles().size() ); }
        FUNCTION( Watch = "ActionCombat.PlayerX", Tooltip = "Player room-plane X (m) in the action combat run" )
        float32 getPlayerX() const { return getTarget().getPlayerPosition()._x; }
        FUNCTION( Watch = "ActionCombat.Cancels", Tooltip = "Recovery cancels done with command moves" )
        int32 getCancelCount() const { return kActionCombatField<MoveRunner>.read( getTarget() ).getCancelCount(); }
        FUNCTION( Watch = "ActionCombat.Awakened", Tooltip = "Whether the awakening state is on" )
        bool isAwakened() const { return kActionCombatField<Awakening>.read( getTarget() ).isActive(); }
        FUNCTION( Watch = "ActionCombat.AwakeningFill", Tooltip = "Awakening gauge 0 to 1" )
        float32 getAwakeningFill() const { return kActionCombatField<Awakening>.read( getTarget() ).getFill( kActionCombatField<AwakeningRulesValue>.read( getTarget() ) ); }
    };
} // namespace sw

#include "ActionCombatGameModeDevEntries.cpp.gen.inl"
