#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Reflection/ScopedTestModule.h"
#include "Unit/Engine/Data/Serialization/JSON/JSONFieldsTestAccess.h"

// ReflectionValidationTest — 검증 함수. 데이터 검증 등록(`DataValidator`) · `REFLECT( ReadValidate = fn )` 를 돌려 결과를 모으는 길.

namespace sw
{
    SW_STATIC_REGISTRATION( dataValidator, DataValidator, DataValidatorAutoRegister, ValidatedPartWeight, "ValidatedPart._weight", &TypeCastUtil::findStaticType<ValidatedPart>, "_weight",
                            &ValidatedPart::validateWeight );
    SW_STATIC_REGISTRATION( dataValidator, DataValidator, DataValidatorAutoRegister, ValidatedSubjectName, "ValidatedSubject._name", &TypeCastUtil::findStaticType<ValidatedSubject>, "_name",
                            &ValidatedSubject::validateName );
    SW_STATIC_REGISTRATION( dataValidator, DataValidator, DataValidatorAutoRegister, ValidatedSubjectRange, "ValidatedSubject._max", &TypeCastUtil::findStaticType<ValidatedSubject>, "_max",
                            &ValidatedSubject::validateRange );
} // namespace sw

SW_TEST_FILE_BEGIN( TestReflectionValidation )

namespace
{
    /** @brief 결과 중 메시지에 @p pText 가 든 것의 수입니다. */
    uint32 countIssues( const sw::vector<sw::ValidationIssue>& listIssue, const utf8* pText )
    {
        uint32 count = 0;
        for ( const sw::ValidationIssue& issue : listIssue )
        {
            if ( issue._message.find( pText ) != sw::string::npos )
                ++count;
        }
        return count;
    }
} // namespace

/**
 * @brief [ReflectionValidationTest] 프로퍼티 검증이 돌고, 값 구조체와 그 시퀀스의 원소까지 내려간다 — 결과는 타입 · 프로퍼티 이름을 단다
 */
SW_TEST_CASE( ReflectionValidationTest, ValidatorsRunOnPropertiesTypesAndNestedValues )
{
    const sw::TypeInfo* pType = sw::ValidatedSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( sw::ReflectionValidation::hasValidator( *pType, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );

    sw::ValidatedSubject clean;
    clean._listPart.resize( 2 );
    sw::ValidationContext cleanContext;
    SW_EXPECT_EQUAL( 0u, sw::ReflectionValidation::validateObject( *pType, &clean, cleanContext, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );

    sw::ValidatedSubject broken;
    broken._name         = "";
    broken._min          = 20;
    broken._part._weight = -1.0f;
    broken._listPart.resize( 3 );
    broken._listPart[2]._weight = -5.0f;
    sw::ValidationContext context;
    context.setSource( 7, "BrokenActor" );
    SW_EXPECT_EQUAL( 4u, sw::ReflectionValidation::validateObject( *pType, &broken, context, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_TRUE( context.hasError() );

    const sw::vector<sw::ValidationIssue>& listIssue = context.getIssues();
    SW_EXPECT_EQUAL( 1u, countIssues( listIssue, "name is empty" ) );
    SW_EXPECT_EQUAL( 2u, countIssues( listIssue, "weight is negative" ) ); // 값 구조체 하나 + 시퀀스 원소 하나
    SW_EXPECT_EQUAL( 1u, countIssues( listIssue, "min is greater than max" ) );
    for ( const sw::ValidationIssue& issue : listIssue )
    {
        SW_EXPECT_EQUAL( sw::string( "BrokenActor" ), issue._sourceLabel );
        if ( issue._message == "name is empty" )
        {
            SW_EXPECT_TRUE( issue._severity == sw::LogLevel::Warning );
            SW_EXPECT_TRUE( issue._typeName == sw::hashed_string( "sw::ValidatedSubject" ) );
            SW_EXPECT_TRUE( issue._propertyName == sw::hashed_string( "_name" ) );
        }
        if ( issue._message == "min is greater than max" )
            SW_EXPECT_TRUE( issue._propertyName == sw::hashed_string( "_max" ) );
    }

    // 검증 함수는 상속된다
    const sw::TypeInfo* pChild = sw::ValidatedChildSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pChild );
    sw::ValidatedChildSubject child;
    child._min = 99;
    sw::ValidationContext childContext;
    SW_EXPECT_EQUAL( 1u, sw::ReflectionValidation::validateObject( *pChild, &child, childContext, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );

    // 검증 함수가 없는 타입은 돌 것이 없다
    const sw::TypeInfo* pPlain = sw::SampleTestSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pPlain );
    SW_EXPECT_FALSE( sw::ReflectionValidation::hasValidator( *pPlain, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
}

/**
 * @brief [ReflectionValidationTest] 값 멤버의 타입에만 올라온 데이터 검증도 돈다 — 바깥 타입에 자기 검증이 없어도 값 멤버를 내려가며 등록을 찾는다
 */
SW_TEST_CASE( ReflectionValidationTest, RegisteredValidatorOnValueMemberOnlyRuns )
{
    const sw::TypeInfo* pType = sw::ValidatedPartHolder::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_FALSE( pType->hasValidator() ); // 형식에 묶인 검사는 없다 — 판정은 등록에서 온다
    SW_EXPECT_TRUE( sw::ReflectionValidation::hasValidator( *pType, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );

    sw::ValidatedPartHolder holder;
    holder._part._weight = -1.0f;
    sw::ValidationContext context;
    SW_EXPECT_EQUAL( 1u, sw::ReflectionValidation::validateObject( *pType, &holder, context, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), context.getIssues().size() );
    SW_EXPECT_TRUE( context.getIssues()[0]._typeName == sw::hashed_string( "sw::ValidatedPart" ) );
    SW_EXPECT_TRUE( context.getIssues()[0]._propertyName == sw::hashed_string( "_weight" ) );
}

/**
 * @brief [ReflectionValidationTest] 읽기 검사(`REFLECT( ReadValidate )`)는 프로퍼티 범위 없이 돌고 상속된다 — 에디터 검증(`validateObject`)과 읽기 거절(`validateRead`)이 함께 본다
 */
SW_TEST_CASE( ReflectionValidationTest, TypeValidatorRunsAndIsInherited )
{
    const sw::TypeInfo* pType = sw::ValidatedRecordChild::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( sw::ReflectionValidation::hasValidator( *pType, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );

    sw::ValidatedRecordChild clean;
    sw::ValidationContext    cleanContext;
    SW_EXPECT_EQUAL( 0u, sw::ReflectionValidation::validateObject( *pType, &clean, cleanContext, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );

    sw::ValidatedRecordChild broken;
    broken._count = 9;
    sw::ValidationContext context;
    SW_EXPECT_EQUAL( 1u, sw::ReflectionValidation::validateObject( *pType, &broken, context, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_TRUE( context.hasError() );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), context.getIssues().size() );
    SW_EXPECT_TRUE( context.getIssues()[0]._typeName == sw::hashed_string( "sw::ValidatedRecord" ) );
    SW_EXPECT_TRUE( context.getIssues()[0]._propertyName.empty() );

    // 읽기 거절은 읽기 검사만 돌린다 — 프로퍼티 검증만 있는 타입(ValidatedSubject)은 돌 것이 없다
    SW_EXPECT_TRUE( pType->hasReadValidator() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), sw::ReflectionValidation::validateRead( *pType, &broken, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ).getIssues().size() );
    const sw::TypeInfo* pEditorOnly = sw::ValidatedSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pEditorOnly );
    SW_EXPECT_FALSE( pEditorOnly->hasReadValidator() );
    sw::ValidatedSubject brokenSubject;
    brokenSubject._name = "";
    SW_EXPECT_TRUE( sw::ReflectionValidation::validateRead( *pEditorOnly, &brokenSubject, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ).getIssues().empty() );
}

/**
 * @brief [ReflectionValidationTest] 필드 읽기(XML 속성 · JSON 키)는 둘 다 읽기 검사를 돌린다 — 한쪽만 돌면 같은 데이터가 형식에 따라 통과한다
 */
SW_TEST_CASE( ReflectionValidationTest, FieldReadersRunReadValidator )
{
    const sw::TypeInfo* pType = sw::ValidatedRecordChild::StaticType();
    SW_REQUIRE_NOT_NULL( pType );

    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Record" );
    root.setAttribute( "count", "9" );
    sw::ValidatedRecordChild xmlRead;
    sw::ValidationContext    context( "Record" );
    SW_EXPECT_FALSE( sw::XMLFields::overlayProperties( root, &xmlRead, *pType, context, nullptr ) );
    SW_EXPECT_TRUE( context.hasError() );

    SW_EXPECT_LOG( "JSONFields.ReadCheckFailed" );
    sw::JSONDocument json;
    SW_REQUIRE_TRUE( json.parse( R"({ "count": 9 })" ) );
    sw::ValidatedRecordChild jsonRead;
    SW_EXPECT_FALSE( sw::JSONFieldsTestAccess::overlayProperties( json.getRoot(), &jsonRead, *pType, "Record" ) );
    SW_EXPECT_EQUAL( 9, jsonRead._count );
}

/**
 * @brief [ReflectionValidationTest] 안전한 고침은 데이터로 남는다 — 프로퍼티를 적지 않으면 지금 검증 범위의 프로퍼티다. 고침 없는 결과는 고칠 수 없다(맵 검사 Fix 단추 없음)
 */
SW_TEST_CASE( ReflectionValidationTest, FixDefaultsToScopeProperty )
{
    sw::ValidationContext context;
    context.setSource( 7, "Lamp" );
    context.setScope( sw::hashed_string( "sw::PointLightComponent" ), sw::hashed_string( "_radius" ) );
    context.addErrorWithFix( "radius is 0", sw::ValidationPropertyEdit{ sw::hashed_string{}, "6", "Set Radius to 6 m" } );
    context.addWarning( "no fix here" );
    const sw::vector<sw::ValidationIssue>& listIssue = context.getIssues();
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listIssue.size() );
    SW_EXPECT_TRUE( listIssue[0]._fix.isValid() );
    SW_EXPECT_TRUE( listIssue[0]._fix._propertyName == sw::hashed_string( "_radius" ) );
    SW_EXPECT_EQUAL( sw::string( "6" ), listIssue[0]._fix._valueText );
    SW_EXPECT_FALSE( listIssue[1]._fix.isValid() );
}

/**
 * @brief [ReflectionValidationTest] 서로를 원소로 담는 타입 쌍(칸 둘씩)도 검증 판정이 곧 끝난다 — 닿는 타입마다 한 번만 본다
 * @details 깊이 한도(32)로만 끊으면 칸이 둘인 순환은 2^32 번 돌아 등록(`computeDerivedFlags`)에서 멈춘다. 순환은 원소 타입이 불완전해 반사 구조체로 못 지어 서술자로 등록한다.
 */
SW_TEST_CASE( ReflectionValidationTest, MutuallyHoldingTypesAreWalkedOnce )
{
    const sw::test::ScopedTestModule scopedModule( "TestValidatorCycle" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::PropertyInfo*          pList    = sw::ValidatedSubject::StaticType()->findProperty( sw::hashed_string( "_listPart" ) );
    SW_REQUIRE_NOT_NULL( pList );
    SW_REQUIRE_NOT_NULL( pList->_container._pWrapper );

    constexpr size_t                listSize = sizeof( sw::vector<sw::ValidatedPart> );
    const sw::NestedContainerDesc   listOfB{ sw::ContainerCategory::Sequence, nullptr, "swtest::ValidatorCycleB", nullptr, pList->_container._pWrapper, nullptr };
    const sw::NestedContainerDesc   listOfA{ sw::ContainerCategory::Sequence, nullptr, "swtest::ValidatorCycleA", nullptr, pList->_container._pWrapper, nullptr };
    const sw::PropertyDesc          arrPropertiesA[] = {
        { "_first", "vector<swtest::ValidatorCycleB>", 0u, nullptr, &listOfB },
        { "_second", "vector<swtest::ValidatorCycleB>", listSize, nullptr, &listOfB },
    };
    const sw::PropertyDesc arrPropertiesB[] = {
        { "_first", "vector<swtest::ValidatorCycleA>", 0u, nullptr, &listOfA },
        { "_second", "vector<swtest::ValidatorCycleA>", listSize, nullptr, &listOfA },
    };
    registry.registerType( sw::TypeDesc{ "ValidatorCycleA", "swtest::ValidatorCycleA", "", "TestValidatorCycle", listSize * 2 }.withProperties( arrPropertiesA ) );
    registry.registerType( sw::TypeDesc{ "ValidatorCycleB", "swtest::ValidatorCycleB", "", "TestValidatorCycle", listSize * 2 }.withProperties( arrPropertiesB ) );
    const sw::TypeInfo* pA = registry.findType( sw::hashed_string( "swtest::ValidatorCycleA" ) );
    SW_REQUIRE_NOT_NULL( pA );
    SW_EXPECT_FALSE( pA->hasValidator() );
    SW_EXPECT_FALSE( sw::ReflectionValidation::hasValidator( *pA, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
}

/**
 * @brief [ReflectionValidationTest] 시퀀스 원소가 많은 값의 검증 비용(ns/원소)을 로그로 남깁니다. 원소마다 프로퍼티의 묶음(`PropertyInfo::resolveElementTypes`)을 읽는 길이다 — 시간 문턱은 두지 않는다
 * @details 재는 법: Release `App --test --test-filter=ReflectionValidationTest.NestedElementCost` 5 번, 로그 `ReflectionValidationTest.NestedElementCost` 의 중앙값.
 */
SW_TEST_CASE( ReflectionValidationTest, NestedElementCost, ._pTags = "bench" )
{
    static constexpr size_t kElementCount = 20000;
    static constexpr int32  kRepeatCount  = 10;

    const sw::TypeInfo* pType = sw::ValidatedSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    sw::ValidatedSubject subject;
    subject._listPart.resize( kElementCount );
    subject._listPart[kElementCount / 2]._weight = -1.0f;

    const sw::MonotonicNanoseconds start = sw::MonotonicClock::now();
    for ( int32 repeat = 0; repeat < kRepeatCount; ++repeat )
    {
        sw::ValidationContext context;
        SW_EXPECT_EQUAL( 1u, sw::ReflectionValidation::validateObject( *pType, &subject, context, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    }
    const int64 elapsedNanoseconds = ( sw::MonotonicClock::now() - start ).toNanoseconds();
    SW_LOG_INFO_ID( "ReflectionValidationTest.NestedElementCost", "Validation of %# sequence elements: %# ns per element", kElementCount,
                    elapsedNanoseconds / static_cast<int64>( kElementCount * kRepeatCount ) );
}

SW_TEST_FILE_END()
