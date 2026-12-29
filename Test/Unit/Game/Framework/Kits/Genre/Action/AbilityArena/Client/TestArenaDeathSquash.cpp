#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Client/ArenaSquashOnDeathComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestArenaDeathSquash )

using namespace sw;

namespace
{
    /** @struct ArenaSquashOnDeathComponentTestAccess @brief `ArenaSquashOnDeathComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ArenaSquashOnDeathComponentTestAccess
    {
        static constexpr const utf8* kSquash = "squash";

        static void squash( ArenaSquashOnDeathComponent& self, float32 remainRatio ) { test::ReflectedMethod<void( float32 )>::call( self, kSquash, remainRatio ); }
    };
} // namespace

/** @brief [ArenaDeathSquashTest] 쓰러진 몸은 스폰 크기에서 높이만 줄고(줄인 크기에서 다시 줄지 않는다), 풀에 돌아가면 스폰 크기다 */
SW_TEST_CASE( ArenaDeathSquashTest, SquashShrinksFromTheSpawnScaleAndResets )
{
    GameObjectManager manager;
    GameObject*       pBody = manager.createGameObject( hashed_string( "ArenaGrunt" ) );
    SW_REQUIRE_NOT_NULL( pBody );
    MeshComponent*             pMesh   = pBody->addComponent<MeshComponent>();
    ArenaSquashOnDeathComponent* pSquash = pBody->addComponent<ArenaSquashOnDeathComponent>();
    SW_REQUIRE_TRUE( pMesh != nullptr && pSquash != nullptr );
    pMesh->setLocalScale( float3{ 2.0f, 2.0f, 2.0f } );

    ArenaSquashOnDeathComponentTestAccess::squash( *pSquash, 0.5f );
    ArenaSquashOnDeathComponentTestAccess::squash( *pSquash, 0.25f );
    SW_EXPECT_EQUAL( 2.0f, pMesh->getLocalScale()._x );
    SW_EXPECT_EQUAL( 0.5f, pMesh->getLocalScale()._y );

    SW_EXPECT_TRUE( pSquash->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_EQUAL( 2.0f, pMesh->getLocalScale()._y );
}

SW_TEST_FILE_END()
