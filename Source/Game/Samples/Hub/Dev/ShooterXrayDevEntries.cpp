#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterXrayComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterXrayField{};
        template <>
        constexpr PrivateField<&ShooterXrayComponent::_boneCount> kShooterXrayField<struct BoneCount>{};
        template <>
        constexpr PrivateField<&ShooterXrayComponent::_brokenCount> kShooterXrayField<struct BrokenCount>{};
    } // namespace

    /**
     * @struct ShooterXrayDevEntries
     * @brief `ShooterXrayComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterXrayDevEntries final : DevEntryExtension<ShooterXrayDevEntries, ShooterXrayComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Shooter.XrayBoneCount", Tooltip = "Bones the X-ray view shows now (0 when it is not shown)" )
        int32 getBoneCount() const { return kShooterXrayField<BoneCount>.read( getTarget() ); }
        FUNCTION( Watch = "Shooter.XrayBrokenCount", Tooltip = "Bones the bullet broke in the X-ray view shown now" )
        int32 getBrokenCount() const { return kShooterXrayField<BrokenCount>.read( getTarget() ); }
    };
} // namespace sw

#include "ShooterXrayDevEntries.cpp.gen.inl"
