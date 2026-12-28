#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/LaserRedirectComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLaserRedirect )

namespace
{
    /** @brief +Z 로 쏜 광선은 큐브에, +X 로 쏜 광선은 `_bWall` 일 때만 벽에 맞습니다. */
    struct CubeThenWallQuery final : sw::IRaycastQuery
    {
        uint64 _cubeID{ 0 };
        bool       _bWall{ false };

        bool raycast( const sw::float3& from, const sw::float3& to, sw::PhysicsLayerMask, uint64, sw::WorldRayHit& outHit ) const override
        {
            const sw::float3 delta = to - from;
            outHit                 = sw::WorldRayHit{};
            outHit._fraction       = 0.5f;
            if ( delta._z > delta._x )
            {
                outHit._objectID = _cubeID;
                return true;
            }
            return _bWall;
        }
    };
} // namespace

SW_TEST_CASE( LaserRedirectTest, CubeTurnsTheBeamTowardItsForward )
{
    sw::GameObjectManager manager;
    sw::GameObject* const pCube = manager.createGameObject( sw::hashed_string( "Cube" ) );
    pCube->addComponent<sw::SceneComponent>()->setLocalRotation( sw::float3{ 0.0f, sw::MathUtil::kPi * 0.5f, 0.0f } );
    (void)pCube->addComponent<sw::LaserRedirectComponent>();

    CubeThenWallQuery query;
    query._cubeID = pCube->getObjectID();
    const sw::float3 forward{ 0.0f, 0.0f, 1.0f };
    SW_EXPECT_FALSE( sw::LaserRedirectComponent::traceBlocked( query, manager, sw::float3{}, forward, 10.0f, 0 ) );
    query._bWall = true;
    SW_EXPECT_TRUE( sw::LaserRedirectComponent::traceBlocked( query, manager, sw::float3{}, forward, 10.0f, 0 ) );
}

SW_TEST_FILE_END()
