#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWesternHorseField{};
        template <>
        constexpr PrivateField<&WesternHorseComponent::_horse> kWesternHorseField<struct Horse>{};
    } // namespace

    /**
     * @struct WesternHorseDevEntries
     * @brief `WesternHorseComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct WesternHorseDevEntries final : DevEntryExtension<WesternHorseDevEntries, WesternHorseComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Western.Stamina", Tooltip = "Stamina ratio (0..1) of the western horse on target" )
        optional<float32> findStaminaRatio() const
        {
            return getHorse().transform( []( const WesternHorse& horse )
            { return horse.getStamina().getRatio(); } );
        }
        FUNCTION( Watch = "Western.HorseFear", Tooltip = "Fear (0..1, 1 spooks it) of the western horse on target" )
        optional<float32> findFear() const { return getHorse().transform( &WesternHorse::getFear ); }
        FUNCTION( Watch = "Western.HorseBond", Tooltip = "Bond experience of the western horse on target" )
        optional<float32> findBondExperience() const { return getHorse().transform( &WesternHorse::getBondExperience ); }
        FUNCTION( Watch = "Western.HorseGeneration", Tooltip = "Generation grade of the western horse on target" )
        optional<int32> findGeneration() const { return getHorse().transform( &WesternHorse::getGeneration ); }
        FUNCTION( Watch = "Western.HorseBreedCount", Tooltip = "Times the western horse on target was used as a breeding partner" )
        optional<int32> findBreedCount() const { return getHorse().transform( &WesternHorse::getBreedCount ); }
        /** @brief 개발 명령 `western.bond <object> <xp>` — 말의 유대 경험치를 더합니다. */
        FUNCTION( DevCommand = "western.bond", Tooltip = "Add bond experience to the horse" )
        bool grantBond( int32 experience )
        {
            if ( getHorse().has_value() == false || experience <= 0 )
                return false;
            kWesternHorseField<Horse>.edit( getTarget() )->addBondXP( static_cast<float32>( experience ) );
            return true;
        }

    private:
        const optional<WesternHorse>& getHorse() const { return kWesternHorseField<Horse>.read( getTarget() ); }
    };
} // namespace sw

#include "WesternHorseDevEntries.cpp.gen.inl"
