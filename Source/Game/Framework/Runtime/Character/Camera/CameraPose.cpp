#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"

#include "Core/Math/MatrixMath.h"

#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"

namespace sw
{
    float32 CameraPose::computeAspectRatio( const CameraComponent& camera )
    {
        const CameraRenderOutput& output = camera.getRenderOutput();
        if ( output._target == CameraOutputTarget::RenderTexture )
        {
            if ( output._renderTextureHeight == 0 )
                return CameraTarget::kDefaultAspectRatio;
            return static_cast<float32>( output._renderTextureWidth ) / static_cast<float32>( output._renderTextureHeight );
        }
        const GameObject*        pOwner   = camera.getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const CameraRegistry*    pCameras = pManager != nullptr ? &pManager->getCameraRegistry() : nullptr;
        if ( pCameras == nullptr || pCameras->getViewportHeight() == 0 )
            return CameraTarget::kDefaultAspectRatio;
        // 화면 사각형(분할 화면, PiP)은 뷰포트의 일부다 — 가로 비율과 세로 비율을 곱해 센다.
        const float32 width  = static_cast<float32>( pCameras->getViewportWidth() ) * output._screenRect._z;
        const float32 height = static_cast<float32>( pCameras->getViewportHeight() ) * output._screenRect._w;
        return height > 0.0f ? width / height : CameraTarget::kDefaultAspectRatio;
    }

    void CameraPose::applyLensToCamera( CameraComponent& camera, const CameraPose& pose )
    {
        camera.setOrthographic( pose._bOrthographic == SW_TRUE );
        // 포즈는 블렌드 · 킥 · 렌즈 초점 길이로 합성한 값이라 카메라가 받는 범위를 넘을 수 있다. 카메라는 범위 밖을 오류로 거절하므로 합성 끝인 여기서 자른다
        // (언리얼 PlayerCameraManager 가 FOV 를 자르는 자리).
        camera.setFieldOfViewY( MathUtil::clamp( pose._fieldOfViewY, CameraFieldOfView::kMinRadians, CameraFieldOfView::kMaxRadians ) );
        camera.setOrthoHeight( pose._orthoHeight );
        camera.setNearPlane( pose._nearPlane );
        camera.setFarPlane( pose._farPlane );
        camera.setPostProcess( pose._postProcess );
        camera.setDepthOfField( pose._depthOfField );
        camera.setLensShift( pose._lensShift );
        camera.setOcclusionHole( pose._occlusionHole );
    }

    void CameraPose::applyToCameraLocal( CameraComponent& camera, const CameraPose& pose )
    {
        applyLensToCamera( camera, pose );
        camera.setLocalPosition( pose._position );
        camera.setLocalRotation( pose._rotation.getEulerAngles() );
    }

    void CameraPose::applyToCamera( CameraComponent& camera, const CameraPose& pose )
    {
        applyLensToCamera( camera, pose );
        float3     worldScale{};
        quaternion worldRotation{};
        float3     worldTranslation{};
        if ( camera.decomposeWorldMatrix( worldTranslation, worldRotation, worldScale ) == false )
            worldScale = float3{ 1.0f, 1.0f, 1.0f };
        camera.setWorldTransform( float4x4::makeTrs( pose._position, pose._rotation, worldScale ) );
    }

    CameraPose CameraPose::makePoseFromCamera( const CameraComponent& camera )
    {
        CameraPose pose;
        float3     worldScale{};
        quaternion worldRotation{};
        float3     worldTranslation{};
        if ( camera.decomposeWorldMatrix( worldTranslation, worldRotation, worldScale ) )
        {
            pose._position = worldTranslation;
            pose._rotation = worldRotation;
        }
        else
        {
            pose._position = camera.getWorldPosition();
        }
        pose._fieldOfViewY  = camera.getFieldOfViewY();
        pose._orthoHeight   = camera.getOrthoHeight();
        pose._nearPlane     = camera.getNearPlane();
        pose._farPlane      = camera.getFarPlane();
        pose._bOrthographic = camera.isOrthographic() ? SW_TRUE : SW_FALSE;
        pose._postProcess   = camera.getPostProcess();
        pose._depthOfField  = camera.getDepthOfField();
        pose._lensShift     = camera.getLensShift();
        pose._occlusionHole = camera.getOcclusionHole();
        return pose;
    }
} // namespace sw
