/**
 * @file TerrainDataValidators.cpp
 * @brief `TerrainComponent` 의 에디터 데이터 검증을 데이터 검증 목록(`DataValidator`)에 올립니다.
 * @details 지형은 월드 자리만 쓰므로 회전 · 배율이 걸려 있으면 경고한다. 높이 · 충돌 · 레이어 질의 · 표면 질의가 모두 축 정렬을 가정하고, 조용히 무시하면 보이는 자리와 충돌이
 *          어긋난 것처럼 보인다(언리얼 랜드스케이프는 회전을 받지만 이 지형은 받지 않는다). 결과만 적고 값은 고치지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Environment/Terrain/TerrainComponent.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct TerrainDataValidatorsInternal
        {
            static void validatePlacement( const void* pInstance, ValidationContext& context )
            {
                const float4x4 world        = static_cast<const TerrainComponent*>( pInstance )->getWorldMatrix();
                const float3   axisX        = float3::transformVector( float3{ 1.0f, 0.0f, 0.0f }, world );
                const float3   axisY        = float3::transformVector( float3{ 0.0f, 1.0f, 0.0f }, world );
                const float3   axisZ        = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world );
                const bool     bAxisAligned = ( axisX - float3{ 1.0f, 0.0f, 0.0f } ).getLength() <= MathUtil::kCoarseEpsilon && ( axisY - float3{ 0.0f, 1.0f, 0.0f } ).getLength() <= MathUtil::kCoarseEpsilon &&
                                              ( axisZ - float3{ 0.0f, 0.0f, 1.0f } ).getLength() <= MathUtil::kCoarseEpsilon;
                if ( bAxisAligned == false )
                    context.addWarning( "The terrain uses only its world position - rotation and scale on it or its parents are not applied (drawing, collision, layer and surface queries stay axis aligned)" );
            }
        };
    } // namespace
} // namespace sw

SW_STATIC_REGISTRATION( dataValidator, ::sw::DataValidator, ::sw::DataValidatorAutoRegister, TerrainPlacement, "TerrainComponent._size", &::sw::TypeCastUtil::findStaticType<::sw::TerrainComponent>, "_size",
                        &::sw::TerrainDataValidatorsInternal::validatePlacement );
