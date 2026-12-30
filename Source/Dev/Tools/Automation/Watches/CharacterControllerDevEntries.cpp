#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Math/VectorMath.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCharacterControllerEntryField{};
        template <>
        constexpr PrivateField<&CharacterControllerComponent::_reportedMoveScale> kCharacterControllerEntryField<struct ReportedMoveScale>{};
    } // namespace

    /** @struct CharacterControllerDevEntries @brief 캐릭터 컨트롤러의 감시 값입니다. */
    REFLECT()
    struct CharacterControllerDevEntries final : DevEntryExtension<CharacterControllerDevEntries, CharacterControllerComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Surface.MoveScale", Tooltip = "Move scale the target's character controller applied to its walk speed last physics frame" )
        float32 getMoveScale() const { return kCharacterControllerEntryField<ReportedMoveScale>.read( getTarget() ).load( std::memory_order_relaxed ); }
        FUNCTION( Watch = "Gravity.UpY", Tooltip = "Y of the character's up direction: 1 on flat ground, -1 on the underside of a planet" )
        float32 getUpY() const { return float3::transform( float3{ 0.0f, 1.0f, 0.0f }, getTarget().getGravityFrame() )._y; }
    };
} // namespace sw

#include "CharacterControllerDevEntries.cpp.gen.inl"
