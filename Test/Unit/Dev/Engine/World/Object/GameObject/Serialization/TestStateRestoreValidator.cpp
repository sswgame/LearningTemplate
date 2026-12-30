// StateRestoreValidatorTest — 복원 검사의 개발 구현이 런타임의 표(`EngineDevTable::_stateRestore`)에 걸려 있고, 다시 세우기 · 시작이 바꾼 상태를 알리는지(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/Serialization/IStateRestoreValidator.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/ScopedSceneStateRegistration.h"

SW_TEST_FILE_BEGIN( TestStateRestoreValidator )

using namespace sw;

/** @brief [StateRestoreValidatorTest] 다시 세우기 앞뒤 바이트가 다르면 오류 하나, 같으면 조용하다. 검사가 꺼진 구성에서는 구현이 걸리지 않는다 */
SW_TEST_CASE( StateRestoreValidatorTest, ChangedBytesAreReported )
{
    SW_EXPECT_EQUAL( build::kDoChecks, EngineDevTable::s_table._stateRestore.get() != nullptr );
    GameObjectManager           manager;
    const SceneComponent* const pFirst  = manager.createGameObject( hashed_string( "First" ) )->addComponent<SceneComponent>();
    const SceneComponent* const pSecond = manager.createGameObject( hashed_string( "Second" ) )->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr );
    // 겹친 다시 세우기 — 앞 바이트는 컴포넌트마다 따로다
    SW_DEV_CALL( _stateRestore, onRestoreNotifyStarted( *pFirst, vector<uint8>{ 1 } ) );
    SW_DEV_CALL( _stateRestore, onRestoreNotifyStarted( *pSecond, vector<uint8>{ 2 } ) );
    SW_DEV_CALL( _stateRestore, onRestoreNotifyFinished( *pFirst, vector<uint8>{ 1 } ) );
    if constexpr ( build::kDoChecks )
        SW_EXPECT_LOG( "GameMode.StateRestoreOverwroteState" );
    SW_DEV_CALL( _stateRestore, onRestoreNotifyFinished( *pSecond, vector<uint8>{ 3 } ) );
}

/** @brief [StateRestoreValidatorTest] 시작을 받지 못한 끝은 견주지 않는다(복원 도중에 구현이 걸린 경우) */
SW_TEST_CASE( StateRestoreValidatorTest, FinishWithoutStartIsIgnored )
{
    GameObjectManager           manager;
    const SceneComponent* const pScene = manager.createGameObject( hashed_string( "Restored" ) )->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pScene );
    SW_DEV_CALL( _stateRestore, onRestoreNotifyFinished( *pScene, vector<uint8>{ 1 } ) );
}

/** @brief [StateRestoreValidatorTest] 다시 입힌 파생 몸의 상태가 읽은 것과 같으면 조용하고, 다르면 오류를 남긴다 */
SW_TEST_CASE( StateRestoreValidatorTest, DerivedStateThatDoesNotComeBackIsReported )
{
    const test::ScopedSceneStateRegistration codec;
    GameObjectManager                        manager;
    GameObject* const                        pObject = manager.createGameObject( hashed_string( "Spawned" ) );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SceneComponent>() );
    vector<uint8> savedBytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( *pObject, savedBytes ) );
    SW_DEV_CALL( _stateRestore, onDerivedStateRestored( *pObject, savedBytes ) );
    if constexpr ( build::kDoChecks )
        SW_EXPECT_LOG( "GameObjectManager.DerivedStateOverwritten" );
    SW_DEV_CALL( _stateRestore, onDerivedStateRestored( *pObject, vector<uint8>{} ) ); // 읽은 상태가 비었다 — 지금 상태와 다르다
}

SW_TEST_FILE_END()
