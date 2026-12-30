/**
 * @file ClothDataValidators.cpp
 * @brief `ClothComponent` 의 에디터 데이터 검증을 데이터 검증 목록(`DataValidator`)에 올립니다.
 * @details 결과만 적는다. 범위 밖 반복 수는 런타임이 자르므로(`ClothComponent::computeLODIterationCount`) 배포에서 이 검증이 빠져도 동작은 같다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Physics/Cloth/ClothComponent.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kClothValidatorField{};
        template <>
        constexpr PrivateField<&ClothComponent::_listLODIterationCount> kClothValidatorField<struct LODIterationCounts>{};

        void validateLODIterationCounts( const void* pInstance, ValidationContext& context )
        {
            for ( const uint32 count : kClothValidatorField<LODIterationCounts>.read( *static_cast<const ClothComponent*>( pInstance ) ) )
            {
                if ( ClothComponent::kMinIterationCount <= count && count <= ClothComponent::kMaxIterationCount )
                    continue;
                context.addError( "Cloth.LODIterationCountOutOfRange", "_listLODIterationCount has %# - solver iterations must be %# to %#", count, ClothComponent::kMinIterationCount,
                                  ClothComponent::kMaxIterationCount );
                return;
            }
        }
    } // namespace

    SW_STATIC_REGISTRATION( DataValidator, ClothLODIterationCount, "ClothComponent._listLODIterationCount",
                            &TypeCastUtil::findStaticType<ClothComponent>, "_listLODIterationCount", &validateLODIterationCounts );
} // namespace sw
