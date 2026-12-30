/**
 * @file QuickSlotComponent.h
 * @brief 캐릭터의 퀵슬롯입니다. 칸을 쓰면 아이템은 가방 명령(`CharacterEquipmentComponent::useItem` · `equipItem`), 어빌리티는 어빌리티 시스템, 매크로는 매크로 실행기로 갑니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/WeakRef.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotBar.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 칸을 쓴 결과입니다. */
    ENUM()
    enum class QuickSlotResult : uint8
    {
        None = 0, ///< 아직 쓴 적 없음
        Ok,
        EmptySlot,   ///< 빈 칸
        Unavailable, ///< 그 아이템 · 어빌리티 · 매크로가 지금 없다
        Refused,     ///< 있지만 지금은 못 쓴다(쿨다운 · 비용 · 쓰임 없음)
    };

    /**
     * @class QuickSlotComponent
     * @brief 조작하는 캐릭터에 두는 공용 퀵슬롯입니다. 화면(패드 휠) · 개발 명령 · 입력이 `useSlot` 하나로 씁니다.
     */
    REFLECT( Category = "Framework", DisplayName = "Quick Slots", Tooltip = "Hotbar of items, abilities and macros the character uses by slot" )
    class SW_GAME_API QuickSlotComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( QuickSlotComponent );

        static constexpr bool kStateBytesRoot = true;

        explicit QuickSlotComponent( GameObject& owner );
        ~QuickSlotComponent() override;

        /** @brief 저장된 것이 없으면 `_listDefault` 로 채웁니다. */
        void onBeginPlay() override;

        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        /** @brief 지금 쪽의 칸 @p local(0 ~ 7)을 씁니다. */
        QuickSlotResult useSlot( int32 local );
        /** @brief 칸에 올리지 않은 것을 씁니다(매크로 단계). 장비 아이템은 착용합니다. */
        QuickSlotResult useEntry( const QuickSlotEntry& entry );
        /** @brief 지금 쓸 수 있으면 true 입니다(소지 · 쿨다운 · 비용). 매크로가 단계를 고를 때 묻습니다. */
        bool canUseEntry( const QuickSlotEntry& entry ) const;

        [[nodiscard]] FUNCTION( Category = "QuickSlot", DevCommand )
        bool use( int32 local ) { return useSlot( local ) == QuickSlotResult::Ok; }
        [[nodiscard]] FUNCTION( Category = "QuickSlot", DevCommand )
        bool assignItem( int32 index, const hashed_string& itemID ) { return _bar.assign( index, QuickSlotEntry{ QuickSlotType::Item, itemID } ); }
        [[nodiscard]] FUNCTION( Category = "QuickSlot", DevCommand )
        bool assignAbility( int32 index, const hashed_string& abilityID ) { return _bar.assign( index, QuickSlotEntry{ QuickSlotType::Ability, abilityID } ); }
        [[nodiscard]] FUNCTION( Category = "QuickSlot", DevCommand )
        bool assignMacro( int32 index, const hashed_string& macroName ) { return _bar.assign( index, QuickSlotEntry{ QuickSlotType::Macro, macroName } ); }
        FUNCTION( Category = "QuickSlot", DevCommand )
        void cyclePage( int32 direction ) { _bar.cyclePage( direction ); }

        /** @brief 어빌리티 @p fromID 를 올린 칸을 @p toID 로 바꿉니다. */
        void replaceAbility( const hashed_string& fromID, const hashed_string& toID ) { _bar.replaceAbility( fromID, toID ); }

        const QuickSlotBar& getBar() const { return _bar; }
        /** @brief 화면이 이 컴포넌트를 약하게 빌리는 출처입니다(`WeakRef`). */
        Subscription::Target<>& getSubscriptionTarget() { return _subscriptionTarget; }

        /** @brief 지금 쪽의 칸 @p local 내용을 `Item:potion_health` 꼴로 씁니다. 비었으면 `(empty)` 입니다. */
        FUNCTION( Watch = "QuickSlot.Entry", Tooltip = "Content of quick slot key (current page) of the object on target" )
        string describeSlot( int32 local ) const;
        FUNCTION( Watch = "QuickSlot.Page", Tooltip = "Active quick slot page of the object on target" )
        int32 getActivePage() const { return _bar._activePage; }
        FUNCTION( Watch = "QuickSlot.LastResult", Tooltip = "Result of the last quick slot use on target" )
        string describeLastResult() const;

    private:
        PROPERTY( Category = "QuickSlot", DisplayName = "Default Slots", Tooltip = "Slots a new character starts with, in order from slot 0" )
        vector<QuickSlotEntry> _listDefault{};
        PROPERTY( RuntimeState )
        QuickSlotBar _bar{};
        PROPERTY( NoSave )
        QuickSlotResult _lastResult;
        PROPERTY( NoSave )
        Subscription::Target<> _subscriptionTarget; ///< 맨 끝 멤버 — 먼저 닫힌다
    };
} // namespace sw
