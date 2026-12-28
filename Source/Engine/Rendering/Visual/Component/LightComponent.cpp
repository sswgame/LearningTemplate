/**
 * @file LightComponent.cpp
 * @brief 빛 공통 기반 구현입니다(색 · 세기 · 위치 · 방향 · 레지스트리 등록).
 */
#include "pch.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"

#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Rendering/Graphics/Lighting/IESProfile.h"
#include "Engine/Rendering/Graphics/Lighting/LensFlareAsset.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Visual/LightShadowSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    namespace
    {
        struct LightComponentInternal
        {
            static constexpr float32 kMinTemperature = 1000.0f;
            static constexpr float32 kMaxTemperature = 15000.0f;

            /** @brief @p channels 에 조명 채널 밖 비트가 있으면 오류를 남기고 true 입니다(세터의 거절과 로드의 떼어 내기가 같은 글을 남긴다). */
            static bool reportOutOfRangeChannels( const hashed_string& ownerName, uint32 channels )
            {
                if ( ( channels & ~shaderslot::kLightingChannelAllMask ) == 0u )
                    return false;
                SW_LOG_ERROR_ID( "LightComponent.LightingChannelOutOfRange", "light '%#': lighting channels 0x%# use bits beyond the %# channels (0..%#) the deferred G-buffer carries",
                                 ownerName.c_str(), Fmt( channels, Format().hex() ), GPULightExtension::kLightingChannelCount, GPULightExtension::kLightingChannelCount - 1u );
                return true;
            }
        };
    } // namespace

    static_assert( LightComponent::kLightingChannelDefaultMask == shaderslot::kLightingChannelDefaultMask, "light channel default differs from the shader contract" );

    LightComponent::LightComponent( GameObject& owner, uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity )
        : SceneComponent{ owner }
        , _color{ defaultColor }
        , _intensity{ defaultIntensity }
        , _intensityScale{ 1.0f }
        , _lightType{ lightType }
        , _bUseTemperature{ SW_FALSE }
        , _reservedLight{ 0 }
    {
    }

    void LightComponent::setColor( const SRGBColor& color )
    {
        _color = color;
        onPropertyChanged( SW_PROPERTY_NAME( LightComponent, _color ) );
    }

    float3 LightComponent::getLinearColor() const
    {
        const float3 color = _color.toLinearRGB();
        return _bUseTemperature == SW_TRUE ? float3::multiply( color, Color::fromTemperature( _temperature ) ) : color;
    }

    void LightComponent::setTemperature( float32 kelvin )
    {
        _temperature = MathUtil::clamp( kelvin, LightComponentInternal::kMinTemperature, LightComponentInternal::kMaxTemperature );
        onPropertyChanged( SW_PROPERTY_NAME( LightComponent, _temperature ) );
    }

    void LightComponent::setUseTemperature( bool bUseTemperature )
    {
        _bUseTemperature = bUseTemperature ? SW_TRUE : SW_FALSE;
        onPropertyChanged( SW_PROPERTY_NAME( LightComponent, _bUseTemperature ) );
    }

    void LightComponent::setIESProfilePath( string_view path )
    {
        _iesProfile = path;
        onPropertyChanged( SW_PROPERTY_NAME( LightComponent, _iesProfile ) );
    }

    void LightComponent::setIntensity( float32 intensity )
    {
        const float32 clamped = MathUtil::max( intensity, 0.0f );
        if ( clamped == _intensity ) // 틱마다 같은 값을 다시 쓰는 호출자(낮 · 깜빡임)가 변경 알림 · 이름 생성을 매번 치르지 않게 한다
            return;
        _intensity = clamped;
        onPropertyChanged( SW_PROPERTY_NAME( LightComponent, _intensity ) );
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

    float3 LightComponent::getLightDirection() const
    {
        return computeLightDirection( float3::Forward );
    }

    void LightComponent::writeGPULight( GPULight& outLight ) const
    {
        outLight                 = GPULight{};
        const float3 color       = getLinearColor();
        outLight._colorIntensity = float4{ color._x, color._y, color._z, getIntensity() };
        outLight._directionType  = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( _lightType ) };
        writeGPULightTypeProperties( outLight );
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
            outExtension._forwardAxis = getLightDirection();
            outExtension._cookieAxis  = computeLightRightAxis();
        }
        outExtension._bCookie = bCookie ? SW_TRUE : SW_FALSE;
    }

    bool LightComponent::setLightingChannels( uint32 channels )
    {
        if ( LightComponentInternal::reportOutOfRangeChannels( getOwnerName(), channels ) )
            return false;
        _lightingChannels = channels;
        onPropertyChanged( SW_PROPERTY_NAME( LightComponent, _lightingChannels ) );
        return true;
    }

    void LightComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        dropOutOfRangeLightingChannels();
    }

    void LightComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        if ( propertyName == SW_PROPERTY_NAME( LightComponent, _lightingChannels ) )
            dropOutOfRangeLightingChannels();
    }

    void LightComponent::dropOutOfRangeLightingChannels()
    {
        if ( LightComponentInternal::reportOutOfRangeChannels( getOwnerName(), _lightingChannels ) == false )
            return;
        _lightingChannels &= shaderslot::kLightingChannelAllMask; // 오류는 남겼다. 그림자 거르기 · 조명이 같은 값을 읽게 밖 비트를 뗀다
    }

    void LightComponent::setLocalLightDirection( const float3& localDirection )
    {
        setLocalRotation( OrientationUtil::computeEulerFromForwardUp( localDirection, float3::Up ) );
    }

    float3 LightComponent::computeLightDirection( const float3& defaultLocalDirection ) const
    {
        // 기본 방향을 월드 행렬의 3x3 으로 돌린다(행 벡터 규약). 회전이 없으면 그대로, 부모가 돌면 따라 돈다.
        // 반환 변수는 하나다. 경로마다 다른 객체를 돌려주면 복사 생략(NRVO)이 걸리지 않는다(-Wnrvo).
        const float3 localDirection = float3{ defaultLocalDirection }.normalized();
        float3       worldDirection = float3::transformVector( localDirection, getWorldMatrix() );
        if ( worldDirection.getLengthSquared() <= MathUtil::kEpsilon )
            worldDirection = localDirection;
        else
            worldDirection = worldDirection.normalized();
        return worldDirection;
    }

    float3 LightComponent::computeLightRightAxis() const
    {
        const float3 forward = getLightDirection();
        const float3 right   = computeLightDirection( float3::UnitX );
        return ( right - forward * right.dot( forward ) ).normalizedOr( forward.cross( float3::Up ).normalizedOr( float3::UnitX, MathUtil::kEpsilon ), MathUtil::kEpsilon );
    }
} // namespace sw
