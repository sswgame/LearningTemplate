#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawPursuitComponent.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawWitnessComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/StealthObserverComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Stealth/StealthObserverComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestLawPursuit )

// LawPursuitTest — 추적 세력을 단계 수만큼 내보내고, 쓰러지면 예비를 보내고, 거둔다.

using namespace sw;

namespace
{
    /** @struct LawPursuitComponentTestAccess @brief `LawPursuitComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LawPursuitComponentTestAccess
    {
        static constexpr const utf8* kSentCountField = "_sentCount";

        static int32 getSentCount( const LawPursuitComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kSentCountField ); }
    };

    GameObject* makeUnit( GameObjectManager& manager, const utf8* pName )
    {
        GameObject* pUnit = manager.createGameObject( hashed_string{ pName } );
        if ( pUnit == nullptr || pUnit->addComponent<SceneComponent>() == nullptr )
            return nullptr;
        if ( pUnit->addComponent<StealthObserverComponent>() == nullptr )
            return nullptr;
        pUnit->setActive( false );
        return pUnit;
    }
} // namespace

SW_TEST_CASE( LawPursuitTest, SendsReservesAndRecalls )
{
    GameObjectManager manager;
    GameObject*       pPost   = manager.createGameObject( hashed_string{ "Post" } );
    GameObject*       pFirst  = makeUnit( manager, "First" );
    GameObject*       pSecond = makeUnit( manager, "Second" );
    const bool        bPlaced = pPost != nullptr && pFirst != nullptr && pSecond != nullptr;
    SW_REQUIRE_TRUE( bPlaced );
    SW_REQUIRE_NOT_NULL( pPost->addComponent<SceneComponent>() );
    pPost->getPrimarySceneComponent()->setWorldPosition( float3{ 5.0f, 0.0f, 0.0f } );
    LawPursuitComponent* pPursuit = pPost->addComponent<LawPursuitComponent>();
    SW_REQUIRE_NOT_NULL( pPursuit );
    test::ReflectedFieldRead::write( *pPursuit, "_listUnit", vector<hashed_string>{ hashed_string{ "First" }, hashed_string{ "Second" } } );

    const float3 target{ 20.0f, 0.0f, 0.0f };
    pPursuit->update( manager, 1, target, true );
    SW_EXPECT_EQUAL( 1, LawPursuitComponentTestAccess::getSentCount( *pPursuit ) );
    SW_EXPECT_TRUE( pFirst->isActiveSelf() );
    SW_EXPECT_FALSE( pSecond->isActiveSelf() );
    SW_EXPECT_NEAR( 5.0f, pFirst->getPrimarySceneComponent()->getWorldPosition()._x, MathUtil::kLooseEpsilon );
    SW_EXPECT_TRUE( pFirst->getComponent<StealthObserverComponent>()->getAwareness()._stage == AwarenessLevel::Searching );

    pFirst->addTag( TargetFilter::getDeadTag() ); // 쓰러진 추적자 대신 예비가 나간다
    pPursuit->update( manager, 1, target, true );
    SW_EXPECT_TRUE( pSecond->isActiveSelf() );
    SW_EXPECT_EQUAL( 1, LawPursuitComponentTestAccess::getSentCount( *pPursuit ) );

    pPursuit->update( manager, 0, target, false );
    SW_EXPECT_EQUAL( 0, LawPursuitComponentTestAccess::getSentCount( *pPursuit ) );
    SW_EXPECT_FALSE( pSecond->isActiveSelf() );
}

SW_TEST_CASE( LawPursuitTest, DisabledObserverIsNoWitnessAndDoesNotChase )
{
    GameObjectManager manager;
    GameObject*       pGuard = manager.createGameObject( hashed_string{ "Guard" } );
    SW_REQUIRE_NOT_NULL( pGuard );
    SW_REQUIRE_NOT_NULL( pGuard->addComponent<SceneComponent>() );
    SW_REQUIRE_NOT_NULL( pGuard->addComponent<LawWitnessComponent>() );
    StealthObserverComponent* pObserver = pGuard->addComponent<StealthObserverComponent>();
    SW_REQUIRE_NOT_NULL( pObserver );

    vector<LawWitness> listWitness;
    LawWitnessComponent::collect( manager, listWitness );
    SW_EXPECT_EQUAL( size_t{ 1 }, listWitness.size() );

    StealthObserverComponentTestAccess::disable( *pObserver );
    pObserver->chase( float3{ 3.0f, 0.0f, 0.0f } );
    LawWitnessComponent::collect( manager, listWitness );
    SW_EXPECT_TRUE( listWitness.empty() );
    SW_EXPECT_TRUE( pObserver->getAwareness()._stage == AwarenessLevel::Unaware );
}

SW_TEST_FILE_END()
