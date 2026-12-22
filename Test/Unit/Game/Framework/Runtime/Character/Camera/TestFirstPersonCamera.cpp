// FirstPersonCameraTest — 1인칭 카메라의 상태 바이트 읽기(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFirstPersonCamera )

using namespace sw;

/**
 * @brief [FirstPersonCameraTest] 끝이 잘린 상태 바이트는 거절하고, 앞 칸(눈 자리)만 읽힌 채 남지 않고 읽기 전 값으로 돌아간다
 */
SW_TEST_CASE( FirstPersonCameraTest, TruncatedStateLeavesEyeUntouched )
{
    GameObjectManager manager;
    GameObject*       pViewer = manager.createGameObject( hashed_string( "Viewer" ) );
    SW_REQUIRE_NOT_NULL( pViewer );
    FirstPersonCameraComponent* pCamera = pViewer->addComponent<FirstPersonCameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );

    pCamera->setEyePosition( float3{ 1.0f, 2.0f, 3.0f } );
    Archive written;
    pCamera->writeState( written );

    pCamera->setEyePosition( float3{ 7.0f, 8.0f, 9.0f } );
    Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( pCamera->readState( truncated ) );
    SW_EXPECT_EQUAL( 7.0f, pCamera->getEyePosition()._x );
    SW_EXPECT_EQUAL( 9.0f, pCamera->getEyePosition()._z );
}

SW_TEST_FILE_END()
