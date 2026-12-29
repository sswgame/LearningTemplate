// GimmickDamageHealthTest — 장치 피해가 무기 · 근접과 같은 맞음 길(`CharacterHitResult::deliverHit` → `AbilitySystemComponent::receiveHit`)로 체력을 깎는다.
// 결함: 장치 피해가 트리거와 "game" 채널 이벤트에만 들어 가시 · 불 · 폭발 통이 캐릭터 체력에 닿지 않았다. (nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGimmickDamageHealth )

using namespace sw;

namespace
{
    /** @struct ExplosiveBarrelComponentTestAccess @brief `ExplosiveBarrelComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ExplosiveBarrelComponentTestAccess
    {
        static constexpr const utf8* kStepOnce = "stepOnce";

        static void stepOnce( ExplosiveBarrelComponent& self ) { test::ReflectedMethod<void()>::call( self, kStepOnce ); }
    };

    struct GimmickDamageHealthTestInternal
    {
        /** @brief 체력 100, 방어 0 인 전투 세트를 가진 유닛을 @p position 에 세웁니다. */
        static AbilitySystemComponent* addUnit( GameObjectManager& manager, const float3& position )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "Unit" ) );
            pObject->addComponent<SceneComponent>()->setLocalPosition( position );
            AbilitySystemComponent* pStats = pObject->addComponent<AbilitySystemComponent>();
            return pStats != nullptr && AbilitySystemComponentTestAccess::addAttributeSet( *pStats, test::CombatAttributeTestUtil::makeCombatAttributeSet() ) != nullptr ? pStats : nullptr;
        }

        static float32 getHealth( const AbilitySystemComponent& stats ) { return stats.getAttributeValue( CombatAttributes::health() ).value_or( -1.0f ); }
    };
} // namespace

/**
 * @brief [GimmickDamageHealthTest] 틱 밖에서 준 장치 피해가 체력 원천의 체력을 깎고, 트리거 대상은 지금처럼 트리거에 쌓인다
 */
SW_TEST_CASE( GimmickDamageHealthTest, HealthSourceAndTriggerBothReceive )
{
    using Internal = GimmickDamageHealthTestInternal;
    GameObjectManager        manager;
    AbilitySystemComponent*  pStats   = Internal::addUnit( manager, float3{} );
    GameObject*              pCrate   = manager.createGameObject( hashed_string( "Crate" ) );
    GimmickTriggerComponent* pTrigger = pCrate->addComponent<GimmickTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pStats );
    SW_REQUIRE_NOT_NULL( pTrigger );
    manager.beginPlay();

    GimmickUtil::applyDamage( pStats->getOwner(), pCrate, hashed_string( "Hazard" ), 25.0f );
    SW_EXPECT_NEAR( 75.0f, Internal::getHealth( *pStats ), 1.0e-4f );

    GimmickUtil::applyDamage( *pCrate, nullptr, hashed_string( "Hazard" ), 10.0f ); // 체력 원천이 없는 트리거 대상 — 트리거만 받고 조용히 지나간다
    SW_EXPECT_EQUAL( 10.0f, pTrigger->consumeDamage() );
    SW_EXPECT_NEAR( 75.0f, Internal::getHealth( *pStats ), 1.0e-4f );
}

/**
 * @brief [GimmickDamageHealthTest] 폭발 감쇠는 중심 1 에서 반경 끝의 비율까지 선형이다
 */
SW_TEST_CASE( GimmickDamageHealthTest, BlastScaleIsLinearToEdge )
{
    SW_EXPECT_EQUAL( 1.0f, GimmickUtil::computeBlastScale( 0.0f, 4.0f, 0.5f ) );
    SW_EXPECT_EQUAL( 0.75f, GimmickUtil::computeBlastScale( 2.0f, 4.0f, GimmickUtil::kFragmentEdgeScale ) );
    SW_EXPECT_EQUAL( 0.5f, GimmickUtil::computeBlastScale( 2.0f, 4.0f, 0.0f ) );
    SW_EXPECT_EQUAL( 0.0f, GimmickUtil::computeBlastScale( 4.0f, 4.0f, 0.0f ) );
}

/**
 * @brief [GimmickDamageHealthTest] 폭발 통이 반경 안의 체력 원천을 대상으로 고른다(트리거 · 파괴 컴포넌트가 없어도), 피해는 거리 감쇠
 * @details 기본 폭발은 반경 4, 중심 피해 80 이다. 거리 2 의 유닛은 80 × (1 − 2/4) = 40, 반경 밖(거리 5)은 그대로다.
 */
SW_TEST_CASE( GimmickDamageHealthTest, ExplosionReachesHealthSourceInRadius )
{
    using Internal = GimmickDamageHealthTestInternal;
    GameObjectManager manager;
    GameObject*       pBarrel = manager.createGameObject( hashed_string( "Barrel" ) );
    pBarrel->addComponent<SceneComponent>();
    GimmickTriggerComponent*  pTrigger = pBarrel->addComponent<GimmickTriggerComponent>();
    ExplosiveBarrelComponent* pBlast   = pBarrel->addComponent<ExplosiveBarrelComponent>();
    AbilitySystemComponent*   pNear    = Internal::addUnit( manager, float3{ 2.0f, 0.0f, 0.0f } );
    AbilitySystemComponent*   pFar     = Internal::addUnit( manager, float3{ 5.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pTrigger );
    SW_REQUIRE_NOT_NULL( pBlast );
    manager.beginPlay();

    pTrigger->applyDamage( 50.0f ); // 기본 체력 30 을 넘는다
    ExplosiveBarrelComponentTestAccess::stepOnce( *pBlast );
    SW_REQUIRE_TRUE( pBlast->hasExploded() );
    SW_EXPECT_NEAR( 60.0f, Internal::getHealth( *pNear ), 1.0e-4f );
    SW_EXPECT_NEAR( 100.0f, Internal::getHealth( *pFar ), 1.0e-4f );
}

/**
 * @brief [GimmickDamageHealthTest] 터진 드럼통을 되돌리면 다시 서고, 앞 판에 쌓인 피해로 곧바로 터지지 않는다
 */
SW_TEST_CASE( GimmickDamageHealthTest, RestoredBarrelStandsAgain )
{
    GameObjectManager manager;
    GameObject*       pBarrel = manager.createGameObject( hashed_string( "Barrel" ) );
    pBarrel->addComponent<SceneComponent>();
    GimmickTriggerComponent*  pTrigger = pBarrel->addComponent<GimmickTriggerComponent>();
    ExplosiveBarrelComponent* pBlast   = pBarrel->addComponent<ExplosiveBarrelComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    SW_REQUIRE_NOT_NULL( pBlast );
    manager.beginPlay();

    pTrigger->applyDamage( 50.0f );
    ExplosiveBarrelComponentTestAccess::stepOnce( *pBlast );
    SW_REQUIRE_TRUE( pBlast->hasExploded() );

    pTrigger->applyDamage( 50.0f ); // 터진 뒤 쌓인 피해
    pBlast->restore();
    ExplosiveBarrelComponentTestAccess::stepOnce( *pBlast );
    SW_EXPECT_FALSE( pBlast->hasExploded() );
    SW_EXPECT_EQUAL( 0.0f, pBlast->getDamageTaken() );
}

/** @brief [GimmickDamageHealthTest] 터진 것을 거뒀는지는 저장을 왕복한다 — 거두기 전 저장은 읽은 뒤 한 번 거두고, 거둔 뒤 저장은 다시 거두지 않는다 */
SW_TEST_CASE( GimmickDamageHealthTest, ConsumedBlastSurvivesSaveAndLoad )
{
    GameObjectManager manager;
    GameObject*       pBarrel = manager.createGameObject( hashed_string( "Barrel" ) );
    pBarrel->addComponent<SceneComponent>();
    GimmickTriggerComponent*  pTrigger = pBarrel->addComponent<GimmickTriggerComponent>();
    ExplosiveBarrelComponent* pBlast   = pBarrel->addComponent<ExplosiveBarrelComponent>();
    SW_REQUIRE_TRUE( pTrigger != nullptr && pBlast != nullptr );
    manager.beginPlay();
    pTrigger->applyDamage( 50.0f );
    ExplosiveBarrelComponentTestAccess::stepOnce( *pBlast );
    SW_REQUIRE_TRUE( pBlast->hasExploded() );

    for ( const bool bExpected : { true, false } )
    {
        vector<uint8> bytes;
        SW_REQUIRE_TRUE( ObjectStateSerializer::save( pBarrel, bytes, ObjectSaveParams{ SerializePurpose::SaveGame } ) );
        GameObject* pRestored = manager.createGameObject( hashed_string( "Restored" ) );
        SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestored, bytes.data(), bytes.size(), ObjectLoadContext{ SerializePurpose::SaveGame } ) != 0 );
        ExplosiveBarrelComponent* pLoaded = pRestored->getComponent<ExplosiveBarrelComponent>();
        SW_REQUIRE_NOT_NULL( pLoaded );
        SW_EXPECT_TRUE( pLoaded->consumeBlast() == bExpected );
        (void)pBlast->consumeBlast();
    }
}

/**
 * @brief [GimmickDamageHealthTest] 부서지는 엄폐물의 단계는 임계값 목록의 자리라 음수면 선언 범위 검사(상태 읽기가 부른다)가 거절한다
 * @details 음수 단계를 받으면 `stepOnce` 가 임계값 목록 밖을 읽었다.
 */
SW_TEST_CASE( GimmickDamageHealthTest, DestructibleStageMustNotBeNegative )
{
    GameObjectManager manager;
    GameObject*       pCover     = manager.createGameObject( hashed_string( "Cover" ) );
    Component*        pComponent = manager.addComponentByName( pCover, hashed_string( "DestructibleComponent" ) );
    SW_REQUIRE_NOT_NULL( pComponent );
    const TypeInfo* pType = pComponent->getCachedTypeInfo();
    SW_REQUIRE_NOT_NULL( pType );
    const PropertyInfo* pStage = pType->findProperty( "_stage" );
    SW_REQUIRE_NOT_NULL( pStage );
    SW_EXPECT_TRUE( PropertyConstraints::isWithinDeclaredRanges( *pType, ObjectAddress{ pComponent } ) );

    *pStage->getValuePointer<int32>( pComponent ) = -1;
    vector<string> listError;
    PropertyConstraints::collectRangeErrors( *pType, ObjectAddress{ pComponent }, "", listError );
    SW_EXPECT_EQUAL( size_t( 1 ), listError.size() );
}

SW_TEST_FILE_END()
