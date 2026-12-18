#include "pch.h"

#include "Editor/Common/SourceControl/EditorSourceControlSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/Job/EditorExternalToolJob.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

namespace sw::editor
{
    EditorSourceControlSubsystem* EditorSourceControlSubsystem::findInEditorScope()
    {
        const bool bEditorActive = editor::isEditorShellActive();
        return bEditorActive ? &editor::getSubsystem<EditorSourceControlSubsystem>() : nullptr;
    }

    EditorSourceControlSubsystem& EditorSourceControlSubsystem::getInEditorScope()
    {
        return editor::getSubsystem<EditorSourceControlSubsystem>();
    }

    namespace
    {
        struct SourceControlDevCommandsInternal
        {
            /** @brief `sourcecontrol.history <저장소 기준 경로>`: 파일 하나의 최근 커밋을 읽는다(History 단추와 같다. 바뀌지 않은 파일도 된다). */
            static DevCommandResult runHistory( const vector<string>& listArgument )
            {
                string                              reply;
                EditorSourceControlSubsystem* const pSourceControl = EditorSourceControlSubsystem::findInEditorScope();
                if ( pSourceControl == nullptr )
                    return DevCommandFailure::invalidArguments();
                if ( pSourceControl->requestHistory( listArgument[0] ) )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "reading history of %#", listArgument[0] );
                    reply = string( replyBuilder.view() );
                }
                else
                {
                    return DevCommandFailure::make( "source control does not track changes (no git)" );
                }
                return DevCommandReply::ok( reply );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SourceControlHistory, "sourcecontrol.history", "sourcecontrol.history <repository path>", "Read the last commits of one file into the Changes window",
                    &SourceControlDevCommandsInternal::runHistory );

    EditorSourceControlSubsystem::EditorSourceControlSubsystem( string_view repositoryRoot )
        : _repositoryRoot{ PathText::normalizeSeparators( repositoryRoot ) }
        , _pProvider{ make_unique<NullSourceControlProvider>() }
        , _pJob{ make_unique<EditorExternalToolJob>() }
        , _listLock{}
        , _listPending{}
        , _running{}
        , _listChange{}
        , _detailPath{}
        , _listDetailLine{}
        , _lastError{}
        , _detailOperation{ SourceControlOperation::None }
        , _bStatusKnown{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool EditorSourceControlSubsystem::requestStatus()
    {
        if ( _pProvider->canTrackChanges() == false )
            return false;
        enqueue( SourceControlOperation::Status, {} );
        return true;
    }

    bool EditorSourceControlSubsystem::requestDiff( string_view repositoryPath )
    {
        if ( _pProvider->canTrackChanges() == false || repositoryPath.empty() )
            return false;
        enqueue( SourceControlOperation::Diff, repositoryPath );
        return true;
    }

    bool EditorSourceControlSubsystem::requestHistory( string_view repositoryPath )
    {
        if ( _pProvider->canTrackChanges() == false || repositoryPath.empty() )
            return false;
        enqueue( SourceControlOperation::History, repositoryPath );
        return true;
    }

    bool EditorSourceControlSubsystem::requestRevert( const SourceControlChange& change )
    {
        if ( _pProvider->canTrackChanges() == false || GitChangeCommands::canRevert( change ) == false )
            return false;
        enqueue( SourceControlOperation::Revert, change._path );
        // 이름 바꾸기는 옛 경로도 HEAD 로 되돌려야 원래 파일이 돌아온다
        if ( change._kind == SourceControlChangeKind::Renamed && change._originalPath.empty() == false )
            enqueue( SourceControlOperation::Revert, change._originalPath );
        return true;
    }

    EditorSourceControlSubsystem::~EditorSourceControlSubsystem() = default;

    void EditorSourceControlSubsystem::initialize()
    {
        if ( _repositoryRoot.empty() == false )
            enqueue( SourceControlOperation::Probe, {} );
    }

    void EditorSourceControlSubsystem::shutdownSubsystem()
    {
        _pJob->cancelAndWait();
        _running = PendingOperation{};
        _listPending.clear();
    }

    void EditorSourceControlSubsystem::resetToFreshEditor()
    {
        // 공급자 · 잠금 · 도는 작업은 저장소와 맞춘 값이라 둔다 — 앞 단계가 보던 변경 목록과 상세만 비운다.
        _listChange.clear();
        _detailPath.clear();
        _listDetailLine.clear();
        _lastError.clear();
        _detailOperation = SourceControlOperation::None;
        _bStatusKnown    = SW_FALSE;
    }

    void EditorSourceControlSubsystem::setProvider( unique_ptr<ISourceControlProvider> pProvider )
    {
        _pProvider = pProvider != nullptr ? std::move( pProvider ) : make_unique<NullSourceControlProvider>();
        _listLock.clear();
    }

    bool EditorSourceControlSubsystem::isBusy() const
    {
        return _running._operation != SourceControlOperation::None || _listPending.empty() == false;
    }

    void EditorSourceControlSubsystem::enqueue( SourceControlOperation operation, string_view repositoryPath )
    {
        for ( const PendingOperation& pending : _listPending )
        {
            if ( pending._operation == operation && pending._repositoryPath == repositoryPath )
                return;
        }
        PendingOperation pending;
        pending._operation      = operation;
        pending._repositoryPath = string{ repositoryPath };
        _listPending.push_back( std::move( pending ) );
    }

    void EditorSourceControlSubsystem::requestRefresh()
    {
        if ( _pProvider->makeRefreshCommand()._executable.empty() == false )
            enqueue( SourceControlOperation::Refresh, {} );
    }

    bool EditorSourceControlSubsystem::requestLock( const AbsolutePath& absolutePath )
    {
        const string repositoryPath = makeRepositoryPath( _repositoryRoot, absolutePath.str() );
        if ( _pProvider->canLock() == false || repositoryPath.empty() )
            return false;
        enqueue( SourceControlOperation::Lock, repositoryPath );
        return true;
    }

    bool EditorSourceControlSubsystem::requestUnlock( const AbsolutePath& absolutePath )
    {
        const string repositoryPath = makeRepositoryPath( _repositoryRoot, absolutePath.str() );
        if ( _pProvider->canLock() == false || repositoryPath.empty() )
            return false;
        enqueue( SourceControlOperation::Unlock, repositoryPath );
        return true;
    }

    void EditorSourceControlSubsystem::update()
    {
        EditorExternalToolResult result;
        if ( _running._operation != SourceControlOperation::None && _pJob->take( result ) == EditorJobPoll::Ready )
        {
            const PendingOperation finished = std::move( _running );
            _running                        = PendingOperation{};
            applyResult( finished, result._exitCode, result._bLaunched, result._listLine );
        }
        if ( _running._operation != SourceControlOperation::None || _listPending.empty() )
            return;

        // 맨 앞 작업은 도구를 띄운 뒤에야 줄에서 뺀다. 먼저 빼면 띄우기가 거절될 때 작업이 사라진다.
        const PendingOperation next = _listPending.front();
        ProcessCommand         command;
        switch ( next._operation )
        {
            case SourceControlOperation::Probe:
            {
                command = GitLfsSourceControlProvider::makeProbeCommand();
                break;
            }
            case SourceControlOperation::Refresh:
            {
                command = _pProvider->makeRefreshCommand();
                break;
            }
            case SourceControlOperation::Lock:
            {
                command = _pProvider->makeLockCommand( next._repositoryPath );
                break;
            }
            case SourceControlOperation::Unlock:
            {
                command = _pProvider->makeUnlockCommand( next._repositoryPath );
                break;
            }
            case SourceControlOperation::ProbeGit:
            {
                command = GitSourceControlProvider::makeProbeCommand();
                break;
            }
            case SourceControlOperation::Status:
            {
                command = GitChangeCommands::makeStatusCommand();
                break;
            }
            case SourceControlOperation::Diff:
            {
                command = GitChangeCommands::makeDiffCommand( next._repositoryPath );
                break;
            }
            case SourceControlOperation::History:
            {
                command = GitChangeCommands::makeHistoryCommand( next._repositoryPath );
                break;
            }
            case SourceControlOperation::Revert:
            {
                command = GitChangeCommands::makeRevertCommand( next._repositoryPath );
                break;
            }
            case SourceControlOperation::None:
            {
                break;
            }
        }
        if ( command._executable.empty() )
        {
            // 그 사이 공급자가 바뀌어 이 작업을 할 수 없다. 띄우지 못한 작업으로 끝내 창 · 로그가 실패를 알린다.
            _listPending.erase( _listPending.begin() );
            applyResult( next, nullopt, false, { string( "the source control provider has no command for this operation" ) } );
            return;
        }
        if ( _pJob->request( std::move( command ), _repositoryRoot ) == false )
            return; // 앞 도구가 아직 끝나지 않았다. 다음 update 에서 다시 띄운다
        _listPending.erase( _listPending.begin() );
        _running = next;
    }

    void EditorSourceControlSubsystem::applyResult( const PendingOperation& operation, const optional<int32>& exitCode, bool bLaunched, const vector<string>& listLine )
    {
        const string lastLine = listLine.empty() ? string{} : listLine.back();
        const string exitText = exitCode.has_value() ? to_string( *exitCode ) : string( "none - not waited for" ); // 기다리지 못한 도구는 종료 코드가 없다(까닭은 마지막 줄)
        switch ( operation._operation )
        {
            case SourceControlOperation::Probe:
            {
                if ( bLaunched && exitCode == 0 )
                {
                    setProvider( make_unique<GitLfsSourceControlProvider>() );
                    SW_LOG_INFO_ID( "SourceControl.SourceControl", "Source control: %# (%#)", _pProvider->getName().data(), lastLine.c_str() );
                    requestRefresh();
                    (void)requestStatus();
                }
                else
                {
                    SW_LOG_INFO_ID( "SourceControl.SourceControlGitLfs", "Source control: git lfs is not available - locking is off, read-only files are still shown" );
                    enqueue( SourceControlOperation::ProbeGit, {} ); // 잠금은 없어도 변경 목록 · diff · 되돌리기는 git 하나로 된다
                }
                return;
            }
            case SourceControlOperation::ProbeGit:
            {
                if ( bLaunched && exitCode == 0 )
                {
                    setProvider( make_unique<GitSourceControlProvider>() );
                    SW_LOG_INFO_ID( "SourceControl.GitOnly", "Source control: %# (%#) - changes, diff and revert without locking", _pProvider->getName().data(), lastLine.c_str() );
                    (void)requestStatus();
                }
                else
                {
                    SW_LOG_INFO_ID( "SourceControl.NoGit", "Source control: git is not available - the Changes window stays empty" );
                }
                return;
            }
            case SourceControlOperation::Status:
            {
                vector<SourceControlChange> listChange;
                if ( exitCode == 0 && GitChangeCommands::parseStatusOutput( listLine, listChange ) )
                {
                    _listChange   = std::move( listChange );
                    _bStatusKnown = SW_TRUE;
                    _lastError.clear();
                }
                else
                {
                    StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
                    lastErrorBuilder.appendFormat( "Listing changes failed (exit %#): %#", exitText, lastLine );
                    _lastError = string( lastErrorBuilder.view() );
                    SW_LOG_WARNING_ID( "SourceControl.StatusFailed", "Source control: %#", _lastError );
                }
                return;
            }
            case SourceControlOperation::Diff:
            case SourceControlOperation::History:
            {
                _detailPath      = operation._repositoryPath;
                _detailOperation = operation._operation;
                _listDetailLine  = listLine;
                if ( exitCode != 0 )
                {
                    StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
                    lastErrorBuilder.appendFormat( "%# of %# failed (exit %#): %#", operation._operation == SourceControlOperation::Diff ? "Diff" : "History", operation._repositoryPath, exitText, lastLine );
                    _lastError = string( lastErrorBuilder.view() );
                }
                return;
            }
            case SourceControlOperation::Revert:
            {
                if ( exitCode == 0 )
                {
                    SW_LOG_INFO_ID( "SourceControl.Reverted", "Source control: reverted %# to HEAD", operation._repositoryPath );
                    _lastError.clear();
                }
                else
                {
                    StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
                    lastErrorBuilder.appendFormat( "Revert of %# failed (exit %#): %#", operation._repositoryPath, exitText, lastLine );
                    _lastError = string( lastErrorBuilder.view() );
                    SW_LOG_WARNING_ID( "SourceControl.RevertFailed", "Source control: %#", _lastError );
                }
                (void)requestStatus();
                return;
            }
            case SourceControlOperation::Refresh:
            {
                vector<SourceControlLock> listLock;
                if ( exitCode == 0 && _pProvider->parseRefreshOutput( listLine, listLock ) )
                    _listLock = std::move( listLock );
                else
                    SW_LOG_WARNING_ID( "SourceControl.SourceControlListingLocks", "Source control: listing locks failed (exit %#): %#", exitText, lastLine.c_str() );
                return;
            }
            case SourceControlOperation::Lock:
            case SourceControlOperation::Unlock:
            {
                const utf8* pVerb = operation._operation == SourceControlOperation::Lock ? "lock" : "unlock";
                if ( exitCode == 0 )
                    SW_LOG_INFO_ID( "SourceControl.SourceControl2", "Source control: %# %# - %#", pVerb, operation._repositoryPath.c_str(), lastLine.c_str() );
                else
                    SW_LOG_WARNING_ID( "SourceControl.SourceControlFailedExit", "Source control: %# %# failed (exit %#): %#", pVerb, operation._repositoryPath.c_str(), exitText, lastLine.c_str() );
                requestRefresh();
                return;
            }
            case SourceControlOperation::None:
            {
                return;
            }
        }
    }

    const SourceControlLock* EditorSourceControlSubsystem::findLock( const AbsolutePath& absolutePath ) const
    {
        if ( _listLock.empty() )
            return nullptr; // 잠금이 없으면 저장소 경로 · 비교 키를 짓지 않는다
        const string repositoryPath = makeRepositoryPath( _repositoryRoot, absolutePath.str() );
        if ( repositoryPath.empty() )
            return nullptr;
        const ComparableDiskPath repositoryKey = PathText::makeComparableDiskPath( repositoryPath ); // 잠금마다 견주는 고정 쪽은 한 번 접는다
        return VectorUtil::findIf( _listLock, [&repositoryKey]( const SourceControlLock& lock )
        { return PathText::isSameDiskPath( repositoryKey, lock._path ); } ); // 저장소 안 경로도 디스크 규칙이다 — 늘 대소문자를 무시하면 Linux 에서 대소문자만 다른 파일의 잠금을 이 파일 것으로 본다
    }

    string EditorSourceControlSubsystem::describeStatus( const AbsolutePath& absolutePath, bool bReadOnly ) const
    {
        const SourceControlLock* pLock = findLock( absolutePath );
        if ( pLock != nullptr )
            return SW_LOCKEYFORMAT( "EdStatus", "SourceControlLockedBy", TextArgumentList().addText( "owner", pLock->_owner ).addText( "provider", _pProvider->getName() ) );
        if ( bReadOnly )
            return string{ _pProvider->canLock() ? SW_LOCKEY( "EdStatus", "SourceControlReadOnlyCheckOut" ) : SW_LOCKEY( "EdStatus", "SourceControlReadOnly" ) };
        return {};
    }

    string EditorSourceControlSubsystem::makeRepositoryPath( string_view repositoryRoot, string_view absolutePath )
    {
        if ( repositoryRoot.empty() || absolutePath.empty() )
            return {};
        // 비교는 OS 대소문자 규칙으로, 돌려주는 경로는 원래 철자로 — git 은 리눅스에서 대소문자를 가린다.
        string relative;
        if ( PathText::tryMakePathUnderRoot( repositoryRoot, absolutePath, relative ) == false )
            return {};
        return relative;
    }
} // namespace sw::editor
