#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Velmora/VelmoraHeroGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kVelmoraHeroField{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_weaponHitCount> kVelmoraHeroField<struct WeaponHitCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_rage> kVelmoraHeroField<struct Rage>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_finisherCount> kVelmoraHeroField<struct FinisherCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_awakeCount> kVelmoraHeroField<struct AwakeCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_callCount> kVelmoraHeroField<struct CallCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_bodyFoundCount> kVelmoraHeroField<struct BodyFoundCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_craftCount> kVelmoraHeroField<struct CraftCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_modCount> kVelmoraHeroField<struct ModCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_gadgetType> kVelmoraHeroField<struct GadgetTypeValue>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_punchCount> kVelmoraHeroField<struct PunchCount>{};
        template <>
        constexpr PrivateField<&VelmoraHeroGameModeComponent::_lineID> kVelmoraHeroField<struct LineID>{};
    } // namespace

    /**
     * @struct VelmoraHeroGameModeDevEntries
     * @brief `VelmoraHeroGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VelmoraHeroGameModeDevEntries final : DevEntryExtension<VelmoraHeroGameModeDevEntries, VelmoraHeroGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "VelmoraHero.Weapon", Tooltip = "ReturningWeaponPhase name of the thrown weapon" )
        ReturningWeaponPhase getWeaponPhase() const { return getTarget().getWeapon().getPhase(); }
        FUNCTION( Watch = "VelmoraHero.WeaponHits", Tooltip = "Hits of the thrown weapon this game" )
        int32 getWeaponHitCount() const { return kVelmoraHeroField<WeaponHitCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Enraged", Tooltip = "1 while the rage holds" )
        int32 getEnragedValue() const { return kVelmoraHeroField<Rage>.read( getTarget() ).isActive() ? 1 : 0; }
        FUNCTION( Watch = "VelmoraHero.Finishers", Tooltip = "Finishers performed" )
        int32 getFinisherCount() const { return kVelmoraHeroField<FinisherCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Heard", Tooltip = "Enemies shown by listen mode" )
        int32 getHeardCount() const { return static_cast<int32>( getTarget().getHeardPositions().size() ); }
        FUNCTION( Watch = "VelmoraHero.Awake", Tooltip = "Living enemies that noticed the player" )
        int32 getAwakeCount() const { return kVelmoraHeroField<AwakeCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Calls", Tooltip = "Enemies woken by another enemy's call" )
        int32 getCallCount() const { return kVelmoraHeroField<CallCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Bodies", Tooltip = "Enemies woken by finding a body" )
        int32 getBodyFoundCount() const { return kVelmoraHeroField<BodyFoundCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Collected", Tooltip = "Collectibles found" )
        int32 getCollectedCount() const { return static_cast<int32>( getTarget().getCollected().getCount() ); }
        FUNCTION( Watch = "VelmoraHero.Crafted", Tooltip = "Field crafts" )
        int32 getCraftCount() const { return kVelmoraHeroField<CraftCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Mods", Tooltip = "Weapon modifications" )
        int32 getModCount() const { return kVelmoraHeroField<ModCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Gadget", Tooltip = "GadgetType name of the gadget" )
        GadgetType getGadgetType() const { return kVelmoraHeroField<GadgetTypeValue>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Height", Tooltip = "Height of the jet hover (m)" )
        float32 getHeightValue() const { return getTarget().getHeight(); }
        FUNCTION( Watch = "VelmoraHero.Punches", Tooltip = "Hits of the extending arm" )
        int32 getPunchCount() const { return kVelmoraHeroField<PunchCount>.read( getTarget() ); }
        FUNCTION( Watch = "VelmoraHero.Line", Tooltip = "Last bark line" )
        string describeLastLine() const { return string( kVelmoraHeroField<LineID>.read( getTarget() ).c_str() ); }
    };
} // namespace sw

#include "VelmoraHeroGameModeDevEntries.cpp.gen.inl"
