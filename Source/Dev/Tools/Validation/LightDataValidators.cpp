/**
 * @file LightDataValidators.cpp
 * @brief `LightProbeVolumeComponent`, `PointLightComponent`, `ReflectionProbeComponent` 의 에디터 데이터 검증을 데이터 검증 목록(`DataValidator`)에 올립니다.
 * @details 결과만 적고 값은 고치지 않는다(반경 0 의 고침은 에디터가 사람 확인 뒤 적용한다). 배포는 DevTools 를 짓지 않아 이 검증이 없어도 런타임 동작은 같다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Rendering/Visual/Component/LightProbeVolumeComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일이 읽는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kLightDataField{};
        template <>
        constexpr PrivateField<&LightProbeVolumeComponent::_volume> kLightDataField<struct LightProbeVolumeBox>{};
        template <>
        constexpr PrivateField<&LightProbeVolumeComponent::_probeDataPath> kLightDataField<struct LightProbeVolumeDataPath>{};
        template <>
        constexpr PrivateField<&ReflectionProbeComponent::_probeDataPath> kLightDataField<struct ReflectionProbeDataPath>{};

        struct LightDataValidatorsInternal
        {
            static void validateLightProbeVolume( const void* pInstance, ValidationContext& context )
            {
                const LightProbeVolumeComponent& volume    = *static_cast<const LightProbeVolumeComponent*>( pInstance );
                const float3&                    half      = kLightDataField<LightProbeVolumeBox>.read( volume )._halfExtents;
                const bool                       bNoExtent = half._x <= 0.0f && half._y <= 0.0f && half._z <= 0.0f;
                if ( bNoExtent )
                    context.addError( "Extent is 0 on every axis - the volume holds a single probe" );
                if ( kLightDataField<LightProbeVolumeDataPath>.read( volume ).empty() && volume.isRealtime() == false )
                    context.addWarning( "Light probe volume is not baked - it gives no indirect light" );
            }

            static void validatePointLightRadius( const void* pInstance, ValidationContext& context )
            {
                // 세터는 0 을 막지만 데이터(씬 · 프리팹)의 0 은 그대로 들어온다. 셰이더가 반경으로 나누는 자리다.
                if ( static_cast<const PointLightComponent*>( pInstance )->getRadius() > 0.0f )
                    return;
                fixed_string<constant::buffer::kMax64> valueText;
                formatstring( valueText, "%#", PointLightComponent::kDefaultRadius );
                fixed_string<constant::buffer::kMax64> description;
                formatstring( description, "Set Radius to the default %# m", PointLightComponent::kDefaultRadius );
                context.addErrorWithFix( "Radius is 0 - the light reaches nothing and the shader divides by it", ValidationPropertyEdit{ hashed_string{}, valueText.c_str(), description.c_str() } );
            }

            static void validateReflectionProbe( const void* pInstance, ValidationContext& context )
            {
                const ReflectionProbeComponent& probe     = *static_cast<const ReflectionProbeComponent*>( pInstance );
                const float3&                   half      = probe.getVolume()._halfExtents;
                const bool                      bNoExtent = half._x <= 0.0f || half._y <= 0.0f || half._z <= 0.0f;
                if ( bNoExtent )
                    context.addError( "Extent is 0 on some axis - no surface is inside the probe box" );
                if ( kLightDataField<ReflectionProbeDataPath>.read( probe ).empty() && probe.isRealtime() == false )
                    context.addWarning( "Reflection probe is not baked - it gives no reflection" );
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( DataValidator, LightProbeVolumeProbeData, "LightProbeVolumeComponent._probeDataPath",
                            &TypeCastUtil::findStaticType<LightProbeVolumeComponent>, "_probeDataPath", &LightDataValidatorsInternal::validateLightProbeVolume );
    SW_STATIC_REGISTRATION( DataValidator, PointLightRadius, "PointLightComponent._radius", &TypeCastUtil::findStaticType<PointLightComponent>,
                            "_radius", &LightDataValidatorsInternal::validatePointLightRadius );
    SW_STATIC_REGISTRATION( DataValidator, ReflectionProbeProbeData, "ReflectionProbeComponent._probeDataPath",
                            &TypeCastUtil::findStaticType<ReflectionProbeComponent>, "_probeDataPath", &LightDataValidatorsInternal::validateReflectionProbe );
} // namespace sw
