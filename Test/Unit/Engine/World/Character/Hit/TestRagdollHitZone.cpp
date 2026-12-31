// RagdollHitZoneTest: 쉬는 래그돌은 중요도의 간이 단계에서 히트 존 바디를 쥐지 않고, 깨어나거나 가까워지면 다시 쥔다(nogpu, 에셋 없음. 쥘 상태만 본다).
#include "pch.h"

#include "Core/Delegate/Subscription.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"
#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRagdollHitZone )

using namespace sw;

namespace
{
    /** @struct RagdollComponentTestAccess @brief `RagdollComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RagdollComponentTestAccess
    {
        static constexpr const utf8* kIsHitZoneActive = "isHitZoneActive";

        static constexpr const utf8* kIsFinishNeeded  = "isFinishNeeded";
        static constexpr const utf8* kFlinchLayer     = "_flinchLayer";
        static constexpr const utf8* kGettingUp       = "_bGettingUp";

        static bool              isHitZoneActive( const RagdollComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsHitZoneActive ); }
        static bool              isFinishNeeded( const RagdollComponent& self, const SkeletalMeshComponent& unit ) { return test::ReflectedMethod<bool( const SkeletalMeshComponent& )>::call( self, kIsFinishNeeded, unit ); }
        static optional<uint32>& editFlinchLayer( RagdollComponent& self ) { return test::ReflectedFieldRead::edit<optional<uint32>>( self, kFlinchLayer ); }
        static void              setGettingUp( RagdollComponent& self ) { test::ReflectedFieldRead::write( self, kGettingUp, true ); }
    };

    struct RagdollHitZoneTestUtil
    {
        static constexpr float32 kFrameSeconds = 0.1f;
        static constexpr float32 kNearX        = 1.0f;
        static constexpr float32 kFarX         = 50.0f;

        /** @brief 10 m 안은 온전한 단계, 그 밖은 간이 단계인 표입니다. */
        static SignificanceSubsystem::Policy makePolicy()
        {
            SignificanceSubsystem::Policy policy;
            policy._tag = hashed_string( "crowd" );
            policy._table._listTier.push_back( SignificanceTier{} );
            policy._table._listTier.push_back( SignificanceTier{} );
            policy._table._listTier[0]._maxDistance = 10.0f;
            policy._table._listTier[1]._maxDistance = 100.0f;
            return policy;
        }

        /** @brief 자리 컴포넌트(x)와 래그돌을 가진 오브젝트를 만듭니다. */
        static RagdollComponent* createRagdollAt( GameObjectManager& manager, const utf8* pName, float32 x )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( pName ) );
            pObject->addComponent<SceneComponent>()->setLocalPosition( float3{ x, 0.0f, 0.0f } );
            return pObject->addComponent<RagdollComponent>();
        }

        /** @brief 원점에 중요도 원천을 둡니다. */
        static void createSource( GameObjectManager& manager )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( "Source" ) );
            (void)pObject->addComponent<SceneComponent>();
            (void)pObject->addComponent<SignificanceSourceComponent>();
        }

        static void step( GameObjectManager& manager ) { manager.update( GameSeconds{ kFrameSeconds } ); }
    };
    using Util = RagdollHitZoneTestUtil;
} // namespace

/** @brief [RagdollHitZoneTest] 중요도를 고르지 않은 오브젝트는 멀어도 히트 존을 쥔다 — 단계 표가 없는 기존 콘텐츠의 동작이 그대로다 */
SW_TEST_CASE( RagdollHitZoneTest, ObjectWithoutSignificanceKeepsItsHitZone )
{
    GameObjectManager  manager;
    const Subscription subscription = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( Util::makePolicy() );
    Util::createSource( manager );
    const RagdollComponent* const pPlain = Util::createRagdollAt( manager, "Plain", Util::kFarX );
    Util::step( manager );
    SW_EXPECT_TRUE( RagdollComponentTestAccess::isHitZoneActive( *pPlain ) );
}

/**
 * @brief [RagdollHitZoneTest] 간이 단계의 쉬는 래그돌은 히트 존을 놓고, 쓰러지거나 줄 충격이 쌓이거나 가까워지면 다시 쥔다
 * @details 변이: 깨어 있음을 보지 않으면 먼 곳에서 쓰러진 몸이 바디 없이 남고, 단계를 보지 않으면 먼 군중이 모두 바디를 쥔다.
 */
SW_TEST_CASE( RagdollHitZoneTest, RestingRagdollInSimplifiedTierDropsItsHitZone )
{
    GameObjectManager  manager;
    const Subscription subscription = manager.getSubsystem<SignificanceSubsystem>().registerPolicy( Util::makePolicy() );
    Util::createSource( manager );
    RagdollComponent* const pFar = Util::createRagdollAt( manager, "Far", Util::kFarX );
    pFar->getOwner().addComponent<SignificanceComponent>()->setTag( hashed_string( "crowd" ) );
    RagdollComponent* const pNear = Util::createRagdollAt( manager, "Near", Util::kNearX );
    pNear->getOwner().addComponent<SignificanceComponent>()->setTag( hashed_string( "crowd" ) );

    Util::step( manager );
    SW_EXPECT_FALSE( RagdollComponentTestAccess::isHitZoneActive( *pFar ) );
    SW_EXPECT_TRUE( RagdollComponentTestAccess::isHitZoneActive( *pNear ) );

    // 쓰러지면 먼 곳에서도 바디가 선다. 풀 반환으로 서면 다시 놓는다.
    pFar->startRagdoll( float3{}, nullopt );
    SW_EXPECT_TRUE( RagdollComponentTestAccess::isHitZoneActive( *pFar ) );
    SW_EXPECT_TRUE( pFar->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_FALSE( RagdollComponentTestAccess::isHitZoneActive( *pFar ) );

    // 줄 충격이 남아 있는 동안은 쥔다.
    pFar->applyHitReaction( 0u, float3{ 0.0f, 0.0f, 5.0f }, float3{} );
    SW_EXPECT_TRUE( RagdollComponentTestAccess::isHitZoneActive( *pFar ) );
    SW_EXPECT_TRUE( pFar->resetToSpawnState() == SpawnStateReset::Reset );

    pFar->getOwner().getPrimarySceneComponent()->setLocalPosition( float3{ Util::kNearX, 0.0f, 0.0f } );
    Util::step( manager );
    SW_EXPECT_TRUE( RagdollComponentTestAccess::isHitZoneActive( *pFar ) );
}

/**
 * @brief [RagdollHitZoneTest] 게임 스레드 마무리는 애니메이터를 바꿀 일(움찔 레이어 · 기상)이 있을 때만 부른다. 서 있거나 쓰러진 것만으로는 부르지 않는다
 * @details 변이: 깨어 있음으로 물으면 캡처가 이미 가중치를 정한 쓰러진 몸이 빈 마무리를 매 프레임 지난다.
 */
SW_TEST_CASE( RagdollHitZoneTest, RestingRagdollSkipsTheAnimationFinish )
{
    GameObjectManager       manager;
    RagdollComponent* const pRagdoll = Util::createRagdollAt( manager, "Resting", Util::kNearX );
    const auto* const       pUnit    = pRagdoll->getOwner().addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pUnit );
    SW_EXPECT_FALSE( RagdollComponentTestAccess::isFinishNeeded( *pRagdoll, *pUnit ) );

    pRagdoll->startRagdoll( float3{}, nullopt );
    SW_EXPECT_FALSE( RagdollComponentTestAccess::isFinishNeeded( *pRagdoll, *pUnit ) ); // 가중치는 캡처의 몫이다

    RagdollComponentTestAccess::editFlinchLayer( *pRagdoll ) = 0u;
    SW_EXPECT_TRUE( RagdollComponentTestAccess::isFinishNeeded( *pRagdoll, *pUnit ) );
    SW_EXPECT_TRUE( pRagdoll->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_FALSE( RagdollComponentTestAccess::isFinishNeeded( *pRagdoll, *pUnit ) );

    RagdollComponentTestAccess::setGettingUp( *pRagdoll );
    SW_EXPECT_TRUE( RagdollComponentTestAccess::isFinishNeeded( *pRagdoll, *pUnit ) );
}

SW_TEST_FILE_END()
