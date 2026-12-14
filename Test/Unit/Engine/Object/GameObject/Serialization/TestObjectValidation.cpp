#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Object/GameObject/Serialization/ObjectValidation.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 데이터 검증이 올라온 컴포넌트입니다 — 오브젝트 로드 · 저장 · 인스펙터 편집 길을 본다. */
    REFLECT( HideInMenu )
    struct ValidatedTestComponent : public Component
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _speed = 1.0f;

        /** @brief 속도는 0 보다 크다. */
        static void validateSpeed( const void* pInstance, ValidationContext& context )
        {
            if ( static_cast<const ValidatedTestComponent*>( pInstance )->_speed <= 0.0f )
                context.addError( "speed must be positive" );
        }
    };

    SW_STATIC_REGISTRATION( dataValidator, DataValidator, DataValidatorRegistrar, ValidatedTestComponent, "ValidatedTestComponent", &findStaticType<ValidatedTestComponent>, nullptr,
                            &ValidatedTestComponent::validateSpeed );
} // namespace sw

SW_TEST_FILE_BEGIN( TestObjectValidation )

// ObjectValidationTest — 오브젝트 로드 · 저장 · 인스펙터 편집이 엔진 입구(`ObjectValidation`)로 컴포넌트 검증 함수를 돌리는 길. 월드의 결과 표는 EngineDev 테스트(`SceneValidationIssuesTest`)가 본다.

/**
 * @brief [ObjectValidationTest] 오브젝트 저장 · 로드가 검증 결과를 로그로 남기고, 검증 결과는 그 오브젝트를 출처로 적으며, 고치면 결과가 없다
 */
SW_TEST_CASE( ObjectValidationTest, LoadSaveAndEditValidateTheObject )
{
    SW_EXPECT_LOG( "ObjectValidation.Issue" ); // 저장 · 로드가 음수 속도를 경고로 남긴다
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "SlowMover" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::ValidatedTestComponent* pComp = pObject->addComponent<sw::ValidatedTestComponent>();
    SW_REQUIRE_NOT_NULL( pComp );
    pComp->_speed = -2.0f;

    // 저장 — 결과를 남기고 저장은 한다
    const sw::expected<sw::string> state = sw::ObjectStateSerializer::save( pObject, sw::SerializeFormat::XML, sw::ObjectSaveParams{ sw::SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( state.has_value() );
    sw::ValidationContext context;
    SW_REQUIRE_EQUAL( 1u, sw::ObjectValidation::validateGameObject( *pObject, context ) );
    SW_EXPECT_EQUAL( pObject->getObjectID(), context.getIssues()[0]._sourceID );
    SW_EXPECT_EQUAL( sw::string( "SlowMover" ), context.getIssues()[0]._sourceLabel );
    SW_EXPECT_TRUE( context.getIssues()[0]._severity == sw::LogLevel::Error );

    // 로드 — 묶음이 값을 다 읽은 뒤 검증한다
    sw::GameObject* pLoaded = manager.createGameObject( sw::hashed_string( "LoadedMover" ) );
    SW_REQUIRE_NOT_NULL( pLoaded );
    sw::ObjectStateBatch  batch( sw::ObjectIDSpace::Live );
    sw::ObjectLoadContext loadContext{ sw::SerializePurpose::Snapshot };
    loadContext._pBatch = &batch;
    SW_REQUIRE_TRUE( sw::ObjectStateSerializer::load( pLoaded, *state, sw::SerializeFormat::XML, loadContext ) );
    SW_EXPECT_TRUE( batch.finish() );
    SW_EXPECT_EQUAL( 1u, sw::ObjectValidation::reportGameObject( *pLoaded, false ) );

    // 고치고 다시 검증(인스펙터 편집 길) — 결과가 없다
    pComp->_speed = 3.0f;
    SW_EXPECT_EQUAL( 0u, sw::ObjectValidation::reportGameObject( *pObject, false ) );
}

SW_TEST_FILE_END()

#include "TestObjectValidation.cpp.gen.inl"
