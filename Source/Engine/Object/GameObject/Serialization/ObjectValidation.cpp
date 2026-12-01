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
        return ObjectValidationInternal::getValidatorSlot().get();
    }

    bool IObjectValidator::attach( const IObjectValidator* pValidator )
    {
        return ObjectValidationInternal::getValidatorSlot().setLogged( pValidator, "Object validator", "ObjectValidator" ) == RegistrationResult::Added;
    }

    void IObjectValidator::detach( const IObjectValidator* pValidator )
    {
        (void)ObjectValidationInternal::getValidatorSlot().reset( pValidator );
    }

    uint32 ObjectValidation::validateGameObjectInternal( const GameObject& object, ValidationContext& context )
    {
        const IObjectValidator* pValidator = IObjectValidator::find();
        return pValidator != nullptr ? pValidator->validateGameObject( object, context ) : 0;
    }

    uint32 ObjectValidation::reportGameObjectInternal( const GameObject& object, const bool bLog )
    {
        const IObjectValidator* pValidator = IObjectValidator::find();
        return pValidator != nullptr ? pValidator->reportGameObject( object, bLog ) : 0;
    }

    uint32 ObjectValidation::reportEmptyRequiredInternal( const Component& component )
    {
        const IObjectValidator* pValidator = IObjectValidator::find();
        return pValidator != nullptr ? pValidator->reportEmptyRequired( component ) : 0;
    }

    void ObjectValidation::removeGameObjectIssuesInternal( GameObjectManager* const pManager, const uint64 objectID )
    {
        const IObjectValidator* pValidator = IObjectValidator::find();
        if ( pValidator != nullptr )
            pValidator->removeGameObjectIssues( pManager, objectID );
    }
} // namespace sw
