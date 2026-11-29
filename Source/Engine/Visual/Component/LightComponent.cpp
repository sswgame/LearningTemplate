/**
 * @file LightComponent.cpp
 * @brief 빛 공통 기반 구현입니다(색 · 세기 · 위치 · 방향 · 레지스트리 등록).
 */
#include "pch.h"

#include "Engine/Visual/Component/LightComponent.h"

#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Graphics/Lighting/IESProfile.h"
#include "Engine/Graphics/Lighting/LensFlareAsset.h"
#include "Engine/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Visual/LightShadowSettings.h"

namespace sw
{
    namespace
    {
        struct LightComponentInternal
        {
            /// @brief 색온도 기본값과 범위(K)입니다. 언리얼 Temperature 와 같다(6500 K 는 거의 흰색).
            static constexpr float32 kDefaultTemperature = 6500.0f;
            static constexpr float32 kMinTemperature     = 1000.0f;
            static constexpr float32 kMaxTemperature     = 15000.0f;
        };
    } // namespace

    LightComponent::LightComponent( uint32 lightType, const float3& defaultColor, float32 defaultIntensity )
        : _color{ defaultColor }
        , _intensity{ defaultIntensity }
        , _lensFlarePath{}
        , _lightingChannels{ shaderslot::kInstanceLayerDefaultMask }
        , _iesProfile{}
        , _temperature{ LightComponentInternal::kDefaultTemperature }
        , _intensityScale{ 1.0f }
        , _lightType{ lightType }
        , _bUseTemperature{ SW_FALSE }
        , _reservedLight{ 0 }
    {
    }

    void LightComponent::setColor( const float3& color )
    {
        _color = color;
        onPropertyChanged( hashed_string( "_color" ) );
    }

    float3 LightComponent::getLinearColor() const
    {
        const float3 color = Color::decodeSRGB( _color );
        return _bUseTemperature == SW_TRUE ? float3::multiply( color, Color::fromTemperature( _temperature ) ) : color;
    }

    void LightComponent::setTemperature( float32 kelvin )
    {
        _temperature = MathUtil::clamp( kelvin, LightComponentInternal::kMinTemperature, LightComponentInternal::kMaxTemperature );
        onPropertyChanged( hashed_string( "_temperature" ) );
    }

    void LightComponent::setUseTemperature( bool bUseTemperature )
    {
        _bUseTemperature = bUseTemperature ? SW_TRUE : SW_FALSE;
        onPropertyChanged( hashed_string( "_bUseTemperature" ) );
    }

    void LightComponent::setIESProfilePath( string_view path )
    {
        _iesProfile = path;
        onPropertyChanged( hashed_string( "_iesProfile" ) );
    }

    void LightComponent::setIntensity( float32 intensity )
    {
        _intensity = MathUtil::max( intensity, 0.0f );
        onPropertyChanged( hashed_string( "_intensity" ) );
    }

    void LightComponent::setIntensityScale( float32 scale )
    {
        _intensityScale = MathUtil::max( scale, 0.0f ); // 수집이 프레임마다 세기를 읽는다 — 저장 값이 아니라 알리지 않는다
    }

    float3 LightComponent::getLightPosition() const
    {
        const float4x4 world = getWorldMatrix();
        return float3{ world._41, world._42, world._43 };
    }

    void LightComponent::writeGPULight( GPULight& outLight ) const
    {
        outLight                 = GPULight{};
        const float3 color       = getLinearColor();
        outLight._colorIntensity = float4{ color._x, color._y, color._z, getIntensity() };
        outLight._directionType  = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( _lightType ) };
        writeGPULightKindProperties( outLight );
        if ( const LightShadowSettings* pShadowSettings = findShadowSettings() )
            pShadowSettings->writeGPULightProperties( outLight );
    }

    void LightComponent::writeGPULightExtension( GPULightExtension& outExtension ) const
    {
        outExtension                   = GPULightExtension{};
        outExtension._lightingChannels = _lightingChannels;
        const bool bCookie             = getCookieTexturePath().empty() == false;
        if ( bCookie || _iesProfile.empty() == false )
        {
            // 쿠키 +U · IES 수평각 0° 는 로컬 +X 를 돌린 것이다(빛은 로컬 +Z 를 비춘다). 부모 배율이 고르지 않아도 빛 축과 직각이 되게 맞춘다.
            const float3 forward      = computeLightDirection( float3::Forward );
            const float3 right        = computeLightDirection( float3::UnitX );
            outExtension._forwardAxis = forward;
            outExtension._cookieAxis  = ( right - forward * right.dot( forward ) ).normalizeOr( forward.cross( float3::Up ).normalizeOr( float3::UnitX, MathUtil::kEpsilon ), MathUtil::kEpsilon );
        }
        outExtension._bCookie = bCookie ? SW_TRUE : SW_FALSE;
    }

    bool LightComponent::setLightingChannels( uint32 channels )
    {
        if ( ( channels & ~GPULightExtension::kLightingChannelAllMask ) != 0u )
        {
            SW_LOG_ERROR_ID( "LightComponent.LightingChannelOutOfRange", "light '%#': lighting channels 0x%# use bits beyond the %# channels (render layers 0..%#) the deferred G-buffer carries",
                             getOwner() != nullptr ? getOwner()->getName().c_str() : "", Fmt( channels, Format().hex() ), GPULightExtension::kLightingChannelCount,
                             GPULightExtension::kLightingChannelCount - 1u );
            return false;
        }
        _lightingChannels = channels;
        onPropertyChanged( hashed_string( "_lightingChannels" ) );
        return true;
    }

    void LightComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        dropOutOfRangeLightingChannels();
    }

    void LightComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == hashed_string( "_lightingChannels" ) )
            dropOutOfRangeLightingChannels();
    }

    void LightComponent::dropOutOfRangeLightingChannels()
    {
        if ( ( _lightingChannels & ~GPULightExtension::kLightingChannelAllMask ) == 0u )
            return;
        SW_LOG_ERROR_ID( "LightComponent.LightingChannelOutOfRange", "light '%#': lighting channels 0x%# use bits beyond the %# channels (render layers 0..%#) the deferred G-buffer carries",
                         getOwner() != nullptr ? getOwner()->getName().c_str() : "", Fmt( _lightingChannels, Format().hex() ), GPULightExtension::kLightingChannelCount,
                         GPULightExtension::kLightingChannelCount - 1u );
        _lightingChannels &= GPULightExtension::kLightingChannelAllMask; // 오류는 남겼다. 그림자 거르기 · 조명이 같은 값을 읽게 밖 비트를 뗀다
    }

    void LightComponent::setLocalLightDirection( const float3& localDirection )
    {
        setLocalRotation( OrientationUtil::computeEulerFromForwardUp( localDirection, float3::Up ) );
    }

    float3 LightComponent::computeLightDirection( const float3& defaultLocalDirection ) const
    {
        // 기본 방향을 월드 행렬의 3x3 으로 돌린다(행 벡터 규약). 회전이 없으면 그대로, 부모가 돌면 따라 돈다.
        // 반환 변수는 하나다. 경로마다 다른 객체를 돌려주면 복사 생략(NRVO)이 걸리지 않는다(-Wnrvo).
        const float3 localDirection = float3{ defaultLocalDirection }.normalize();
        float3       worldDirection = float3::transformVector( localDirection, getWorldMatrix() );
        if ( worldDirection.getLengthSquared() <= MathUtil::kEpsilon )
            worldDirection = localDirection;
        else
            worldDirection = worldDirection.normalize();
        return worldDirection;
    }
} // namespace sw
