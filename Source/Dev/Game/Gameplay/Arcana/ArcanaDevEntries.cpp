#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Arcana/ArcanaComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kArcanaField{};
        template <>
        constexpr PrivateField<&ArcanaComponent::_listKnownEnchantment> kArcanaField<struct KnownEnchantment>{};
        template <>
        constexpr PrivateField<&ArcanaComponent::_listRevealed> kArcanaField<struct Revealed>{};
        template <>
        constexpr PrivateField<&ArcanaComponent::_enchantedCount> kArcanaField<struct EnchantedCount>{};
    } // namespace

    /**
     * @struct ArcanaDevEntries
     * @brief `ArcanaComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ArcanaDevEntries final : DevEntryExtension<ArcanaDevEntries, ArcanaComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Arcana.KnownEnchantments", Tooltip = "Enchantments learned" )
        float32 getKnownEnchantmentCount() const { return static_cast<float32>( kArcanaField<KnownEnchantment>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Arcana.RevealedEffects", Tooltip = "Ingredient effects revealed" )
        float32 getRevealedCount() const { return static_cast<float32>( kArcanaField<Revealed>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Arcana.Enchanted", Tooltip = "Pieces enchanted" )
        float32 getEnchantedCount() const { return static_cast<float32>( kArcanaField<EnchantedCount>.read( getTarget() ) ); }
    };
} // namespace sw

#include "ArcanaDevEntries.cpp.gen.inl"
