#include "pch.h"

#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Job/EditorExternalToolJob.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 잠그기가 없는 공급자입니다. 버전 관리가 없으면 아무것도 하지 않고(`createNoneProvider`, 읽기 전용 표시는 파일 속성만으로 한다),
         *        LFS 없이 git 만 있으면 바뀐 파일 · diff · 이력 · 되돌리기만 한다(`createGitProvider`, 작업 트리 질의는 git 만으로 된다).
         */
        class BasicSourceControlProvider final : public ISourceControlProvider
        {
        public:
            /** @brief 버전 관리가 없을 때의 공급자("None")입니다. */
            static unique_ptr<ISourceControlProvider> createNoneProvider() { return make_unique<BasicSourceControlProvider>( "None", false ); }
            /** @brief LFS 잠금 없이 git 만 있을 때의 공급자("Git")입니다. */
            static unique_ptr<ISourceControlProvider> createGitProvider() { return make_unique<BasicSourceControlProvider>( "Git", true ); }

            BasicSourceControlProvider( const utf8* pName, bool bTracksChanges )
                : _pName{ pName }
                , _bTracksChanges{ bTracksChanges ? SW_TRUE : SW_FALSE }
            {
            }

            string_view        getName() const override { return _pName; }
            bool               canLock() const override { return false; }
            Process::Command   makeRefreshCommand() const override { return {}; }
            [[nodiscard]] bool parseRefreshOutput( const vector<string>& /*listLine*/, vector<SourceControlLock>& outListLock ) const override
            {
                outListLock.clear();
                return true;
            }
            Process::Command makeLockCommand( string_view /*repositoryPath*/ ) const override { return {}; }
            Process::Command makeUnlockCommand( string_view /*repositoryPath*/ ) const override { return {}; }
            bool             canTrackChanges() const override { return _bTracksChanges == SW_TRUE; }

        private:
            const utf8* _pName;
            uint8       _bTracksChanges : 1;
        };

        /**
         * @brief 잠금을 메모리에만 적는 공급자입니다. 시나리오가 원격 잠금 서버 없이 잠그기 · 풀기 · 목록 갱신 길을 지난다.
         * @details 명령은 아무것도 바꾸지 않는 `git --version` 이고, 잠금 목록은 그 명령을 만들 때 바꾼다(공급자는 결과를 받지 않는다).
         */
        class MemorySourceControlProvider final : public ISourceControlProvider
        {
        public:
            string_view        getName() const override { return "Memory"; }
            bool               canLock() const override { return true; }
            Process::Command   makeRefreshCommand() const override { return GitChangeCommands::makeProbeCommand(); }
            [[nodiscard]] bool parseRefreshOutput( const vector<string>& /*listLine*/, vector<SourceControlLock>& outListLock ) const override
            {
                outListLock = _listLock;
                return true;
            }
            Process::Command makeLockCommand( string_view repositoryPath ) const override
            {
                (void)makeUnlockCommand( repositoryPath ); // 앞 도구가 안 끝나면 같은 명령을 다시 만든다 - 잠금이 겹치지 않게
                _listLock.push_back( SourceControlLock{ string( repositoryPath ), "scenario", "1" } );
                return GitChangeCommands::makeProbeCommand();
            }
            Process::Command makeUnlockCommand( string_view repositoryPath ) const override
            {
                VectorUtil::removeIf( _listLock, [repositoryPath]( const SourceControlLock& lock )
                { return lock._path == repositoryPath; } );
                return GitChangeCommands::makeProbeCommand();
            }
            bool canTrackChanges() const override { return true; }

        private:
            mutable vector<SourceControlLock> _listLock;
        };

        struct EditorSourceControlSubsystemInternal
        {
            /** @brief `sourcecontrol.useMemoryLocks <on|off>`: 잠금 공급자를 메모리 공급자로 바꾸거나, 저장소의 공급자를 다시 찾는다. */
            static DevCommandResult runUseMemoryLocks( const vector<string>& listArgument )
            {
                EditorSourceControlSubsystem* const pSourceControl = EditorSubsystem::findInEditorScope<EditorSourceControlSubsystem>();
                const bool                          bOn            = listArgument[0] == "on";
                const bool                          bKnownArgument = bOn || listArgument[0] == "off";
                if ( pSourceControl == nullptr || bKnownArgument == false )
                    return DevCommandFailure::invalidArguments();
                if ( bOn )
                {
                    pSourceControl->setProvider( make_unique<MemorySourceControlProvider>() );
                }
                else
                {
                    pSourceControl->setProvider( nullptr );
                    pSourceControl->initialize();
                }
                return DevCommandReply::okFormat( "memory locks %#", listArgument[0] );
            }

            /** @brief 감시 값 `Editor.SourceControlLockCount` — 마지막으로 읽은 잠금 목록의 수입니다. */
            [[nodiscard]] static bool tryGetLockCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorSourceControlSubsystem* const pSourceControl = EditorSubsystem::findInEditorScope<EditorSourceControlSubsystem>();
                if ( pSourceControl == nullptr )
                    return false;
                outValue = static_cast<float64>( pSourceControl->getLockCount() );
                return true;
            }

            /** @brief `sourcecontrol.history <저장소 기준 경로>`: 파일 하나의 최근 커밋을 읽는다(History 단추와 같다. 바뀌지 않은 파일도 된다). */
            static DevCommandResult runHistory( const vector<string>& listArgument )
            {
                EditorSourceControlSubsystem* const pSourceControl = EditorSubsystem::findInEditorScope<EditorSourceControlSubsystem>();
                if ( pSourceControl == nullptr )
                    return DevCommandFailure::invalidArguments();
                if ( pSourceControl->requestHistory( listArgument[0] ) == false )
                    return DevCommandFailure::make( "source control does not track changes (no git)" );
                return DevCommandReply::okFormat( "reading history of %#", listArgument[0] );
            }

            /** @brief 절대 경로를 저장소 기준의 `/` 경로로 바꿉니다. 저장소 밖이면 빈 문자열입니다. */
            static string makeRepositoryPath( string_view repositoryRoot, string_view absolutePath )
            {
                if ( repositoryRoot.empty() || absolutePath.empty() )
                    return {};
                // 비교는 OS 대소문자 규칙으로, 돌려주는 경로는 원래 철자로 — git 은 리눅스에서 대소문자를 가린다.
                string relative;
                if ( PathUtil::tryMakePathUnderRoot( repositoryRoot, absolutePath, relative ) == false )
                    relative.clear();
                return relative;
            }
        };
    } // namespace

    SW_DEV_COMMAND( SourceControlHistory, "sourcecontrol.history", "sourcecontrol.history <repository path>", "Read the last commits of one file into the Changes window",
                    &EditorSourceControlSubsystemInternal::runHistory );
    SW_DEV_COMMAND( SourceControlUseMemoryLocks, "sourcecontrol.useMemoryLocks", "sourcecontrol.useMemoryLocks <on|off>", "Keep file locks in memory instead of asking the lock server (off probes the repository again)",
                    &EditorSourceControlSubsystemInternal::runUseMemoryLocks );
    SW_AUTOMATION_WATCH( editorSourceControlLockCount, "Editor.SourceControlLockCount", "File locks in the last lock listing", &EditorSourceControlSubsystemInternal::tryGetLockCount, Simulation );

    EditorSourceControlSubsystem::EditorSourceControlSubsystem( string_view repositoryRoot )
        : _repositoryRoot{ PathUtil::normalizeSeparators( repositoryRoot ) }
        , _pProvider{ BasicSourceControlProvider::createNoneProvider() }
        , _pJob{ make_unique<EditorExternalToolJob>() }
        , _listLock{}
        , _mapLockIndex{}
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
        return enqueueIfSupported( _pProvider->canTrackChanges(), SourceControlOperation::Diff, repositoryPath );
    }

    bool EditorSourceControlSubsystem::requestHistory( string_view repositoryPath )
    {
        return enqueueIfSupported( _pProvider->canTrackChanges(), SourceControlOperation::History, repositoryPath );
    }

    bool EditorSourceControlSubsystem::requestRevert( const SourceControlChange& change )
    {
        if ( _pProvider->canTrackChanges() == false || GitChangeCommands::canRevert( change ) == false )
            return false;
        enqueue( SourceControlOperation::Revert, change._path );
        // 이름 바꾸기는 옛 경로도 HEAD 로 되돌려야 원래 파일이 돌아온다
        if ( change._type == SourceControlChangeType::Renamed && change._originalPath.empty() == false )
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
        _pProvider = pProvider != nullptr ? std::move( pProvider ) : BasicSourceControlProvider::createNoneProvider();
        assignLocks( {} );
    }

    void EditorSourceControlSubsystem::assignLocks( vector<SourceControlLock>&& listLock )
    {
        _listLock = std::move( listLock );
        _mapLockIndex.clear();
        for ( uint32 index = 0; index < _listLock.size(); ++index )
        {
            _mapLockIndex.emplace( PathUtil::makeComparableDiskPath( _listLock[index]._path ).str(), index ); // 겹치면 앞 잠금(옛 findIf 와 같다)
        }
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

    bool EditorSourceControlSubsystem::enqueueIfSupported( bool bSupported, SourceControlOperation operation, string_view repositoryPath )
    {
        if ( bSupported == false || repositoryPath.empty() )
            return false;
        enqueue( operation, repositoryPath );
        return true;
    }

    void EditorSourceControlSubsystem::requestRefresh()
    {
        if ( _pProvider->makeRefreshCommand()._executable.empty() == false )
            enqueue( SourceControlOperation::Refresh, {} );
    }

    bool EditorSourceControlSubsystem::requestLock( const AbsolutePath& absolutePath )
    {
        return enqueueIfSupported( _pProvider->canLock(), SourceControlOperation::Lock, EditorSourceControlSubsystemInternal::makeRepositoryPath( _repositoryRoot, absolutePath.str() ) );
    }

    bool EditorSourceControlSubsystem::requestUnlock( const AbsolutePath& absolutePath )
    {
        return enqueueIfSupported( _pProvider->canLock(), SourceControlOperation::Unlock, EditorSourceControlSubsystemInternal::makeRepositoryPath( _repositoryRoot, absolutePath.str() ) );
    }

    struct EditorSourceControlSubsystem::FinishedTool
    {
        const optional<int32> _exitCode;
        const vector<string>& _listLine;
        const string&         _lastLine;
        const string&         _exitText;
        bool                  _bLaunched{ false };
    };

    struct EditorSourceControlSubsystem::OperationOps
    {
        Process::Command ( *_pMakeCommand )( EditorSourceControlSubsystem& self, const string& repositoryPath );
        void ( *_pApply )( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool );

        /** @brief 작업 종류 하나의 명령 만들기(`makeCommand`)와 결과 반영(`apply`)입니다. 종류를 더하면 아래에 특수화 하나를 더한다(빠지면 표가 컴파일되지 않는다). */
        template <SourceControlOperation kOperation>
        struct Of;

        static const OperationOps& get( SourceControlOperation operation );

    protected:
        static void applyDetail( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool, const utf8* pName )
        {
            self._detailPath      = operation._repositoryPath;
            self._detailOperation = operation._operation;
            self._listDetailLine  = tool._listLine;
            if ( tool._exitCode != 0 )
            {
                StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
                lastErrorBuilder.appendFormat( "%# of %# failed (exit %#): %#", pName, operation._repositoryPath, tool._exitText, tool._lastLine );
                self._lastError = lastErrorBuilder.toString();
            }
        }

        static void applyLockChange( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool, const utf8* pVerb )
        {
            if ( tool._exitCode == 0 )
                SW_LOG_INFO_ID( "SourceControl.SourceControl2", "Source control: %# %# - %#", pVerb, operation._repositoryPath.c_str(), tool._lastLine.c_str() );
            else
                SW_LOG_WARNING_ID( "SourceControl.SourceControlFailedExit", "Source control: %# %# failed (exit %#): %#", pVerb, operation._repositoryPath.c_str(), tool._exitText, tool._lastLine.c_str() );
            self.requestRefresh();
        }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::None> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem&, const string& ) { return Process::Command{}; }
        static void             apply( EditorSourceControlSubsystem&, const PendingOperation&, const FinishedTool& ) {}
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::Probe> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem&, const string& ) { return GitLfsSourceControlProvider::makeProbeCommand(); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation&, const FinishedTool& tool )
        {
            if ( tool._bLaunched && tool._exitCode == 0 )
            {
                self.setProvider( make_unique<GitLfsSourceControlProvider>() );
                SW_LOG_INFO_ID( "SourceControl.SourceControl", "Source control: %# (%#)", self._pProvider->getName().data(), tool._lastLine.c_str() );
                self.requestRefresh();
                (void)self.requestStatus();
            }
            else
            {
                SW_LOG_INFO_ID( "SourceControl.SourceControlGitLfs", "Source control: git lfs is not available - locking is off, read-only files are still shown" );
                self.enqueue( SourceControlOperation::ProbeGit, {} ); // 잠금은 없어도 변경 목록 · diff · 되돌리기는 git 하나로 된다
            }
        }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::Refresh> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem& self, const string& ) { return self._pProvider->makeRefreshCommand(); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation&, const FinishedTool& tool )
        {
            vector<SourceControlLock> listLock;
            if ( tool._exitCode == 0 && self._pProvider->parseRefreshOutput( tool._listLine, listLock ) )
                self.assignLocks( std::move( listLock ) );
            else
                SW_LOG_WARNING_ID( "SourceControl.SourceControlListingLocks", "Source control: listing locks failed (exit %#): %#", tool._exitText, tool._lastLine.c_str() );
        }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::Lock> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem& self, const string& repositoryPath ) { return self._pProvider->makeLockCommand( repositoryPath ); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool ) { applyLockChange( self, operation, tool, "lock" ); }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::Unlock> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem& self, const string& repositoryPath ) { return self._pProvider->makeUnlockCommand( repositoryPath ); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool ) { applyLockChange( self, operation, tool, "unlock" ); }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::ProbeGit> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem&, const string& ) { return GitChangeCommands::makeProbeCommand(); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation&, const FinishedTool& tool )
        {
            if ( tool._bLaunched && tool._exitCode == 0 )
            {
                self.setProvider( BasicSourceControlProvider::createGitProvider() );
                SW_LOG_INFO_ID( "SourceControl.GitOnly", "Source control: %# (%#) - changes, diff and revert without locking", self._pProvider->getName().data(), tool._lastLine.c_str() );
                (void)self.requestStatus();
            }
            else
            {
                SW_LOG_INFO_ID( "SourceControl.NoGit", "Source control: git is not available - the Changes window stays empty" );
            }
        }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::Status> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem&, const string& ) { return GitChangeCommands::makeStatusCommand(); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation&, const FinishedTool& tool )
        {
            vector<SourceControlChange> listChange;
            if ( tool._exitCode == 0 && GitChangeCommands::parseStatusOutput( tool._listLine, listChange ) )
            {
                self._listChange   = std::move( listChange );
                self._bStatusKnown = SW_TRUE;
                self._lastError.clear();
            }
            else
            {
                StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
                lastErrorBuilder.appendFormat( "Listing changes failed (exit %#): %#", tool._exitText, tool._lastLine );
                self._lastError = lastErrorBuilder.toString();
                SW_LOG_WARNING_ID( "SourceControl.StatusFailed", "Source control: %#", self._lastError );
            }
        }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::Diff> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem&, const string& repositoryPath ) { return GitChangeCommands::makeDiffCommand( repositoryPath ); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool ) { applyDetail( self, operation, tool, "Diff" ); }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::History> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem&, const string& repositoryPath ) { return GitChangeCommands::makeHistoryCommand( repositoryPath ); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool ) { applyDetail( self, operation, tool, "History" ); }
    };

    template <>
    struct EditorSourceControlSubsystem::OperationOps::Of<SourceControlOperation::Revert> : OperationOps
    {
        static Process::Command makeCommand( EditorSourceControlSubsystem&, const string& repositoryPath ) { return GitChangeCommands::makeRevertCommand( repositoryPath ); }
        static void             apply( EditorSourceControlSubsystem& self, const PendingOperation& operation, const FinishedTool& tool )
        {
            if ( tool._exitCode == 0 )
            {
                SW_LOG_INFO_ID( "SourceControl.Reverted", "Source control: reverted %# to HEAD", operation._repositoryPath );
                self._lastError.clear();
            }
            else
            {
                StringBuilder<constant::buffer::kMax256> lastErrorBuilder;
                lastErrorBuilder.appendFormat( "Revert of %# failed (exit %#): %#", operation._repositoryPath, tool._exitText, tool._lastLine );
                self._lastError = lastErrorBuilder.toString();
                SW_LOG_WARNING_ID( "SourceControl.RevertFailed", "Source control: %#", self._lastError );
            }
            (void)self.requestStatus();
        }
    };

    const EditorSourceControlSubsystem::OperationOps& EditorSourceControlSubsystem::OperationOps::get( SourceControlOperation operation )
    {
        static constexpr auto kArrRow = EnumArray<SourceControlOperation, OperationOps>::makeEach( []( auto key )
        { return OperationOps{ &Of<decltype( key )::value>::makeCommand, &Of<decltype( key )::value>::apply }; } );
        return kArrRow[operation];
    }

    void EditorSourceControlSubsystem::update()
    {
        EditorExternalToolResult result;
        if ( _running._operation != SourceControlOperation::None && _pJob->take( result ) == AsyncLoadState::Ready )
        {
            const PendingOperation finished = std::move( _running );
            _running                        = PendingOperation{};
            applyResult( finished, result._exitCode, result._bLaunched, result._listLine );
        }
        if ( _running._operation != SourceControlOperation::None || _listPending.empty() )
            return;

        // 맨 앞 작업은 도구를 띄운 뒤에야 줄에서 뺀다. 먼저 빼면 띄우기가 거절될 때 작업이 사라진다.
        const PendingOperation next    = _listPending.front();
        Process::Command       command = OperationOps::get( next._operation )._pMakeCommand( *this, next._repositoryPath );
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

    void EditorSourceControlSubsystem::applyResult( const PendingOperation& operation, const optional<int32> exitCode, bool bLaunched, const vector<string>& listLine )
    {
        const string       lastLine = listLine.empty() ? string{} : listLine.back();
        const string       exitText = exitCode.has_value() ? to_string( *exitCode ) : string( "none - not waited for" ); // 기다리지 못한 도구는 종료 코드가 없다(까닭은 마지막 줄)
        const FinishedTool tool{ exitCode, listLine, lastLine, exitText, bLaunched };
        OperationOps::get( operation._operation )._pApply( *this, operation, tool );
    }

    const SourceControlLock* EditorSourceControlSubsystem::findLock( const AbsolutePath& absolutePath ) const
    {
        if ( _listLock.empty() )
            return nullptr; // 잠금이 없으면 저장소 경로 · 비교 키를 짓지 않는다
        const string repositoryPath = EditorSourceControlSubsystemInternal::makeRepositoryPath( _repositoryRoot, absolutePath.str() );
        if ( repositoryPath.empty() )
            return nullptr;
        // 저장소 안 경로도 디스크 규칙이다 — 늘 대소문자를 무시하면 Linux 에서 대소문자만 다른 파일의 잠금을 이 파일 것으로 본다. 파일 행마다 프레임마다 부르므로 색인으로 찾는다.
        const auto itLock = _mapLockIndex.find( PathUtil::makeComparableDiskPath( repositoryPath ).str() );
        return itLock != _mapLockIndex.end() ? &_listLock[itLock->second] : nullptr;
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

    SW_EDITOR_SUBSYSTEM( EditorSourceControlSubsystem, []( SubsystemCollection& scope )
    { (void)scope.emplaceSubsystem<EditorSourceControlSubsystem>( ProcessRoots::get()._project.str() ); } );
} // namespace sw::editor
