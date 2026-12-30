#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kFarmField{};
        template <>
        constexpr PrivateField<&FarmGameModeComponent::_playerPosition> kFarmField<struct PlayerPosition>{};
        template <>
        constexpr PrivateField<&FarmGameModeComponent::_field> kFarmField<struct Field>{};
        template <>
        constexpr PrivateField<&FarmGameModeComponent::_shipment> kFarmField<struct Shipment>{};
    } // namespace

    /**
     * @struct FarmGameModeDevEntries
     * @brief `FarmGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct FarmGameModeDevEntries final : DevEntryExtension<FarmGameModeDevEntries, FarmGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Farm.FarmerX", Tooltip = "World X of the farmer" )
        float32 getPlayerX() const { return kFarmField<PlayerPosition>.read( getTarget() )._x; }
        FUNCTION( Watch = "Farm.TilledCount", Tooltip = "Tilled field tiles" )
        optional<int32> findTilledCount() const
        {
            return getField().transform( []( const FarmField& field )
            { return static_cast<int32>( field.getTilledCount() ); } );
        }
        FUNCTION( Watch = "Farm.WateredCount", Tooltip = "Field tiles watered today" )
        optional<int32> findWateredCount() const
        {
            return getField().transform( []( const FarmField& field )
            { return static_cast<int32>( field.getWateredCount() ); } );
        }
        FUNCTION( Watch = "Farm.CropCount", Tooltip = "Field tiles with a crop" )
        optional<int32> findCropCount() const
        {
            return getField().transform( []( const FarmField& field )
            { return static_cast<int32>( field.getCropCount() ); } );
        }
        FUNCTION( Watch = "Farm.ShippedCount", Tooltip = "Items in the shipping bin that are paid tonight" )
        int32 getShippedCount() const { return kFarmField<Shipment>.read( getTarget() ).getShippedItemCount(); }
        /** @brief 농부 폰을 쥔 조종자의 종류입니다(`ControlSystem::findControllerType`). 폰이 없으면 값이 없다. */
        FUNCTION( Watch = "Farm.FarmerControllerType", Tooltip = "PawnControllerType name of who holds the farmer (AI is the auto farmer AI)" )
        optional<PawnControllerType> findFarmerControllerType() const { return ControlSystem::findControllerType( ReflectedMethod<const PawnComponent*()>::call( getTarget(), "findFarmerPawn" ) ); }

    private:
        const optional<FarmField>& getField() const { return kFarmField<Field>.read( getTarget() ); }
    };
} // namespace sw

#include "FarmGameModeDevEntries.cpp.gen.inl"
