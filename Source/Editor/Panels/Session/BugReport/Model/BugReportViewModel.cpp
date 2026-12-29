#include "pch.h"

#include "Editor/Panels/Session/BugReport/Model/BugReportViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Client/Capture/BugReport.h"

#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include <algorithm>

namespace sw::editor
{
    BugReportViewModel::BugReportViewModel()
        : BugReportViewModel{ BugReport::getRoot() }
    {
    }

    BugReportViewModel::BugReportViewModel( AbsolutePath rootFolder )
        : _rootFolder{ std::move( rootFolder ) }
        , _listRow{}
        , _requestedGeneration{ 1 }
        , _readGeneration{ 0 }
    {
    }

    void BugReportViewModel::gather( BugReportViewState& outState )
    {
        if ( _readGeneration != _requestedGeneration )
        {
            _readGeneration = _requestedGeneration;
            readRows();
        }
        outState._listRow = _listRow;
    }

    bool BugReportViewModel::captureNow( const string& note )
    {
        AbsolutePath    directory;
        BugReportInputs inputs = BugReport::makeInputs( note );
        inputs._root           = _rootFolder;
        const bool bCaptured   = BugReport::capture( inputs, directory );
        requestRefresh();
        if ( bCaptured )
            editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyBugReportSaved" ), directory.str(), NotificationType::Success } );
        else
            editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyBugReportTitle" ), SW_LOCKEY( "EdCommon", "NotifyBugReportFailed" ), NotificationType::Error } );
        return bCaptured;
    }

    void BugReportViewModel::readRows()
    {
        _listRow.clear();
        vector<AbsolutePath> listFolder;
        if ( FileUtil::collectFolders( _rootFolder, listFolder, ScanDepth::TopOnly ) == false )
            return; // 아직 한 번도 모으지 않았으면 루트가 없다
        // 이름이 yyyyMMdd-HHmmss(-n) 이라 이름 역순이 최근 순이다(BugReport::findLatestFolder 와 같은 규칙).
        VectorUtil::sort( listFolder, []( const AbsolutePath& lhs, const AbsolutePath& rhs )
        { return rhs < lhs; } );
        _listRow.reserve( listFolder.size() );
        for ( const AbsolutePath& folder : listFolder )
        {
            BugReportRow row{};
            row._folder = folder.str();
            row._name   = PathUtil::getFileNamePart( folder.str() );
            BugReport report;
            if ( BugReport::readInfo( folder, report ) )
                row._note = report._note;
            _listRow.push_back( std::move( row ) );
        }
    }

    void BugReportViewModel::showInFileExplorer( const string& folder )
    {
        (void)EditorAssetFileCommands::showInFileExplorer( folder );
    }

    void BugReportViewModel::goTo( const string& folder )
    {
        SceneSubsystem* const  pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        const DevCommandResult moved         = pSceneManager != nullptr ? BugReport::goTo( *pSceneManager, folder ) : DevCommandResult( DevCommandFailure::make( "no scene manager" ) );
        if ( moved.has_value() == false )
            SW_LOG_WARNING_ID( "BugReportPanel.BugReportGoFailed", "BugReport go to failed: %#", moved.error()._reason );
        else
            SW_LOG_INFO_ID( "BugReportPanel.Reply", "%#", *moved );
    }
} // namespace sw::editor
