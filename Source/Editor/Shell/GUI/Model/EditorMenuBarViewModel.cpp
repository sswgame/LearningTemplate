#include "pch.h"

#include "Editor/Shell/GUI/Model/EditorMenuBarViewModel.h"

#include "Core/Base/Duration.h"

#include "Editor/Base/Commands/Scene/EditorSceneFileCommands.h"
#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Layout/EditorLayoutStore.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw::editor
{
    namespace
    {
        struct EditorMenuBarViewModelInternal
        {
            static constexpr Duration kSucceededToast = Duration::fromSeconds( 4 ); ///< 빌드 성공 알림이 떠 있는 시간
            static constexpr Duration kFailedToast    = Duration::fromSeconds( 6 ); ///< 빌드 실패 알림은 더 오래 둔다(이유를 읽을 시간)
        };
    } // namespace

    void EditorMenuBarViewModel::requestOpenDocumentPanel( const EditorAssetType& type )
    {
        editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().requestOpenDocumentPanel( type );
    }

    bool EditorMenuBarViewModel::takeOpenPanelRequests( vector<EditorPanelOpenRequest>& outRequests )
    {
        return editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().takeOpenPanelRequests( outRequests );
    }

    void EditorMenuBarViewModel::requestFloatPanelByID( string_view panelID )
    {
        editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().requestFloatPanelByID( panelID );
    }

    void EditorMenuBarViewModel::processSceneRequests()
    {
        EditorSceneFileCommands::syncAfterSceneGenerationChange();
    }

    EditorPendingSceneAction EditorMenuBarViewModel::getPendingSceneAction()
    {
        return editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().getPendingSceneAction();
    }

    void EditorMenuBarViewModel::requestUnsavedSceneChoice( EditorUnsavedChoice choice )
    {
        editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().requestUnsavedSceneChoice( choice );
    }

    void EditorMenuBarViewModel::collectLayoutNames( vector<string>& outNames )
    {
        outNames.clear();
        EditorLayoutStore::collectNames( EditorLayoutStore::getDefaultFolder(), outNames );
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
        BuildState& lastObservedState = uiState._lastObservedBuildState;

        const bool       bCompiling = compiler.isCompiling();
        const BuildState state      = compiler.getBuildState();

        // 컴파일이 끝나는 순간을 잡는다(Compiling -> Success / Failed)
        if ( lastObservedState == BuildState::Compiling && bCompiling == false )
        {
            const string                 targetName    = compiler.getTargetName();
            const string                 displayName   = targetName.empty() ? string{ SW_LOCKEY( "EdCommon", "LiveCodingAllModules" ) } : targetName;
            const float32                duration      = compiler.getLastElapsedSeconds();
            EditorNotificationSubsystem& notifications = editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>();

            if ( state == BuildState::Success )
            {
                fixed_string<constant::buffer::kMax32> secondsBuffer;
                formatstring( secondsBuffer, "%#", Fmt( static_cast<float64>( duration ), Format().precision( 2 ) ) );
                const string content = SW_LOCKEYFORMAT( "EdCommon", "LiveCodingSucceeded", TextArgumentList().addText( "target", displayName ).addText( "seconds", secondsBuffer.c_str() ) );
                notifications.push( { SW_LOCKEY( "EdCommon", "LiveCodingSucceededTitle" ), content, NotificationType::Success, EditorMenuBarViewModelInternal::kSucceededToast } );
            }
            else if ( state == BuildState::Failed )
            {
                const string content = SW_LOCKEYFORMAT( "EdCommon", "LiveCodingFailed", TextArgumentList().addText( "target", displayName ).addInteger( "code", compiler.getLastExitCode() ) );
                notifications.push( { SW_LOCKEY( "EdCommon", "LiveCodingFailedTitle" ), content, NotificationType::Error, EditorMenuBarViewModelInternal::kFailedToast } );
            }
        }

        lastObservedState = bCompiling ? BuildState::Compiling : state;
    }

    const utf8* EditorMenuBarViewModel::getRHIBackendName()
    {
        IRHIDevice* pRHIDevice = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice();
        return pRHIDevice != nullptr ? pRHIDevice->getBackendName() : "n/a";
    }
} // namespace sw::editor
