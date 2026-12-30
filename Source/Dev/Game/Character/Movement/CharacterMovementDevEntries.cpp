#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/Animation/Rig/RigCharacterInput.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct CharacterMovementDevEntries
     * @brief `CharacterMovementComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CharacterMovementDevEntries final : DevEntryExtension<CharacterMovementDevEntries, CharacterMovementComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Traversal.Mode", Tooltip = "Traversal mode of the character (None, Swing, Glide, Ride ...)" )
        string describeTraversalMode() const { return string{ EnumNameCache::getEnumName( getTarget().getTraversalState()._mode ) }; }
        FUNCTION( Watch = "Traversal.TrickCount", Tooltip = "Tricks landed since the gear was mounted" )
        int32 getTraversalTrickCount() const { return getTarget().getTraversalState()._trickCount; }
        FUNCTION( Watch = "Traversal.Gear", Tooltip = "Index of the chosen ride gear (0 is the first)" )
        int32 getTraversalGear() const { return getTarget().getTraversalState()._gearIndex; }
        FUNCTION( Watch = "Traversal.Speed", Tooltip = "Speed of the active traversal mode in m/s (0 while walking)" )
        float32 getTraversalSpeed() const { return getTarget().getTraversalState()._mode == TraversalMode::None ? 0.0f : getTarget().getTraversalState()._velocity.getLength(); }
        FUNCTION( Watch = "Traversal.HandContact", Tooltip = "Blend weight of the traversal hand IK target on this character's rig (0 without one)" )
        float32 getTraversalHandContact() const
        {
            const PoseModifierComponent* pModifier = getTarget().getOwner().getComponent<PoseModifierComponent>();
            return pModifier != nullptr ? pModifier->getTargetPointWeight( TraversalContacts::getLeftHandTarget() ) : 0.0f;
        }
        FUNCTION( Watch = "Traversal.FootLift", Tooltip = "Foot lift in m the rig's foot placement uses (shoes plus ride gear, 0 without a rig)" )
        float32 getTraversalFootLift() const
        {
            const PoseModifierComponent* pModifier = getTarget().getOwner().getComponent<PoseModifierComponent>();
            return pModifier != nullptr && pModifier->isRigReady() ? pModifier->getRigInstance().getBodyInput().getFootLift() : 0.0f;
        }
        FUNCTION( Watch = "Movement.SpeedScale", Tooltip = "Move speed multiplier from every constraint source on target (effects, needs)" )
        float32 getSpeedScale() const { return MovementConstraint::read( getTarget().getOwner() )._speedScale; }
    };
} // namespace sw

#include "CharacterMovementDevEntries.cpp.gen.inl"
