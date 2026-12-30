#include "pch.h"

#include "Engine/Rendering/Visual/Component/PlanarReflectionComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    PlanarReflectionComponent::PlanarReflectionComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    optional<CameraWindowView> PlanarReflectionComponent::computeView( const float4x4& mirrorWorld, const float3& viewerEye )
    {
        const float3 center{ mirrorWorld._41, mirrorWorld._42, mirrorWorld._43 };
        const float3 widthAxis{ mirrorWorld._11, mirrorWorld._12, mirrorWorld._13 };
        const float3 heightAxis{ mirrorWorld._21, mirrorWorld._22, mirrorWorld._23 };
        const float3 up     = heightAxis.normalized();
        float3       normal = widthAxis.cross( up ).normalized();
        if ( ( viewerEye - center ).dot( normal ) < 0.0f )
            normal = normal * -1.0f; // 거울은 어느 면에서 보든 보는 쪽이 앞이다
        // 눈을 거울 평면에 비친 자리에서 거울을 창으로 본다
        const float3 reflectedEye = viewerEye - normal * ( 2.0f * ( viewerEye - center ).dot( normal ) );
        return CameraWindowView::make( reflectedEye, center, normal, up, widthAxis.getLength(), heightAxis.getLength() );
    }

    void PlanarReflectionComponent::onTick( TickContext& context )
    {
        CameraComponent*       pCamera             = getOwner().getComponent<CameraComponent>();
        const SceneComponent*  pMirror             = context.readOther<SceneComponent>( _mirrorObject );
        const CameraComponent* pViewer             = context.getManager().getCameraRegistry().selectCamera( CameraRole::Game );
        const bool             bHasMirrorAndViewer = pMirror != nullptr && pViewer != nullptr;
        if ( pCamera == nullptr || bHasMirrorAndViewer == false )
            return;

        const optional<CameraWindowView> view = computeView( pMirror->getWorldMatrix(), pViewer->getCameraPosition() );
        if ( view.has_value() == false )
            return;
        if ( view->isMatchingTexture( pCamera->getRenderOutput() ) == false )
        {
            SW_LOG_ERROR_ID( "PlanarReflection.AspectMismatch", "'%#': 렌더 텍스처의 가로세로 비가 거울의 비 %# 와 다르다 - 렌더 텍스처 크기를 거울 비율로 맞춘다",
                             getOwner().getName().c_str(), view->_aspect );
            return;
        }
        view->apply( *pCamera, pViewer->getFarPlane() );
    }
} // namespace sw
