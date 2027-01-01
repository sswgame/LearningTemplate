/**
 * @file NeedStationComponent.h
 * @brief 욕구 행동을 내놓는 자리입니다(구급함의 항생제 · 붕대, 재료를 끓이는 냄비, 낮에는 카드 밤에는 잠을 내놓는 벤치).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct ScheduleConditionContext;

    /** @brief 자리가 내놓는 것 한 줄입니다. 한 자리에 조건이 다른 줄을 여럿 둡니다(레드 데드 리뎀션 2 의 시나리오). */
    REFLECT()
    struct SW_GAME_API NeedStationOffer
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _action{};
        PROPERTY( Tooltip = "Condition that opens this offer (phase(Night), season(Winter), weather(Rain), flags); empty is always", Meta = "NotLocalizable" )
        string _when{};
        PROPERTY( Tooltip = "Animation state or clip an autonomous character loops while doing it; empty keeps the current one" )
        hashed_string _montage{};
        PROPERTY( DisplayName = "Material", Tooltip = "Item taken from the user's bag each use (raw meat for a cook pot, dirty water for a kettle)" )
        hashed_string _material{};
        PROPERTY( DisplayName = "Material Count", Min = 0, Tooltip = "Items per use; 0 is free. Autonomy picks free offers only" )
        int32 _materialCount{ 0 };
    };

    /**
     * @class NeedStationComponent
     * @brief 욕구 행동의 자리입니다(심즈의 가구 · 좀보이드의 약). 같은 오브젝트의 상호작용(`InteractableComponent`)을 끝낸 쪽에는 조건이 맞는 첫 줄을 걸고,
     *        자율 행동(`NeedsComponent`)은 조건이 맞는 줄을 모두 후보로 봅니다.
     * @details 같은 오브젝트에 `SmartObjectComponent` 가 있으면 자율 행동은 그 슬롯을 차지한 동안만 씁니다(없으면 몇이든 함께 씁니다).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Need Station", Tooltip = "Offers needs actions to whoever uses this object, by hand or by autonomy" )
    class SW_GAME_API NeedStationComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( NeedStationComponent );

        explicit NeedStationComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~NeedStationComponent() override = default;

        void onBeginPlay() override;
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief 놓인 차례의 줄입니다. */
        const vector<NeedStationOffer>& getOffers() const { return _listOffer; }
        /** @brief @p index 번째 줄의 조건이 @p context 에서 참이면 true 입니다. 조건이 비면 늘 참, 틀린 조건이면 늘 거짓입니다. */
        bool isOfferOpen( size_t index, const GameplayContext& context ) const;
        /** @brief 자리 조건이 읽는 문맥(시계 · 날씨 · 월드 플래그 · @p user 의 태그)을 채웁니다. @p outCalendar 는 @p outContext 를 쓰는 동안 살아 있어야 합니다. */
        static void fillConditionContext( const GameObject& user, const GameObjectManager* pManager, ScheduleConditionContext& outCalendar, GameplayContext& outContext );

    private:
        void compileConditions();
        void handleUsed( const GameObject& user );
        /** @brief 조건이 맞는 첫 줄의 재료를 @p target 의 가방에서 받고 욕구에 그 행동을 겁니다. 맞는 줄 · 욕구 · 재료가 없으면 false 입니다(게임 스레드, 틱 밖). */
        FUNCTION( TestCallable )
        bool applyTo( GameObject& target );

    private:
        Subscription _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( DisplayName = "Offers", Tooltip = "Needs actions this station offers, each with an optional condition and performance" )
        vector<NeedStationOffer> _listOffer{};
        PROPERTY( NoSave )
        vector<ConditionExpr> _listCondition{}; ///< `_listOffer` 와 같은 자리의 컴파일한 조건
    };
} // namespace sw
