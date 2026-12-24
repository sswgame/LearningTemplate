// MarkComponentTest — 태그한 대상의 윤곽(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Mark/MarkComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMarkComponent )

using namespace sw;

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

    SW_REQUIRE_TRUE( pMarks->markAt( MarkKind::Enemy, float3{}, pTarget->getHandle() ) );
    SW_EXPECT_TRUE( pMesh->getHighlight()._style == InstanceHighlightStyle::OccludedOutline );

    // 수명(기본 10 초)이 지나면 윤곽도 걷힌다
    for ( uint32 frame = 0; frame < 12; ++frame )
    {
        manager.update( GameSeconds{ 1.0f } );
    }
    SW_EXPECT_EQUAL( 0, pMarks->countMarks() );
    SW_EXPECT_TRUE( pMesh->getHighlight() == InstanceHighlight{} );
}

SW_TEST_FILE_END()
