// MarkComponentTest — 태그한 대상의 윤곽(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Mark/MarkComponent.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

SW_TEST_FILE_BEGIN( TestMarkComponent )

using namespace sw;

namespace
{
    /** @struct MarkComponentTestAccess @brief `MarkComponent` 의 비공개 값을 테스트에 엽니다. */
    struct MarkComponentTestAccess
    {
        static constexpr const utf8* kBoardField = "_board";
        static constexpr const utf8* kOutlinedField = "_listOutlined";
        static constexpr const utf8* kTeamMarkField = "_listTeamMark";

        static int32 countMarks( const MarkComponent& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<PingBoard>( self, kBoardField ).getMarks().size() ); }
        static int32 countOutlined( const MarkComponent& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<GameObjectHandle>>( self, kOutlinedField ).size() ); }
        static int32 countTeamMarks( const MarkComponent& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<CoopPing>>( self, kTeamMarkField ).size() ); }
    };
} // namespace

/** @brief [MarkComponentTest] 대상이 있는 표식은 그 메시에 벽 너머 윤곽을 걸고, 만료되면 지운다 */
SW_TEST_CASE( MarkComponentTest, TaggedTargetIsOutlinedUntilTheMarkExpires )
{
    GameObjectManager manager;
    GameObject* const pOwner  = manager.createGameObject( hashed_string( "Owner" ) );
    GameObject* const pTarget = manager.createGameObject( hashed_string( "Target" ) );
    MarkComponent* const pMarks = pOwner->addComponent<MarkComponent>();
    MeshComponent* const pMesh  = pTarget->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMarks );
    SW_REQUIRE_NOT_NULL( pMesh );
    manager.mergePendingAdds();
    manager.beginPlay();

    SW_REQUIRE_TRUE( pMarks->markAt( PingType::Enemy, float3{}, pTarget->getHandle() ) );
    SW_EXPECT_TRUE( pMesh->getHighlight()._style == InstanceHighlightStyle::OccludedOutline );

    // 수명(기본 10 초)이 지나면 윤곽도 걷힌다
    for ( uint32 frame = 0; frame < 12; ++frame )
    {
        manager.update( GameSeconds{ 1.0f } );
    }
    SW_EXPECT_EQUAL( 0, MarkComponentTestAccess::countMarks( *pMarks ) );
    SW_EXPECT_TRUE( pMesh->getHighlight() == InstanceHighlight{} );
}

/** @brief [MarkComponentTest] 협동 파티의 클라이언트는 표식을 자기 보드에 세우지 않고 서버에 청하며, 돌아온 팀 표식을 그린다 */
SW_TEST_CASE( MarkComponentTest, CoopClientAsksTheServerAndDrawsTeamMarks )
{
    GameObjectManager             manager;
    const SceneNetLinkTestBinding clientLink{ manager, NetPeerRole::Client };
    CoopGroupComponent* const     pGroup = manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
    MarkComponent* const          pMarks = manager.createGameObject( hashed_string( "Owner" ) )->addComponent<MarkComponent>();
    SW_REQUIRE_NOT_NULL( pGroup );
    SW_REQUIRE_NOT_NULL( pMarks );
    manager.mergePendingAdds();
    manager.beginPlay();

    SW_REQUIRE_TRUE( pMarks->markAt( PingType::Danger, float3{ 1.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( 0, MarkComponentTestAccess::countMarks( *pMarks ) );
    vector<CoopPing> listSent;
    pGroup->takeOutgoingMarks( listSent );
    SW_EXPECT_TRUE( listSent.size() == 1 && listSent[0]._type == PingType::Danger );

    pGroup->setReplicatedMarks( listSent );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 틱 뒤에 만든 표시 오브젝트가 다음 틱에 이름 조회에 선다
    SW_EXPECT_EQUAL( 1, MarkComponentTestAccess::countTeamMarks( *pMarks ) );
    SW_EXPECT_TRUE( manager.findGameObjectByName( hashed_string( "PingMark" ) ) != nullptr );
}

/** @brief [MarkComponentTest] 협동 파티의 클라이언트는 청한 대상을 기억하고, 도배 간격 안의 요청은 보내지 않는다 */
SW_TEST_CASE( MarkComponentTest, CoopClientRemembersWhatItAskedFor )
{
    GameObjectManager             manager;
    const SceneNetLinkTestBinding clientLink{ manager, NetPeerRole::Client };
    CoopGroupComponent* const     pGroup  = manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
    MarkComponent* const          pMarks  = manager.createGameObject( hashed_string( "Owner" ) )->addComponent<MarkComponent>();
    GameObject* const             pTarget = manager.createGameObject( hashed_string( "Target" ) );
    SW_REQUIRE_NOT_NULL( pGroup );
    SW_REQUIRE_NOT_NULL( pMarks );
    SW_REQUIRE_NOT_NULL( pTarget );
    manager.mergePendingAdds();
    manager.beginPlay();

    SW_REQUIRE_TRUE( pMarks->markAt( PingType::Enemy, float3{}, pTarget->getHandle() ) );
    SW_EXPECT_TRUE( pMarks->hasTargetMark( pTarget->getHandle() ) );
    SW_EXPECT_TRUE( pMarks->markAt( PingType::Danger, float3{} ) == false );
    vector<CoopPing> listSent;
    pGroup->takeOutgoingMarks( listSent );
    SW_EXPECT_TRUE( listSent.size() == 1 );
}

/** @brief [MarkComponentTest] 리슨 서버 호스트의 표식은 협동 파티의 목록에 오르고, 호스트 화면에는 한 번만 그린다 */
SW_TEST_CASE( MarkComponentTest, CoopHostPublishesItsMarks )
{
    GameObjectManager         manager;
    CoopGroupComponent* const pGroup = manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
    MarkComponent* const      pMarks = manager.createGameObject( hashed_string( "Owner" ) )->addComponent<MarkComponent>();
    SW_REQUIRE_NOT_NULL( pGroup );
    SW_REQUIRE_NOT_NULL( pMarks );
    manager.mergePendingAdds();
    manager.beginPlay();

    SW_REQUIRE_TRUE( pMarks->markAt( PingType::Danger, float3{ 1.0f, 0.0f, 0.0f } ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1, MarkComponentTestAccess::countMarks( *pMarks ) );
    SW_EXPECT_EQUAL( 0, MarkComponentTestAccess::countTeamMarks( *pMarks ) );
    SW_EXPECT_TRUE( pGroup->collectMarks().size() == 1 );
}

/** @brief [MarkComponentTest] 대상이 실린 팀 표식은 동료 화면에서도 윤곽을 걸고, 거두면 지운다 */
SW_TEST_CASE( MarkComponentTest, TeamMarkOutlinesItsTarget )
{
    GameObjectManager             manager;
    const SceneNetLinkTestBinding clientLink{ manager, NetPeerRole::Client };
    CoopGroupComponent* const     pGroup  = manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
    MarkComponent* const          pMarks  = manager.createGameObject( hashed_string( "Owner" ) )->addComponent<MarkComponent>();
    GameObject* const             pTarget = manager.createGameObject( hashed_string( "Target" ) );
    MeshComponent* const          pMesh   = pTarget->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pGroup );
    SW_REQUIRE_NOT_NULL( pMarks );
    SW_REQUIRE_NOT_NULL( pMesh );
    manager.mergePendingAdds();
    manager.beginPlay();

    pGroup->setReplicatedMarks( { CoopPing{ float3{}, PingType::Enemy, pTarget->getHandle() } } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1, MarkComponentTestAccess::countOutlined( *pMarks ) );
    SW_EXPECT_TRUE( pMesh->getHighlight()._style == InstanceHighlightStyle::OccludedOutline );

    pGroup->setReplicatedMarks( {} );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 0, MarkComponentTestAccess::countOutlined( *pMarks ) );
    SW_EXPECT_TRUE( pMesh->getHighlight() == InstanceHighlight{} );
}

SW_TEST_FILE_END()
