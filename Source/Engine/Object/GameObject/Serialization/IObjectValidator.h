/**
 * @file IObjectValidator.h
 * @brief 오브젝트 검증의 구현 창구 `IObjectValidator` 입니다. 엔진은 입구(`ObjectValidation`)만 부르고 구현은 EngineDev 의 정적 등록 하나다(배포에는 창구가 없다).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/EngineMinimal.h"

namespace sw
{
    class Component;
    class GameObject;
    class GameObjectManager;
    class ValidationContext;
} // namespace sw

namespace sw
{
    /** @class IObjectValidator @brief 함수마다 뜻은 같은 이름의 `ObjectValidation` 입구와 같다. */
    class SW_API IObjectValidator
    {
    public:
        virtual ~IObjectValidator() = default;

        virtual uint32 validateGameObject( const GameObject& object, ValidationContext& context ) const = 0;
        virtual uint32 reportGameObject( const GameObject& object, bool bLog ) const                    = 0;
        virtual uint32 reportEmptyRequired( const Component& component ) const                          = 0;
        virtual void   removeGameObjectIssues( GameObjectManager* pManager, uint64 objectID ) const     = 0;

        /** @brief 걸린 창구입니다. 배포는 EngineDev 가 없어 nullptr 이고, 개발 구성에서 창구가 없으면 멈춘다(`RegistrationSlot::getDevRequired`). */
        [[nodiscard]] static const IObjectValidator* find();
        /** @brief 창구를 겁니다(정적 등록자가 부른다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 false 입니다. */
        [[nodiscard]] static bool attach( const IObjectValidator* pValidator );
        /** @brief 걸린 창구를 뗍니다(건 이미지가 내려갈 때). */
        static void detach( const IObjectValidator* pValidator );

        /** @struct Registrar @brief EngineDev 가 정적 객체로 창구를 겁니다(이미지에 하나). */
        struct Registrar final : StaticRegistrar<const IObjectValidator*>
        {
            explicit Registrar( const IObjectValidator& validator )
                : StaticRegistrar{ &validator, &IObjectValidator::attach, &IObjectValidator::detach }
            {
            }
        };
    };
} // namespace sw
