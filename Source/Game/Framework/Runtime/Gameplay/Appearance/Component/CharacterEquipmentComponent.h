/**
 * @file CharacterEquipmentComponent.h
 * @brief 캐릭터 장비 컴포넌트입니다. 장비 칸(`Equipment`)과 가방(`Inventory`)의 아이템 인스턴스(염색 · 피해 · 떨어져 나간 부품)를 들고, 같은 오브젝트의 외형에 장비를 빌려 줍니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/WeakRef.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Gameplay/Ability/ActiveEffectHandle.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/EquipmentCondition.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbilitySystemComponent;
    class AppearanceDatabase;
    struct InventoryRules;
    struct ActiveEffect;
    struct ExpandedAppearance;
    struct ReflectedValue;
    class PrefabAsset;

    /**
     * @class CharacterEquipmentComponent
     * @brief 장비 칸과 가방을 들고 같은 오브젝트의 `CharacterAppearanceComponent` 에 장비를 빌려 준다(`setEquipment`). 장비 칸의 아이템이 프리셋의 장비 구성을 덮는다.
     * @details 아이템 인스턴스의 꾸미기 값(`InventorySlot::_customization` — 염색 색 · 머티리얼 변형)은 인스턴스를 따라다닌다: 벗어 가방에 넣고 다시 껴도,
     *          같은 아이템 정의의 다른 인스턴스(염색한 것 · 기본색)와 바꿔 껴도 그 인스턴스의 값이 외형 해석을 지나 그 부품의 머티리얼 값이 된다(구운 메시 캐시 키에는 들지 않는다).
     *          언리얼 Lyra 의 장비 관리자(인벤토리 항목 인스턴스 → 장비 인스턴스 → 외형) · 유니티 게임들의 아이템 인스턴스 데이터와 같은 자리다.
     *          가방은 아이템 받기 계약(`IItemCollector`)을 포트로 내보낸다 — 상자 · 채집 · 줍기가 이 캐릭터에게 바로 준다(조종자의 `InventoryComponent` 보다 먼저 찾힌다).
     *          상태(장비 칸 · 가방)는 게임 세이브에 실린다(`serializeState` — 아이템 칸은 `Inventory::serializeSlot` 하나로 쓴다). 시작 전에 받은 상태는 시작 때 건다.
     *          장비 칸 표는 외형 데이터의 칸 표다(`SlotCatalog::makeEquipmentLayout` — 게임플레이 칸과 외형 칸이 한 표에서 나온다).
     *          같은 오브젝트에 `AbilitySystemComponent` 가 있으면 낀 장비의 효과(`Equipment::collectWornEffects`)와 능력치(`<StatAttribute>` 대응)를 지속 이펙트로 걸고 벗으면 거둔다
     *          (언리얼 Lyra 의 장비 정의가 주는 AbilitySet). 이 이펙트는 세이브에 싣지 않는다 — 상태를 되돌린 뒤 장비에서 다시 건다.
     */
    REFLECT( Category = "Character", DisplayName = "Character Equipment", Tooltip = "Equipment slots and a bag of item instances (dye, damage) that dress the character's appearance" )
    class SW_GAME_API CharacterEquipmentComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "CEQP" };

        explicit CharacterEquipmentComponent( GameObject& owner );
        ~CharacterEquipmentComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 걸어 둔 장비 효과를 다시 맞춥니다. 어빌리티 시스템이 아직 시작하지 않았거나 효과가 밖에서 거둬졌을 때만 틱합니다. */
        void onTick( TickContext& context ) override;

        /** @brief 외형이 조립할 전개 @p spec 을 알립니다(`CharacterAppearanceComponent` 가 조립 앞에서 부른다). 몸 종류 · 체형 · 프리셋 태그가 바뀌었으면 장착 조건을 다시 봅니다. */
        void setCharacterSpec( const ExpandedAppearance& spec );

        /** @brief 장비 칸을 벗겨 가방에 넣습니다(함께 벗겨진 것도, 명령 `unequipItem` 을 낸다). 재생 중이거나 자리가 없거나 거부되면 그대로 두고 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Equipment", DevCommand )
        bool unequipToBag( const hashed_string& slot );
        /**
         * @brief @p manager 에서 이름이 @p objectName 인 오브젝트의 시작한 장비 컴포넌트입니다. 없거나 아직 시작하지 않았으면 nullptr 입니다.
         * @details 부르는 쪽의 매니저에서 찾는다. 활성 씬에서 찾으면 리플레이 · 넷 시뮬 월드의 컴포넌트가 다른 월드의 캐릭터를 잡는다.
         */
        static CharacterEquipmentComponent* findStarted( GameObjectManager& manager, const hashed_string& objectName );

        // ---- 가방 명령 ----
        // 명령 하나는 함수 하나다(인벤토리 화면 · 패드 · 개발 명령 · 서버 · 리플레이가 모두 이 함수를 지난다). 명령을 더하면 여기 함수 하나를 더하고 열거 · 분기 · 등록은 없다.
        // 처음 불리면 제 이름과 인자를 명령 입구(`ControlSystem::acceptCommand`)에 넣고, 입구를 지난 뒤(라이브 · 재생) 같은 함수가 다시 불려 규칙을 적용한다(`GameCommandCall`).
        // 리플레이를 트는 중이면 입구가 거절해 아무것도 바꾸지 않고 비어 있다(재생 중 화면은 읽기 전용). 기록 중이면 호출이 리플레이에 실려 재생이 같은 틱에 같은 함수를 부른다.
        // 시작 전이면 `InvalidSlot` 이다. 장비가 바뀌면 외형을 다시 빌려 주고, 명령마다 한 번 넘친 아이템을 빈 칸으로 돌려받는다.
        // 가방 · 장비를 바꾸는 공개 길은 이 함수들과 증표를 받는 `getMutableBag` 뿐이다(언리얼 GAS 가 상태 변경을 서버 RPC 로 모으는 자리). 시뮬레이션 안의 주기(`IItemCollector` — 상자 · 채집 · 제작 결과, `wearFrom`)만 따로 간다.
        // - 원격: `Server` 함수는 이 컴포넌트를 원격 대상으로 등록한 서버에서 주인 연결만 부른다(`RemoteCallServer::registerTarget`). 이름 인자는 글(`string_view`)로 받아 이미 있는 이름만 찾는다 —
        //   클라이언트가 보낸 글을 이름 표에 넣지 않는다. 대상은 장비 칸 이름 `equipSlot` 이고, 비우면 가방 칸 `targetSlot` 이다.
        // - 검증 짝(`validate<이름>`): 정상 클라이언트가 보낼 수 없는 꼴(음수 칸 · 0 이하 수량 · 상한을 넘는 이름)이면 거짓이고 호출 층이 그 연결을 끊는다.
        //   게임 규칙의 거절(빈 칸 · 가진 것보다 많은 수량 · 조건 · 돈)은 함수 몸이 서버의 가방 · 장비로 판정해 결과 값으로 돌려준다. 로컬 호출은 검증 짝 없이 몸의 판정만 거친다.
        // - `giveItem` 은 `Server` 가 아니다: 주기는 서버 · 개발 명령만 한다(클라이언트가 부르면 아이템을 만들어 낸다).
        /** @brief 가방 칸 @p fromSlot 의 것을 칸 @p toSlot 으로 옮깁니다. 같은 아이템이면 합치고(넘치면 남김) 다르면 바꿉니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> moveItem( int32 fromSlot, int32 toSlot );
        FUNCTION()
        bool validateMoveItem( int32 fromSlot, int32 toSlot ) const;
        /** @brief 가방 칸 @p fromSlot 에서 @p count 개를 떼어 빈 칸에 둡니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> splitItem( int32 fromSlot, int32 count );
        FUNCTION()
        bool validateSplitItem( int32 fromSlot, int32 count ) const;
        /** @brief 가방 칸 @p fromSlot 에서 @p count 개를 꺼내 캐릭터 앞에 줍는 아이템(`PickupComponent::spawn`)으로 놓습니다. 세우지 못한 조각은 가방에 돌려줍니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> dropItem( int32 fromSlot, int32 count );
        FUNCTION()
        bool validateDropItem( int32 fromSlot, int32 count ) const;
        /** @brief 가방 칸 @p fromSlot 의 아이템을 장비 칸 @p equipSlot 에 낍니다(비우면 받는 칸을 고른다). 연령 규칙이 꺼진 아이템은 `Refused` 입니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> equipItem( int32 fromSlot, string_view equipSlot );
        FUNCTION()
        bool validateEquipItem( int32 fromSlot, string_view equipSlot ) const;
        /** @brief 장비 칸 @p equipSlot 을 벗겨 가방에 넣습니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> unequipItem( string_view equipSlot );
        FUNCTION()
        bool validateUnequipItem( string_view equipSlot ) const;
        /** @brief 가방 칸 @p fromSlot 의 아이템 하나를 쓰고 그 쓰임(`ItemDef::_useEffect`)을 겁니다. 걸 이펙트가 없으면 소비하지 않고 `Refused` 입니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> useItem( int32 fromSlot );
        FUNCTION()
        bool validateUseItem( int32 fromSlot ) const;
        /** @brief 가방을 정렬하고 겹칠 수 있는 것을 합칩니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable )
        optional<InventoryCommandResult> sortItems();
        /** @brief 새 아이템 @p itemID 를 @p count 개 가방에 넣습니다(개발 명령 · 보상). */
        [[nodiscard]] FUNCTION( Command )
        optional<InventoryCommandResult> giveItem( string_view itemID, int32 count );
        /**
         * @brief 장비 칸 @p equipSlot 에 낀 인스턴스의 꾸미기 값 하나를 바꿉니다(염색). 값은 매개변수 @p parameter 의 고른 항목 @p option 과 수(슬라이더는 @p red, 색은 넷)입니다.
         * @details 값을 그 아이템 스키마로 올린 뒤 넣는다(`CustomizationSchemaDef::applyValue`). 칸이 비었으면 `EmptySlot`, 스키마가 없거나 모르는 값이면 `Refused` 다.
         */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> dyeItem( string_view equipSlot, string_view parameter, string_view option, float32 red, float32 green, float32 blue,
                                                  float32 alpha );
        FUNCTION()
        bool validateDyeItem( string_view equipSlot, string_view parameter, string_view option, float32 red, float32 green, float32 blue, float32 alpha ) const;
        /**
         * @brief 이 캐릭터의 오브젝트 관리자에서 이름이 @p pickupName 인 `PickupComponent` 를 통째로 줍습니다. 없으면 `InvalidSlot`, 손 닿는 거리(`_pickupReach`) 밖이면 `OutOfReach`,
         *        다 들어가지 않으면 `NoRoom` 입니다.
         * @details 거리는 이 월드(서버)의 캐릭터 자리와 픽업 자리로 잰다 — 클라이언트는 이름만 보낸다.
         */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> pickUpItem( string_view pickupName );
        FUNCTION()
        bool validatePickUpItem( string_view pickupName ) const;
        /** @brief 가방 칸 @p gemSlot 의 아이템을 대상의 어빌리티 칸 @p socket 번에 끼웁니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> socketItem( string_view equipSlot, int32 targetSlot, int32 gemSlot, int32 socket );
        FUNCTION()
        bool validateSocketItem( string_view equipSlot, int32 targetSlot, int32 gemSlot, int32 socket ) const;
        /** @brief 대상의 어빌리티 칸 @p socket 번의 것을 빼 가방에 넣습니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> unsocketItem( string_view equipSlot, int32 targetSlot, int32 socket );
        FUNCTION()
        bool validateUnsocketItem( string_view equipSlot, int32 targetSlot, int32 socket ) const;
        /** @brief 대상을 한 단계 강화합니다. 굴림은 서버 난수이고 돈은 지갑에서 냅니다 — 모자라면 `Refused` 이고 아무것도 바뀌지 않습니다. 굴림의 결과는 `getLastReport` 입니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> enhanceItem( string_view equipSlot, int32 targetSlot );
        FUNCTION()
        bool validateEnhanceItem( string_view equipSlot, int32 targetSlot ) const;
        /** @brief 가방 칸 @p fromSlot 의 아이템 하나를 분해합니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> disassembleItem( int32 fromSlot );
        FUNCTION()
        bool validateDisassembleItem( int32 fromSlot ) const;
        /** @brief 대상을 아이템 @p formID 로 진화시킵니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> evolveItem( string_view equipSlot, int32 targetSlot, string_view formID );
        FUNCTION()
        bool validateEvolveItem( string_view equipSlot, int32 targetSlot, string_view formID ) const;
        /** @brief 대상을 진화 앞 아이템으로 되돌립니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> devolveItem( string_view equipSlot, int32 targetSlot );
        FUNCTION()
        bool validateDevolveItem( string_view equipSlot, int32 targetSlot ) const;
        /** @brief 대상의 부옵션을 앞의 @p lockedCount 줄만 두고 다시 굴립니다. 돈이 모자라면 `Refused` 이고 아무것도 바뀌지 않습니다. */
        [[nodiscard]] FUNCTION( Command, Server, Reliable, Validate )
        optional<InventoryCommandResult> rerollItem( string_view equipSlot, int32 targetSlot, int32 lockedCount );
        FUNCTION()
        bool validateRerollItem( string_view equipSlot, int32 targetSlot, int32 lockedCount ) const;

        /**
         * @brief 다른 가방 @p source 의 @p item 하나를 개체 상태(부옵션 · 내구도)째 꺼내 받는 칸에 낍니다. 벗은 것은 @p source 로 돌아갑니다.
         * @details 행동 `equipment.wear(item)` 의 몸통이다. 시뮬레이션이 낸 일이라 명령 입구(가방 명령 함수)를 지나지 않는다 — 입구는 재생 중에 거절해 행동이 실패한다.
         */
        [[nodiscard]] bool wearFrom( Inventory& source, const hashed_string& item );

        /** @brief 장비입니다. 한 번도 시작하지 않았으면 오류를 남기고 멈춥니다(`isStarted` 로 먼저 본다. 끝난 뒤에는 마지막 장비가 남는다). */
        const Equipment& requireEquipment() const
        {
            if ( _equipment.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_equipment;
        }
        /** @brief 가방입니다. 한 번도 시작하지 않았으면 오류를 남기고 멈춥니다(`isStarted` 로 먼저 본다. 끝난 뒤에는 마지막 가방이 남는다). */
        const Inventory& requireBag() const
        {
            if ( _bag.has_value() == false )
                ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_bag;
        }
        /** @brief 가방에서 아이템이 든 칸 수입니다. 시작 전이면 0 입니다. */
        FUNCTION( Watch = "Equipment.BagUsedSlots", Tooltip = "Equipment bag slots that hold an item" )
        int32 countUsedBagSlots() const { return _bag.has_value() ? _bag->getSlotCount() - _bag->countEmptySlots() : 0; }
        /** @brief 가방 칸 @p bagSlot(0 부터)에 든 개수입니다(빈 칸은 0). 칸 번호가 가방 밖이면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.BagCount", Tooltip = "How many items the equipment bag slot key holds (0 when empty)" )
        optional<int32> findBagSlotCount( int32 bagSlot ) const;
        /** @brief 장비 칸 @p slot 에 낀 아이템 id 입니다. 비었거나 없는 칸이면 `(empty)` 입니다. */
        FUNCTION( Watch = "Equipment.Worn", Tooltip = "Item the character's equipment wears in the slot named by key ('(empty)' when empty)" )
        string describeWornItem( const hashed_string& slot ) const;
        /** @brief 가방에 든 아이템 @p itemID 개수의 합입니다. */
        FUNCTION( Watch = "Equipment.ItemCount", Tooltip = "How many of the item key the equipment bag holds" )
        int32 countItem( const hashed_string& itemID ) const { return _bag.has_value() ? _bag->getItemCount( itemID ) : 0; }
        /** @brief 낀 장비 능력치 @p stat(예: armor)의 합입니다(숨김 칸 제외, `Equipment::computeStats`). */
        FUNCTION( Watch = "Equipment.Stat", Tooltip = "Sum of the stat key over the worn equipment (suppressed slots excluded)" )
        float32 computeEquippedStat( const hashed_string& stat ) const;
        /** @brief 장비 칸 @p slot 에 낀 것의 강화 단계입니다. 비었거나 없는 칸이면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.EnhanceLevel", Tooltip = "Enhancement level of the item worn in the slot named by key (no value when empty)" )
        optional<int32> findWornEnhanceLevel( const hashed_string& slot ) const;
        /** @brief 가방 칸 @p bagSlot 에 든 것의 강화 단계입니다. 빈 칸이거나 가방 밖이면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.BagEnhanceLevel", Tooltip = "Enhancement level of the item in the equipment bag slot key (no value when empty)" )
        optional<int32> findBagEnhanceLevel( int32 bagSlot ) const;
        /** @brief 가방 칸 @p bagSlot 장비의 다음 강화 성공 확률(%)입니다. 강화할 단계가 없으면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.BagEnhanceChance", Tooltip = "Success chance in percent of the next enhancement of the bag slot key, including the failure bonus" )
        optional<float32> findBagEnhanceChance( int32 bagSlot ) const;
        /** @brief 장비 칸 @p slot 에 낀 것의 어빌리티 칸 내용을 칸 번호 순서로 쉼표로 이어 씁니다(빈 칸은 `-`). 어빌리티 칸이 없으면 `(none)` 입니다. */
        FUNCTION( Watch = "Equipment.Sockets", Tooltip = "Socketed items of the slot named by key, comma separated ('-' for an empty socket, '(none)' without sockets)" )
        string describeWornSockets( const hashed_string& slot ) const;
        /** @brief 낀 장비 가운데 태그 @p tag 나 그 하위 태그를 단 것의 수입니다(`Equipment::countWornTag` — 태그 수 효과 `<TagSet>` 의 단계가 보는 값). 태그 표에 없는 이름이거나 장비가 없으면 값이 없습니다. */
        FUNCTION( Watch = "Equipment.WornTagCount", Tooltip = "Worn items carrying the tag named key or a child tag (suppressed slots excluded) - the count <TagSet> tiers read" )
        optional<int32> findWornTagCount( string_view tag ) const;
        /** @brief 마지막 강화의 결과 이름입니다(`EnhanceResult` —한 적이 없으면 `None`). */
        FUNCTION( Watch = "Equipment.LastEnhance", Tooltip = "Outcome of the last enhancement: None, Success, Kept, Downgraded or Destroyed" )
        string describeLastEnhance() const;
        /** @brief 지금 이 장비가 어빌리티 시스템에 걸어 둔 착용 효과 수입니다(능력치 효과는 빼고 센다). */
        FUNCTION( Watch = "Equipment.EffectCount", Tooltip = "Worn effects this equipment keeps applied on the ability system (stat modifiers not counted)" )
        int32 countAppliedEffects() const;
        /**
         * @brief 명령 입구를 지난 바깥 거래(제작 대기열 · 가게 사기)에 가방을 빌려 줍니다. 시작 전이면 nullptr 입니다.
         * @details 증표(`AcceptedGameCommand`)는 `ControlSystem` 만 만든다(라이브 `acceptCommand` · 재생 `receiveCommand`). 그래서 입구 밖에서는 가방을 바꿀 수 없다.
         */
        [[nodiscard]] Inventory* getMutableBag( const AcceptedGameCommand& /*accepted*/ ) { return findStartedBag(); }
        /**
         * @brief 서버 원장의 장비 개체를 가방 · 장비에 비추게 빌려 줍니다. 시작 전이면 @p mirror 를 부르지 않고 false 입니다.
         * @details 플레이어 명령이 아니라 바깥 원본을 옮기는 것이라 명령 입구를 지나지 않는다(`Wallet` 에 원장 잔액을 덮는 것과 같다). @p mirror 는 `( Inventory&, Equipment& )` 다.
         */
        template <typename TMirror>
        [[nodiscard]] bool mirrorServerItems( TMirror mirror )
        {
            if ( _bStarted == SW_FALSE )
                return false;
            mirror( *_bag, *_equipment );
            handleEquipmentChanged();
            return true;
        }
        /** @brief 가방 규칙과 칸 수를 겁니다(`InventoryRulesComponent`). 내용을 바꾸는 명령이 아니라 게임 설정이라 명령 입구를 지나지 않는다. 시작 전이면 false 입니다. */
        [[nodiscard]] bool applyBagRules( const InventoryRules& rules, int32 slotCount );
        /** @brief 데이터에 적은 가방 칸 수입니다. */
        int32 getBaseBagSlotCount() const { return _bagSlotCount; }
        bool  isStarted() const { return _bStarted == SW_TRUE; }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 아이템을 모두 넣거나 하나도 넣지 않습니다. 가방이 열리기 전이면 자리가 없습니다(`NoRoom`). */
        [[nodiscard]] ItemGrantResult receiveItem( const hashed_string& item, int32 count ) { return IItemCollector::addItemToBag( findStartedBag(), item, count ); }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 조각을 개체 상태째 모두 넣거나 하나도 넣지 않습니다. */
        [[nodiscard]] ItemGrantResult receiveStack( const InventorySlot& stack ) { return IItemCollector::addStackToBag( findStartedBag(), stack ); }
        /** @brief `IItemCollector` 포트의 몸통입니다 — 받은(주운) @p stack 과 내용이 같은 것을 가방에서 도로 뺍니다. 걸쳤으면 가방에 없어 false 입니다. */
        [[nodiscard]] bool removeStack( const InventorySlot& stack );
        /** @brief `IItemCollector` 포트의 몸통입니다 — 가방에서 @p item 을 @p count 개 씁니다. 가방이 열리기 전이거나 모자라면 아무것도 쓰지 않고 false 입니다. */
        [[nodiscard]] bool consumeItem( const hashed_string& item, int32 count );
        /** @brief `ICommandable` 포트의 몸통입니다 — 재생이 기록된 가방 명령을 다시 냅니다. 입구 검사(`acceptCommand`)를 거치지 않고 기록된 이름의 명령 함수를 부른다. 읽지 못하면 알리고 건너뛴다. */
        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted );
        /** @brief 화면(엔진 UI 소유 — 컴포넌트보다 오래 살 수 있다)이 이 컴포넌트를 약하게 빌리는 출처입니다(`WeakRef`). */
        WeakRefSource& getWeakRefSource() { return _weakRefSource; }
        /** @brief 이 컴포넌트를 원격 대상으로 올린 등록(`RemoteCallServer::registerTarget`)을 맡습니다. 플레이가 끝나면 내려, 서버가 사라진 컴포넌트를 부르지 않습니다. 빈 구독이면 지금 내립니다. */
        void holdRemoteTarget( Subscription registration ) { _remoteTarget = std::move( registration ); }
        /**
         * @brief 가방 명령을 서버로 보내는 길을 겁니다. 걸려 있는 동안 명령 함수는 여기 가방을 바꾸지 않고 제 이름과 인자를 보낸 뒤 빈 결과를 돌려줍니다. 묶이지 않은 델리게이트면 풉니다.
         * @details 결과와 바뀐 가방은 서버가 보내 준다(`recordCommandResult` · `getDeferredStateRestore`). 화면 · 패드는 로컬과 원격을 가르지 않고 같은 명령 함수를 부른다.
         *          @p sender 는 보냈으면 true 다. 보내지 못한 명령은 `Refused` 로 적는다.
         */
        void setRemoteSender( const Delegate<bool( string_view, const vector<ReflectedValue>& )>& sender ) { _remoteSender = sender; }
        /** @brief 이 가방이 서버의 가방을 비추고 명령을 서버로 보내면 true 입니다. */
        bool isRemote() const { return _remoteSender.isBound(); }
        /** @brief 마지막으로 답한 명령의 결과입니다. */
        const InventoryCommandReport& getLastReport() const { return _lastReport; }
        /** @brief 명령 하나의 결과를 적습니다. 로컬 명령은 스스로 적고, 원격이면 서버의 답을 받은 쪽이 부릅니다. */
        void recordCommandResult( InventoryCommandResult result, EnhanceResult enhance );
        /**
         * @brief 주인 클라이언트에 보낼 상태를 @p outBytes 에 씁니다. 저장 바이트와 같은 꼴이고 강화 난수만 기본값이다 — 난수를 보내면 클라이언트가 다음 굴림을 미리 안다.
         * @return 쓰지 못하면(길이 한도) false 이고 @p outBytes 는 빕니다.
         */
        [[nodiscard]] bool writeOwnerState( vector<uint8>& outBytes );

        /** @brief `ComponentStateCodec` 계약 — 장비 칸(칸 이름 + 인스턴스)과 가방입니다. 읽기는 아이템 카탈로그가 선 뒤(`onBeginPlay`)에만 된다. */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 시작 전에 받은 상태는 `_restore` 가 들고 있다가 `onBeginPlay` 가 연다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 되돌린 차림을 외형에 다시 빌려 줍니다. */
        void onStateApplied( bool bRestored ) override;

    protected:
        void onRegister( GameObjectManager& manager ) override;

    private:
        friend struct CharacterEquipmentComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 장비가 바뀌었습니다 — 외형을 다시 빌려 주고 효과를 맞춥니다. */
        void handleEquipmentChanged();
        /** @brief 어빌리티 시스템에 걸린 효과를 지금 장비(시작 전 · 끝난 뒤면 없음)에 맞춥니다. 같은 것은 그대로 두고, 새 것을 먼저 건 뒤 남는 것을 거둡니다. */
        void syncEquipmentEffects();
        /** @brief 착용 효과를 맞추고 남길 핸들을 @p inoutListKept 에 더합니다. 카탈로그에 없거나 무한 · 쌓지 않는 이펙트가 아니면 알리고 건너뜁니다. */
        void syncWornEffects( AbilitySystemComponent& ability, vector<ActiveEffectHandle>& inoutListKept );
        /** @brief 낀 장비의 능력치를 어트리뷰트 모디파이어 하나(`_statEffectID`)로 맞춥니다. 값이 같으면 그대로 둡니다. */
        void syncStatEffect( AbilitySystemComponent& ability, vector<ActiveEffectHandle>& inoutListKept );
        /** @brief 걸어 둔 효과가 거둬졌습니다(세이브 불러오기 · 태그로 지우기) — 다음 틱에 다시 건다. */
        void handleEffectRemoved( const ActiveEffect& effect );
        /** @brief 연령 기록이 바뀌었습니다 — 다음 틱에 낀 것을 다시 봅니다. */
        void handleRatingChanged();
        /** @brief 연령 규칙(`ItemDef::_contentRule`)이 꺼진 낀 장비를 벗겨 가방에 넣습니다. */
        void unequipRestrictedItems();
        /** @brief 이 캐릭터가 값을 치르는 지갑(`WalletComponent::findForObject`)의 통화로 @p gold 를 냅니다(0 이하면 늘 true). 지갑이 없거나 모자라면 false 입니다. */
        [[nodiscard]] bool trySpendGold( int32 gold );
        /** @brief 오브젝트의 태그가 바뀌었습니다(`GameObjectEvents::_tagsChanged`). */
        void handleTagsChanged( const TagContainer& tags );
        /** @brief 조건이 볼 캐릭터 정보를 오브젝트 태그와 외형 전개에서 다시 모읍니다. */
        void rebuildCharacter( const TagContainer& ownerTags );
        /** @brief 시작한 동안의 가방입니다. 시작 전이면 nullptr 입니다(포트 · `getMutableBag` 가 함께 쓴다). */
        Inventory* findStartedBag() { return _bStarted == SW_TRUE ? &*_bag : nullptr; }
        /** @brief 외형에 장비를 다시 빌려 줍니다 — 장비의 판이 바뀌었으면 다시 해석한다. */
        void updateAppearance();
        /** @brief 명령 함수의 첫머리가 제 이름 @p function 과 인자로 부릅니다 — 호출을 적어 명령 입구에 넣고, 입구가 받으면 그 함수가 적용 중으로 다시 불립니다. 입구가 거절하면 비어 있습니다. */
        template <typename... TArgs>
        [[nodiscard]] optional<InventoryCommandResult> submitCommand( string_view function, const TArgs&... args );
        /** @brief 입구를 지난 명령 호출 @p reader 의 함수를 적용 중으로 부르고 뒤처리(외형 · 넘친 아이템)를 합니다(라이브와 재생이 함께 쓴다). 읽지 못하면 비어 있습니다. */
        [[nodiscard]] optional<InventoryCommandResult> runRecordedCommand( BitReader& reader );
        /** @brief 가방에 아이템 인스턴스를 넣습니다. 시작 전이거나 자리가 없으면 false 입니다(게임 안 주기 포트 · 버린 조각 돌려주기만 쓴다). */
        [[nodiscard]] bool addToBag( const InventorySlot& item );
        /** @brief `dyeItem` 의 적용입니다. 칸이 비었거나 스키마가 값을 받지 않으면 false 이고 인스턴스는 그대로입니다. */
        [[nodiscard]] bool setEquippedValue( const hashed_string& slot, const CustomizationValue& value );
        /** @brief 버린 조각을 세울 프리팹입니다(`PickupComponent::spawn`). 비면 버린 조각을 세우지 못한다 — 버리기 화면이 가방에 돌려준다. */
        const string& getPickupPrefab() const { return _pickupPrefab.path(); }
        /**
         * @brief 세이브에서 읽은 아이템 인스턴스의 꾸미기 값을 그 아이템 스키마의 지금 판으로 올립니다 — 세이브 · 판 올림 길의 입구다(`setEquippedValue` 의 모르는 매개변수 거절을 거치지 않는다).
         * @details 지금 판에 뜻이 없는 값은 그 값만 빼고 오류 로그를 남긴다(나머지는 읽는다). 더 새 판(다운그레이드)이면 알리고 false 다 — 부르는 쪽은 읽기를 거절하고 세이브는 그대로다.
         */
        [[nodiscard]] static bool upgradeSavedItem( const AppearanceDatabase& database, InventorySlot& inoutItem );

    private:
        PROPERTY( NoSave )
        EquipmentCharacterContext _character; ///< 장착 조건이 보는 캐릭터 정보(장비가 빌린다 — 장비보다 먼저 선언)
        PROPERTY( NoSave )
        TagContainer _specTags; ///< 외형 전개(프리셋)가 준 태그. 오브젝트 태그와 합쳐 `_character` 가 된다
        Subscription _tagSubscription;
        PROPERTY( CustomSave )
        optional<Equipment> _equipment; ///< 시작에서 카탈로그와 함께 만든다(외형이 주소를 빌리므로 다시 만들어도 자리는 그대로다). 비어 있으면 한 번도 시작하지 않은 것이다
        PROPERTY( CustomSave )
        optional<Inventory> _bag; ///< 시작에서 카탈로그와 함께 만든다. 비어 있으면 한 번도 시작하지 않은 것이다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        PROPERTY( Category = "Equipment", DisplayName = "Bag Slots", Min = 1, Max = 256, Tooltip = "Item instances the character carries besides what it wears" )
        int32 _bagSlotCount{ 16 };
        PROPERTY( Category = "Equipment", DisplayName = "Bag Max Weight", Min = 0.0, Tooltip = "Most weight the bag carries (0: no limit)" )
        float32 _bagMaxWeight{ 0.0f };
        PROPERTY( DefaultName, Category = "Equipment", DisplayName = "Stat Effect", Tooltip = "Infinite, non-stacking AbilityCatalog effect that carries the worn stat modifiers" )
        hashed_string _statEffectID{ "GE_EquipmentStats" }; ///< 저장한 이펙트는 카탈로그 id 로만 되살아나므로 코드에서 만든 정의를 쓰지 않는다
        PROPERTY( Category = "Equipment", DisplayName = "Pickup Prefab", Tooltip = "Prefab a dropped item is spawned as (needs a PickupComponent; give it an interaction so it can be picked up again)" )
        AssetRef<PrefabAsset> _pickupPrefab;
        PROPERTY( Category = "Equipment", DisplayName = "Pickup Reach", Min = 0.0, Units = m, Tooltip = "Farthest world item the pick up command takes (keep it above the PickUpItem interaction distance)" )
        float32 _pickupReach{ 3.0f }; ///< 상호작용 `PickUpItem` 의 2.5 m 에, 요청이 오는 동안 걸은 몫 0.5 m 를 더한 값이다
        PROPERTY( NoSave )
        uint8 _bStarted;
        PROPERTY( NoSave )
        uint8 _bSyncingEffects; ///< 효과를 맞추는 동안 우리가 거두는 것은 `handleEffectRemoved` 가 무시한다
        PROPERTY( NoSave )
        uint8                                                        _bApplyingCommand; ///< 입구를 지난 명령의 함수를 부르는 중이다(`runRecordedCommand`) — 명령 함수가 넣기와 적용을 가른다
        Subscription                                                 _effectRemovedSubscription;
        Subscription                                                 _ratingSubscription;
        Subscription                                                 _remoteTarget; ///< 서버의 원격 대상 등록(`holdRemoteTarget`)
        Delegate<bool( string_view, const vector<ReflectedValue>& )> _remoteSender; ///< 명령을 서버로 보내는 길(`setRemoteSender`). 비면 여기서 적용한다
        PROPERTY( CustomSave )
        DeterministicRandom32 _enhanceRandom{}; ///< 강화 · 부옵션 재설정 굴림. 상태째 저장해 불러오기로 다시 굴리지 못한다
        PROPERTY( Category = "Equipment", DisplayName = "Enhance Seed", Min = 1, Tooltip = "Seed of the enhancement rolls (a server world draws its own)" )
        uint32 _enhanceSeed{ 1 };
        PROPERTY( NoSave )
        EnhanceResult _lastEnhance{ EnhanceResult::None };
        PROPERTY( NoSave )
        InventoryCommandReport _lastReport{};
        PROPERTY( Interface = IItemCollector )
        ItemReceiverPort<CharacterEquipmentComponent> _itemReceiverPort{ *this };
        PROPERTY( Interface = ICommandable )
        GameCommandReceiverPort<CharacterEquipmentComponent> _commandReceiverPort{ *this };
        // 컴포넌트 핸들(`TComponentHandle`)은 오브젝트 관리자마다의 id 공간이라 관리자가 새로 서면 같은 id 가 다른 컴포넌트를 가리킬 수 있다 — 관리자보다 오래 사는 빌림은 약한 참조다.
        PROPERTY( NoSave )
        WeakRefSource _weakRefSource; ///< 맨 끝 멤버 — 먼저 닫혀, 다른 멤버가 사라지는 동안 화면이 컴포넌트를 돌려받지 않는다
    };
} // namespace sw
