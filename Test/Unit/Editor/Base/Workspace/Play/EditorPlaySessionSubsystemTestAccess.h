/**
 * @file EditorPlaySessionSubsystemTestAccess.h
 * @brief 테스트가 `EditorPlaySessionSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"

#if defined( SW_SHIPPING )
    #error "EditorPlaySessionSubsystemTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorPlaySessionSubsystemTestAccess @brief `EditorPlaySessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorPlaySessionSubsystemTestAccess
    {
        static EditorSceneEditRoute          chooseSceneEditRoute( bool bPlayStopped, bool bEditsHeld ) { return EditorPlaySessionSubsystem::chooseSceneEditRoute( bPlayStopped, bEditsHeld ); }
        static bool                          captureSnapshot( PlaySessionData& data ) { return EditorPlaySessionSubsystem::captureSnapshot( data ); }
        static void                          restoreSnapshot( PlaySessionData& data ) { EditorPlaySessionSubsystem::restoreSnapshot( data ); }
        static unique_ptr<ScenePlaySnapshot> saveSessionState( PlaySessionData& data ) { return EditorPlaySessionSubsystem::saveSessionState( data ); }
        static bool                          restoreSessionState( PlaySessionData& data, unique_ptr<ScenePlaySnapshot> snapshot ) { return EditorPlaySessionSubsystem::restoreSessionState( data, std::move( snapshot ) ); }
    };
} // namespace sw::editor
