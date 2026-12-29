#include "pch.h"

#include "Editor/Shell/GUI/Status/Model/EditorStatusViewModel.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"
#include "Dev/Tools/Client/Shader/ShaderRecompiler.h"

#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Base/Commands/Scene/EditorLightProbeBakeSubsystem.h"
#include "Editor/Base/Commands/Scene/EditorReflectionProbeBakeSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorStatusViewModelInternal
        {
            static ShaderRecompiler* findShaderRecompiler()
            {
                const ShaderHotReloadSubsystem* const pShaderHotReload = EditorSubsystem::findSubsystem<ShaderHotReloadSubsystem>();
                return pShaderHotReload != nullptr ? pShaderHotReload->findShaderRecompiler() : nullptr;
            }

            /** @brief 돌고 있는 @p type 베이크입니다. 서브시스템이 없거나 돌지 않으면 nullptr 입니다. */
            static EditorBakeSubsystem* findRunningBake( EditorProbeBakeType type )
            {
                EditorBakeSubsystem* pSession = nullptr;
                if ( type == EditorProbeBakeType::Light )
                    pSession = EditorSubsystem::findSubsystem<EditorLightProbeBakeSubsystem>();
                else
                    pSession = EditorSubsystem::findSubsystem<EditorReflectionProbeBakeSubsystem>();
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

    bool EditorStatusViewModel::gatherAssetImport( AssetImportStatus& outStatus )
    {
        // 상태줄은 에디터 범위가 활성일 때만 그려지고 AssetHotReloadSubsystem 는 그 범위의 서브시스템이다 — 없으면 버그.
        const AssetHotReloadSubsystem& hotReload = EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>();
        if ( hotReload.isImportBusy() == false )
            return false;
        outStatus._runningCount = static_cast<uint32>( hotReload.getRunningImportCount() );
        outStatus._queuedCount  = static_cast<uint32>( hotReload.getQueuedImportCount() );
        return true;
    }

    const vector<EditorAssetOverwriteRow>& EditorStatusViewModel::gatherAssetOverwrite()
    {
        // 확인 창이 떠 있는 동안 프레임마다 불린다 — 질문 목록이 바뀐 때(더하기 · 답)만 줄의 글을 다시 짓는다.
        const AssetHotReloadSubsystem& hotReload = EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>();
        EditorStatusCache&             cache     = EditorSubsystem::getSubsystem<EditorMainFrameSubsystem>().getStatusCache();
        if ( cache._overwriteGeneration == hotReload.getOverwriteQuestionGeneration() )
            return cache._listOverwriteRow;
        cache._overwriteGeneration = hotReload.getOverwriteQuestionGeneration();
        cache._listOverwriteRow.clear();
        for ( const AssetHotReloadSubsystem::OverwriteQuestion& question : hotReload.getOverwriteQuestionList() )
        {
            for ( const AbsolutePath& target : question._listTarget )
            {
                cache._listOverwriteRow.push_back( EditorAssetOverwriteRow{ question._item._relativePath, target.str() } );
            }
        }
        return cache._listOverwriteRow;
    }

    void EditorStatusViewModel::answerAssetOverwrite( bool bOverwrite )
    {
        EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().answerOverwrite( bOverwrite );
    }

    bool EditorStatusViewModel::gatherProbeBake( EditorProbeBakeType type, ProbeBakeStatus& outStatus )
    {
        const EditorBakeSubsystem* pSession = EditorStatusViewModelInternal::findRunningBake( type );
        if ( pSession == nullptr )
            return false;
        outStatus._done  = pSession->getStartedTargetCount();
        outStatus._total = pSession->getTargetCount();
        if ( type == EditorProbeBakeType::Light )
            outStatus._itemProgress = static_cast<const EditorLightProbeBakeSubsystem*>( pSession )->getVolumeProgress();
        return true;
    }

    void EditorStatusViewModel::cancelProbeBake( EditorProbeBakeType type )
    {
        EditorBakeSubsystem* pSession = EditorStatusViewModelInternal::findRunningBake( type );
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
        EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().dismiss( key );
    }

    void EditorStatusViewModel::syncShaderReloadNotifications()
    {
        using Internal                            = EditorStatusViewModelInternal;
        const ShaderRecompiler* const pRecompiler = Internal::findShaderRecompiler();
        if ( pRecompiler == nullptr || EditorSubsystem::getSubsystem<CommandLine>().isAutomatedRun() )
            return;
        // 목록은 묶음 끝과, 묶음 뒤 렌더 스레드에서 PSO 를 다시 만들지 못해 앞의 PSO 로 되돌렸을 때 바뀐다 — 묶음 수만 보면 뒤의 것을 놓친다.
        EditorStatusCache& cache         = EditorSubsystem::getSubsystem<EditorMainFrameSubsystem>().getStatusCache();
        const uint32       failureSerial = pRecompiler->getFailureSerial();
        if ( failureSerial == cache._seenShaderFailureSerial )
            return;
        cache._seenShaderFailureSerial = failureSerial;

        // 묶음은 이 실행에서 컴파일한 셰이더를 모두 돈다. 이번 실패 목록에 없는 파일은 고쳐졌으니 그 알림을 닫는다.
        const vector<ShaderRecompiler::ReloadFailure> listFailure   = pRecompiler->copyLastFailures();
        EditorNotificationSubsystem&                  notifications = EditorSubsystem::getSubsystem<EditorNotificationSubsystem>();
        for ( const string& shownPath : cache._listShownShaderPath )
        {
            bool bStillFailing = false;
            for ( const ShaderRecompiler::ReloadFailure& failure : listFailure )
            {
                bStillFailing = bStillFailing || failure._path == shownPath;
            }
            if ( bStillFailing == false )
                notifications.dismiss( Internal::makeShaderKey( shownPath ) );
        }
        cache._listShownShaderPath.clear();
        for ( const ShaderRecompiler::ReloadFailure& failure : listFailure )
        {
            const string_view      message = clipToastError( failure._errorMessage );
            const string           key     = Internal::makeShaderKey( failure._path );
            EditorNotificationDesc desc{ failure._path, message, NotificationType::Error };
            desc._key            = key;
            desc._bReloadShaders = true;
            notifications.push( desc );
            cache._listShownShaderPath.push_back( failure._path );
        }
    }

    string_view EditorStatusViewModel::clipToastError( string_view errorMessage )
    {
        return errorMessage.substr( 0, StringUtil::floorToUTF8Boundary( errorMessage, kMaxToastErrorBytes ) );
    }
} // namespace sw::editor
