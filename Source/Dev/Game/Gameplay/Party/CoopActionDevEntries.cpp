#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopActionComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCoopActionField{};
        template <>
        constexpr PrivateField<&CoopActionComponent::_bCompleted> kCoopActionField<struct Completed>{};
    } // namespace

    /**
     * @struct CoopActionDevEntries
     * @brief `CoopActionComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CoopActionDevEntries final : DevEntryExtension<CoopActionDevEntries, CoopActionComponent>
    {
        REFLECT_BODY();

        /** @brief 함께 하기가 끝났는지입니다. */
        FUNCTION( Watch = "Coop.Completed", Tooltip = "True once every role was held long enough" )
        bool isCompleted() const { return kCoopActionField<Completed>.read( getTarget() ); }
    };
} // namespace sw

#include "CoopActionDevEntries.cpp.gen.inl"
