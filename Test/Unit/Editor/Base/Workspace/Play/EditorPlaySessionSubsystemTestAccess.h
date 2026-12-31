/**
 * @file EditorPlaySessionSubsystemTestAccess.h
 * @brief 테스트가 `EditorPlaySessionSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "EditorPlaySessionSubsystemTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorPlaySessionSubsystemTestAccess @brief `EditorPlaySessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorPlaySessionSubsystemTestAccess
    {
        static constexpr const utf8* kChooseSceneEditRoute = "chooseSceneEditRoute";
        static constexpr const utf8* kApplyState = "applyState";
        static constexpr const utf8* kAdvanceQueuedStart = "advanceQueuedStart";
        static constexpr const utf8* kCaptureSnapshot = "captureSnapshot";
        static constexpr const utf8* kRestoreSnapshot = "restoreSnapshot";
        static constexpr const utf8* kSaveSessionState = "saveSessionState";
        static constexpr const utf8* kRestoreSessionState = "restoreSessionState";
        static constexpr const utf8* kDataField = "_data";

        /** @brief 세션의 상태 칸을 열쇠 없이 고칠 수 있게 돌려줍니다. */
        static PlaySessionData&              editData( EditorPlaySessionSubsystem& session ) { return test::ReflectedFieldRead::edit<PlaySessionData>( session, kDataField ); }
        static EditorSceneEditRoute          chooseSceneEditRoute( bool bPlayStopped, bool bEditsHeld ) { return test::ReflectedMethod<EditorSceneEditRoute( bool, bool )>::callStatic<EditorPlaySessionSubsystem>( kChooseSceneEditRoute, bPlayStopped, bEditsHeld ); }
        static void                          applyState( EditorPlaySessionSubsystem& session, PlaySessionState state ) { test::ReflectedMethod<void( PlaySessionState )>::call( session, kApplyState, state ); }
        static void                          advanceQueuedStart( EditorPlaySessionSubsystem& session ) { test::ReflectedMethod<void()>::call( session, kAdvanceQueuedStart ); }
        static bool                          captureSnapshot( EditorPlaySessionSubsystem& session ) { return test::ReflectedMethod<bool()>::call( session, kCaptureSnapshot ); }
        static void                          restoreSnapshot( EditorPlaySessionSubsystem& session ) { test::ReflectedMethod<void()>::call( session, kRestoreSnapshot ); }
        static unique_ptr<ScenePlaySnapshot> saveSessionState( EditorPlaySessionSubsystem& session ) { return test::ReflectedMethod<unique_ptr<ScenePlaySnapshot>()>::call( session, kSaveSessionState ); }
        static bool                          restoreSessionState( EditorPlaySessionSubsystem& session, unique_ptr<ScenePlaySnapshot> snapshot ) { return test::ReflectedMethod<bool( unique_ptr<ScenePlaySnapshot> )>::call( session, kRestoreSessionState, std::move( snapshot ) ); }
    };
} // namespace sw::editor
