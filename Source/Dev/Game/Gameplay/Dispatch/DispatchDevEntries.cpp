#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kDispatchField{};
        template <>
        constexpr PrivateField<&DispatchComponent::_listIncident> kDispatchField<struct Incident>{};
        template <>
        constexpr PrivateField<&DispatchComponent::_onSceneCount> kDispatchField<struct OnSceneCount>{};
        template <>
        constexpr PrivateField<&DispatchComponent::_radio> kDispatchField<struct Radio>{};
    } // namespace

    /**
     * @struct DispatchDevEntries
     * @brief `DispatchComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct DispatchDevEntries final : DevEntryExtension<DispatchDevEntries, DispatchComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Dispatch.Active", Tooltip = "Incidents the Dispatch component on target is handling, including the ones returning" )
        int32 getActiveCount() const { return static_cast<int32>( kDispatchField<Incident>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Dispatch.OnScene", Tooltip = "Responders of the Dispatch component on target standing at their incident" )
        int32 getOnSceneCount() const { return kDispatchField<OnSceneCount>.read( getTarget() ); }
        FUNCTION( Watch = "Dispatch.Blocks", Tooltip = "Cars the Dispatch component on target holds across a road" )
        int32 countBlocks() const
        {
            const GameObjectManager* const pManager = getTarget().findManager();
            if ( pManager == nullptr )
                return 0;
            int32 count = 0;
            for ( const DispatchIncident& incident : kDispatchField<Incident>.read( getTarget() ) )
            {
                for ( const DispatchBlock& block : incident._listBlock )
                {
                    if ( pManager->resolveGameObject( block._car ) != nullptr )
                        ++count;
                }
            }
            return count;
        }
        FUNCTION( Watch = "Dispatch.Radio", Tooltip = "Line id the dispatch radio on target is speaking (empty when silent)" )
        string getRadioLine() const { return string( kDispatchField<Radio>.read( getTarget() ).getSpeakingLineID().view() ); }
    };
} // namespace sw

#include "DispatchDevEntries.cpp.gen.inl"
