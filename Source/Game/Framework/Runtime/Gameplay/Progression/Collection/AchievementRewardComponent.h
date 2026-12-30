/**
 * @file AchievementRewardComponent.h
 * @brief 푼 업적의 게임 안 보상(`AchievementDef::_rewardItem`)을 캐릭터의 가방에 한 번씩 넣습니다.
 * @details 업적은 프로필(플랫폼)의 것이고 보상은 캐릭터의 것이라, 받은 업적 id 를 가방과 같은 게임 상태에 싣는다. 풀린 자리에서 넣지 않고 받기를 눌러 준다
 *          (가방이 차면 넣지 않고 남겨 둔다). 게임이 업적 보상을 "수령" 화면으로 주는 것과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class AchievementRewardComponent
     * @brief 받은 업적 보상의 목록입니다. 아이템은 같은 오브젝트(또는 그 폰의 조종자)의 `IItemCollector` 가 받습니다.
     */
    REFLECT( Category = "Framework", DisplayName = "Achievement Rewards", Tooltip = "Puts the reward item of an unlocked achievement into the bag, once per character" )
    class SW_GAME_API AchievementRewardComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AchievementRewardComponent );

        static constexpr bool kStateBytesRoot = true;

        explicit AchievementRewardComponent( GameObject& owner );
        ~AchievementRewardComponent() override;

        /** @brief 풀렸고 보상이 있고 아직 안 받은 업적의 보상을 가방에 넣습니다. 가방에 자리가 없으면 false 이고 다음에 다시 받을 수 있습니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool claimAchievementReward( const hashed_string& achievementID );
        /** @brief 이 업적의 보상을 받았으면 true 입니다. */
        bool hasClaimedReward( const hashed_string& achievementID ) const;

        FUNCTION( Watch = "AchievementReward.ClaimedCount", Tooltip = "How many achievement rewards the target has claimed" )
        int32 getClaimedCount() const { return static_cast<int32>( _listClaimed.size() ); }

        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        PROPERTY( RuntimeState )
        vector<hashed_string> _listClaimed{};
    };
} // namespace sw
