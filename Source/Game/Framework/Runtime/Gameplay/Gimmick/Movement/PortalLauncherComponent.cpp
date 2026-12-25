#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/PortalLauncherComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    PortalLauncherComponent::PortalLauncherComponent( GameObject& owner )
        : Component{ owner }
        , _fireAIndex{}
        , _fireBIndex{}
    {
    }

    void PortalLauncherComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _fireAIndex = PawnComponent::findOwnerButton( *this, _fireAButton );
        _fireBIndex = PawnComponent::findOwnerButton( *this, _fireBButton );
        if ( _portalA.isValid() == false || _portalB.isValid() == false )
            SW_LOG_ERROR_ID( "PortalGun.NoPortal", "포털 총 '%#' 에 포털 오브젝트 둘이 필요합니다", getOwnerName().c_str() );
    }

    void PortalLauncherComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        // 틱 뒤 일은 캡처할 수 없어 포털마다 람다를 둔다.
        if ( pPawn->wasButtonTriggered( _fireAIndex ) )
        {
            context.deferPostTickOnComponent( *this, []( PortalLauncherComponent& gun )
            { gun.shootAimed( 0 ); } );
        }
        else if ( pPawn->wasButtonTriggered( _fireBIndex ) )
        {
            context.deferPostTickOnComponent( *this, []( PortalLauncherComponent& gun )
            { gun.shootAimed( 1 ); } );
        }
    }

    void PortalLauncherComponent::shootAimed( int32 portal )
    {
        if ( const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>() )
            (void)shootDirection( portal, OrientationUtil::computeLookDirection( pPawn->getIntent()._controlYaw, pPawn->getIntent()._controlPitch ) );
    }

    bool PortalLauncherComponent::shoot( int32 portal, float32 yawDegree, float32 pitchDegree )
    {
        return shootDirection( portal, OrientationUtil::computeLookDirection( yawDegree * MathUtil::kDegreeToRadian, pitchDegree * MathUtil::kDegreeToRadian ) );
    }

    bool PortalLauncherComponent::shootDirection( int32 portal, const float3& direction )
    {
        GameObjectManager* const    pManager = findMutableManager();
        const SceneComponent* const pSelf    = findOwnerScene();
        const bool                  bCannot  = pManager == nullptr || pSelf == nullptr || portal < 0 || portal > 1;
        if ( bCannot )
            return false;
        const float3 origin = pSelf->getWorldPosition() + float3{ 0.0f, _muzzleHeight, 0.0f };
        WorldRayHit  hit;
        if ( ScenePhysicsRaycastQuery{ *pManager }.raycast( origin, origin + direction * _range, getOwnerObjectID(), hit ) == false )
            return false;
        if ( _surfaceMaterial.empty() == false && hit._material != _surfaceMaterial )
            return false;
        GameObject* const     pPortal = pManager->resolveGameObject( portal == 0 ? _portalA : _portalB );
        SceneComponent* const pScene  = pPortal != nullptr ? pPortal->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        float3 position{};
        float3 rotation{};
        computePlacement( hit._point, hit._normal.normalized(), _surfaceOffset, direction, position, rotation );
        pScene->setLocalRotation( rotation );
        pScene->teleportTo( position, TeleportType::ResetPhysics );
        _placedMask = static_cast<uint8>( _placedMask | ( 1u << portal ) );
        if ( _placedMask != kBothPlaced )
            return true;
        for ( const GameObjectHandle& handle : { _portalA, _portalB } )
        {
            if ( GameObject* const pObject = pManager->resolveGameObject( handle ) )
                pObject->setActive( true );
        }
        return true;
    }

    void PortalLauncherComponent::close()
    {
        _placedMask                       = 0;
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        for ( const GameObjectHandle& handle : { _portalA, _portalB } )
        {
            if ( GameObject* const pObject = pManager->resolveGameObject( handle ) )
                pObject->setActive( false );
        }
    }

    void PortalLauncherComponent::computePlacement( const float3& point, const float3& normal, float32 offset, const float3& aimDirection, float3& outPosition, float3& outRotation )
    {
        static constexpr float32 kFlatSurface = 0.999f;
        const bool               bFlat        = MathUtil::abs( normal._y ) > kFlatSurface;
        const float3             up           = bFlat ? float3{ aimDirection._x, 0.0f, aimDirection._z } : float3{ 0.0f, 1.0f, 0.0f };
        outPosition                           = point + normal * offset;
        outRotation                           = OrientationUtil::computeEulerFromForwardUp( normal, up );
    }
} // namespace sw
