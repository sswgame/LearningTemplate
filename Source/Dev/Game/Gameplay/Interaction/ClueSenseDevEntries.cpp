#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/ClueSenseComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kClueSenseField{};
        template <>
        constexpr PrivateField<&ClueSenseComponent::_listMarked> kClueSenseField<struct Marked>{};
    } // namespace

    /**
     * @struct ClueSenseDevEntries
     * @brief `ClueSenseComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ClueSenseDevEntries final : DevEntryExtension<ClueSenseDevEntries, ClueSenseComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Sense.Marked", Tooltip = "Interactables highlighted by the clue sense" )
        int32 getMarkedCount() const { return static_cast<int32>( kClueSenseField<Marked>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "ClueSenseDevEntries.cpp.gen.inl"
