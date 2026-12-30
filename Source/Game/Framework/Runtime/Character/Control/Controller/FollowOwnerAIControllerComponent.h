/**
 * @file FollowOwnerAIControllerComponent.h
 * @brief 주인을 따라오는 AI 조종자입니다(동료 · 펫 · 탈것). 탄 사람이 없을 때 폰을 조종합니다. 감각(주인까지 거리 · 따라갈 자리)과 부름(`recall`)만 내고, 판단은 행동 트리 데이터입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FollowOwnerAIControllerComponent
     * @brief `AIControllerComponent` 를 상속합니다. 움직임은 폰의 이동 컴포넌트(서부극 키트에서는 말의 `MountMovementComponent`)가 처리합니다(플레이어가 몰 때와 같은 경로입니다).
     * @details 폰의 자동 빙의를 `AI` 로 두고 이 조종자를 가진 프리팹을 주면 시작할 때 폰을 조종한다. 누가 타면 빙의가 탄 사람의 조종자로 넘어가고, 내리면
     *          탈 때 폰을 조종하던 이 조종자가 다시 조종한다(`VehicleSeatComponent`).
     *          블랙보드: `FollowPosition`(주인 자리, 높이는 폰의 것) · `OwnerDistance`(수평 m). 주인이나 폰의 자리가 없으면 지운다. `Called`(부름을 받았다 — 트리가 닿으면 지운다).
     *          판단(멀어지면 다가오고, 가까우면 멈추고, 부르면 어디서든 온다)과 거리는 트리 데이터(게임 팩의 `horse.bt.xml`)가 정한다.
     */
    REFLECT( Category = "AI", DisplayName = "Follow Owner AI Controller", Tooltip = "Senses its owner when nobody controls the pawn; its behavior tree decides when to follow" )
    class SW_GAME_API FollowOwnerAIControllerComponent : public AIControllerComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( FollowOwnerAIControllerComponent );

        explicit FollowOwnerAIControllerComponent( GameObject& owner );
        ~FollowOwnerAIControllerComponent() override = default;

        /** @brief 주인을 따르는 조종자들을 주인 쪽 역색인(`OccupantRelation::Follow`)에서 찾아 모두 부릅니다(`recall`). 부른 수를 돌려줍니다. */
        static int32 recallFollowers( GameObjectManager& manager, const GameObjectHandle& owner );
        /** @brief 주인을 바꾸고 역색인을 옮깁니다(영입 · 주인 부활). 게임 스레드, 틱 밖에서만 부른다. */
        void                    setOwnerObject( const GameObjectHandle& owner );
        const GameObjectHandle& getOwnerObject() const { return _ownerObject; }
        /** @brief 저장된 주인을 색인에 심습니다. 런타임에는 `setOwnerObject` 로 바꾼다. */
        void onBeginPlay() override;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;
        /** @brief 이번 판단에서는 지금 자리에 머뭅니다(기다리라는 명령 · 쓰러짐). 부름도 지웁니다. */
        void holdPosition( const PawnComponent& pawn );
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 주인 쪽 색인에서 이 조종자를 뺍니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 주인 곁으로 부릅니다(블랙보드 `Called`). 트리가 거리와 상관없이 주인 곁으로 오게 하고, 닿으면 지웁니다. */
        void recall();

    private:
        PROPERTY( Category = "Follow", DisplayName = "Owner", Tooltip = "Object this pawn follows" )
        GameObjectHandle _ownerObject{};
        PROPERTY( NoSave )
        GameObjectHandle _indexSource{}; ///< 색인에 적는 이 조종자의 오브젝트 핸들(`onUnregister` 때는 소유자가 이미 끊겼을 수 있다)
    };
} // namespace sw
