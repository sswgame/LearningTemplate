#include "pch.h"

#include "Editor/Common/GUI/Status/Model/EditorStatusViewModel.h"

#include "Editor/Common/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Common/Commands/Scene/EditorLightProbeBakeSubsystem.h"
#include "Editor/Common/Commands/Scene/EditorReflectionProbeBakeSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"

namespace sw::editor
{
    bool EditorStatusViewModel::gatherAssetImport( EditorAssetImportStatus& outStatus )
    {
        // 상태줄은 에디터 컨텍스트가 활성일 때만 그려지고 AssetHotReloadSubsystem 는 그 범위의 서브시스템이다 — 없으면 버그.
        const AssetHotReloadSubsystem& hotReload = getSubsystem<AssetHotReloadSubsystem>();
        if ( hotReload.isImportBusy() == false )
            return false;
        outStatus._runningCount = static_cast<uint32>( hotReload.getRunningImportCount() );
        outStatus._queuedCount  = static_cast<uint32>( hotReload.getQueuedImportCount() );
        return true;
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
} // namespace sw::editor
