// CharacterMoveHistoryTest — 캐릭터 이동 디버거의 스텝 기록(nogpu): 캐릭터마다 최근 스텝만 남고, 캐릭터가 오브젝트에서 떨어지면 그 기록을 놓는다.
#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Dev/Tools/World/Interface/CharacterMoveHistorySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCharacterMoveHistorySubsystem )

using namespace sw;

namespace
{
    /** @struct CharacterMoveHistorySubsystemTestAccess @brief `CharacterMoveHistorySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CharacterMoveHistorySubsystemTestAccess
    {
        static constexpr const utf8* kRemoveCharacter = "removeCharacter";
        static constexpr const utf8* kRecord = "record";

        static void removeCharacter( CharacterMoveHistorySubsystem& self, const CharacterControllerComponent& character ) { test::ReflectedMethod<void( const CharacterControllerComponent& )>::call( self, kRemoveCharacter, character ); }
        static void record( CharacterMoveHistorySubsystem& self, const CharacterControllerComponent& character, const float3& stepVelocity, const PhysicsCharacterState3D& result ) { test::ReflectedMethod<void( const CharacterControllerComponent&, const float3&, const PhysicsCharacterState3D& )>::call( self, kRecord, character, stepVelocity, result ); }
    };

    /** @brief X 속도가 @p stepNumber 인 스텝 하나를 @p history 에 적습니다(순서를 X 로 읽는다). */
    void recordStep( CharacterMoveHistorySubsystem& history, const CharacterControllerComponent& character, uint32 stepNumber )
    {
        CharacterMoveHistorySubsystemTestAccess::record( history, character, float3{ static_cast<float32>( stepNumber ), 0.0f, 0.0f }, PhysicsCharacterState3D{} );
    }
} // namespace

/** @brief [CharacterMoveHistoryTest] 캐릭터마다 최근 `kCapacity` 스텝을 오래된 것부터 돌려주고, 게임 인스턴스 경계에서 비운다 */
SW_TEST_CASE( CharacterMoveHistoryTest, KeepsTheLatestStepsPerCharacter )
{
    CharacterMoveHistorySubsystem history; // 엔진 것과 따로 선 기록 — 다른 케이스가 적은 것과 섞이지 않는다
    GameObjectManager             manager;
    GameObject* const             pFirst  = manager.createGameObject( hashed_string( "Moving" ) );
    GameObject* const             pSecond = manager.createGameObject( hashed_string( "Standing" ) );
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr );
    CharacterControllerComponent* const pFirstCharacter  = pFirst->addComponent<CharacterControllerComponent>();
    CharacterControllerComponent* const pSecondCharacter = pSecond->addComponent<CharacterControllerComponent>();
    SW_REQUIRE_TRUE( pFirstCharacter != nullptr && pSecondCharacter != nullptr );

    vector<CharacterMoveHistorySubsystem::MoveRecord> listRecord;
    history.collect( *pFirstCharacter, listRecord );
    SW_EXPECT_TRUE( listRecord.empty() );
    SW_EXPECT_NULL( history.findGameInstanceStateName() );

    static constexpr uint32 kStepCount = CharacterMoveHistorySubsystem::kCapacity + 3;
    for ( uint32 stepNumber = 0; stepNumber < kStepCount; ++stepNumber )
    {
        recordStep( history, *pFirstCharacter, stepNumber );
    }
    history.collect( *pFirstCharacter, listRecord );
    SW_REQUIRE_EQUAL( static_cast<size_t>( CharacterMoveHistorySubsystem::kCapacity ), listRecord.size() );
    SW_EXPECT_NEAR( 3.0f, listRecord.front()._stepVelocity._x, 0.0f ); // 앞의 셋은 밀려났다
    SW_EXPECT_NEAR( static_cast<float32>( kStepCount - 1 ), listRecord.back()._stepVelocity._x, 0.0f );
    SW_EXPECT_NOT_NULL( history.findGameInstanceStateName() );

    history.collect( *pSecondCharacter, listRecord ); // 적은 적 없는 캐릭터는 다른 캐릭터의 기록을 받지 않는다
    SW_EXPECT_TRUE( listRecord.empty() );

    CharacterMoveHistorySubsystemTestAccess::removeCharacter( history, *pSecondCharacter ); // 기록이 없는 캐릭터를 놓아도 남의 기록은 그대로다
    history.collect( *pFirstCharacter, listRecord );
    SW_EXPECT_EQUAL( static_cast<size_t>( CharacterMoveHistorySubsystem::kCapacity ), listRecord.size() );
    CharacterMoveHistorySubsystemTestAccess::removeCharacter( history, *pFirstCharacter );
    history.collect( *pFirstCharacter, listRecord );
    SW_EXPECT_TRUE( listRecord.empty() );

    recordStep( history, *pFirstCharacter, 0 );
    history.resetGameInstanceState( GameInstanceBoundary::Ended );
    history.collect( *pFirstCharacter, listRecord );
    SW_EXPECT_TRUE( listRecord.empty() );
    SW_EXPECT_NULL( history.findGameInstanceStateName() );
}

/** @brief [CharacterMoveHistoryTest] 캐릭터 컴포넌트를 떼면 엔진 창구가 그 기록을 놓는다 — 스폰과 제거를 되풀이하는 판에서 사라진 캐릭터의 고리가 판이 끝날 때까지 쌓였다 */
SW_TEST_CASE( CharacterMoveHistoryTest, UnregisteredCharacterLeavesNoRecord )
{
    CharacterMoveHistorySubsystem& history = engine::EngineScopeUtil::getSubsystem<CharacterMoveHistorySubsystem>();
    history.resetGameInstanceState( GameInstanceBoundary::Ended ); // 앞 케이스가 남긴 진단 기록을 비우고 시작한다
    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Summoned" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    CharacterControllerComponent* const pCharacter = pObject->addComponent<CharacterControllerComponent>();
    SW_REQUIRE_NOT_NULL( pCharacter );

    recordStep( history, *pCharacter, 1 );
    SW_EXPECT_NOT_NULL( history.findGameInstanceStateName() );
    SW_REQUIRE_TRUE( pObject->removeComponent( pCharacter ) );
    SW_EXPECT_NULL( history.findGameInstanceStateName() );
}

SW_TEST_FILE_END()
