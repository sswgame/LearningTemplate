#include "pch.h"

#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Registry/RegistrationUtil.h"

#include "Engine/World/Object/GameObject/Serialization/IObjectValidator.h"

namespace sw
{
    namespace
    {
        struct ObjectValidationInternal
        {
            /** @brief 오브젝트 검증 창구의 자리입니다(이미지에 하나, EngineDev 의 정적 등록자가 건다). */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getValidatorTarget, build::PresentInDev<const IObjectValidator>, "ObjectValidator" )
        };
    } // namespace

    const IObjectValidator* IObjectValidator::find()
    {
        return RegistrationUtil::getDevRequired( ObjectValidationInternal::getValidatorTarget() );
    }

    Subscription IObjectValidator::subscribe( const IObjectValidator* pValidator )
    {
        return RegistrationUtil::bindOrLogError( ObjectValidationInternal::getValidatorTarget(), pValidator, "Object validator" );
    }

    // 개발 구성에서 `find` 는 창구 없이 돌아오지 않는다(배포는 창구가 없어 0 이다).
    uint32 ObjectValidation::validateGameObject( const GameObject& object, ValidationContext& context )
    {
        if constexpr ( kEnabled )
            return IObjectValidator::find()->validateGameObject( object, context );
        else
            return 0;
    }

    uint32 ObjectValidation::reportGameObject( const GameObject& object, const bool bLog )
    {
        if constexpr ( kEnabled )
            return IObjectValidator::find()->reportGameObject( object, bLog );
        else
            return 0;
    }

    uint32 ObjectValidation::reportEmptyRequired( const Component& component )
    {
        if constexpr ( kEnabled )
            return IObjectValidator::find()->reportEmptyRequired( component );
        else
            return 0;
    }

    void ObjectValidation::removeGameObjectIssues( GameObjectManager* const pManager, const uint64 objectID )
    {
        // 지우기는 창구가 없어도 멈추지 않는다. 결과 표가 EngineDev 안에 있어 창구가 떨어졌으면(종료 중 이미지 내림) 지울 표도 없다.
        const IObjectValidator* pValidator = ObjectValidationInternal::getValidatorTarget().get();
        if ( pValidator != nullptr )
            pValidator->removeGameObjectIssues( pManager, objectID );
    }
} // namespace sw
