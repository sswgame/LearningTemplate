#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Survival/CampSupplyComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCampSupplyField{};
        template <>
        constexpr PrivateField<&CampSupplyComponent::_goodDays> kCampSupplyField<struct GoodDays>{};
        template <>
        constexpr PrivateField<&CampSupplyComponent::_dailyUse> kCampSupplyField<struct DailyUse>{};
    } // namespace

    /**
     * @struct CampSupplyDevEntries
     * @brief `CampSupplyComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CampSupplyDevEntries final : DevEntryExtension<CampSupplyDevEntries, CampSupplyComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Camp.Morale", Tooltip = "0 no supply, 1 low, 2 good" )
        int32 getMoraleIndex() const
        {
            return static_cast<int32>( ReflectedMethod<CampMorale( int32, int32, int32 )>::callStatic<CampSupplyComponent>( "computeMorale", getTarget().getSupply(), kCampSupplyField<DailyUse>.read( getTarget() ), kCampSupplyField<GoodDays>.read( getTarget() ) ) );
        }
    };
} // namespace sw

#include "CampSupplyDevEntries.cpp.gen.inl"
