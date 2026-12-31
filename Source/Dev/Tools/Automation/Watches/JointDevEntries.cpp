#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Physics/Component/JointComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kJointEntryField{};
        template <>
        constexpr PrivateField<&JointBaseComponent::_joint> kJointEntryField<struct JointHandle>{};
    } // namespace

    /** @struct JointDevEntries @brief 3D 관절의 감시 값입니다. */
    REFLECT()
    struct JointDevEntries final : DevEntryExtension<JointDevEntries, JointComponent>
    {
        REFLECT_BODY();

        /** @brief Hinge 면 지금 각, Slider 면 지금 거리, Distance · Pulley 면 지금 길이(Pulley 는 양쪽 로프의 합)입니다. 씬이 없으면 0 입니다. */
        FUNCTION( Watch = "Joint.Position", Tooltip = "Hinge angle (rad), slider distance, distance or rope length of the first joint" )
        float32 getJointPosition() const
        {
            const ScenePhysicsSubsystem* const pPhysics = getTarget().findScenePhysics();
            const IPhysicsScene3D* const       pScene   = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
            return pScene != nullptr ? pScene->getJointPosition( kJointEntryField<JointHandle>.read( getTarget() ) ) : 0.0f;
        }
    };
} // namespace sw

#include "JointDevEntries.cpp.gen.inl"
