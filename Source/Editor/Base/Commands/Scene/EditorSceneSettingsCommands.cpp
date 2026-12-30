#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorSceneSettingsCommands.h"

#include "Core/Log/Logger.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 되돌리기 · 다시 하기 단계의 처리기입니다(`SW_UNDO_STEP`). 활성 씬에 @p sceneSettingsXML 을 두고 씬을 dirty 로 표시합니다. */
        void restoreActiveSceneSettings( const string& sceneSettingsXML )
        {
            Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
            if ( pScene == nullptr )
            {
                // 씬을 바꾸면 스택을 비운다(`EditorSceneSessionSubsystem::applySceneGeneration`) — 씬 없이 이 단계가 도는 것은 기록과 씬이 어긋났다는 뜻이다.
                SW_LOG_ERROR_ID( "EditorSceneSettingsCommands.NoActiveScene", "No active scene - the scene settings undo step is skipped" );
                return;
            }
            if ( EditorSceneSettingsCommands::restoreSceneSettingsXML( *pScene, sceneSettingsXML ) )
                EditorTransaction::markActiveSceneUnsaved();
        }
    } // namespace

    bool EditorSceneSettingsCommands::apply( Scene& scene, const SceneSettings& sceneSettings, const string_view undoLabel )
    {
        EditorTransaction transaction;
        const string      beforeXML = writeSceneSettingsXML( scene.getSceneSettings() );
        const string      afterXML  = writeSceneSettingsXML( sceneSettings );
        if ( beforeXML == afterXML )
            return false;
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Scene settings" ) == false )
            return false;
        if ( ValidationContext::validateAndReport( sceneSettings, scene.getName() ) == false )
            return false;
        scene.setSceneSettings( sceneSettings );
        transaction.pushSceneStep( SW_UNDO_STEP( restoreActiveSceneSettings, beforeXML ),
                                   SW_UNDO_STEP( restoreActiveSceneSettings, afterXML ), undoLabel );
        EditorTransaction::markActiveSceneUnsaved();
        return true;
    }

    string EditorSceneSettingsCommands::writeSceneSettingsXML( const SceneSettings& sceneSettings )
    {
        return XMLSerializer::serialize( &sceneSettings, *SceneSettings::StaticType() );
    }

    bool EditorSceneSettingsCommands::restoreSceneSettingsXML( Scene& scene, const string_view sceneSettingsXML )
    {
        SceneSettings sceneSettings{};
        if ( XMLSerializer::deserialize( &sceneSettings, *SceneSettings::StaticType(), sceneSettingsXML ).isRead() == false || ValidationContext::validateAndReport( sceneSettings, scene.getName() ) == false )
        {
            SW_LOG_ERROR_ID( "EditorSceneSettingsCommands.CouldNotRestore", "Scene settings of '%#' could not be read back from the undo record - the settings are left as they are", scene.getName().c_str() );
            return false;
        }
        scene.setSceneSettings( sceneSettings );
        return true;
    }
} // namespace sw::editor
