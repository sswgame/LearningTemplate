// SceneWatchesTest — 씬 감시 값(`Scene.*`, Dev/Tools/Diagnostics/SceneWatches.cpp).
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSceneWatches )

using namespace sw;

namespace
{
    /** @brief 씬 컴포넌트 하나를 가진 오브젝트 하나를 @p x 에 둔 매니저의 `Scene.TransformHash` 를 읽습니다. 읽지 못하면 false 입니다. */
    [[nodiscard]] bool readTransformHash( const AutomationWatchRegistration& watch, float32 x, float64& outHash )
    {
        GameObjectManager manager;
        GameObject* const pObject = manager.createGameObject( hashed_string( "HashTarget" ) );
        SceneComponent*   pScene  = pObject != nullptr ? pObject->addComponent<SceneComponent>() : nullptr;
        if ( pScene == nullptr )
            return false;
        pScene->setLocalPosition( float3{ x, 0.0f, 0.0f } );
        AutomationWatchValue value;
        if ( AutomationWatchRegistry::read( watch, AutomationWatchQuery::make( &manager, {}, {} ), value ) == false )
            return false;
        outHash = value._number;
        return true;
    }
} // namespace

/**
 * @brief [SceneWatchesTest] 1 mm 칸이 int64 를 넘는 위치도 미정의 변환 없이 끝값으로 묶여, 양 · 음의 먼 위치가 다른 해시를 낸다
 * @details 고치기 전에는 두 값 모두 int64 로 넘치는 변환이었다(x64 에서는 둘 다 같은 최솟값이 되어 해시가 같았다).
 */
SW_TEST_CASE( SceneWatchesTest, FarPositionsSaturateInsteadOfOverflowing )
{
    const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( "Scene.TransformHash" );
    SW_REQUIRE_NOT_NULL( pWatch );
    float64 farPositive = 0.0;
    float64 farNegative = 0.0;
    SW_REQUIRE_TRUE( readTransformHash( *pWatch, 1.0e30f, farPositive ) );
    SW_REQUIRE_TRUE( readTransformHash( *pWatch, -1.0e30f, farNegative ) );
    SW_EXPECT_TRUE( farPositive != farNegative );
    // 범위 안 위치는 예전 계산 그대로다. 같은 위치는 같은 해시다.
    float64 first  = 0.0;
    float64 second = 0.0;
    SW_REQUIRE_TRUE( readTransformHash( *pWatch, 12.5f, first ) );
    SW_REQUIRE_TRUE( readTransformHash( *pWatch, 12.5f, second ) );
    SW_EXPECT_EQUAL( first, second );
}

SW_TEST_FILE_END()
