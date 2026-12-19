/**
 * @file LightDataValidators.cpp
 * @brief `LightProbeVolumeComponent`, `PointLightComponent`, `ReflectionProbeComponent` 의 에디터 데이터 검증을 데이터 검증 목록(`DataValidator`)에 올립니다.
 * @details 결과만 적고 값은 고치지 않는다(반경 0 의 고침은 에디터가 사람 확인 뒤 적용한다). 배포는 EngineDev 를 짓지 않아 이 검증이 없어도 런타임 동작은 같다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/fixed_string.h"

#include "Engine/Visual/Component/LightProbeVolumeComponent.h"
#include "Engine/Visual/Component/PointLightComponent.h"
#include "Engine/Visual/Component/ReflectionProbeComponent.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct LightDataValidatorsInternal
        {
            static void validateLightProbeVolume( const void* pInstance, ValidationContext& context )
            {
                const LightProbeVolumeComponent& volume    = *static_cast<const LightProbeVolumeComponent*>( pInstance );
                const VolumeShape&               shape     = volume.getVolume();
                const float3&                    half      = shape._halfExtents;
                const bool                       bNoExtent = half._x <= 0.0f && half._y <= 0.0f && half._z <= 0.0f;
                if ( shape._kind != VolumeShapeKind::Box )
                    context.addError( "모양이 상자(Box)가 아니다 - 프로브 격자는 축 정렬 상자에만 놓여 이 볼륨은 프로브를 내지 않는다" );
                else if ( bNoExtent )
                    context.addError( "Extent is 0 on every axis - the volume holds a single probe" );
                if ( volume.getProbeDataPath().empty() && volume.isRealtime() == false )
                    context.addWarning( "Light probe volume is not baked - it gives no indirect light" );
            }

            static void validatePointLightRadius( const void* pInstance, ValidationContext& context )
            {
                // 세터는 0 을 막지만 데이터(씬 · 프리팹)의 0 은 그대로 들어온다. 셰이더가 반경으로 나누는 자리다.
                if ( static_cast<const PointLightComponent*>( pInstance )->getRadius() > 0.0f )
                    return;
                fixed_string<constant::buffer::kMax64> valueText;
                valueText.assignFormat( "%#", PointLightComponent::kDefaultRadius );
                fixed_string<constant::buffer::kMax64> description;
                description.assignFormat( "Set Radius to the default %# m", PointLightComponent::kDefaultRadius );
                context.addErrorWithFix( "Radius is 0 - the light reaches nothing and the shader divides by it", ValidationPropertyEdit{ hashed_string{}, valueText.c_str(), description.c_str() } );
            }

            static void validateReflectionProbe( const void* pInstance, ValidationContext& context )
            {
                const ReflectionProbeComponent& probe     = *static_cast<const ReflectionProbeComponent*>( pInstance );
                const VolumeShape&              shape     = probe.getVolume();
                const float3&                   half      = shape._halfExtents;
                const bool                      bNoExtent = half._x <= 0.0f || half._y <= 0.0f || half._z <= 0.0f;
                if ( shape._kind != VolumeShapeKind::Box )
                    context.addError( "모양이 상자(Box)가 아니다 - 시차 보정은 축 정렬 상자 식이라 이 프로브는 반사를 내지 않는다" );
                else if ( bNoExtent )
                    context.addError( "Extent is 0 on some axis - no surface is inside the probe box" );
                if ( probe.getProbeDataPath().empty() )
                    context.addWarning( "Reflection probe is not baked - it gives no reflection" );
            }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( dataValidator, ::sw::DataValidator, ::sw::DataValidatorRegistrar, LightProbeVolumeProbeData, "LightProbeVolumeComponent._probeDataPath",
                        &::sw::findStaticType<::sw::LightProbeVolumeComponent>, "_probeDataPath", &::sw::LightDataValidatorsInternal::validateLightProbeVolume );
SW_STATIC_REGISTRATION( dataValidator, ::sw::DataValidator, ::sw::DataValidatorRegistrar, PointLightRadius, "PointLightComponent._radius", &::sw::findStaticType<::sw::PointLightComponent>,
                        "_radius", &::sw::LightDataValidatorsInternal::validatePointLightRadius );
SW_STATIC_REGISTRATION( dataValidator, ::sw::DataValidator, ::sw::DataValidatorRegistrar, ReflectionProbeProbeData, "ReflectionProbeComponent._probeDataPath",
                        &::sw::findStaticType<::sw::ReflectionProbeComponent>, "_probeDataPath", &::sw::LightDataValidatorsInternal::validateReflectionProbe );
