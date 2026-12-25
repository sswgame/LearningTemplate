/**
 * @file ArcanaComponent.h
 * @brief 연금과 마법부여입니다(엘더스크롤). 재료가 함께 가진 효과로 물약을 빚고, 마법 물건을 분해해 마법을 배워 영혼석으로 장비에 겁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    struct ItemDef;

    /** @brief 연금 재료 하나와 그 재료가 가진 효과입니다. */
    REFLECT()
    struct SW_GAME_API ArcanaIngredient
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Item id in the ItemCatalog" )
        hashed_string _item{};
        PROPERTY( Name = "effects", Tooltip = "Effects hidden in the ingredient; tasting shows the first one" )
        vector<hashed_string> _listEffect{};
    };

    /** @brief 효과 하나가 빚어 내는 물약입니다. */
    REFLECT()
    struct SW_GAME_API ArcanaPotion
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Effect the potion carries" )
        hashed_string _effect{};
        PROPERTY( Required, Tooltip = "Item id of the potion" )
        hashed_string _item{};
        PROPERTY( Tooltip = "AbilityEffect applied to the drinker; empty = the potion cannot be drunk" )
        hashed_string _drinkEffect{};
    };

    /** @brief 마법 하나입니다. `_sourceItem` 을 분해하면 배우고, 장비에는 부옵션 `_statID` 으로 걸립니다. */
    REFLECT()
    struct SW_GAME_API ArcanaEnchantment
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name arcana.enchant uses" )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Item that teaches the enchantment when disenchanted" )
        CatalogKey<ItemDef> _sourceItem{};
        PROPERTY( Required, Tooltip = "Stat the enchanted piece gains" )
        hashed_string _statID{};
        PROPERTY( Min = 1, Tooltip = "Value with a soul gem of scale 1" )
        int32 _value{ 1 };
    };

    /** @brief 영혼석 하나입니다. 클수록 마법의 값이 큽니다. */
    REFLECT()
    struct SW_GAME_API ArcanaSoulGem
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Item id of the gem" )
        hashed_string _item{};
        PROPERTY( Min = 0.1, Tooltip = "Factor on the enchantment value" )
        float32 _scale{ 1.0f };
    };

    /** @brief 재료 상자를 받을 때 들어오는 아이템 한 줄입니다. */
    REFLECT()
    struct SW_GAME_API ArcanaSupply
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Item id" )
        hashed_string _item{};
        PROPERTY( Min = 1, Tooltip = "How many" )
        int32 _count{ 1 };
    };

    /** @brief 알아낸 (재료, 효과) 한 쌍입니다. */
    REFLECT()
    struct SW_GAME_API ArcanaReveal
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _item{};
        PROPERTY()
        hashed_string _effect{};
    };

    /**
     * @class ArcanaComponent
     * @brief 가방(`InventoryComponent`)의 아이템으로 물약을 빚고 장비에 마법을 겁니다. 대화가 `arcana.*` 행동으로 부릅니다.
     * @details 건 마법은 장비 개체의 부옵션(`InventorySlot::_listOption`)이라 `Equipment::computeStats` 가 그대로 더한다. 부옵션이 이미 있거나 재설정하는
     *          아이템(`ItemDef::_optionCount`)에는 걸지 않는다(스카이림: 마법 걸린 물건에는 다시 못 건다, 재설정이 마법을 지우지 않는다).
     *          분해로 배운 마법은 뽑아낼 수 있는 아이템이 아니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Arcana", Tooltip = "Alchemy and enchanting with the items of the bag" )
    class SW_GAME_API ArcanaComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ArcanaComponent );

        /** @brief 배운 것을 코덱 상태로도 싣는다. */
        static constexpr bool kStateBytesRoot = true;

        explicit ArcanaComponent( GameObject& owner );
        ~ArcanaComponent() override = default;

        SW_DECLARE_STATE_IO_OR_REVERT();

        /** @brief 데이터를 더합니다(코드 · 테스트). 장면은 같은 목록에 적습니다. */
        void addIngredient( const ArcanaIngredient& ingredient ) { _listIngredient.push_back( ingredient ); }
        void addPotion( const ArcanaPotion& potion ) { _listPotion.push_back( potion ); }
        void addEnchantment( const ArcanaEnchantment& enchantment ) { _listEnchantment.push_back( enchantment ); }
        void addSoulGem( const ArcanaSoulGem& gem ) { _listSoulGem.push_back( gem ); }
        void addSupply( const ArcanaSupply& supply ) { _listSupply.push_back( supply ); }

        /** @brief 재료 상자를 @p bag 에 한 번만 넣습니다. 이미 받았거나 다 못 넣으면 false 이고 가방은 그대로입니다. */
        bool takeSupplies( Inventory& bag );
        /** @brief 두 재료를 하나씩 써 함께 가진 첫 효과의 물약을 빚고, 함께 가진 효과를 모두 알아냅니다. 함께 가진 효과가 없거나 자리가 없으면 false 이고 아무것도 쓰지 않습니다. */
        bool brew( Inventory& bag, const hashed_string& first, const hashed_string& second );
        /** @brief 재료 하나를 먹어 첫 효과를 알아냅니다. */
        bool taste( Inventory& bag, const hashed_string& item );
        /** @brief 물약 @p item 하나를 마셔 그 이펙트를 자신의 `AbilitySystemComponent` 에 겁니다. 효과가 없는 물약이거나 걸 곳이 없으면 false 이고 아무것도 쓰지 않습니다. */
        bool drink( Inventory& bag, const hashed_string& item );
        /** @brief 마법 물건 @p item 하나를 없애고 그 마법을 배웁니다. 이미 배웠으면 false 입니다. */
        bool disenchant( Inventory& bag, const hashed_string& item );
        /** @brief 배운 마법을 가방의 장비 @p item 에 영혼석 @p gem 을 써서 겁니다. */
        bool enchant( Inventory& bag, const hashed_string& item, const hashed_string& enchantmentID, const hashed_string& gem );

        FUNCTION( Watch = "Arcana.KnownEnchantments", Tooltip = "Enchantments learned" )
        float32 getKnownEnchantmentCount() const { return static_cast<float32>( _listKnownEnchantment.size() ); }
        FUNCTION( Watch = "Arcana.RevealedEffects", Tooltip = "Ingredient effects revealed" )
        float32 getRevealedCount() const { return static_cast<float32>( _listRevealed.size() ); }
        FUNCTION( Watch = "Arcana.Enchanted", Tooltip = "Pieces enchanted" )
        float32 getEnchantedCount() const { return static_cast<float32>( _enchantedCount ); }

    private:
        void reveal( const hashed_string& item, const hashed_string& effect );

    private:
        PROPERTY( Category = "Alchemy", DisplayName = "Ingredients", Tooltip = "Ingredients and their effects" )
        vector<ArcanaIngredient> _listIngredient{};
        PROPERTY( Category = "Alchemy", DisplayName = "Potions", Tooltip = "Potion made per effect" )
        vector<ArcanaPotion> _listPotion{};
        PROPERTY( Category = "Enchanting", DisplayName = "Enchantments", Tooltip = "Enchantments that can be learned" )
        vector<ArcanaEnchantment> _listEnchantment{};
        PROPERTY( Category = "Enchanting", DisplayName = "Soul Gems", Tooltip = "Gems that power an enchantment" )
        vector<ArcanaSoulGem> _listSoulGem{};
        PROPERTY( Category = "Supplies", DisplayName = "Supplies", Tooltip = "Items given once by arcana.takeSupplies" )
        vector<ArcanaSupply> _listSupply{};

        PROPERTY( RuntimeState )
        vector<hashed_string> _listKnownEnchantment{};
        PROPERTY( RuntimeState )
        vector<ArcanaReveal> _listRevealed{};
        PROPERTY( RuntimeState )
        int32 _enchantedCount{ 0 };
        PROPERTY( RuntimeState )
        uint8 _bSuppliesTaken : 1;
    };
} // namespace sw
