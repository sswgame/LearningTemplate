// PropertyNameSourceTest — 이름 칸의 출처(`PROPERTY( NameSource = … )`): 물리 출처 셋은 설정의 이름을 표 차례로 내고, 리플렉션 검증이 표에 없는 이름을 고침과 함께 오류로 적는다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Reflection/PropertyInfo.h"
#include "Engine/Reflection/PropertyMetadata.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Reflection/TypeInfo.h"

#include "EngineDev/Reflection/PropertyNameSource.h"

using namespace sw;

/** @brief [PropertyNameSourceTest] PhysicsMaterial 은 물리 재질 이름, CollisionProfile 은 배포 설정의 프로필(첫째 Default), CollisionChannel 은 채널(트레이스 채널 Camera 포함)을 내고, 강체의 프로필 칸은 그 출처를 런타임 메타로 든다 */
SW_TEST_CASE( PropertyNameSourceTest, CollisionNamesComeFromPhysicsSettings )
{
    vector<hashed_string> listName;
    SW_REQUIRE_TRUE( PropertyNameSource::collectNames( hashed_string( "CollisionProfile" ), listName ) );
    SW_REQUIRE_TRUE( listName.empty() == false );
    SW_EXPECT_TRUE( listName.front() == hashed_string( "Default" ) );
    SW_REQUIRE_TRUE( PropertyNameSource::collectNames( hashed_string( "CollisionChannel" ), listName ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listName, hashed_string( "Camera" ) ) );

    const PropertyInfo* pLayer = RigidBodyComponent::StaticType()->findProperty( hashed_string( "_layer" ) );
    SW_REQUIRE_NOT_NULL( pLayer );
    SW_EXPECT_TRUE( pLayer->_metadata->_nameSource == hashed_string( "CollisionProfile" ) );

    SW_REQUIRE_TRUE( PropertyNameSource::collectNames( hashed_string( "PhysicsMaterial" ), listName ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listName, hashed_string( "Stone" ) ) );

    SW_EXPECT_LOG( "Reflection.UnknownNameSource" );
    SW_EXPECT_FALSE( PropertyNameSource::collectNames( hashed_string( "Nowhere" ), listName ) );
}

/** @brief [PropertyNameSourceTest] 리플렉션 검증이 셰이프의 재질 칸을 출처 표로 본다 — 표에 없는 이름은 이름을 지우는 고침이 붙은 오류 하나, 표의 이름 · 빈 이름은 문제가 없다 */
SW_TEST_CASE( PropertyNameSourceTest, ValidationFlagsUnknownName )
{
    const TypeInfo* pType = PhysicsShapeDesc3D::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_REQUIRE_TRUE( ReflectionValidation::hasValidator( *pType ) );

    PhysicsShapeDesc3D shape;
    shape._material = hashed_string( "NoSuchMaterial" );
    ValidationContext context;
    SW_EXPECT_EQUAL( 1u, ReflectionValidation::validateObject( *pType, &shape, context ) );
    SW_REQUIRE_TRUE( context.getIssues().empty() == false );
    SW_EXPECT_TRUE( context.getIssues().front()._fix.isValid() );
    SW_EXPECT_TRUE( context.getIssues().front()._propertyName == hashed_string( "_material" ) );

    context.clear();
    shape._material = hashed_string( "Stone" );
    SW_EXPECT_EQUAL( 0u, ReflectionValidation::validateObject( *pType, &shape, context ) );
    shape._material = hashed_string{};
    SW_EXPECT_EQUAL( 0u, ReflectionValidation::validateObject( *pType, &shape, context ) );
}
