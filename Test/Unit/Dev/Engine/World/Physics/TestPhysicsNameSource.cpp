// PropertyNameSourceTest — 이름 칸의 출처(`PROPERTY( NameSource = … )`): 물리 출처 셋은 설정의 이름을 표 차례로 내고, 리플렉션 검증이 표에 없는 이름을 고침과 함께 오류로 적는다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Engine/Data/Reflection/PropertyNameSource.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPhysicsNameSource )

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

    const PropertyInfo* pLayer = RigidBodyComponent::StaticType()->findProperty( hashed_string( "_layer" ) ); // 칸은 기반(`RigidBodyBaseComponent`)의 것이다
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
    SW_REQUIRE_TRUE( ReflectionValidation::hasValidator( *pType, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ) );

    PhysicsShapeDesc3D shape;
    shape._material = hashed_string( "NoSuchMaterial" );
    ValidationContext context;
    SW_EXPECT_EQUAL( 1u, ReflectionValidation::validateObject( *pType, &shape, context, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ) );
    SW_REQUIRE_TRUE( context.getIssues().empty() == false );
    SW_EXPECT_TRUE( context.getIssues().front()._fix.isValid() );
    SW_EXPECT_TRUE( context.getIssues().front()._propertyName == hashed_string( "_material" ) );

    context.clear();
    shape._material = hashed_string( "Stone" );
    SW_EXPECT_EQUAL( 0u, ReflectionValidation::validateObject( *pType, &shape, context, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ) );
    shape._material = hashed_string{};
    SW_EXPECT_EQUAL( 0u, ReflectionValidation::validateObject( *pType, &shape, context, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ) );
}

/**
 * @brief [PropertyNameSourceTest] 빈 이름도 오류인 출처(CollisionProfile)의 모르는 이름에는 이름을 지우는 고침이 없다 — 지우면 빈 프로필 오류로 바뀔 뿐이다
 * @details 변이: `PropertyNameSourceInternal::canClear` 가 출처를 보지 않으면 고침이 붙어 마지막 단언이 진다.
 */
SW_TEST_CASE( PropertyNameSourceTest, UnknownProfileHasNoClearFix )
{
    const TypeInfo* pType = RigidBodyComponent::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const PropertyInfo* pLayer = pType->findProperty( hashed_string( "_layer" ) );
    SW_REQUIRE_NOT_NULL( pLayer );

    GameObject bodyOwner;
    RigidBodyComponent body{ bodyOwner };
    *static_cast<hashed_string*>( pLayer->getRawPointer( &body ) ) = hashed_string( "NoSuchProfile" ); // 칸이 비공개라 프로퍼티로 쓴다
    ValidationContext     context;
    PropertyNameListCache cache;
    PropertyNameSource::validateProperty( *pLayer, &body, context, cache );
    SW_REQUIRE_TRUE( context.getIssues().size() == 1u );
    SW_EXPECT_FALSE( context.getIssues().front()._fix.isValid() );
}

/**
 * @brief [PropertyNameSourceTest] 검증 한 번 안에서는 출처 표를 처음 한 번만 모으고 다음 칸은 모은 표를 읽는다
 * @details 변이: 칸마다 `_pCollect` 로 표를 다시 모으면 둘째 검사가 표에 넣어 둔 이름을 보지 못해 오류를 적는다.
 */
SW_TEST_CASE( PropertyNameSourceTest, NameTableIsCollectedOncePerValidation )
{
    const PropertyInfo* pLayer = RigidBodyComponent::StaticType()->findProperty( hashed_string( "_layer" ) );
    SW_REQUIRE_NOT_NULL( pLayer );
    GameObject bodyOwner;
    RigidBodyComponent body{ bodyOwner };
    *static_cast<hashed_string*>( pLayer->getRawPointer( &body ) ) = hashed_string( "Default" );

    ValidationContext     context;
    PropertyNameListCache cache;
    PropertyNameSource::validateProperty( *pLayer, &body, context, cache );
    SW_EXPECT_TRUE( context.getIssues().empty() );
    const auto foundIt = cache.find( hashed_string( "CollisionProfile" ) );
    SW_REQUIRE_TRUE( foundIt != cache.end() );

    // 모은 표에만 있는 이름 — 다시 모으면 오류가 난다
    foundIt->second.push_back( hashed_string( "CachedOnlyProfile" ) );
    *static_cast<hashed_string*>( pLayer->getRawPointer( &body ) ) = hashed_string( "CachedOnlyProfile" );
    PropertyNameSource::validateProperty( *pLayer, &body, context, cache );
    SW_EXPECT_TRUE( context.getIssues().empty() );
}

SW_TEST_FILE_END()
