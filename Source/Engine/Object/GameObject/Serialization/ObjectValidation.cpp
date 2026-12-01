#include "pch.h"

#include "Engine/Object/GameObject/Serialization/ObjectValidation.h"

#include "Core/Registry/RegistrationSlot.h"

#include "Engine/Object/GameObject/Serialization/IObjectValidator.h"

namespace sw
{
    namespace
    {
        struct ObjectValidationInternal
        {
            /** @brief 오브젝트 검증 창구의 자리입니다(이미지에 하나, EngineDev 의 정적 등록자가 건다). */
            static SW_DEFINE_REGISTRATION_SLOT( getValidatorSlot, const IObjectValidator, "ObjectValidator" )
        };
    } // namespace

    const IObjectValidator* IObjectValidator::find()
    {
        return ObjectValidationInternal::getValidatorSlot().getDevRequired();
    }

    bool IObjectValidator::attach( const IObjectValidator* pValidator )
    {
        return ObjectValidationInternal::getValidatorSlot().setLogged( pValidator, "Object validator", "ObjectValidator" ) == RegistrationResult::Added;
    }

    void IObjectValidator::detach( const IObjectValidator* pValidator )
    {
        (void)ObjectValidationInternal::getValidatorSlot().reset( pValidator );
    }

    // 입구(`ObjectValidation`)는 개발 구성에서만 여기로 온다 — `find` 가 창구 없이 돌아오지 않는다.
    uint32 ObjectValidation::validateGameObjectInternal( const GameObject& object, ValidationContext& context )
    {
        return IObjectValidator::find()->validateGameObject( object, context );
    }

    uint32 ObjectValidation::reportGameObjectInternal( const GameObject& object, const bool bLog )
    {
        return IObjectValidator::find()->reportGameObject( object, bLog );
    }

    uint32 ObjectValidation::reportEmptyRequiredInternal( const Component& component )
    {
        return IObjectValidator::find()->reportEmptyRequired( component );
    }

    void ObjectValidation::removeGameObjectIssuesInternal( GameObjectManager* const pManager, const uint64 objectID )
    {
        // 지우기는 창구가 없어도 멈추지 않는다. 결과 표가 EngineDev 안에 있어 창구가 떨어졌으면(종료 중 이미지 내림) 지울 표도 없다.
        const IObjectValidator* pValidator = ObjectValidationInternal::getValidatorSlot().get();
        if ( pValidator != nullptr )
            pValidator->removeGameObjectIssues( pManager, objectID );
    }
} // namespace sw
