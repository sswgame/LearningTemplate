/**
 * @file TestEditorPlaySessionWriteKey.cpp
 * @brief 플레이 세션 쓰기 열쇠 계약(`EditorPlaySessionWriteKey`)을 봅니다 — 게임 스레드 입구(친구) 밖에서는 만들 수 없어 ViewModel · 패널이 세션을 바로 바꾸지 못한다.
 * @details 계약은 형식이 지킨다 — 아래 정적 단언이 빌드에서 멈춘다. 쓰기 함수가 열쇠를 받는지는 함수 형식으로 본다.
 */
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/Play/EditorPlaySessionSubsystemTestAccess.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestEditorPlaySessionWriteKey )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ScopedSceneEditLockTestAccess @brief `ScopedSceneEditLock` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScopedSceneEditLockTestAccess
    {
        static constexpr const utf8* kHeldField = "_bHeld";

        static bool isHeld( const ScopedSceneEditLock& self ) { return test::ReflectedFieldRead::read<uint8>( self, kHeldField ) == SW_TRUE; }
    };
} // namespace

// 친구가 아닌 곳에서는 열쇠를 만들 수 없다 — 기본 생성자가 비공개이고, 집합체가 아니라 `{}` 로도 건너뛰지 못한다(C++17 집합체 규칙).
static_assert( std::is_default_constructible_v<EditorPlaySessionWriteKey> == false, "only game-thread entry points may create the play session write key" );
static_assert( std::is_aggregate_v<EditorPlaySessionWriteKey> == false, "an aggregate key would let `{}` bypass the private constructor" );
// 열쇠를 받은 쪽은 참조로 넘겨 쓰고, 복사 · 이동은 막혀 멤버에 들고 나가지 못한다(`PassKey`).
static_assert( std::is_copy_constructible_v<EditorPlaySessionWriteKey> == false && std::is_move_constructible_v<EditorPlaySessionWriteKey> == false, "a stored key would outlive the game-thread entry point" );
// 세션을 바꾸는 함수는 열쇠를 받는다 — 열쇠 없는 모양이 다시 생기면 이 단언이 멈춘다.
static_assert( std::is_same_v<decltype( &EditorPlaySessionSubsystem::startSession ), void ( EditorPlaySessionSubsystem::* )( const EditorPlaySessionWriteKey&, EditorPlaySessionMode )>,
               "starting a session needs the write key" );
static_assert( std::is_same_v<decltype( &EditorPlaySessionSubsystem::pause ), void ( EditorPlaySessionSubsystem::* )( const EditorPlaySessionWriteKey& )>, "pause needs the write key" );
static_assert( std::is_same_v<decltype( &EditorPlaySessionSubsystem::stop ), void ( EditorPlaySessionSubsystem::* )( const EditorPlaySessionWriteKey& )>, "stop needs the write key" );
static_assert( std::is_same_v<decltype( &EditorPlaySessionSubsystem::toggleEject ), void ( EditorPlaySessionSubsystem::* )( const EditorPlaySessionWriteKey& )>, "eject needs the write key" );
static_assert( std::is_same_v<decltype( &EditorPlaySessionSubsystem::setStartPosition ), void ( EditorPlaySessionSubsystem::* )( const EditorPlaySessionWriteKey&, const float3& )>, "the start position needs the write key" );
static_assert( std::is_same_v<decltype( &EditorPlaySessionSubsystem::keepObjectState ), bool ( EditorPlaySessionSubsystem::* )( const EditorPlaySessionWriteKey&, const GameObject* )>, "kept changes need the write key" );
// 씬 편집 막기는 열쇠를 받아서만 생기고, 쥔 객체(RAII)만 푼다 — 복사하면 두 번 풀리므로 옮기기만 된다.
static_assert( std::is_same_v<decltype( &EditorPlaySessionSubsystem::lockSceneEdits ), ScopedSceneEditLock ( EditorPlaySessionSubsystem::* )( const EditorPlaySessionWriteKey& )>, "holding scene edits needs the write key" );
static_assert( std::is_copy_constructible_v<ScopedSceneEditLock> == false, "a copied hold would release twice" );
static_assert( std::is_nothrow_move_constructible_v<ScopedSceneEditLock>, "a hold moves into its owner" );

/**
 * @brief [EditorPlaySessionWriteKeyTest] 정적 읽기(`getLiveState` · `validateSceneEdit`)는 에디터 범위에 건 세션의 상태로 답하고, 범위가 없으면 "정지" 로 답한다 — 범위에 걸지 않은 세션의 상태는 새지 않는다
 */
SW_TEST_CASE( EditorPlaySessionWriteKeyTest, StaticReadsAnswerForTheSessionInTheScope )
{
    EditorPlaySessionSubsystem session;
    EditorPlaySessionSubsystemTestAccess::editData( session )._state = PlaySessionState::Playing;
    SW_EXPECT_TRUE( EditorPlaySessionSubsystem::getLiveState().isStopped() );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystem::validateSceneEdit( "Test edit" ) );

    SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &session ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystem::getLiveState().isPlaying() );
    SW_EXPECT_LOG( "Editor.SceneEditRefused" );
    SW_EXPECT_FALSE( EditorPlaySessionSubsystem::validateSceneEdit( "Test edit" ) );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystem::routeSceneEdit( "Test edit" ) == EditorSceneEditRoute::PlayCopy );
}

/** @brief [EditorPlaySessionWriteKeyTest] 쥐지 않은 막기는 놓아도 아무 일이 없고, 새 단계로 되돌린 세션은 카메라에서 시작을 잊는다 */
SW_TEST_CASE( EditorPlaySessionWriteKeyTest, EmptyLockAndResetTouchNothingElse )
{
    ScopedSceneEditLock empty;
    empty.release();
    SW_EXPECT_FALSE( ScopedSceneEditLockTestAccess::isHeld( empty ) );

    EditorPlaySessionSubsystem session;
    PlaySessionData&           data = EditorPlaySessionSubsystemTestAccess::editData( session );
    data._bStartAtPosition          = SW_TRUE;
    session.resetToFreshEditor();
    SW_EXPECT_TRUE( data._bStartAtPosition == SW_FALSE );
}

/**
 * @brief [EditorPlaySessionWriteKeyTest] UI 가 읽는 플레이 상태 값(`EditorPlaySessionSubsystem::StateSnapshot`)의 판정은 세션 질의와 같은 규칙이다 — Step 대기는 재생 중, Simulate 는 플레이어 조종이 아님, 막기는 편집 거절
 */
SW_TEST_CASE( EditorPlaySessionWriteKeyTest, UIStateRules )
{
    EditorPlaySessionSubsystem::StateSnapshot state;
    SW_EXPECT_TRUE( state.isStopped() );
    SW_EXPECT_TRUE( state.allowsSceneEdits() );
    SW_EXPECT_FALSE( EditorPlaySessionSubsystem::getUIState().isPlaying() ); // 에디터 범위가 없으면 "정지"

    state._state        = PlaySessionState::Paused;
    state._bPendingStep = SW_TRUE;
    SW_EXPECT_TRUE( state.isPlaying() );
    SW_EXPECT_TRUE( state.isPlayerActive() );
    SW_EXPECT_FALSE( state.allowsSceneEdits() );

    state._bSimulate = SW_TRUE;
    SW_EXPECT_TRUE( state.isSimulating() );
    SW_EXPECT_FALSE( state.isPlayerActive() );

    EditorPlaySessionSubsystem::StateSnapshot held;
    held._bSceneEditsHeld = SW_TRUE;
    SW_EXPECT_FALSE( held.allowsSceneEdits() );
}

/**
 * @brief [EditorPlaySessionWriteKeyTest] 씬 편집의 길은 셋이다 — 정지는 기록, 플레이 중은 사본 편집, 정지인데 베이크가 잠갔으면 거절이다
 * @details 결함: 허용 여부 bool 하나로 가르던 명령(활성 켜기 · 컴포넌트 지우기 · 옮기기)이 베이크 잠금을 플레이 중으로 읽어 기록 없이 씬을 바꿨다.
 */
SW_TEST_CASE( EditorPlaySessionWriteKeyTest, HeldEditsAreRefusedNotApplied )
{
    SW_EXPECT_TRUE( EditorPlaySessionSubsystemTestAccess::chooseSceneEditRoute( true, false ) == EditorSceneEditRoute::Record );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystemTestAccess::chooseSceneEditRoute( true, true ) == EditorSceneEditRoute::Refused );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystemTestAccess::chooseSceneEditRoute( false, false ) == EditorSceneEditRoute::PlayCopy );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystemTestAccess::chooseSceneEditRoute( false, true ) == EditorSceneEditRoute::PlayCopy );
    SW_EXPECT_TRUE( EditorPlaySessionSubsystem::routeSceneEdit( "Test edit" ) == EditorSceneEditRoute::Record ); // 에디터 범위가 없으면 "정지"
}

SW_TEST_FILE_END()
