#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSCommandInputComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRTSCommandInputField{};
        template <>
        constexpr PrivateField<&RTSCommandInputComponent::_selection> kRTSCommandInputField<struct Selection>{};
    } // namespace

    /**
     * @struct RTSCommandInputDevEntries
     * @brief `RTSCommandInputComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct RTSCommandInputDevEntries final : DevEntryExtension<RTSCommandInputDevEntries, RTSCommandInputComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Skirmish.SelectedCount", Tooltip = "Units in the human selection" )
        uint32 getSelectedCount() const { return static_cast<uint32>( getSelection().getSelected().size() ); }
        /** @brief 고른 유닛 가운데 앞 명령이 이동인 수입니다. 같은 오브젝트에 디렉터가 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.SelectedMovingCount", Tooltip = "Selected units whose current order is a move" )
        optional<int32> countSelectedMoving() const
        {
            const SkirmishGameModeComponent* const pDirector = findGameMode();
            if ( pDirector == nullptr )
                return nullopt;
            int32 count = 0;
            for ( const RTSUnitID unitID : getSelection().getSelected() )
            {
                const RTSUnit* const  pUnit  = pDirector->getWorld().findUnit( unitID );
                const RTSOrder* const pOrder = pUnit != nullptr ? pUnit->findOrder() : nullptr;
                if ( pOrder != nullptr && pOrder->_type == RTSOrderType::Move )
                    ++count;
            }
            return count;
        }
        /** @brief 고른 유닛들의 지금 명령 목표 가운데 가장 먼 둘의 거리입니다. 대형이면 자리가 갈라져 0 보다 크고, 아니면 모두 같은 점이라 0 입니다. */
        FUNCTION( Watch = "Skirmish.FormationSpread", Tooltip = "Largest distance between the order targets of the selected units (0 without a formation)" )
        optional<float32> findFormationSpread() const
        {
            const SkirmishGameModeComponent* const pDirector = findGameMode();
            if ( pDirector == nullptr )
                return nullopt;
            vector<float3> listTarget;
            for ( const RTSUnitID unitID : getSelection().getSelected() )
            {
                const RTSUnit* const  pUnit  = pDirector->getWorld().findUnit( unitID );
                const RTSOrder* const pOrder = pUnit != nullptr ? pUnit->findOrder() : nullptr;
                if ( pOrder != nullptr )
                    listTarget.push_back( pOrder->_target );
            }
            float32 spread = 0.0f;
            for ( const float3& left : listTarget )
            {
                for ( const float3& right : listTarget )
                {
                    spread = MathUtil::max( spread, float3::getHorizontalDistance( left, right ) );
                }
            }
            return spread;
        }
        /** @brief 고른 건물(첫 유닛)의 생산 대기열 수입니다. 건물을 고르지 않았거나 같은 오브젝트에 디렉터가 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.PrimaryQueue", Tooltip = "Units queued at the primary selected building (empty when no building is selected)" )
        optional<int32> countPrimaryQueue() const
        {
            const SkirmishGameModeComponent* const pDirector = findGameMode();
            const RTSUnit* const                   pPrimary  = pDirector != nullptr ? pDirector->getWorld().findUnit( getSelection().getPrimary() ) : nullptr;
            if ( pPrimary == nullptr || pPrimary->isBuilding() == false )
                return nullopt;
            return static_cast<int32>( pPrimary->_listProduction.size() );
        }

    private:
        const RTSSelection& getSelection() const { return kRTSCommandInputField<Selection>.read( getTarget() ); }
        /** @brief 같은 오브젝트의 디렉터입니다(감시 값). 없으면 nullptr 입니다. 틱 밖에서만 부릅니다. */
        const SkirmishGameModeComponent* findGameMode() const { return getTarget().getOwner().getComponent<SkirmishGameModeComponent>(); }
    };
} // namespace sw

#include "RTSCommandInputDevEntries.cpp.gen.inl"
