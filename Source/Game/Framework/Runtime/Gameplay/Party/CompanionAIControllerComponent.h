/**
 * @file CompanionAIControllerComponent.h
 * @brief 편성(`PartyComponent`)의 동료 · 펫 몸을 조종하는 AI 조종자입니다. 따라가기는 `FollowOwnerAIControllerComponent`, 그 위에 명령 · 줍기 · 주인 효과 · 함께 하기의 빈 자리를 얹습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct PartyMemberDef;

    /**
     * @class CompanionAIControllerComponent
     * @brief 게임 모드가 몸을 세운 뒤 `bind` 로 편성 · 일원을 잇습니다. 판단은 행동 트리 데이터입니다.
     * @details 블랙보드: 따라가기 칸(기반) · `OrderWait` · `OrderAttack`(그 명령이 내려졌을 때만 값이 있다) · 보낸 자리 `PostPosition` · `PostDistance` · 펫은 `PickupPosition` · `PickupDistance`.
     *          감각은 게임 스레드(틱 앞)에서 읽으므로 줍기(남의 가방)와 주인 효과를 여기서 바로 처리한다.
     */
    REFLECT( Category = "AI", DisplayName = "Companion AI Controller", Tooltip = "Follows its owner and obeys the party's orders; pets fetch pickups and keep a buff on the owner" )
    class SW_GAME_API CompanionAIControllerComponent : public FollowOwnerAIControllerComponent
    {
    public:
        REFLECT_BODY();
        static constexpr BlackboardKey<bool>    kOrderWaitKey{ "OrderWait" };
        static constexpr BlackboardKey<bool>    kOrderAttackKey{ "OrderAttack" };
        static constexpr BlackboardKey<float3>  kPickupPositionKey{ "PickupPosition" };
        static constexpr BlackboardKey<float32> kPickupDistanceKey{ "PickupDistance" };
        static constexpr BlackboardKey<float3>  kCoopPositionKey{ "CoopPosition" };
        static constexpr BlackboardKey<float32> kCoopDistanceKey{ "CoopDistance" };
        static constexpr BlackboardKey<float3>  kPostPositionKey{ "PostPosition" };
        static constexpr BlackboardKey<float32> kPostDistanceKey{ "PostDistance" };

        explicit CompanionAIControllerComponent( GameObject& owner );
        ~CompanionAIControllerComponent() override = default;

        /** @brief 이 조종자가 편성 @p party 의 일원 @p memberID 입니다. 게임 스레드, 틱 밖. */
        void bind( const GameObjectHandle& party, const hashed_string& memberID );

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        /** @brief 누가 시작한 함께 하기(`CoopActionComponent`)의 빈 자리를 맡으면 그 위치를 칸에 적습니다. @p bAssist 가 false 면 맡은 자리를 내놓습니다. */
        void writeCoopSense( GameObjectManager& manager, const PawnComponent& pawn, bool bAssist );
        /** @brief 주인 @p owner 에게 일원의 효과가 없으면 겁니다. */
        static void keepBuff( const PartyMemberDef& def, GameObject& owner );
        /** @brief 주인 곁(`_fetchRadius`)의 가장 가까운 줍는 것을 칸에 적고, 닿았으면 편성 오브젝트의 가방에 넣습니다. */
        void collectPickup( GameObjectManager& manager, const GameObject& bagOwner, const float3& petPosition, const float3& ownerPosition );

    private:
        PROPERTY( Category = "Pet", DisplayName = "Fetch Radius", Tooltip = "A pet fetches pickups this close to its owner", Min = 0.0, Units = m )
        float32 _fetchRadius{ 8.0f };
        PROPERTY( Category = "Pet", DisplayName = "Pickup Reach", Tooltip = "Distance at which the pet takes the pickup", Min = 0.1, Units = m )
        float32 _pickupReach{ 1.0f };
        PROPERTY( Transient )
        GameObjectHandle _party{};
        PROPERTY( Transient )
        hashed_string _memberID{};
        PROPERTY( Transient )
        GameObjectHandle _refusedPickup{}; ///< 가방이 받지 않은 것(매 프레임 다시 시도하지 않는다)
    };
} // namespace sw
