/**
 * @file VehicleDamageComponent.cpp
 * @brief 차 한 대의 손상입니다. 차 몸에 맞은 피해를 맞은 점에 가까운 부위(자식 오브젝트의 `VehiclePartComponent`)에 주고, 엔진 · 조향 · 바퀴 손상을 주행에 먹입니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageSummary.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLampControlComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehiclePartComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VehicleDamageComponent
     * @brief 차 몸의 맞음 받는 쪽(`IHittable`)입니다. 부위에는 콜라이더가 없어 총알 · 폭발은 차 몸에 맞고, 여기서 가장 가까운 부위로 나눕니다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Vehicle Damage", Tooltip = "Routes hits to the vehicle's parts and lowers driving performance" )
    class VehicleDamageComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit VehicleDamageComponent( GameObject& owner );
        ~VehicleDamageComponent() override = default;

        /** @brief 복원한 손상을 차에 다시 먹입니다. */
        void onStateApplied( bool bRestored ) override;

        /** @brief 맞은 점에서 가장 가까운 부위에 피해를 줍니다(`HitReceiverPort`). */
        void receiveHit( const HitInfo& hit );
        /** @brief 이름이 @p partName 인 자식 부위에 피해를 줍니다. 그런 부위가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "vehicle.damage", Tooltip = "Damage the named part of the vehicle on the object" )
        bool damagePart( const hashed_string& partName, float32 amount );

    private:
        /** @brief 부위 하나에 피해를 주고, 단계가 바뀌면 주행 손상에 더해 차에 먹입니다. */
        void damage( VehiclePartComponent& part, float32 amount );
        /** @brief 지금 손상을 같은 오브젝트의 차 · 램프에 먹입니다. */
        void applyToVehicle();

    private:
        PROPERTY( RuntimeState )
        VehiclePartCondition _engineStage{ VehiclePartCondition::Intact };
        PROPERTY( RuntimeState )
        VehiclePartCondition _steeringStage{ VehiclePartCondition::Intact };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _brokenLeftWheels{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _brokenRightWheels{ 0 };

        PROPERTY( Interface = IHittable )
        HitReceiverPort<VehicleDamageComponent> _hitReceiverPort{ *this };
    };

    VehicleDamageComponent::VehicleDamageComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void VehicleDamageComponent::onStateApplied( bool /*bRestored*/ )
    {
        applyToVehicle();
    }

    void VehicleDamageComponent::receiveHit( const HitInfo& hit )
    {
        vector<GameObject*> listChild;
        getOwner().getChildren( listChild );
        VehiclePartComponent* pNearest        = nullptr;
        float32               nearestDistance = 0.0f;
        for ( GameObject* pChild : listChild )
        {
            VehiclePartComponent* pPart  = pChild->getComponent<VehiclePartComponent>();
            const SceneComponent* pScene = pChild->getPrimarySceneComponent();
            if ( pPart == nullptr || pScene == nullptr )
                continue;
            const float32 distance = float3::getDistance( pScene->getWorldPosition(), hit._point );
            if ( pNearest == nullptr || distance < nearestDistance )
            {
                pNearest        = pPart;
                nearestDistance = distance;
            }
        }
        if ( pNearest != nullptr )
            damage( *pNearest, hit._damage * hit._damageMultiplier );
    }

    bool VehicleDamageComponent::damagePart( const hashed_string& partName, float32 amount )
    {
        vector<GameObject*> listChild;
        getOwner().getChildren( listChild );
        for ( GameObject* pChild : listChild )
        {
            VehiclePartComponent* pPart = pChild->getName() == partName ? pChild->getComponent<VehiclePartComponent>() : nullptr;
            if ( pPart == nullptr )
                continue;
            damage( *pPart, amount );
            return true;
        }
        return false;
    }

    void VehicleDamageComponent::damage( VehiclePartComponent& part, float32 amount )
    {
        // 떼어지기 전에 읽는다 — 좌우는 차 기준 자리다
        const SceneComponent*      pScene   = part.getOwner().getPrimarySceneComponent();
        const bool                 bLeft    = pScene != nullptr && pScene->getLocalPosition()._x < 0.0f;
        const VehiclePartCondition previous = part.getStage();
        if ( part.addDamage( amount ) == false )
            return;
        const VehiclePartCondition stage = part.getStage();
        if ( part.getType() == VehiclePartType::Engine && stage > _engineStage )
            _engineStage = stage;
        if ( part.getType() == VehiclePartType::Steering && stage > _steeringStage )
            _steeringStage = stage;
        const bool bWheelBroke = part.getType() == VehiclePartType::Wheel && previous != VehiclePartCondition::Broken;
        if ( bWheelBroke && stage == VehiclePartCondition::Broken )
            ++( bLeft ? _brokenLeftWheels : _brokenRightWheels );
        applyToVehicle();
    }

    void VehicleDamageComponent::applyToVehicle()
    {
        const VehicleDamageSummary summary{ _engineStage, _steeringStage, _brokenLeftWheels, _brokenRightWheels };
        const VehicleDriveModifier modifier = summary.computeDriveModifier();
        if ( WheeledVehicleComponent* pWheels = getOwner().getComponent<WheeledVehicleComponent>() )
            pWheels->setDriveModifier( modifier );
        if ( KinematicVehicleComponent* pKinematic = getOwner().getComponent<KinematicVehicleComponent>() )
            pKinematic->setDriveModifier( modifier );
        // 엔진이 멎으면 비상등
        VehicleLampControlComponent* pLampControl = getOwner().getComponent<VehicleLampControlComponent>();
        if ( pLampControl != nullptr && _engineStage == VehiclePartCondition::Broken )
            pLampControl->setHazard( true );
    }
} // namespace sw

#include "VehicleDamageComponent.cpp.gen.inl"
