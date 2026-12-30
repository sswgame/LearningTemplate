#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/AchievementRewardComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAchievementRewardField{};
        template <>
        constexpr PrivateField<&AchievementRewardComponent::_listClaimed> kAchievementRewardField<struct Claimed>{};
    } // namespace

    /**
     * @struct AchievementRewardDevEntries
     * @brief `AchievementRewardComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AchievementRewardDevEntries final : DevEntryExtension<AchievementRewardDevEntries, AchievementRewardComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "AchievementReward.ClaimedCount", Tooltip = "How many achievement rewards the target has claimed" )
        int32 getClaimedCount() const { return static_cast<int32>( kAchievementRewardField<Claimed>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "AchievementRewardDevEntries.cpp.gen.inl"
