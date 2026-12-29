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
        static constexpr const utf8* kCaptureSnapshot = "captureSnapshot";
        static constexpr const utf8* kRestoreSnapshot = "restoreSnapshot";
        static constexpr const utf8* kSaveSessionState = "saveSessionState";
        static constexpr const utf8* kRestoreSessionState = "restoreSessionState";

        static EditorSceneEditRoute          chooseSceneEditRoute( bool bPlayStopped, bool bEditsHeld ) { return test::ReflectedMethod<EditorSceneEditRoute( bool, bool )>::callStatic<EditorPlaySessionSubsystem>( kChooseSceneEditRoute, bPlayStopped, bEditsHeld ); }
        static bool                          captureSnapshot( PlaySessionData& data ) { return test::ReflectedMethod<bool( PlaySessionData& )>::callStatic<EditorPlaySessionSubsystem>( kCaptureSnapshot, data ); }
        static void                          restoreSnapshot( PlaySessionData& data ) { test::ReflectedMethod<void( PlaySessionData& )>::callStatic<EditorPlaySessionSubsystem>( kRestoreSnapshot, data ); }
        static unique_ptr<ScenePlaySnapshot> saveSessionState( PlaySessionData& data ) { return test::ReflectedMethod<unique_ptr<ScenePlaySnapshot>( PlaySessionData& )>::callStatic<EditorPlaySessionSubsystem>( kSaveSessionState, data ); }
        static bool                          restoreSessionState( PlaySessionData& data, unique_ptr<ScenePlaySnapshot> snapshot ) { return test::ReflectedMethod<bool( PlaySessionData&, unique_ptr<ScenePlaySnapshot> )>::callStatic<EditorPlaySessionSubsystem>( kRestoreSessionState, data, std::move( snapshot ) ); }
    };
} // namespace sw::editor
