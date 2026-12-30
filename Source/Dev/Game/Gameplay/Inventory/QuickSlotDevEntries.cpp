#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kQuickSlotField{};
        template <>
        constexpr PrivateField<&QuickSlotComponent::_lastResult> kQuickSlotField<struct LastResult>{};
    } // namespace

    /**
     * @struct QuickSlotDevEntries
     * @brief `QuickSlotComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct QuickSlotDevEntries final : DevEntryExtension<QuickSlotDevEntries, QuickSlotComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 쪽의 칸 @p local 내용을 `Item:potion_health` 꼴로 씁니다. 비었으면 `(empty)` 입니다. */
        FUNCTION( Watch = "QuickSlot.Entry", Tooltip = "Content of quick slot key (current page) of the object on target" )
        string describeSlot( int32 local ) const
        {
            const QuickSlotEntry entry = getTarget().getBar().getEntry( getTarget().getBar().toSlotIndex( local ) );
            if ( entry.isEmpty() )
                return string( "(empty)" );
            StringBuilder<constant::buffer::kMax128> builder;
            builder.appendFormat( "%#:%#", EnumNameCache::getEnumName( entry._type ), entry._entryID.c_str() );
            return builder.toString();
        }
        FUNCTION( Watch = "QuickSlot.Page", Tooltip = "Active quick slot page of the object on target" )
        int32 getActivePage() const { return getTarget().getBar()._activePage; }
        FUNCTION( Watch = "QuickSlot.LastResult", Tooltip = "Result of the last quick slot use on target" )
        string describeLastResult() const { return string( EnumNameCache::getEnumName( kQuickSlotField<LastResult>.read( getTarget() ) ) ); }
    };
} // namespace sw

#include "QuickSlotDevEntries.cpp.gen.inl"
