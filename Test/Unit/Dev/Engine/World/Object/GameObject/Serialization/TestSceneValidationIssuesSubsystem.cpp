// SceneValidationIssuesTest — 월드(씬)마다 하나 있는 검증 결과 표(`SceneValidationIssuesSubsystem`): 오브젝트 검증이 출처 결과를 바꾸고, 파괴 · 씬 비우기가 결과를 지운다.
#include "pch.h"

#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSceneValidationIssues )
using namespace sw;

namespace
{
    /** @struct SceneValidationIssuesSubsystemTestAccess @brief `SceneValidationIssuesSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneValidationIssuesSubsystemTestAccess
    {
        static constexpr const utf8* kScannedIssueCountField = "_scannedIssueCount";

        static const DevCounter& getScannedIssueCount( const SceneValidationIssuesSubsystem& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kScannedIssueCountField ); }
    };

    /** @brief 출처 @p sourceID 의 결과 하나입니다(검증 함수 없이 표를 채운다). */
    sw::vector<sw::ValidationIssue> makeIssues( const uint64 sourceID )
    {
        sw::ValidationIssue issue;
        issue._message  = "speed must be positive";
        issue._sourceID = sourceID;
        issue._severity = sw::LogLevel::Error;
        return { issue };
    }
} // namespace

/**
 * @brief [SceneValidationIssuesTest] 검증 결과가 없는 오브젝트를 다시 검증하면 표에서 그 오브젝트의 결과만 빠진다(인스펙터가 고친 뒤의 길)
 */
SW_TEST_CASE( SceneValidationIssuesTest, ReportReplacesTheObjectIssues )
{
    sw::GameObjectManager   manager;
    sw::SceneValidationIssuesSubsystem& issueLog = manager.getSubsystem<sw::SceneValidationIssuesSubsystem>();
    sw::GameObject*         pFixed   = manager.createGameObject( sw::hashed_string( "FixedMover" ) );
    sw::GameObject*         pKept    = manager.createGameObject( sw::hashed_string( "KeptMover" ) );
    SW_REQUIRE_NOT_NULL( pFixed );
    SW_REQUIRE_NOT_NULL( pKept );
    issueLog.replaceIssues( pFixed->getObjectID(), makeIssues( pFixed->getObjectID() ) );
    issueLog.replaceIssues( pKept->getObjectID(), makeIssues( pKept->getObjectID() ) );
    SW_REQUIRE_EQUAL( 2u, issueLog.getIssueCount() );

    SW_EXPECT_EQUAL( 0u, sw::ObjectValidation::reportGameObject( *pFixed, false ) );
    sw::vector<sw::ValidationIssue> listIssue;
    issueLog.collectIssues( listIssue );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listIssue.size() );
    SW_EXPECT_EQUAL( pKept->getObjectID(), listIssue[0]._sourceID );
}

/**
 * @brief [SceneValidationIssuesTest] 오브젝트가 파괴되면 그 결과가 자기 월드의 표에서 빠지고, 다른 월드(씬)의 표에는 결과가 섞이지 않으며, 씬을 비우면 표도 빈다
 * @details 결과는 오브젝트 ID 로 들어간다. 오브젝트가 사라진 뒤에도 남으면 맵 검사 패널이 없는 오브젝트의 줄을 보인다.
 *          표는 월드마다 하나다 — 에디터 미리보기 창 · 씬 둘이 한 표를 나누면 결과가 섞인다.
 */
SW_TEST_CASE( SceneValidationIssuesTest, DestroyedObjectLeavesTheIssueLog )
{
    sw::vector<sw::ValidationIssue> listIssue;
    sw::GameObjectManager           otherWorld;
    sw::GameObjectManager           manager;
    sw::SceneValidationIssuesSubsystem&         issueLog   = manager.getSubsystem<sw::SceneValidationIssuesSubsystem>();
    sw::GameObject*                 pDestroyed = manager.createGameObject( sw::hashed_string( "DestroyedMover" ) );
    sw::GameObject*                 pKept      = manager.createGameObject( sw::hashed_string( "KeptMover" ) );
    SW_REQUIRE_NOT_NULL( pDestroyed );
    SW_REQUIRE_NOT_NULL( pKept );
    issueLog.replaceIssues( pDestroyed->getObjectID(), makeIssues( pDestroyed->getObjectID() ) );
    issueLog.replaceIssues( pKept->getObjectID(), makeIssues( pKept->getObjectID() ) );
    SW_EXPECT_EQUAL( 2u, issueLog.getIssueCount() );

    const uint64 keptID = pKept->getObjectID();
    manager.destroyGameObject( pDestroyed );
    manager.processDeferredDestruction( sw::ObjectDestructionTestAccess::getKey() );
    issueLog.collectIssues( listIssue );
    SW_REQUIRE_TRUE_MSG( listIssue.size() == 1, "The result of the destroyed object remains in the table" );
    SW_EXPECT_EQUAL( keptID, listIssue[0]._sourceID );
    SW_EXPECT_TRUE_MSG( otherWorld.getSubsystem<sw::SceneValidationIssuesSubsystem>().getIssueCount() == 0, "Another world's results leaked into this world's table" );

    manager.clear( sw::ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_TRUE_MSG( issueLog.getIssueCount() == 0, "Object results remain in the table after the scene was cleared" );
}

/**
 * @brief [SceneValidationIssuesTest] 출처 하나를 바꾸거나 지울 때 다른 출처의 결과를 훑지 않고, 같은 결과로 바꾸면 번호가 오르지 않는다
 * @details 씬 언로드는 오브젝트마다 `removeSource` 를 부른다 — 표 전체를 훑으면 오브젝트 M 개에 결과 K 개면 M×K 다. 변이: 출처 색인 없이 목록을 훑으면 훑은 수가 결과 수만큼 늘고,
 *          같은 결과를 바꿈으로 세면 인스펙터가 프레임마다 다시 검증할 때 맵 검사 패널이 프레임마다 목록을 다시 모은다.
 */
SW_TEST_CASE( SceneValidationIssuesTest, ReplacingOneSourceLeavesTheOthersUnscanned )
{
    sw::GameObjectManager               manager;
    sw::SceneValidationIssuesSubsystem& issueLog     = manager.getSubsystem<sw::SceneValidationIssuesSubsystem>();
    constexpr uint64                    kSourceCount = 1000;
    for ( uint64 sourceID = 1; sourceID <= kSourceCount; ++sourceID )
    {
        issueLog.replaceIssues( sourceID, makeIssues( sourceID ) );
    }
    SW_REQUIRE_EQUAL( static_cast<uint32>( kSourceCount ), issueLog.getIssueCount() );

    const uint64 scannedBefore  = SceneValidationIssuesSubsystemTestAccess::getScannedIssueCount( issueLog ).get();
    const uint32 revisionBefore = issueLog.getRevision();
    issueLog.removeSource( kSourceCount + 1 ); // 없는 출처
    issueLog.replaceIssues( 7, makeIssues( 7 ) ); // 같은 결과
    SW_EXPECT_EQUAL( revisionBefore, issueLog.getRevision() );
    SW_EXPECT_TRUE( SceneValidationIssuesSubsystemTestAccess::getScannedIssueCount( issueLog ).get() - scannedBefore <= 1 ); // 같은 결과를 견준 출처 7 의 결과 하나뿐이다

    issueLog.removeSource( 7 );
    SW_EXPECT_EQUAL( static_cast<uint32>( kSourceCount - 1 ), issueLog.getIssueCount() );
    SW_EXPECT_TRUE( issueLog.getRevision() != revisionBefore );
}

SW_TEST_FILE_END()
