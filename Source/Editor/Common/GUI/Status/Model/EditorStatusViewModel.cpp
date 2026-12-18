#include "pch.h"

#include "Editor/Common/GUI/Status/Model/EditorStatusViewModel.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"
#include "Dev/Tools/Client/Shader/ShaderRecompiler.h"

#include "Editor/Common/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Common/Commands/Scene/EditorLightProbeBakeSubsystem.h"
#include "Editor/Common/Commands/Scene/EditorReflectionProbeBakeSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorStatusViewModelInternal
        {
            /** @brief 셰이더 재컴파일 알림이 본 묶음 수와 지금 띄운 파일입니다. 에디터 범위의 상태 저장소가 소유한다. */
            struct ShaderReloadNotificationState
            {
                uint32         _seenPassCount{ 0 };
                vector<string> _listShownPath;
            };

            static ShaderRecompiler* findShaderRecompiler()
            {
                const ShaderHotReloadSubsystem* const pShaderHotReload = findSubsystem<ShaderHotReloadSubsystem>();
                return pShaderHotReload != nullptr ? pShaderHotReload->findShaderRecompiler() : nullptr;
            }

            /** @brief 셰이더 파일 @p path 의 알림 열쇠입니다. */
            static string makeShaderKey( string_view path )
            {
                StringBuilder<constant::buffer::kMax256> key;
                key.appendFormat( "shader:%#", path );
                return string( key.view() );
            }
        };
    } // namespace

    bool EditorStatusViewModel::gatherAssetImport( EditorAssetImportStatus& outStatus )
    {
        // 상태줄은 에디터 범위가 활성일 때만 그려지고 AssetHotReloadSubsystem 는 그 범위의 서브시스템이다 — 없으면 버그.
        const AssetHotReloadSubsystem& hotReload = getSubsystem<AssetHotReloadSubsystem>();
        if ( hotReload.isImportBusy() == false )
            return false;
        outStatus._runningCount = static_cast<uint32>( hotReload.getRunningImportCount() );
        outStatus._queuedCount  = static_cast<uint32>( hotReload.getQueuedImportCount() );
        return true;
    }

    bool EditorStatusViewModel::gatherAssetOverwrite( vector<EditorAssetOverwriteRow>& outListRow )
    {
        outListRow.clear();
        for ( const AssetHotReloadSubsystem::OverwriteQuestion& question : getSubsystem<AssetHotReloadSubsystem>().getOverwriteQuestionList() )
        {
            for ( const AbsolutePath& target : question._listTarget )
            {
                outListRow.push_back( EditorAssetOverwriteRow{ question._item._relativePath, target.str() } );
            }
        }
        return outListRow.empty() == false;
    }

    void EditorStatusViewModel::answerAssetOverwrite( bool bOverwrite )
    {
        getSubsystem<AssetHotReloadSubsystem>().answerOverwrite( bOverwrite );
    }

    bool EditorStatusViewModel::gatherLightProbeBake( EditorProbeBakeStatus& outStatus )
    {
        const EditorLightProbeBakeSubsystem* pSession = findSubsystem<EditorLightProbeBakeSubsystem>();
        if ( pSession == nullptr || pSession->isRunning() == false )
            return false;
        outStatus._done         = pSession->getVolumeIndex() + 1;
        outStatus._total        = pSession->getVolumeCount();
        outStatus._itemProgress = pSession->getVolumeProgress();
        return true;
    }

    bool EditorStatusViewModel::gatherReflectionProbeBake( EditorProbeBakeStatus& outStatus )
    {
        const EditorReflectionProbeBakeSubsystem* pSession = findSubsystem<EditorReflectionProbeBakeSubsystem>();
        if ( pSession == nullptr || pSession->isRunning() == false )
            return false;
        outStatus._done  = pSession->getDoneProbeCount();
        outStatus._total = pSession->getProbeCount();
        return true;
    }

    void EditorStatusViewModel::cancelLightProbeBake()
    {
        EditorLightProbeBakeSubsystem* pSession = findSubsystem<EditorLightProbeBakeSubsystem>();
        if ( pSession != nullptr && pSession->isRunning() )
            pSession->cancel( "canceled" );
    }

    void EditorStatusViewModel::cancelReflectionProbeBake()
    {
        EditorReflectionProbeBakeSubsystem* pSession = findSubsystem<EditorReflectionProbeBakeSubsystem>();
        if ( pSession != nullptr && pSession->isRunning() )
            pSession->cancel( "canceled" );
    }

    void EditorStatusViewModel::showInFileExplorer( string_view absolutePath )
    {
        (void)EditorAssetFileCommands::showInFileExplorer( absolutePath ); // 실패는 명령이 알린다
    }

    void EditorStatusViewModel::reloadShaders()
    {
        if ( ShaderRecompiler* const pRecompiler = EditorStatusViewModelInternal::findShaderRecompiler() )
            pRecompiler->triggerReloadAll(); // 다음 프레임 끝에 묶음이 돈다(Ctrl+F8 과 같은 길)
    }

    void EditorStatusViewModel::dismissNotification( string_view key )
    {
        getSubsystem<EditorNotificationSubsystem>().dismiss( key );
    }

    void EditorStatusViewModel::syncShaderReloadNotifications()
    {
        using Internal                            = EditorStatusViewModelInternal;
        const ShaderRecompiler* const pRecompiler = Internal::findShaderRecompiler();
        if ( pRecompiler == nullptr || getSubsystem<CommandLine>().isAutomatedRun() )
            return;
        Internal::ShaderReloadNotificationState& state     = getEditorState<Internal::ShaderReloadNotificationState>();
        const uint32                             passCount = pRecompiler->getCompletedPassCount();
        if ( passCount == state._seenPassCount )
            return;
        state._seenPassCount = passCount;

        // 묶음은 이 실행에서 컴파일한 셰이더를 모두 돈다. 이번 실패 목록에 없는 파일은 고쳐졌으니 그 알림을 닫는다.
        const vector<ShaderReloadFailure> listFailure   = pRecompiler->copyLastFailures();
        EditorNotificationSubsystem&      notifications = getSubsystem<EditorNotificationSubsystem>();
        for ( const string& shownPath : state._listShownPath )
        {
            bool bStillFailing = false;
            for ( const ShaderReloadFailure& failure : listFailure )
            {
                bStillFailing = bStillFailing || failure._path == shownPath;
            }
            if ( bStillFailing == false )
                notifications.dismiss( Internal::makeShaderKey( shownPath ) );
        }
        state._listShownPath.clear();
        for ( const ShaderReloadFailure& failure : listFailure )
        {
            const string_view      message = clipToastError( failure._errorMessage );
            const string           key     = Internal::makeShaderKey( failure._path );
            EditorNotificationDesc desc{ failure._path, message, NotificationKind::Error };
            desc._key            = key;
            desc._bReloadShaders = true;
            notifications.push( desc );
            state._listShownPath.push_back( failure._path );
        }
    }

    string_view EditorStatusViewModel::clipToastError( string_view errorMessage )
    {
        return errorMessage.substr( 0, StringUtil::floorToUTF8Boundary( errorMessage, kMaxToastErrorBytes ) );
    }
} // namespace sw::editor
