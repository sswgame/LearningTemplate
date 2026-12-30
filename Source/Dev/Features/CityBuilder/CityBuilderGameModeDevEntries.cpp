#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCityBuilderField{};
        template <>
        constexpr PrivateField<&CityBuilderGameModeComponent::_city> kCityBuilderField<struct City>{};
        template <>
        constexpr PrivateField<&CityBuilderGameModeComponent::_pCatalog> kCityBuilderField<struct Catalog>{};
    } // namespace

    /**
     * @struct CityBuilderGameModeDevEntries
     * @brief `CityBuilderGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CityBuilderGameModeDevEntries final : DevEntryExtension<CityBuilderGameModeDevEntries, CityBuilderGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 도시의 인구입니다. */
        FUNCTION( Watch = "City.Population", Tooltip = "Population of the city" )
        optional<int32> findPopulation() const { return getCity().transform( &CitySimulation::getPopulation ); }
        FUNCTION( Watch = "City.TradeUnits", Tooltip = "Goods moved by trade deals" )
        optional<int32> findTradeUnitCount() const { return getCity().transform( &CitySimulation::getTradeUnitCount ); }
        FUNCTION( Watch = "City.ZonedTiles", Tooltip = "Tiles painted with a zone" )
        optional<int32> findZonedTileCount() const { return getCity().transform( &CitySimulation::getZonedTileCount ); }
        FUNCTION( Watch = "City.Disasters", Tooltip = "Disasters that struck" )
        optional<int32> findDisasterCount() const { return getCity().transform( &CitySimulation::getDisasterCount ); }
        FUNCTION( Watch = "City.UtilityShortages", Tooltip = "Road networks short of a utility" )
        optional<int32> findUtilityShortageCount() const { return getCity().transform( &CitySimulation::getUtilityShortageCount ); }
        FUNCTION( Watch = "City.ResidentialDemand", Tooltip = "Demand for residential zones" )
        optional<int32> findResidentialDemand() const { return findZoneDemand( CityZoneDemand::Residential ); }
        FUNCTION( Watch = "City.CommercialDemand", Tooltip = "Demand for commercial zones" )
        optional<int32> findCommercialDemand() const { return findZoneDemand( CityZoneDemand::Commercial ); }
        FUNCTION( Watch = "City.IndustrialDemand", Tooltip = "Demand for industrial zones" )
        optional<int32> findIndustrialDemand() const { return findZoneDemand( CityZoneDemand::Industrial ); }

    private:
        const optional<CitySimulation>& getCity() const { return kCityBuilderField<City>.read( getTarget() ); }
        /** @brief 종류 @p demand 의 첫 구역의 수요입니다. 구역이 없으면 비어 있습니다. */
        optional<int32> findZoneDemand( CityZoneDemand demand ) const
        {
            if ( getCity().has_value() == false )
                return nullopt;
            const vector<CityZoneDef>& listZone = kCityBuilderField<Catalog>.read( getTarget() )->getZones();
            for ( size_t index = 0; index < listZone.size(); ++index )
            {
                if ( listZone[index]._demand == demand )
                    return getCity()->computeZoneDemand( static_cast<int32>( index ) );
            }
            return nullopt;
        }
    };
} // namespace sw

#include "CityBuilderGameModeDevEntries.cpp.gen.inl"
