#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRaisingField{};
        template <>
        constexpr PrivateField<&RaisingComponent::_generation> kRaisingField<struct Generation>{};
    } // namespace

    /**
     * @struct RaisingDevEntries
     * @brief `RaisingComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct RaisingDevEntries final : DevEntryExtension<RaisingDevEntries, RaisingComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Raising.IsForm", Tooltip = "Whether the subject is in the form named by key" )
        bool isForm( const hashed_string& form ) const { return getTarget().getForm() == form; }
        FUNCTION( Watch = "Raising.Generation", Tooltip = "Generations inherited" )
        int32 getGeneration() const { return kRaisingField<Generation>.read( getTarget() ); }
    };
} // namespace sw

#include "RaisingDevEntries.cpp.gen.inl"
