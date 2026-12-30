// HidingSpotTest — 숨는 곳: 들어가면 숨음 태그, 나오면 뗌. 걸어 나가거나 숨는 곳이 사라져도 태그가 남지 않는다(nogpu).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HidingSpotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestHidingSpot )

using namespace sw;

namespace
{
    /** @struct SmartObjectComponentTestAccess @brief `SmartObjectComponent` 의 비공개 값을 테스트에 엽니다. */
    struct SmartObjectComponentTestAccess
    {
        static constexpr const utf8* kClaimantField = "_listClaimant";
        static constexpr const utf8* kMutexField = "_mutex";

        static int32 countFreeSlots( const SmartObjectComponent& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) }; // 원래 `mutable` 인 칸이다
            return VectorUtil::countBy<&GameObjectHandle::isValid>( test::ReflectedFieldRead::readReference<vector<GameObjectHandle>>( self, kClaimantField ), false );
        }
    };

    /** @brief 슬롯 하나인 사물함과 그 앞의 플레이어입니다. */
    struct HidingSpotFixture
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;

        GameObjectManager    _manager;
        GameObject*          _pLocker{ nullptr };
        GameObject*          _pPlayer{ nullptr };
        HidingSpotComponent* _pSpot{ nullptr };

        HidingSpotFixture()
            : _pLocker{ _manager.createGameObject( hashed_string( "Locker" ) ) }
        {
            (void)_pLocker->addComponent<SceneComponent>();
            SmartObjectDef     smart;
            SmartObjectSlotDef slot;
            slot._tags.addTag( "Activity.Hide"_tag );
            smart._id = hashed_string( "locker" );
            smart._listSlot.push_back( slot );
            _pLocker->addComponent<SmartObjectComponent>()->setDefinition( smart );
            InteractionDef     def;
            InteractionStepDef step;
            def._id          = hashed_string( "hide" );
            def._maxDistance = 2.0f;
            def._listStep.push_back( step );
            _pLocker->addComponent<InteractableComponent>()->setDefinition( def );
            _pSpot   = _pLocker->addComponent<HidingSpotComponent>();
            _pPlayer = _manager.createGameObject( hashed_string( "Player" ) );
            (void)_pPlayer->addComponent<SceneComponent>();
            _manager.beginPlay();
        }
    };
} // namespace

/** @brief [HidingSpotTest] 숨은 채 걸어 나가면 저절로 나온다 — 자리도 비고 다시 숨을 수 있다 */
SW_TEST_CASE( HidingSpotTest, WalkingAwayLeavesTheSpot )
{
    HidingSpotFixture fixture;
    SW_REQUIRE_TRUE( fixture._pSpot->enter( *fixture._pPlayer ) );
    fixture._manager.update( GameSeconds{ fixture.kFrame } );
    SW_EXPECT_TRUE( HidingSpotComponent::isHidden( *fixture._pPlayer ) ); // 자리에 있으면 그대로다
    fixture._pPlayer->getPrimarySceneComponent()->setWorldPosition( float3{ 10.0f, 0.0f, 0.0f } );
    fixture._manager.update( GameSeconds{ fixture.kFrame } );
    SW_EXPECT_FALSE( HidingSpotComponent::isHidden( *fixture._pPlayer ) );
    SW_EXPECT_EQUAL( 1, SmartObjectComponentTestAccess::countFreeSlots( *fixture._pLocker->getComponent<SmartObjectComponent>() ) );
    SW_EXPECT_FALSE( fixture._pSpot->exit( *fixture._pPlayer ) );
    SW_EXPECT_TRUE( fixture._pSpot->enter( *fixture._pPlayer ) );
}

/** @brief [HidingSpotTest] 숨는 곳이 사라지면(부서짐 · 스트리밍) 숨었던 쪽은 나온 것이다 */
SW_TEST_CASE( HidingSpotTest, DestroyedSpotRevealsItsOccupant )
{
    HidingSpotFixture fixture;
    SW_REQUIRE_TRUE( fixture._pSpot->enter( *fixture._pPlayer ) );
    fixture._manager.destroyGameObject( fixture._pLocker );
    fixture._manager.update( GameSeconds{ fixture.kFrame } );
    fixture._manager.update( GameSeconds{ fixture.kFrame } );
    SW_EXPECT_FALSE( HidingSpotComponent::isHidden( *fixture._pPlayer ) );
}

SW_TEST_FILE_END()
