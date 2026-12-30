// CoopActionComponentTest — 자리를 함께 채워야 끝나는 동작, 돕는 쪽의 자리 맡기(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopActionComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCoopActionComponent )

using namespace sw;

namespace
{
    /** @struct CoopActionComponentTestAccess @brief `CoopActionComponent` 의 비공개 값을 테스트에 엽니다. */
    struct CoopActionComponentTestAccess
    {
        static constexpr const utf8* kCompletedField = "_bCompleted";

        static bool isCompleted( const CoopActionComponent& self ) { return test::ReflectedFieldRead::read<bool>( self, kCompletedField ); }
    };

    /** @brief 자리 둘(원점 · x 3)인 성소와 그 위에 선 폰 둘입니다. */
    struct CoopFixture
    {
        static constexpr const utf8* kRoleField   = "_listRole";
        static constexpr const utf8* kButtonField = "_button";

        GameObjectManager        _manager;
        CoopActionComponent*     _pAction{ nullptr };
        GimmickTriggerComponent* _pTrigger{ nullptr };
        PawnComponent*           _pLead{ nullptr };
        PawnComponent*           _pHelper{ nullptr };

        CoopFixture()
        {
            GameObject* pShrine = _manager.createGameObject( hashed_string( "Shrine" ) );
            pShrine->addComponent<SceneComponent>();
            _pAction  = pShrine->addComponent<CoopActionComponent>();
            _pTrigger = pShrine->addComponent<GimmickTriggerComponent>();
            test::ReflectedFieldRead::write( *_pAction, kRoleField, vector<float3>{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 3.0f, 0.0f, 0.0f } } );
            test::ReflectedFieldRead::write( *_pAction, kButtonField, hashed_string( "Assist" ) );
            _pLead   = spawnPawn( "Lead", 0.0f );
            _pHelper = spawnPawn( "Helper", 3.0f );
            _manager.beginPlay();
        }

        PawnComponent* spawnPawn( const utf8* pName, float32 x )
        {
            GameObject*     pObject = _manager.createGameObject( hashed_string( pName ) );
            SceneComponent* pRoot   = pObject->addComponent<SceneComponent>();
            pRoot->setLocalPosition( float3{ x, 0.0f, 0.0f } );
            PawnComponent* pPawn = pObject->addComponent<PawnComponent>();
            pPawn->setButtonNames( { hashed_string( "Assist" ) } );
            return pPawn;
        }

        /** @brief @p pawn 이 버튼을 @p frameCount 프레임 누르고 있게 합니다. */
        void hold( PawnComponent& pawn, int32 frameCount )
        {
            ControlIntent intent;
            intent.setButton( 0, true );
            IntentTrackControllerComponent* pController = _manager.createGameObject( hashed_string( "Controller" ) )->addComponent<IntentTrackControllerComponent>();
            pController->play( pawn, vector<ControlIntent>( static_cast<size_t>( frameCount ), intent ), false );
        }

        void update( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ 1.0f / 60.0f } );
            }
        }
    };
} // namespace

/** @brief [CoopActionComponentTest] 한 자리만 채우면 끝나지 않고, 시작한 쪽이 있을 때만 돕는 폰이 빈 자리를 맡는다 */
SW_TEST_CASE( CoopActionComponentTest, HelperClaimsTheEmptyRoleOnlyAfterAStart )
{
    CoopFixture                fixture;
    const GameObjectHandle helper = fixture._pHelper->getOwner().getHandle();
    fixture.update( 2 );
    SW_EXPECT_FALSE( fixture._pAction->claimRole( helper ).has_value() );

    fixture.hold( *fixture._pLead, 120 );
    fixture.update( 90 );
    SW_EXPECT_EQUAL( 1, fixture._pAction->getFilledRoleCount() );
    SW_EXPECT_FALSE( CoopActionComponentTestAccess::isCompleted( *fixture._pAction ) );
    const optional<float3> spot = fixture._pAction->claimRole( helper );
    SW_REQUIRE_TRUE( spot.has_value() );
    SW_EXPECT_NEAR( 3.0f, spot->_x, 1e-4f );
}

/** @brief [CoopActionComponentTest] 돕던 폰이 꺼지거나 자리를 내놓으면 다른 폰이 맡는다 */
SW_TEST_CASE( CoopActionComponentTest, RoleReturnsWhenTheHelperLeaves )
{
    CoopFixture                fixture;
    GameObject*            pFirst  = fixture._manager.createGameObject( hashed_string( "First" ) );
    const GameObjectHandle first   = pFirst->getHandle();
    const GameObjectHandle second  = fixture._manager.createGameObject( hashed_string( "Second" ) )->getHandle();
    fixture.hold( *fixture._pLead, 120 );
    fixture.update( 5 );
    SW_REQUIRE_TRUE( fixture._pAction->claimRole( first ).has_value() );
    SW_EXPECT_FALSE( fixture._pAction->claimRole( second ).has_value() );

    pFirst->setActive( false );
    fixture.update( 1 );
    SW_EXPECT_TRUE( fixture._pAction->claimRole( second ).has_value() );

    fixture._pAction->releaseRole( second );
    SW_EXPECT_TRUE( fixture._pAction->claimRole( fixture._pHelper->getOwner().getHandle() ).has_value() );
}

/** @brief [CoopActionComponentTest] 두 자리를 함께 채우고 있으면 끝나고 신호가 들어간다 */
SW_TEST_CASE( CoopActionComponentTest, CompletesWhenEveryRoleIsHeld )
{
    CoopFixture fixture;
    fixture.hold( *fixture._pLead, 120 );
    fixture.hold( *fixture._pHelper, 120 );
    fixture.update( 90 );
    SW_EXPECT_TRUE( CoopActionComponentTestAccess::isCompleted( *fixture._pAction ) );
    SW_EXPECT_EQUAL( 1.0f, fixture._pTrigger->getSignal() );
}

SW_TEST_FILE_END()
