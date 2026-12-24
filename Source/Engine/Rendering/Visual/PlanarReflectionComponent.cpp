#include "pch.h"

#include "Engine/Rendering/Visual/PlanarReflectionComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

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

    optional<PlanarReflectionView> PlanarReflectionComponent::computeView( const float4x4& mirrorWorld, const float3& viewerEye )
    {
        const float3  center{ mirrorWorld._41, mirrorWorld._42, mirrorWorld._43 };
        const float3  widthAxis{ mirrorWorld._11, mirrorWorld._12, mirrorWorld._13 };
        const float3  heightAxis{ mirrorWorld._21, mirrorWorld._22, mirrorWorld._23 };
        const float32 width  = widthAxis.getLength();
        const float32 height = heightAxis.getLength();
        if ( width <= MathUtil::kEpsilon || height <= MathUtil::kEpsilon )
            return nullopt;

        const float3 up     = heightAxis.normalize();
        float3       normal = widthAxis.cross( up ).normalize();
        if ( ( viewerEye - center ).dot( normal ) < 0.0f )
            normal = normal * -1.0f; // 거울은 어느 면에서 보든 보는 쪽이 앞이다
        const float32 distance = ( viewerEye - center ).dot( normal );
        if ( distance < kMinEyeDistance )
            return nullopt;

        PlanarReflectionView outView;
        outView._eye      = viewerEye - normal * ( 2.0f * distance );
        outView._rotation = quaternion::lookRotation( normal, up );
        // 카메라 오른쪽은 up × forward 다(`quaternion::lookRotation` 의 기저). 거울 중심이 시선에서 벗어난 만큼 렌즈를 옮긴다.
        const float3 right     = up.cross( normal ).normalize();
        const float3 toCenter  = center - outView._eye;
        outView._lensShift     = float2{ toCenter.dot( right ) / width, toCenter.dot( up ) / height };
        outView._fovY          = 2.0f * MathUtil::atan2( height, 2.0f * distance );
        outView._aspect        = width / height;
        outView._planeDistance = distance;
        return outView;
    }

    void PlanarReflectionComponent::onTick( TickContext& context )
    {
        CameraComponent*       pCamera             = getOwner().getComponent<CameraComponent>();
        const SceneComponent*  pMirror             = context.readOther<SceneComponent>( _mirrorObject );
        const CameraComponent* pViewer             = context.getManager().getCameraRegistry().selectCamera( CameraRole::Game );
        const bool             bHasMirrorAndViewer = pMirror != nullptr && pViewer != nullptr;
        if ( pCamera == nullptr || bHasMirrorAndViewer == false )
            return;

        const optional<PlanarReflectionView> view = computeView( pMirror->getWorldMatrix(), pViewer->getCameraPosition() );
        // 거울에 아주 가깝거나 멀면 시야각이 카메라 범위를 벗어난다 — 자리만 옮기면 그림이 틀어지므로 지난 자세를 둔다.
        const bool bInFieldOfViewRange = view.has_value() && CameraFieldOfView::isInRange( view->_fovY );
        if ( bInFieldOfViewRange == false )
            return;

        const CameraRenderOutput& output        = pCamera->getRenderOutput();
        const float32             textureAspect = static_cast<float32>( output._renderTextureWidth ) / static_cast<float32>( output._renderTextureHeight );
        if ( MathUtil::abs( textureAspect / view->_aspect - 1.0f ) > kMaxAspectMismatch )
        {
            SW_LOG_ERROR_ID( "PlanarReflection.AspectMismatch", "'%#': 렌더 텍스처의 가로세로 비 %# 가 거울의 비 %# 와 다르다 - 렌더 텍스처 크기를 거울 비율로 맞춘다",
                             getOwner().getName().c_str(), textureAspect, view->_aspect );
            return;
        }

        pCamera->setLocalPosition( view->_eye ); // 캡처 카메라 오브젝트는 루트다
        pCamera->setLocalRotation( view->_rotation.getEulerAngles() );
        pCamera->setFieldOfViewY( view->_fovY );
        pCamera->setLensShift( view->_lensShift );
        pCamera->setNearPlane( view->_planeDistance + kMinEyeDistance );
        pCamera->setFarPlane( view->_planeDistance + pViewer->getFarPlane() );
    }
} // namespace sw
