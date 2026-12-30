#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Feature/World/Estate/Component/EstateGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kEstateField{};
        template <>
        constexpr PrivateField<&EstateGameModeComponent::_lastResult> kEstateField<struct LastResult>{};
        template <>
        constexpr PrivateField<&EstateGameModeComponent::_pCatalog> kEstateField<struct Catalog>{};
    } // namespace

    /**
     * @struct EstateGameModeDevEntries
     * @brief `EstateGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct EstateGameModeDevEntries final : DevEntryExtension<EstateGameModeDevEntries, EstateGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Estate.LastResult", Tooltip = "EstateResult name of the last command" )
        EstateResult getLastResult() const { return kEstateField<LastResult>.read( getTarget() ); }
        FUNCTION( Watch = "Estate.UsedContribution", Tooltip = "Contribution points tied up in connected nodes" )
        int32 getUsedContribution() const { return getCatalog() != nullptr ? getTarget().getState().computeUsedContribution( *getCatalog() ) : 0; }
        FUNCTION( Watch = "Estate.Connected", Tooltip = "1 when the node named by key is connected" )
        int32 findConnected( const hashed_string& node ) const { return getCatalog() != nullptr && getTarget().getState().isConnected( *getCatalog(), node ) ? 1 : 0; }
        FUNCTION( Watch = "Estate.TownStock", Tooltip = "Items stored in the warehouse of the town named by key" )
        int32 findTownStock( const hashed_string& town ) const
        {
            int32 count = 0;
            for ( const EstateStock& stock : getTarget().getState()._listStock )
            {
                if ( stock._town == town )
                    count += stock._count;
            }
            return count;
        }
        FUNCTION( Watch = "Estate.Stock", Tooltip = "Count of the item named by key over all warehouses" )
        int32 findStock( const hashed_string& item ) const
        {
            int32 count = 0;
            for ( const EstateStock& stock : getTarget().getState()._listStock )
            {
                if ( stock._item == item )
                    count += stock._count;
            }
            return count;
        }
        FUNCTION( Watch = "Estate.Shipments", Tooltip = "Shipments on the road" )
        int32 getShipmentCount() const { return static_cast<int32>( getTarget().getState()._listShipment.size() ); }
        FUNCTION( Watch = "Estate.Affinity", Tooltip = "Affinity with the person named by key" )
        int32 findAffinity( const hashed_string& person ) const { return getTarget().getState().getAffinity( person ); }
        FUNCTION( Watch = "Estate.Knows", Tooltip = "1 when the topic named by key is known" )
        int32 findKnowledge( const hashed_string& topic ) const { return getTarget().getState().hasKnowledge( topic ) ? 1 : 0; }
        FUNCTION( Watch = "Estate.TalkTurns", Tooltip = "Topics left in the running talk" )
        int32 getTalkTurns() const { return getTarget().getState()._talkTurns; }
        FUNCTION( Watch = "Estate.WorkerStamina", Tooltip = "Stamina of the hired worker named by key" )
        optional<int32> findWorkerStamina( const hashed_string& worker ) const
        {
            const EstateHiredWorker* const pHired = VectorUtil::findBy<&EstateHiredWorker::_worker>( getTarget().getState()._listHire, worker );
            if ( pHired == nullptr )
                return nullopt;
            return pHired->_stamina;
        }

    private:
        const BoundAssetRef<EstateCatalog>& getCatalog() const { return kEstateField<Catalog>.read( getTarget() ); }
    };
} // namespace sw

#include "EstateGameModeDevEntries.cpp.gen.inl"
