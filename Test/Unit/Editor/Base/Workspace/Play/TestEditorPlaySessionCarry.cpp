/**
 * @file TestEditorPlaySessionCarry.cpp
 * @brief 플레이 세션을 에디터 모듈 리로드 너머로 맡겼다 되찾는 왕복(`EditorPlaySessionSubsystem::saveSessionState` · `restoreSessionState`)을 봅니다(nogpu).
 * @details 상태 바이트와 롤백 스냅샷은 한 값(`ScenePlaySnapshot`)으로 넘어간다. 에디터 범위 없이 본다.
 */
#include "pch.h"

#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/Play/EditorPlaySessionSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestEditorPlaySessionCarry )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 플레이 중인 세션 하나를 꾸밉니다. 롤백 스냅샷 · 남길 변경 · 맡기지 않을 편집 막기와 거절 기록까지 넣는다. */
    void fillPlayingSession( EditorPlaySessionSubsystem& session )
    {
        PlaySessionData& data    = EditorPlaySessionSubsystemTestAccess::editData( session );
        data._state             = PlaySessionState::Paused;
        data._queuedState        = PlaySessionState::Playing;
        data._pendingStepCount   = 3;
        data._heldSceneEditCount = 7;
        data._startPosition      = float3{ 1.0f, 2.0f, 3.0f };
        data._bSimulate          = SW_TRUE;
        data._bStartAtPosition   = SW_TRUE;
        data._bStartMovePending  = SW_TRUE;
        data._bEjected           = SW_TRUE;
        data._sceneEditHoldCount = 2;
        data._lastRefusedAction  = "Move";

        ScenePlaySnapshot::ObjectSnapshot entry;
        entry._identity._objectID = 42;
        entry._name               = "Crate";
        entry._bytes              = vector<uint8>{ 1, 2, 3 };
        data._snapshot._listSnapshot.push_back( entry );
        data._snapshot._listStartObjectID.push_back( 42 );
        entry._name = "Kept";
        data._snapshot._listKept.push_back( entry );
        data._snapshot._sceneGeneration = 5;
        data._snapshot._sceneName       = "edit";
        data._snapshot._sceneSourcePath = "maps/edit.scene.xml";
        data._snapshot._bHasSnapshot    = SW_TRUE;
    }
} // namespace

/**
 * @brief [EditorPlaySessionCarryTest] 맡긴 세션을 새 인스턴스가 그대로 되찾는다. 상태 · Step · 시작 위치 · 플래그와 롤백 스냅샷(편집 씬 백업)이 같고, 편집 막기 · 거절 기록은 넘어가지 않는다
 */
SW_TEST_CASE( EditorPlaySessionCarryTest, CarryOutThenInRoundTrips )
{
    EditorPlaySessionSubsystem oldSession;
    fillPlayingSession( oldSession );

    unique_ptr<ScenePlaySnapshot> held = EditorPlaySessionSubsystemTestAccess::saveSessionState( oldSession );
    SW_REQUIRE_TRUE( held != nullptr );
    SW_EXPECT_FALSE( held->_carriedSessionState.empty() );
    const PlaySessionData& oldInstance = EditorPlaySessionSubsystemTestAccess::editData( oldSession );
    SW_EXPECT_TRUE( oldInstance._state == PlaySessionState::Stopped ); // 옛 인스턴스는 빈 세션으로 남는다
    SW_EXPECT_TRUE( oldInstance._snapshot._listSnapshot.empty() );

    EditorPlaySessionSubsystem newSession;
    const PlaySessionData&     newInstance = EditorPlaySessionSubsystemTestAccess::editData( newSession );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystemTestAccess::restoreSessionState( newSession, std::move( held ) ) );
    SW_EXPECT_TRUE( newInstance._state == PlaySessionState::Paused );
    SW_EXPECT_TRUE( newInstance._queuedState == PlaySessionState::Playing );
    SW_EXPECT_EQUAL( newInstance._pendingStepCount, 3u );
    SW_EXPECT_EQUAL( newInstance._heldSceneEditCount, 7u );
    SW_EXPECT_EQUAL( newInstance._startPosition._y, 2.0f );
    SW_EXPECT_TRUE( newInstance._bSimulate == SW_TRUE );
    SW_EXPECT_TRUE( newInstance._bStartAtPosition == SW_TRUE );
    SW_EXPECT_TRUE( newInstance._bStartMovePending == SW_TRUE );
    SW_EXPECT_TRUE( newInstance._bEjected == SW_TRUE );
    SW_EXPECT_TRUE( newInstance._bStartQueued == SW_FALSE );
    SW_EXPECT_EQUAL( newInstance._sceneEditHoldCount, 0u ); // 막기를 쥔 작업은 옛 인스턴스와 함께 사라졌다
    SW_EXPECT_TRUE( newInstance._lastRefusedAction.empty() );

    const ScenePlaySnapshot& snapshot = newInstance._snapshot;
    SW_EXPECT_TRUE( snapshot._bHasSnapshot == SW_TRUE );
    SW_EXPECT_TRUE( snapshot._carriedSessionState.empty() ); // 상태 바이트는 읽은 뒤 들고 있지 않는다
    SW_EXPECT_EQUAL( snapshot._sceneGeneration, 5u );
    SW_EXPECT_TRUE( snapshot._sceneName == "edit" );
    SW_EXPECT_TRUE( snapshot._sceneSourcePath == "maps/edit.scene.xml" );
    SW_EXPECT_EQUAL( snapshot._listSnapshot.size(), 1u );
    SW_EXPECT_EQUAL( snapshot._listSnapshot[0]._identity._objectID, 42u );
    SW_EXPECT_EQUAL( snapshot._listSnapshot[0]._bytes.size(), 3u );
    SW_EXPECT_EQUAL( snapshot._listStartObjectID.size(), 1u );
    SW_EXPECT_EQUAL( snapshot._listKept.size(), 1u );
}

/**
 * @brief [EditorPlaySessionCarryTest] 맡긴 값이 없으면(씬 관리자가 새로 떴다) 상태도 스냅샷도 없이 정지로 시작한다. 상태만 넘어가 되돌릴 스냅샷 없이 플레이가 이어지는 경우가 없다
 */
SW_TEST_CASE( EditorPlaySessionCarryTest, NothingHeldStartsStopped )
{
    EditorPlaySessionSubsystem session;
    const PlaySessionData&     data = EditorPlaySessionSubsystemTestAccess::editData( session );
    SW_EXPECT_FALSE( EditorPlaySessionSubsystemTestAccess::restoreSessionState( session, nullptr ) );
    SW_EXPECT_TRUE( data._state == PlaySessionState::Stopped );
    SW_EXPECT_TRUE( data._snapshot._bHasSnapshot == SW_FALSE );
}

/**
 * @brief [EditorPlaySessionCarryTest] 읽을 수 없는 상태 바이트(형식 판이 다름)는 세션을 건드리지 않고 false 다
 */
SW_TEST_CASE( EditorPlaySessionCarryTest, UnreadableStateStartsStopped )
{
    SW_EXPECT_LOG( "EditorPlaySessionSubsystem.CarriedPlaySessionUnreadable" );
    unique_ptr<ScenePlaySnapshot> held = make_unique<ScenePlaySnapshot>();
    held->_carriedSessionState         = vector<uint8>{ 0xFF, 0xFF, 0xFF, 0xFF };
    EditorPlaySessionSubsystem session;
    SW_EXPECT_FALSE( EditorPlaySessionSubsystemTestAccess::restoreSessionState( session, std::move( held ) ) );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystemTestAccess::editData( session )._state == PlaySessionState::Stopped );
}

SW_TEST_FILE_END()
