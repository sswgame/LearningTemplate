/**
 * @file SpellbookComponent.h
 * @brief 재료 효과를 조합해 주문을 만들고(크기 · 시간) 마나를 내고 쓰는 주문책입니다(오블리비언의 주문 제작 제단).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbilitySystemComponent;

    /**
     * @brief 주문에 섞을 수 있는 효과 하나입니다. 이펙트는 어빌리티 카탈로그에 있고, 고른 크기는 `_valueBase + 크기 * _valueScale` 로 SetByCaller 에 넣습니다.
     */
    REFLECT()
    struct SW_GAME_API SpellIngredient
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name the altar dialogue composes with" )
        hashed_string _id{};
        PROPERTY( Required, Tooltip = "Effect id in the AbilityCatalog" )
        hashed_string _effect{};
        PROPERTY( Required, Tooltip = "SetByCaller name the magnitude goes to" )
        hashed_string _setByCaller{};
        PROPERTY( Tooltip = "Value at magnitude 0" )
        float32 _valueBase{ 0.0f };
        PROPERTY( Tooltip = "Value per magnitude point" )
        float32 _valueScale{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Mana cost factor" )
        float32 _baseCost{ 10.0f };
        PROPERTY( Tooltip = "Hit the nearest other ability system in range instead of the caster" )
        bool _bOnOther{ false };
    };

    /** @brief 주문에 든 효과 하나입니다(만들 때 정한 크기 · 시간). */
    REFLECT()
    struct SW_GAME_API SpellPart
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _ingredient{};
        PROPERTY()
        float32 _magnitude{ 0.0f };
        PROPERTY( Units = s )
        Duration _duration{ Duration::zero() };
    };

    /** @brief 외침의 단어 하나입니다. 배운 단어 수만큼의 단어가 나갑니다(스카이림의 힘의 말 — 단어가 늘수록 세고 오래 쉰다). */
    REFLECT()
    struct SW_GAME_API SpellShoutWord
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Effect id in the AbilityCatalog" )
        hashed_string _effect{};
        PROPERTY( Required, Tooltip = "SetByCaller name the value goes to" )
        hashed_string _setByCaller{};
        PROPERTY( Tooltip = "Value of the effect" )
        float32 _value{ 0.0f };
        PROPERTY( Units = s, Tooltip = "How long a lasting effect stays" )
        Duration _duration{ Duration::zero() };
        PROPERTY( Units = s, Min = 0.0, Tooltip = "Wait before any shout can be used again" )
        Duration _cooldown{ Duration::zero() };
    };

    /** @brief 외침 하나입니다. 단어는 적은 순서로 배웁니다. */
    REFLECT()
    struct SW_GAME_API SpellShout
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Name the word wall teaches" )
        hashed_string _id{};
        PROPERTY( Name = "words" )
        vector<SpellShoutWord> _listWord{};
        PROPERTY( Tooltip = "Hit the nearest other ability system in range instead of the caster" )
        bool _bOnOther{ false };
    };

    /**
     * @class SpellbookComponent
     * @brief 제단 대화가 `spell.compose` 로 초안에 효과를 더하고 `spell.commit` 로 새깁니다. 새긴 주문은 `_castAction` 입력이 씁니다.
     * @details 비용은 효과마다 `_baseCost/10 * 크기^1.28 * 시간 * 0.15` 의 합이다(오블리비언 주문 제작의 식, 1 미만의 값은 1로 본다). 마나는 `_manaCostEffect` 가 뺀다.
     *          단어 벽 대화가 `spell.learnWord` 로 외침의 단어를 하나씩 가르치고, `_shoutAction` 입력이 마지막으로 배운 외침을 외친다. 마나 대신 모든 외침이 함께 쓰는 재사용 대기가 있다.
     *          shortcut: 새긴 주문은 하나이고 외침은 마지막에 배운 것이다. 여러 칸과 고르기는 주문 화면이 생길 때 더한다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Spellbook", Tooltip = "Composes spells from data ingredients and casts them for mana" )
    class SW_GAME_API SpellbookComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SpellbookComponent );

        /** @brief 초안과 새긴 주문을 코덱 상태로도 싣는다. */
        static constexpr bool kStateBytesRoot = true;

        explicit SpellbookComponent( GameObject& owner );
        ~SpellbookComponent() override = default;

        void onTick( TickContext& context ) override;
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );

        /** @brief 재료 목록에 하나 더합니다(코드 · 테스트). 데이터는 `_listIngredient` 에 적습니다. */
        void addIngredient( const SpellIngredient& ingredient ) { _listIngredient.push_back( ingredient ); }
        /** @brief 초안에 효과를 더합니다. 모르는 재료, 이미 든 재료, `_maxParts` 초과, 0 이하 크기, 음수 시간은 false 입니다. 시간은 지속 효과만 씁니다. */
        bool compose( const hashed_string& ingredientID, float32 magnitude, Duration duration );
        /** @brief 초안을 주문으로 새깁니다. 초안이 비었으면 false 입니다. */
        bool commitDraft();
        /** @brief 초안을 버립니다. */
        void discard() { _listDraft.clear(); }

        FUNCTION( Watch = "Spell.DraftCount", Tooltip = "Effects in the draft" )
        float32 getDraftCount() const { return static_cast<float32>( _listDraft.size() ); }
        FUNCTION( Watch = "Spell.Count", Tooltip = "Effects in the inscribed spell" )
        float32 getSpellCount() const { return static_cast<float32>( _listSpell.size() ); }
        /** @brief 외침 목록에 하나 더합니다(코드 · 테스트). 데이터는 `_listShout` 에 적습니다. */
        void addShout( const SpellShout& shout ) { _listShout.push_back( shout ); }
        /** @brief 외침 @p shoutID 의 다음 단어를 배우고 그 외침을 고릅니다. 모르는 외침이거나 다 배웠으면 false 입니다. */
        bool learnWord( const hashed_string& shoutID );
        FUNCTION( Watch = "Spell.WordCount", Tooltip = "Words learned of the chosen shout" )
        float32 getWordCount() const { return static_cast<float32>( countWords( _chosenShout ) ); }
        FUNCTION( Watch = "Spell.ShoutResting", Tooltip = "1 while no shout can be used again yet" )
        bool isShoutResting() const { return _shoutCooldown.isActive(); }

        /** @brief 새긴 주문의 마나 비용입니다. */
        FUNCTION( Watch = "Spell.Cost", Tooltip = "Mana cost of the inscribed spell" )
        float32 getSpellCost() const;

    private:
        const SpellIngredient*  findIngredient( const hashed_string& ingredientID ) const;
        AbilitySystemComponent* findNearestOther() const;
        int32                   countWords( const hashed_string& shoutID ) const;
        /** @brief 효과 하나의 마나 비용입니다. */
        FUNCTION( TestCallable )
        static float32 computeCost( float32 baseCost, float32 magnitude, Duration duration );
        /** @brief 새긴 주문을 씁니다. 주문이 없거나 마나가 모자라거나 맞힐 상대가 없으면 false 이고 마나를 쓰지 않습니다. */
        FUNCTION( TestCallable )
        bool cast();
        /** @brief 재사용 대기를 흘립니다(틱). */
        FUNCTION( TestCallable )
        void advanceShoutCooldown( GameSeconds deltaTime ) { (void)_shoutCooldown.update( deltaTime ); }
        /** @brief 고른 외침을 배운 단어 수만큼 외칩니다. 배운 것이 없거나 재사용 대기 중이거나 맞힐 상대가 없으면 false 입니다. */
        FUNCTION( TestCallable )
        bool shout();

    private:
        PROPERTY( Category = "Spell", DisplayName = "Ingredients", Tooltip = "Effects this caster can combine" )
        vector<SpellIngredient> _listIngredient{};
        PROPERTY( Category = "Spell", DisplayName = "Max Parts", Min = 1, Tooltip = "Effects one spell may combine" )
        int32 _maxParts{ 3 };
        PROPERTY( Category = "Spell", DisplayName = "Range", Units = "m", Min = 0.0, Tooltip = "Reach of effects that hit another object" )
        float32 _range{ 8.0f };
        PROPERTY( Category = "Spell", DisplayName = "Cast Action", Tooltip = "Input action that casts the inscribed spell" )
        hashed_string _castAction{};
        PROPERTY( DefaultName, Category = "Spell", DisplayName = "Mana Attribute" )
        hashed_string _manaAttribute{ "Mana" };
        PROPERTY( DefaultName, Category = "Spell", DisplayName = "Mana Cost Effect", Tooltip = "Instant effect that adds the SetByCaller Data.Mana to the mana attribute" )
        hashed_string _manaCostEffect{ "GE_SpellManaCost" };

        PROPERTY( Category = "Shout", DisplayName = "Shouts", Tooltip = "Shouts this caster can learn word by word" )
        vector<SpellShout> _listShout{};
        PROPERTY( Category = "Shout", DisplayName = "Shout Action", Tooltip = "Input action that shouts the chosen shout" )
        hashed_string _shoutAction{};

        PROPERTY( RuntimeState )
        vector<hashed_string> _listLearnedWord{}; ///< 배운 단어마다 외침 id 하나
        PROPERTY( RuntimeState )
        hashed_string _chosenShout{};
        PROPERTY( RuntimeState )
        Countdown _shoutCooldown{};
        PROPERTY( RuntimeState )
        vector<SpellPart> _listDraft{};
        PROPERTY( RuntimeState )
        vector<SpellPart> _listSpell{};
    };
} // namespace sw
