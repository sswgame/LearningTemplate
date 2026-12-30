#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kWesternField{};
        template <>
        constexpr PrivateField<&WesternGameModeComponent::_outlaw> kWesternField<struct Outlaw>{};
        template <>
        constexpr PrivateField<&WesternGameModeComponent::_encounter> kWesternField<struct Encounter>{};
        template <>
        constexpr PrivateField<&WesternGameModeComponent::_store> kWesternField<struct Store>{};
    } // namespace

    /**
     * @struct WesternGameModeDevEntries
     * @brief `WesternGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct WesternGameModeDevEntries final : DevEntryExtension<WesternGameModeDevEntries, WesternGameModeComponent>
    {
        REFLECT_BODY();

        // 감시 값입니다. 판을 열기 전에는 값이 없다.
        FUNCTION( Watch = "Western.Honor", Tooltip = "Honor of the western game mode on target" )
        optional<int32> findHonor() const { return getOutlaw().transform( &WesternOutlaw::getHonorValue ); }
        FUNCTION( Watch = "Western.Bounty", Tooltip = "Bounty in the region of the western game mode on target" )
        optional<int32> findBounty() const { return getOutlaw().transform( &WesternOutlaw::getBounty ); }
        FUNCTION( Watch = "Western.PendingReports", Tooltip = "Witnesses waiting to report on the western game mode on target" )
        optional<int32> countPendingReports() const { return getOutlaw().transform( &WesternOutlaw::countPendingReports ); }
        FUNCTION( Watch = "Western.Money", Tooltip = "Money in the catalog currency of the western game mode on target" )
        optional<int64> findMoney() const { return getOutlaw().transform( &WesternOutlaw::getMoney ); }
        FUNCTION( Watch = "Western.SentenceDays", Tooltip = "Days left in jail on the western game mode on target (0 when free)" )
        optional<int32> findSentenceDays() const { return getOutlaw().transform( &WesternOutlaw::getSentenceDays ); }
        FUNCTION( Watch = "Western.Day", Tooltip = "World clock day of the western game mode on target" )
        optional<int32> findDay() const { return getOutlaw().transform( &WesternOutlaw::getDay ); }
        FUNCTION( Watch = "Western.Carcasses", Tooltip = "Carcasses held by the western game mode on target" )
        optional<int32> countCarcasses() const { return getOutlaw().transform( &WesternOutlaw::getCarcassCount ); }
        FUNCTION( Watch = "Western.Pelts", Tooltip = "Pelts held by the western game mode on target" )
        optional<int32> countPelts() const { return getOutlaw().transform( &WesternOutlaw::getPeltCount ); }
        FUNCTION( Watch = "Western.StaminaCore", Tooltip = "Stamina core (0..100) of the western game mode on target" )
        optional<float32> findStaminaCore() const
        {
            return getOutlaw().transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getCore( WesternCore::Stamina ); } );
        }
        FUNCTION( Watch = "Western.HealthCore", Tooltip = "Health core (0..100) of the western game mode on target" )
        optional<float32> findHealthCore() const
        {
            return getOutlaw().transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getCore( WesternCore::Health ); } );
        }
        FUNCTION( Watch = "Western.Raiders", Tooltip = "Raiders standing at the road ambush of the western game mode on target (0 before it is triggered)" )
        optional<int32> findRaiderCount() const { return kWesternField<Encounter>.read( getTarget() ).transform( &WesternEncounter::getAliveCount ); }
        FUNCTION( Watch = "Western.Warmth", Tooltip = "Warmth of the clothes worn on the western game mode on target" )
        optional<float32> findWarmth() const
        {
            return getOutlaw().transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().computeWarmth(); } );
        }
        FUNCTION( Watch = "Western.SlowAimMarks", Tooltip = "Targets marked with dead eye (0 while it is off) on the western game mode on target" )
        optional<int32> countSlowAimMarks() const
        {
            return getOutlaw().transform( []( const WesternOutlaw& outlaw )
            { return static_cast<int32>( outlaw.getSurvival().getMarks().size() ); } );
        }
        FUNCTION( Watch = "Western.SlowAimTimeScale", Tooltip = "Time scale dead eye asks of the world (1 while it is off) on the western game mode on target" )
        optional<float32> findSlowAimTimeScale() const
        {
            return getOutlaw().transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getTimeScale(); } );
        }
        FUNCTION( Watch = "Western.SlowAimLevel", Tooltip = "Dead eye level (rises with hunts) of the western game mode on target" )
        optional<int32> findSlowAimLevel() const
        {
            return getOutlaw().transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getSlowAimLevel(); } );
        }
        FUNCTION( Watch = "Western.Basket", Tooltip = "Goods picked and not yet paid on the western game mode on target" )
        optional<int32> countBasket() const
        {
            return kWesternField<Store>.read( getTarget() ).transform( []( const WesternStore& store )
            { return store.getBasketItems().getTotalCount(); } );
        }
        FUNCTION( Watch = "Western.Loaded", Tooltip = "Goods loaded on the horse on the western game mode on target" )
        optional<int32> countLoaded() const
        {
            return kWesternField<Store>.read( getTarget() ).transform( []( const WesternStore& store )
            { return store.getLoadedItems().getTotalCount(); } );
        }
        FUNCTION( Watch = "Western.WeaponFouling", Tooltip = "Worst weapon fouling (0..100) on the western game mode on target" )
        optional<int32> findWeaponFouling() const { return getOutlaw().transform( &WesternOutlaw::getWorstFouling ); }
        FUNCTION( Watch = "Western.Properties", Tooltip = "Businesses owned on the western game mode on target" )
        optional<int32> countProperties() const { return getOutlaw().transform( &WesternOutlaw::getPropertyCount ); }

    private:
        const optional<WesternOutlaw>& getOutlaw() const { return kWesternField<Outlaw>.read( getTarget() ); }
    };
} // namespace sw

#include "WesternGameModeDevEntries.cpp.gen.inl"
