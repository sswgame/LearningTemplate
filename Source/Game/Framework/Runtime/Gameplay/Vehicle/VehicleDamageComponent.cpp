#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageComponent.h"

#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLampControlComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehiclePartComponent.h"

namespace sw
{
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
