#include "pch.h"

#include "Editor/Shell/GUI/Model/EditorMenuBarViewModel.h"

#include "Core/Time/Duration.h"

#include "Editor/Base/Commands/Scene/EditorSceneFileCommands.h"
#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Layout/EditorLayoutStore.h"
#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw::editor
{
    namespace
    {
        constexpr Duration kSucceededToast = Duration::fromSeconds( 4 ); ///< 빌드 성공 알림이 떠 있는 시간
        constexpr Duration kFailedToast    = Duration::fromSeconds( 6 ); ///< 빌드 실패 알림은 더 오래 둔다(이유를 읽을 시간)
    } // namespace

    void EditorMenuBarViewModel::requestOpenDocumentPanel( const EditorAssetType& type )
    {
        editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestOpenDocumentPanel( type );
    }

    bool EditorMenuBarViewModel::takeOpenPanelRequests( vector<EditorPanelOpenRequest>& outListRequest )
    {
        return editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().takeOpenPanelRequests( outListRequest );
    }

    void EditorMenuBarViewModel::requestFloatPanelByID( string_view panelID )
    {
        editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestFloatPanelByID( panelID );
    }

    void EditorMenuBarViewModel::processSceneRequests()
    {
        EditorSceneFileCommands::syncAfterSceneGenerationChange();
    }

    EditorPendingSceneAction EditorMenuBarViewModel::getPendingSceneAction()
    {
        return editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().getPendingSceneAction();
    }

    void EditorMenuBarViewModel::requestUnsavedSceneChoice( EditorUnsavedChoice choice )
    {
        editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().requestUnsavedSceneChoice( choice );
    }

    void EditorMenuBarViewModel::collectLayoutNames( vector<string>& outListName )
    {
        outListName.clear();
        EditorLayoutStore::collectNames( EditorLayoutStore::getDefaultFolder(), outListName );
    }

    bool EditorMenuBarViewModel::removeLayout( string_view name )
    {
        return EditorLayoutStore::remove( EditorLayoutStore::getDefaultFolder(), name );
    }

    IModuleCompiler* EditorMenuBarViewModel::findModuleCompiler()
    {
        return EditorSubsystem::findSubsystem<IModuleCompiler>(); // 선택: Shipping 에는 모듈 컴파일러가 없다(GameHostLoop 가 SW_SHIPPING 에서 만들지 않는다)
    }

    void EditorMenuBarViewModel::notifyLiveCodingResult( EditorMenuBarUIState& uiState, IModuleCompiler& compiler )
    {
        RunState& lastObservedState = uiState._lastObservedBuildState;

        const bool     bCompiling = compiler.isCompiling();
        const RunState state      = compiler.getBuildState();

        // 컴파일이 끝나는 순간을 잡는다(Compiling -> Success / Failed)
        if ( lastObservedState == RunState::Running && bCompiling == false )
        {
            const string                 targetName    = compiler.getTargetName();
            const string                 displayName   = targetName.empty() ? string{ SW_LOCKEY( "EdCommon", "LiveCodingAllModules" ) } : targetName;
            const float32                duration      = compiler.getLastElapsedSeconds();
            EditorNotificationSubsystem& notifications = editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>();

            if ( state == RunState::Succeeded )
            {
                fixed_string<constant::buffer::kMax32> secondsBuffer;
                formatstring( secondsBuffer, "%.2f", static_cast<float64>( duration ) );
                const string           content = SW_LOCKEYFORMAT( "EdCommon", "LiveCodingSucceeded", TextArgumentList().addText( "target", displayName ).addText( "seconds", secondsBuffer.c_str() ) );
                EditorNotificationDesc toast{ SW_LOCKEY( "EdCommon", "LiveCodingSucceededTitle" ), content, NotificationType::Success };
                toast._duration = kSucceededToast;
                notifications.push( toast );
            }
            else if ( state == RunState::Failed )
            {
                const string           content = SW_LOCKEYFORMAT( "EdCommon", "LiveCodingFailed", TextArgumentList().addText( "target", displayName ).addInteger( "code", compiler.getLastExitCode() ) );
                EditorNotificationDesc toast{ SW_LOCKEY( "EdCommon", "LiveCodingFailedTitle" ), content, NotificationType::Error };
                toast._duration = kFailedToast;
                notifications.push( toast );
            }
        }

        lastObservedState = bCompiling ? RunState::Running : state;
    }

    const utf8* EditorMenuBarViewModel::getRHIBackendName()
    {
        IRHIDevice* pRHIDevice = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice();
        return pRHIDevice != nullptr ? pRHIDevice->getBackendName() : "n/a";
    }
} // namespace sw::editor
