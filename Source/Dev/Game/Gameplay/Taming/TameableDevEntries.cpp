#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTameableField{};
        template <>
        constexpr PrivateField<&TameableComponent::_affinity> kTameableField<struct Affinity>{};
        template <>
        constexpr PrivateField<&TameableComponent::_loyalty> kTameableField<struct Loyalty>{};
        template <>
        constexpr PrivateField<&TameableComponent::_lastResult> kTameableField<struct LastResult>{};
        template <>
        constexpr PrivateField<&TameableComponent::_controller> kTameableField<struct Controller>{};
    } // namespace

    /**
     * @struct TameableDevEntries
     * @brief `TameableComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct TameableDevEntries final : DevEntryExtension<TameableDevEntries, TameableComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령 — 이름의 오브젝트로 `tame` 을 부릅니다. 먹이 · 명령은 플레이어 입력(`TamerComponent`)만 있습니다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.tame", Tooltip = "Let the named object try to tame this creature (consumes food)" )
        bool tameByName( const hashed_string& tamerName )
        {
            GameObjectManager* const pManager = getTarget().findMutableManager();
            GameObject* const        pTamer   = pManager != nullptr ? pManager->findGameObjectByName( tamerName ) : nullptr;
            return pTamer != nullptr ? getTarget().tame( *pTamer ) : ReflectedMethod<bool( TamingResult )>::call( getTarget(), "finish", TamingResult::NotTameable );
        }
        FUNCTION( Watch = "Taming.Tamed", Tooltip = "1 when the creature on target is tamed" )
        int32 getTamedValue() const { return ReflectedFieldRead::read<bool>( getTarget(), "_bTamed" ); }
        FUNCTION( Watch = "Taming.Affinity", Tooltip = "Affinity of the creature on target" )
        int32 getAffinity() const { return kTameableField<Affinity>.read( getTarget() ); }
        FUNCTION( Watch = "Taming.Loyalty", Tooltip = "Loyalty of the tamed creature on target" )
        int32 getLoyalty() const { return kTameableField<Loyalty>.read( getTarget() ); }
        FUNCTION( Watch = "Taming.Species", Tooltip = "Species id of the creature on target" )
        string describeSpecies() const { return string( getTarget().getSpeciesID().c_str() ); }
        FUNCTION( Watch = "Taming.LastResult", Tooltip = "Result name of the last tame or feed on target" )
        string describeLastResult() const { return string( EnumNameCache::getEnumName( kTameableField<LastResult>.read( getTarget() ) ) ); }
        /** @brief 지금 폰의 조종자가 이 컴포넌트가 세운 길든 조종자면 1 입니다. */
        FUNCTION( Watch = "Taming.Driven", Tooltip = "1 when the tamed controller drives the creature on target" )
        int32 getDrivenValue() const
        {
            const GameObjectManager* const   pManager = getTarget().findManager();
            const PawnComponent* const       pPawn    = getTarget().getOwner().getComponent<PawnComponent>();
            const ControllerComponent* const pCurrent = pManager != nullptr && pPawn != nullptr && pPawn->isPossessed() ? pManager->resolveComponent( pPawn->getController() ) : nullptr;
            return pCurrent != nullptr && pCurrent->getOwner().getHandle() == kTameableField<Controller>.read( getTarget() ) ? 1 : 0;
        }
    };
} // namespace sw

#include "TameableDevEntries.cpp.gen.inl"
