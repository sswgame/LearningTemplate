#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHideSeekField{};
        template <>
        constexpr PrivateField<&HideSeekComponent::_listPlaced> kHideSeekField<struct Placed>{};
        template <>
        constexpr PrivateField<&HideSeekComponent::_savedCount> kHideSeekField<struct SavedCount>{};
    } // namespace

    /**
     * @struct HideSeekDevEntries
     * @brief `HideSeekComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HideSeekDevEntries final : DevEntryExtension<HideSeekDevEntries, HideSeekComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "HideSeek.Placed", Tooltip = "Placed props of the match on target" )
        int32 getPlacedCount() const { return static_cast<int32>( kHideSeekField<Placed>.read( getTarget() ).size() ); }
        FUNCTION( WallWatch = "HideSeek.Saved", Tooltip = "Props written by the last finished user map save of the match on target" )
        int32 getSavedCount() const { return kHideSeekField<SavedCount>.read( getTarget() ); }
    };
} // namespace sw

#include "HideSeekDevEntries.cpp.gen.inl"
