#include "pch.h"

#include "Engine/Rendering/Visual/CameraWindowView.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/CameraComponent.h"

namespace sw
{
    optional<CameraWindowView> CameraWindowView::make( const float3& eye, const float3& center, const float3& forward, const float3& up, float32 width, float32 height )
    {
        if ( width <= MathUtil::kEpsilon || height <= MathUtil::kEpsilon )
            return nullopt;
        const float3  toCenter = center - eye;
        const float32 distance = toCenter.dot( forward );
        if ( distance < kMinEyeDistance )
            return nullopt;

        optional<CameraWindowView> outView{ std::in_place };
        outView->_eye      = eye;
        outView->_rotation = quaternion::lookRotation( forward, up );
        // 카메라 오른쪽은 up × forward 다(`quaternion::lookRotation` 의 기저). 창 가운데가 시선에서 벗어난 만큼 렌즈를 옮긴다.
        const float3 right      = up.cross( forward ).normalized();
        outView->_lensShift     = float2{ toCenter.dot( right ) / width, toCenter.dot( up ) / height };
        outView->_fovY          = 2.0f * MathUtil::atan2( height, 2.0f * distance );
        outView->_aspect        = width / height;
        outView->_planeDistance = distance;
        return outView;
    }

    bool CameraWindowView::isMatchingTexture( const CameraRenderOutput& output ) const
    {
        const float32 textureAspect = static_cast<float32>( output._renderTextureWidth ) / static_cast<float32>( output._renderTextureHeight );
        return MathUtil::abs( textureAspect / _aspect - 1.0f ) <= kMaxAspectMismatch;
    }

    void CameraWindowView::apply( CameraComponent& camera, float32 viewDistance ) const
    {
        // 창에 아주 가깝거나 멀면 시야각이 카메라 범위를 벗어난다 — 자리만 옮기면 그림이 틀어진다
        if ( CameraFieldOfView::isInRange( _fovY ) == false )
            return;
        camera.setLocalPosition( _eye );
        camera.setLocalRotation( _rotation.getEulerAngles() );
        camera.setFieldOfViewY( _fovY );
        camera.setLensShift( _lensShift );
        camera.setNearPlane( _planeDistance + kMinEyeDistance );
        camera.setFarPlane( _planeDistance + viewDistance );
    }
} // namespace sw
