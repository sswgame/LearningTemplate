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

            /** @brief 덮어쓰기 확인 창의 줄과 그 줄을 지은 질문 목록의 세대입니다. 에디터 범위의 상태 저장소가 소유한다. */
            struct OverwriteRowCache
            {
                uint64                          _generation{ 0 };
                vector<EditorAssetOverwriteRow> _listRow;
            };

            static ShaderRecompiler* findShaderRecompiler()
            {
                const ShaderHotReloadSubsystem* const pShaderHotReload = findSubsystem<ShaderHotReloadSubsystem>();
                return pShaderHotReload != nullptr ? pShaderHotReload->findShaderRecompiler() : nullptr;
            }

            /** @brief 돌고 있는 @p kind 베이크입니다. 서브시스템이 없거나 돌지 않으면 nullptr 입니다. */
            static EditorBakeSubsystem* findRunningBake( EditorProbeBakeKind kind )
            {
                EditorBakeSubsystem* pSession = nullptr;
                if ( kind == EditorProbeBakeKind::Light )
                    pSession = findSubsystem<EditorLightProbeBakeSubsystem>();
                else
                    pSession = findSubsystem<EditorReflectionProbeBakeSubsystem>();
                return pSession != nullptr && pSession->isRunning() ? pSession : nullptr;
            }

            /** @brief 셰이더 파일 @p path 의 알림 열쇠입니다. */
            static string makeShaderKey( string_view path )
            {
                StringBuilder<constant::buffer::kMax256> key;
                key.appendFormat( "shader:%#", path );
                return key.toString();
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

    const vector<EditorAssetOverwriteRow>& EditorStatusViewModel::gatherAssetOverwrite()
    {
        // 확인 창이 떠 있는 동안 프레임마다 불린다 — 질문 목록이 바뀐 때(더하기 · 답)만 줄의 글을 다시 짓는다.
        const AssetHotReloadSubsystem&                    hotReload = getSubsystem<AssetHotReloadSubsystem>();
        EditorStatusViewModelInternal::OverwriteRowCache& cache     = getEditorState<EditorStatusViewModelInternal::OverwriteRowCache>();
        if ( cache._generation == hotReload.getOverwriteQuestionGeneration() )
            return cache._listRow;
        cache._generation = hotReload.getOverwriteQuestionGeneration();
        cache._listRow.clear();
        for ( const AssetHotReloadSubsystem::OverwriteQuestion& question : hotReload.getOverwriteQuestionList() )
        {
            for ( const AbsolutePath& target : question._listTarget )
            {
                cache._listRow.push_back( EditorAssetOverwriteRow{ question._item._relativePath, target.str() } );
            }
        }
        return cache._listRow;
    }

    void EditorStatusViewModel::answerAssetOverwrite( bool bOverwrite )
    {
        getSubsystem<AssetHotReloadSubsystem>().answerOverwrite( bOverwrite );
    }

    bool EditorStatusViewModel::gatherProbeBake( EditorProbeBakeKind kind, EditorProbeBakeStatus& outStatus )
    {
        const EditorBakeSubsystem* pSession = EditorStatusViewModelInternal::findRunningBake( kind );
        if ( pSession == nullptr )
            return false;
        outStatus._done  = pSession->getStartedTargetCount();
        outStatus._total = pSession->getTargetCount();
        if ( kind == EditorProbeBakeKind::Light )
            outStatus._itemProgress = static_cast<const EditorLightProbeBakeSubsystem*>( pSession )->getVolumeProgress();
        return true;
    }

    void EditorStatusViewModel::cancelProbeBake( EditorProbeBakeKind kind )
    {
        EditorBakeSubsystem* pSession = EditorStatusViewModelInternal::findRunningBake( kind );
        if ( pSession != nullptr )
            pSession->cancel( "canceled" );
    }

    void EditorStatusViewModel::showInFileExplorer( string_view absolutePath )
    {
        (void)EditorAssetFileCommands::showInFileExplorer( absolutePath ); // 실패는 명령이 알린다
    }

    void EditorStatusViewModel::reloadShaders()
    {
        if ( ShaderRecompiler* const pRecompiler = EditorStatusViewModelInternal::findShaderRecompiler() )
            pRecompiler->queueReloadAll(); // 다음 프레임 끝에 묶음이 돈다(Ctrl+F8 과 같은 길)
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
