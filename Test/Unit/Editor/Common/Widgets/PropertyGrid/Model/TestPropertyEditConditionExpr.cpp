#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyEditConditionExpr.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TextAddress.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Reflection/ReflectionTestSamples.h"

SW_TEST_FILE_BEGIN( TestPropertyEditConditionExpr )

// PropertyEditConditionTest — 인스펙터의 EditCondition 판정. 다른 프로퍼티 값을 따라 막고 · 숨긴다(엔진 테스트 타입 `DisplayMetaSubject` 로 본다).

namespace
{
    /** @brief @p pName 프로퍼티의 판정입니다. 프로퍼티가 있는지는 부르는 쪽이 먼저 본다(없으면 `Enabled`). */
    sw::PropertyEditState getState( const sw::TypeInfo& type, const sw::DisplayMetaSubject& subject, const utf8* pName )
    {
        const sw::PropertyInfo* pProp = type.findPropertyInHierarchy( sw::hashed_string( pName ) );
        return pProp != nullptr ? sw::PropertyEditConditionExpr::getEditState( *pProp, sw::ObjectAddress{ &subject } ) : sw::PropertyEditState::Enabled;
    }
} // namespace

/**
 * @brief [PropertyEditConditionTest] EditCondition 이 다른 프로퍼티 값을 따라 막고 · 숨긴다 — bool · 부정 · 열거형 같음 · 다름
 */
SW_TEST_CASE( PropertyEditConditionTest, EditConditionFollowsTheOtherProperty )
{
    const sw::TypeInfo* pType = sw::DisplayMetaSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::TypeInfo&    type = *pType;
    sw::DisplayMetaSubject subject;
    for ( const utf8* pName : { "_speed", "_fallback", "_orbitRadius", "_blend", "_height" } )
    {
        SW_REQUIRE_NOT_NULL( type.findPropertyInHierarchy( sw::hashed_string( pName ) ) );
    }

    SW_EXPECT_TRUE( getState( type, subject, "_speed" ) == sw::PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_fallback" ) == sw::PropertyEditState::Enabled );
    SW_EXPECT_TRUE( getState( type, subject, "_orbitRadius" ) == sw::PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_blend" ) == sw::PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_height" ) == sw::PropertyEditState::Enabled );

    subject._bEnabled = SW_TRUE;
    subject._mode     = sw::DisplayMetaMode::Orbit;
    SW_EXPECT_TRUE( getState( type, subject, "_speed" ) == sw::PropertyEditState::Enabled );
    SW_EXPECT_TRUE( getState( type, subject, "_fallback" ) == sw::PropertyEditState::Hidden );
    SW_EXPECT_TRUE( getState( type, subject, "_orbitRadius" ) == sw::PropertyEditState::Enabled );
    SW_EXPECT_TRUE( getState( type, subject, "_blend" ) == sw::PropertyEditState::Enabled );

    subject._mode = sw::DisplayMetaMode::Follow;
    SW_EXPECT_TRUE( getState( type, subject, "_orbitRadius" ) == sw::PropertyEditState::Disabled );
    SW_EXPECT_TRUE( getState( type, subject, "_blend" ) == sw::PropertyEditState::Enabled );
}

SW_TEST_FILE_END()
