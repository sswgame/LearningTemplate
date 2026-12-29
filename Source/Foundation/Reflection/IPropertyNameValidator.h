/**
 * @file IPropertyNameValidator.h
 * @brief 이름 칸(`PROPERTY( NameSource = … )`)이 출처 표에 있는지 보는 창구 `IPropertyNameValidator` 입니다. `ReflectionValidation::validateObject` 가 이름 칸마다 부른다.
 * @details 구현(출처 목록 `PropertyNameSource` 와 그 검사)은 EngineDev 의 정적 등록 하나다. 배포는 EngineDev 를 짓지 않아 창구가 없고 이 검사를 하지 않는다.
 *          개발 구성에서 창구가 없으면 처음 부를 때 멈춘다(이름 칸 검사를 조용히 건너뛰지 않는다).
 *          등록 판정(`computeHasValidator`)은 창구가 걸렸는지 보지 않고 구성만 본다. 타입 등록이 EngineDev 가 올라오기 전에 돌 수 있어서다.
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreMinimal.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class ValidationContext;

    struct PropertyInfo;

    /**
     * @brief 검증 한 번(`ReflectionValidation::validateObject`) 동안 출처 이름마다 모은 이름 표입니다. 이름 칸마다 출처 표를 다시 모으지 않는다.
     * @details 표는 검증 사이에 다시 읽힐 수 있어(설정 핫 리로드) 검증 한 번을 넘겨 들지 않는다(`hasAnyValidatorCached` 의 표와 같은 수명).
     */
    using PropertyNameListCache = unordered_map<hashed_string, vector<hashed_string>>;

    /** @class IPropertyNameValidator @brief 이름 칸 검사 창구입니다(파일 머리말). */
    class SW_API IPropertyNameValidator
    {
    public:
        virtual ~IPropertyNameValidator() = default;

        /** @brief 이름 칸 @p prop 의 값(@p pInstance 안)이 출처의 표에 있는지 보고, 없으면 @p context 에 적습니다. 출처 표는 @p inoutCache 에서 찾고 없으면 모아 둡니다. */
        virtual void validateProperty( const PropertyInfo& prop, const void* pInstance, ValidationContext& context, PropertyNameListCache& inoutCache ) const = 0;

        /** @brief 걸린 창구입니다. 배포는 EngineDev 가 없어 nullptr 이고, 개발 구성에서 창구가 없으면 멈춘다(`RegistrationUtil::getDevRequired`). */
        [[nodiscard]] static const IPropertyNameValidator* find();

        /** @struct AutoRegister @brief EngineDev 가 정적 객체로 창구를 겁니다(이미지에 하나). */
        SW_DEFINE_STATIC_AUTO_REGISTER( AutoRegister, const IPropertyNameValidator*, &IPropertyNameValidator::subscribe );

    private:
        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription subscribe( const IPropertyNameValidator* pCheck );
    };
} // namespace sw
