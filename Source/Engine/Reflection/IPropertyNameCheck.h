/**
 * @file IPropertyNameCheck.h
 * @brief 이름 칸(`PROPERTY( NameSource = … )`)이 출처 표에 있는지 보는 창구 `IPropertyNameCheck` 입니다. `ReflectionValidation::validateObject` 가 이름 칸마다 부른다.
 * @details 구현(출처 목록 `PropertyNameSource` 와 그 검사)은 EngineDev 의 정적 등록 하나다. 배포는 EngineDev 를 짓지 않아 창구가 없고 이 검사를 하지 않는다.
 *          개발 구성에서 창구가 없으면 처음 부를 때 멈춘다(이름 칸 검사를 조용히 건너뛰지 않는다).
 *          등록 판정(`computeHasValidator`)은 창구가 걸렸는지 보지 않고 구성만 본다. 타입 등록이 EngineDev 가 올라오기 전에 돌 수 있어서다.
 */
#pragma once
#include "Core/Registry/RegistrationList.h"

#include "Engine/EngineMinimal.h"

namespace sw
{
    class ValidationContext;

    struct PropertyInfo;
} // namespace sw

namespace sw
{
    /** @class IPropertyNameCheck @brief 이름 칸 검사 창구입니다(파일 머리말). */
    class SW_API IPropertyNameCheck
    {
    public:
        virtual ~IPropertyNameCheck() = default;

        /** @brief 이름 칸 @p prop 의 값(@p pInstance 안)이 출처의 표에 있는지 보고, 없으면 @p context 에 적습니다. */
        virtual void validateProperty( const PropertyInfo& prop, const void* pInstance, ValidationContext& context ) const = 0;

        /** @brief 걸린 창구입니다. 배포는 EngineDev 가 없어 nullptr 이고, 개발 구성에서 창구가 없으면 멈춘다(`RegistrationSlot::getDevRequired`). */
        [[nodiscard]] static const IPropertyNameCheck* find();
        /** @brief 창구를 겁니다(정적 등록자가 부른다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 false 입니다. */
        [[nodiscard]] static bool attach( const IPropertyNameCheck* pCheck );
        /** @brief 걸린 창구를 뗍니다(건 이미지가 내려갈 때). */
        static void detach( const IPropertyNameCheck* pCheck );

        /** @struct Registrar @brief EngineDev 가 정적 객체로 창구를 겁니다(이미지에 하나). */
        struct Registrar final : StaticRegistrar<const IPropertyNameCheck*>
        {
            explicit Registrar( const IPropertyNameCheck& check )
                : StaticRegistrar{ &check, &IPropertyNameCheck::attach, &IPropertyNameCheck::detach }
            {
            }
        };
    };
} // namespace sw
