#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Ability/SpellbookComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSpellbookField{};
        template <>
        constexpr PrivateField<&SpellbookComponent::_listDraft> kSpellbookField<struct Draft>{};
        template <>
        constexpr PrivateField<&SpellbookComponent::_listSpell> kSpellbookField<struct Spell>{};
        template <>
        constexpr PrivateField<&SpellbookComponent::_chosenShout> kSpellbookField<struct ChosenShout>{};
    } // namespace

    /**
     * @struct SpellbookDevEntries
     * @brief `SpellbookComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SpellbookDevEntries final : DevEntryExtension<SpellbookDevEntries, SpellbookComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Spell.DraftCount", Tooltip = "Effects in the draft" )
        float32 getDraftCount() const { return static_cast<float32>( kSpellbookField<Draft>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Spell.Count", Tooltip = "Effects in the inscribed spell" )
        float32 getSpellCount() const { return static_cast<float32>( kSpellbookField<Spell>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Spell.WordCount", Tooltip = "Words learned of the chosen shout" )
        float32 getWordCount() const { return static_cast<float32>( ReflectedMethod<int32( const hashed_string& )>::call( getTarget(), "countWords", kSpellbookField<ChosenShout>.read( getTarget() ) ) ); }
    };
} // namespace sw

#include "SpellbookDevEntries.cpp.gen.inl"
