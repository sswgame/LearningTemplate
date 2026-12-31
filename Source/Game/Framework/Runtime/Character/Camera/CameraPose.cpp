#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"

#include "Game/Framework/Runtime/Character/Camera/CameraModeState.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPresetCatalog.h"
#include "Game/Framework/Runtime/Character/Camera/CameraShakeOffset.h"

namespace sw
{
    namespace
    {
        /** @brief 렌즈(원근 · 직교, 시야각, 높이, 가까운 · 먼 면, 피사계 심도), 후처리 값, 가림 구멍만 씁니다(자리 · 회전은 두지 않는다). */
        void applyLensToCamera( CameraComponent& camera, const CameraPose& pose )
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

        /** @brief @p from 을 @p to 로 돌리는 가장 짧은 월드 회전 벡터(축 × 각)입니다. */
        float3 computeRotationVector( const quaternion& from, const quaternion& to )
        {
            const quaternion turn     = to * from.inverse();
            const float32    sign     = turn._w < 0.0f ? -1.0f : 1.0f; // q 와 -q 는 같은 회전이다 — 반 바퀴 안쪽을 고른다
            const float3     axis     = float3{ turn._x, turn._y, turn._z } * sign;
            const float32    halfSine = axis.getLength();
            // 작은 각에서 각 ÷ 사인은 2 로 모인다(사원수는 반각을 든다).
            const float32 scale = halfSine > MathUtil::kEpsilon ? 2.0f * MathUtil::atan2( halfSine, turn._w * sign ) / halfSine : 2.0f;
            return axis * scale;
        }
    } // namespace

    CameraPose CameraPose::blend( const CameraPose& from, const CameraPose& to, float32 weight )
    {
        CameraPose pose;
        pose._position      = float3::lerp( from._position, to._position, weight );
        pose._rotation      = quaternion::slerp( from._rotation, to._rotation, weight );
        pose._fieldOfViewY  = MathUtil::lerp( from._fieldOfViewY, to._fieldOfViewY, weight );
        pose._orthoHeight   = MathUtil::lerp( from._orthoHeight, to._orthoHeight, weight );
        pose._nearPlane     = MathUtil::lerp( from._nearPlane, to._nearPlane, weight );
        pose._farPlane      = MathUtil::lerp( from._farPlane, to._farPlane, weight );
        pose._depthOfField  = DepthOfFieldSettings::blend( from._depthOfField, to._depthOfField, weight );
        pose._lensShift     = float2::lerp( from._lensShift, to._lensShift, weight );
        pose._postProcess   = PostProcessSettings::blend( from._postProcess, to._postProcess, weight );
        pose._bOrthographic = weight < 0.5f ? from._bOrthographic : to._bOrthographic;
        // 구멍이 한쪽에만 있으면 그 자리에서 반지름만 키우거나 줄인다. 없는 쪽의 중심(0, 0)에서 원을 끌고 오지 않게 한다.
        float4 fromHole = from._occlusionHole;
        float4 toHole   = to._occlusionHole;
        if ( fromHole._z <= 0.0f )
            fromHole = float4{ toHole._x, toHole._y, 0.0f, toHole._w };
        if ( toHole._z <= 0.0f )
            toHole = float4{ fromHole._x, fromHole._y, 0.0f, fromHole._w };
        pose._occlusionHole = float4::lerp( fromHole, toHole, weight );
        return pose;
    }

    CameraPose CameraPose::damp( const CameraPose& current, const CameraPose& target, const CameraDampingDef& damping, float32 deltaTime, CameraModeState& inoutState )
    {
        // 어긋남은 지금 목표에서 재고 목표가 간 만큼을 더해 지난 목표에서 본 값으로 만든다. 축이 섞인 회전에서도 시간이 흐르지 않으면 제자리다.
        const float3 targetMove = target._position - inoutState._springTargetPosition;
        float3       offset     = current._position - target._position + targetMove;
        damping._position.step( offset, inoutState._springVelocity, targetMove, deltaTime );
        const float3 targetTurn = computeRotationVector( inoutState._springTargetRotation, target._rotation );
        float3       turn       = computeRotationVector( target._rotation, current._rotation ) + targetTurn;
        damping._orientation.step( turn, inoutState._springAngularVelocity, targetTurn, deltaTime );
        inoutState._springTargetPosition = target._position;
        inoutState._springTargetRotation = target._rotation;

        CameraPose pose = target;
        pose._position  = target._position + offset;
        pose._rotation  = ( quaternion::makeFromAxisAngle( turn, turn.getLength() ) * target._rotation ).normalized();
        return pose;
    }

    CameraPose CameraPose::applyShake( const CameraPose& pose, const CameraShakeOffset& offset )
    {
        CameraPose   shaken  = pose;
        const float3 right   = pose._rotation.getRightVector();
        const float3 up      = pose._rotation.getUpVector();
        const float3 forward = pose._rotation.getForwardVector();
        shaken._position     = pose._position + right * offset._position._x + up * offset._position._y + forward * offset._position._z;
        // 회전은 카메라 로컬에서 먼저 돈다 — 해밀턴 곱 `포즈 × 로컬` 은 로컬을 먼저 적용한다(`makeFromYawPitchRoll` = 요 × 피치 와 같은 규약).
        const quaternion local = quaternion::makeFromYawPitchRoll( offset._rotation._y, offset._rotation._x, offset._rotation._z );
        shaken._rotation       = pose._rotation * local;
        return shaken;
    }

    Ray CameraPose::computeScreenRay( const CameraPose& pose, float32 aspectRatio, const float2& mouseNormalized )
    {
        const float3  right   = pose._rotation.getRightVector();
        const float3  up      = pose._rotation.getUpVector();
        const float3  forward = pose._rotation.getForwardVector();
        const float32 aspect  = MathUtil::max( CameraTarget::kMinAspectRatio, aspectRatio );
        const float32 screenX = mouseNormalized._x * 2.0f - 1.0f;
        const float32 screenY = 1.0f - mouseNormalized._y * 2.0f;
        Ray           ray;
        if ( pose._bOrthographic == SW_TRUE )
        {
            // 직교 — 광선은 모두 앞 방향과 나란하고, 시작점이 화면 평면 위에서 옮겨진다.
            const float32 halfHeight = pose._orthoHeight * 0.5f;
            ray._origin              = pose._position + right * ( screenX * halfHeight * aspect ) + up * ( screenY * halfHeight );
            ray._direction           = forward;
            return ray;
        }
        const float32 tanHalfY  = MathUtil::tan( pose._fieldOfViewY * 0.5f );
        float3        direction = forward + right * ( screenX * tanHalfY * aspect ) + up * ( screenY * tanHalfY );
        direction               = direction.normalized();
        ray._origin             = pose._position;
        ray._direction          = direction;
        return ray;
    }

    bool CameraPose::tryComputeScreenPoint( const CameraPose& pose, float32 aspectRatio, const float3& point, float2& outNormalized )
    {
        const float3  right   = pose._rotation.getRightVector();
        const float3  up      = pose._rotation.getUpVector();
        const float3  forward = pose._rotation.getForwardVector();
        const float32 aspect  = MathUtil::max( CameraTarget::kMinAspectRatio, aspectRatio );
        const float3  offset  = point - pose._position;
        const float32 depth   = offset.dot( forward );
        float32       screenX = 0.0f;
        float32       screenY = 0.0f;
        if ( pose._bOrthographic == SW_TRUE )
        {
            const float32 halfHeight = MathUtil::max( MathUtil::kEpsilon, pose._orthoHeight * 0.5f );
            screenX                  = offset.dot( right ) / ( halfHeight * aspect );
            screenY                  = offset.dot( up ) / halfHeight;
        }
        else
        {
            if ( depth <= MathUtil::kEpsilon )
                return false;
            const float32 tanHalfY = MathUtil::max( MathUtil::kEpsilon, MathUtil::tan( pose._fieldOfViewY * 0.5f ) );
            screenX                = offset.dot( right ) / ( depth * tanHalfY * aspect );
            screenY                = offset.dot( up ) / ( depth * tanHalfY );
        }
        outNormalized = float2{ ( screenX + 1.0f ) * 0.5f, ( 1.0f - screenY ) * 0.5f };
        return true;
    }

    float32 CameraPose::computeAspectRatio( const CameraComponent& camera )
    {
        const CameraRenderOutput& output = camera.getRenderOutput();
        if ( output._target == CameraOutputTarget::RenderTexture )
        {
            if ( output._renderTextureHeight == 0 )
                return CameraTarget::kDefaultAspectRatio;
            return static_cast<float32>( output._renderTextureWidth ) / static_cast<float32>( output._renderTextureHeight );
        }
        const GameObjectManager* pManager = camera.findManager();
        const CameraRegistry*    pCameras = pManager != nullptr ? &pManager->getCameraRegistry() : nullptr;
        if ( pCameras == nullptr || pCameras->getViewportHeight() == 0 )
            return CameraTarget::kDefaultAspectRatio;
        // 화면 사각형(분할 화면, PiP)은 뷰포트의 일부다 — 가로 비율과 세로 비율을 곱해 센다.
        const float32 width  = static_cast<float32>( pCameras->getViewportWidth() ) * output._screenRect._z;
        const float32 height = static_cast<float32>( pCameras->getViewportHeight() ) * output._screenRect._w;
        return height > 0.0f ? width / height : CameraTarget::kDefaultAspectRatio;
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
