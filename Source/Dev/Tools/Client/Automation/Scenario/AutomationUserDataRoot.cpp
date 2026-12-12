#include "pch.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationUserDataRoot.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/QuitRequestSubsystem.h"
#include "Engine/Config/GameSelection.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    /**
     * @brief `-gv_automationAllowOutsideUserData=true`: 자동화 실행(`-unattended` · `-scenario`)이 자동화 폴더 밖의 사용자 데이터 뿌리와 사람의 상태 폴더를 쓴다
     *        (환경 변수가 없으면 사람의 OS 사용자 폴더 그대로).
     * @details 기본은 거짓 — 자동화가 사람의 세이브 · 장치 키 · 에디터 상태를 바꾸거나 다른 실행과 한 폴더를 다투지 않게 한다(`AutomationUserDataRoot`). 일부러 실제 세이브로 재현할 때만 켠다.
     */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_automationAllowOutsideUserData, false,
                             "자동화 실행이 자동화 폴더(Saved/Automation) 밖의 사용자 데이터 폴더와 사람의 상태 폴더를 쓰게 둡니다 (사람의 실제 세이브로 재현할 때만)" );

    namespace
    {
        struct AutomationUserDataRootInternal
        {
            /**
             * @brief 실행마다 따로 써야 하는 상태 자리를 가리키는 전역 변수입니다 — 값을 주면 자동 자리(사용자 데이터 뿌리 · 프로세스별 폴더) 대신 그 자리를 읽고 쓴다.
             * @details `gv_editorStateDir`(에디터 상태 폴더, `EditorPaths`), `gv_userSettingsFile`(사용자 설정 파일, `DevToolsHostSubsystem`). 산출물 경로(`gv_screenshot` · 트레이스 · 보고)는
             *          쓰기만 하고 다음 실행이 읽지 않아 여기 넣지 않는다. 새 상태 자리 변수를 만들면 여기에 더한다.
             */
            static constexpr string_view kArrStateVariable[] = { "gv_editorStateDir", "gv_userSettingsFile" };

            /** @brief @p path 의 마디 가운데 `..` 가 있으면 true 입니다. */
            static bool hasParentSegment( string_view path )
            {
                StringBuilder<constant::buffer::kMax1024> wrapped;
                wrapped.appendFormat( "/%#/", PathText::normalizeSeparators( path ) );
                return wrapped.view().find( "/../" ) != string_view::npos;
            }

            /**
             * @brief 상태 자리 변수 @p name 의 값(절대 경로)입니다. 주지 않았으면 빈 글. 상대 경로를 풀 수 없으면 오류입니다.
             * @details 에디터 변수는 기동 단계에 아직 등록 전이라(에디터 모듈이 뒤에 선다) 명령줄의 보류 값으로 읽고 작업 폴더 기준으로 푼다(`GlobalDiskPath` 와 같은 규칙).
             */
            static expected<string> readStateVariable( const CommandLine& commandLine, string_view name )
            {
                if ( const GlobalVariableInfo* pVariable = engine::getSubsystem<GlobalVariableManager>().findVariable( name ) )
                    return pVariable->getValueAsString(); // 등록된 디스크 경로 변수는 받을 때 이미 절대로 풀었다
                string text;
                if ( commandLine.findPendingGlobalValue( name, text ) == false || text.empty() )
                    return string{};
                const optional<AbsolutePath> workingFolder = AbsolutePath::tryMake( FileUtil::getCurrentPath().str() );
                const optional<AbsolutePath> resolved      = workingFolder.has_value() ? AbsolutePath::tryResolve( text, *workingFolder ) : optional<AbsolutePath>{};
                if ( resolved.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a state path variable is not a usable path", text } );
                return resolved->str();
            }

            /** @brief 감시 값 `UserData.Isolated` — 사용자 데이터 뿌리가 자동화 폴더 아래면 1, 아니면 0 입니다. */
            [[nodiscard]] static bool readIsolated( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                string     root;
                const bool bUnder = Process::tryReadEnvironmentNonEmpty( kUserDataRootVariable, root ) && AutomationUserDataRoot::validateUnderBase( root, AutomationUserDataRoot::getBaseFolder().str() ).has_value();
                outValue          = bUnder ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `UserData.PlatformFolderChanged` — 사람의 데이터 폴더(활성 게임)가 이 실행의 기동 뒤로 바뀌었으면 1 입니다. 그 폴더를 모르면 값이 없다. */
            [[nodiscard]] static bool readPlatformFolderChanged( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AutomationUserDataSubsystem* const pIsolation = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<AutomationUserDataSubsystem>() : nullptr;
                if ( pIsolation == nullptr || pIsolation->getPlatformFolder().empty() )
                    return false;
                outValue = UserDataFolderStat::take( pIsolation->getPlatformFolder() ) != pIsolation->getPlatformStartStat() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( userDataIsolated, "UserData.Isolated", "1 while the user data root (SW_USER_DATA_ROOT) is under Saved/Automation - saves cannot touch the person's folder",
                         &AutomationUserDataRootInternal::readIsolated, Simulation );
    // 활동 수 없음: 바뀜은 OS 폴더 도장(항목 수 · 마지막 쓰기 시각)이 한 번 달라지는 사건이라 그 앞에 셀 중간 진척이 없다 — 시한만 본다.
    SW_AUTOMATION_WALL_WATCH( userDataPlatformFolderChanged, "UserData.PlatformFolderChanged",
                              "1 when the person's OS user data folder of the active game changed since this run started (entry count or latest write time)",
                              &AutomationUserDataRootInternal::readPlatformFolderChanged, nullptr, Simulation );

    AbsolutePath AutomationUserDataRoot::getBaseFolder()
    {
        return ProcessRoots::get()._saved.join( "Automation" );
    }

    AbsolutePath AutomationUserDataRoot::makeRunUserDataRoot( const AbsolutePath& runRoot )
    {
        return runRoot.join( kRunSubfolder );
    }

    expected<void> AutomationUserDataRoot::validateUnderBase( string_view root, string_view baseFolder )
    {
        using Internal = AutomationUserDataRootInternal;
        if ( AbsolutePath::isStrictAbsolute( root ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the user data root is not an absolute path", root } );
        if ( Internal::hasParentSegment( root ) )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the user data root has a '..' segment", root } );
        // 대소문자는 OS 규칙이다 — 리눅스에서 `userdata` 는 `UserData` 가 아니다(예전 소문자 비교는 그 바깥 폴더를 안으로 봤다).
        // 글 판정만 하면 자동화 폴더 안 링크(아직 없는 뿌리의 조상 포함)가 사람의 폴더를 가리켜도 받는다 — 쓰기 입구와 같은 증명(연 폴더 핸들에서 읽은 실제 자리)으로 본다.
        // 판정한 뿌리는 환경 변수로 자식 프로세스 · `UserDataPath` 에 넘기는 글이라 핸들로 들고 갈 수 없다. 그 뒤의 쓰기는 쓰기 입구가 쓸 때마다 다시 판정한다.
        const optional<AbsolutePath> rootPath = AbsolutePath::tryMake( root );
        const optional<AbsolutePath> basePath = AbsolutePath::tryMake( baseFolder );
        bool                         bUnder   = false;
        if ( rootPath.has_value() && basePath.has_value() )
        {
            const expected<FileWriteTarget> target = FileWriteTarget::open( *rootPath );
            bUnder                                 = target.has_value() && target->isUnder( *basePath, RootInclusion::ExcludeRoot );
        }
        if ( bUnder == false )
            return unexpected( Error{ ErrorKind::Unsupported, "an automated run keeps user data under Saved/Automation (pass -gv_automationAllowOutsideUserData=true to use another folder on purpose)", root } );
        return {};
    }

    vector<string> AutomationUserDataRoot::makePersonFolders()
    {
        vector<string> listFolder{ ProcessRoots::get()._project.join( config::kDirSavedEditor ).str() };
        // 게임마다 폴더의 부모(`SWEngine` · `swengine`) — 모든 게임의 사람 세이브 · 설정이다. 모르면(샌드박스) 그 칸이 없다.
        const string listGameFolder[] = { UserDataPath::findPlatformDataFolder( "" ).str(), UserDataPath::findPlatformConfigFolder( "" ).str() };
        for ( const string& gameFolder : listGameFolder )
        {
            if ( gameFolder.empty() == false )
                listFolder.push_back( string( PathText::getFolderPart( gameFolder ) ) );
        }
        return listFolder;
    }

    expected<void> AutomationUserDataRoot::validateStatePath( string_view name, string_view path, const vector<string>& listPersonFolder )
    {
        // 막는 판정이라 글이나 실제 자리 어느 쪽이든 사람의 폴더면 거절한다. 실제 자리는 쓰기 입구와 같은 증명(`FileWriteTarget` — 연 폴더 핸들에서 읽은 자리)이다.
        // 열 수 없는 자리(길을 막는 항목 · 끊어진 링크)는 어디에 닿을지 몰라 막는다. 디스크 경로 꼴이 아닌 글(다른 OS 의 경로)은 글로만 본다.
        // 값은 명령줄 변수 글로 에디터 · 자식 프로세스가 읽어 핸들로 들고 갈 수 없다. 그 뒤의 쓰기는 쓰기 입구가 쓸 때마다 다시 판정한다.
        const optional<AbsolutePath> statePath = AbsolutePath::tryMake( path );
        expected<FileWriteTarget>    target    = unexpected( Error{ ErrorKind::InvalidArgument, "the state path is not a disk path", path } );
        if ( statePath.has_value() )
            target = FileWriteTarget::open( *statePath );
        for ( const string& folder : listPersonFolder )
        {
            const optional<AbsolutePath> personPath = AbsolutePath::tryMake( folder );
            bool                         bPerson    = PathText::isPathUnderRoot( folder, path, RootInclusion::IncludeRoot );
            const bool                   bBothPaths = statePath.has_value() && personPath.has_value();
            if ( bPerson == false && bBothPaths )
                bPerson = target.has_value() == false || target->canReach( *personPath, RootInclusion::IncludeRoot );
            if ( bPerson )
            {
                StringBuilder<constant::buffer::kMax1024> detail;
                detail.appendFormat( "%#=%#", name, path );
                return unexpected( Error{ ErrorKind::Unsupported, "an automated run may not point a state variable at the person's folder (pass -gv_automationAllowOutsideUserData=true on purpose)",
                                          detail.view() } );
            }
        }
        return {};
    }

    optional<string> AutomationUserDataRoot::findSharedStateArgument( const vector<string>& listArgument )
    {
        using Internal = AutomationUserDataRootInternal;
        for ( const string& argument : listArgument )
        {
            const string_view name = CommandLine::getArgumentName( argument );
            if ( std::find( std::begin( Internal::kArrStateVariable ), std::end( Internal::kArrStateVariable ), name ) != std::end( Internal::kArrStateVariable ) )
                return argument;
        }
        return {};
    }

    expected<string> AutomationUserDataRoot::resolve( bool bAllowOutside )
    {
        string root;
        if ( Process::tryReadEnvironmentNonEmpty( kUserDataRootVariable, root ) )
        {
            if ( bAllowOutside )
                return root;
            expected<void> under = validateUnderBase( root, getBaseFolder().str() );
            if ( under.has_value() == false )
                return unexpected( under.error() );
            return root;
        }
        if ( bAllowOutside )
            return string{}; // 사람이 고른 OS 사용자 폴더 그대로
        // 실행 뿌리는 실행마다 새 폴더다 — 옛 실행의 세이브가 없어 비울 것도, 거둘 형제도 없다(거두기는 `SavedCleanup`).
        root                                   = makeRunUserDataRoot( ProcessRoots::get()._run ).str();
        expected<void> validateUnderBaseResult = validateUnderBase( root, getBaseFolder().str() );
        if ( validateUnderBaseResult.has_value() == false )
            return unexpected( validateUnderBaseResult.error() ); // 부모가 실행 뿌리를 자동화 폴더 밖에 줬다
        if ( Process::trySetEnvironment( kUserDataRootVariable, root ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not set the user data root variable", root } );
        return root;
    }

    bool AutomationUserDataRoot::isOutsideAllowed()
    {
        return gv_automationAllowOutsideUserData;
    }

    UserDataFolderStat UserDataFolderStat::take( const AbsolutePath& folder )
    {
        UserDataFolderStat folderStat;
        folderStat._bExists = FileUtil::isFolder( folder );
        if ( folderStat._bExists == false )
            return folderStat;
        FileStat rootStat{};
        folderStat._latestWriteTicks = FileUtil::getFileStat( folder, rootStat, FileStatTarget::FileOrFolder ) ? static_cast<int64>( rootStat._writeTime ) : 0; // 못 읽으면 0 — 항목 시각이 채운다
        (void)FileUtil::forEachFolderEntry( folder, ScanDepth::Recursive, [&folderStat]( const FolderEntry& entry )
        {
            ++folderStat._entryCount;
            FileStat entryStat{};
            if ( FileUtil::getFileStat( entry.makePath(), entryStat, FileStatTarget::FileOrFolder ) && static_cast<int64>( entryStat._writeTime ) > folderStat._latestWriteTicks )
                folderStat._latestWriteTicks = static_cast<int64>( entryStat._writeTime );
            return true;
        } ); // 훑다 멈추면 그때까지의 수 — 다음에 찍을 때 달라져 바뀐 것으로 보인다(거짓 통과가 아니다)
        return folderStat;
    }

    SubsystemInitResult AutomationUserDataSubsystem::initializeSubsystem()
    {
        using Internal                 = AutomationUserDataRootInternal;
        const CommandLine& commandLine = engine::getSubsystem<CommandLine>();
        if ( commandLine.isAutomatedRun() == false )
            return SubsystemInitResult::Succeeded; // 사람의 실행은 사람의 폴더를 쓴다
        _platformFolder                = UserDataPath::findPlatformDataFolder( GameSelection::getName() );
        _platformStartStat             = _platformFolder.empty() ? UserDataFolderStat{} : UserDataFolderStat::take( _platformFolder );
        const bool       bAllowOutside = AutomationUserDataRoot::isOutsideAllowed();
        expected<string> root          = AutomationUserDataRoot::resolve( bAllowOutside );
        if ( root.has_value() == false )
            return reject( root.error() );
        _root = std::move( *root );
        // 실행마다 따로 써야 하는 상태 자리를 명령줄로 옮겼으면 그 자리도 사람의 폴더가 아니어야 한다(뿌리와 같은 판정 — 주지 않았으면 자동 자리라 볼 것이 없다).
        if ( bAllowOutside == false )
        {
            const vector<string> listPersonFolder = AutomationUserDataRoot::makePersonFolders();
            for ( const string_view name : Internal::kArrStateVariable )
            {
                const expected<string> path = Internal::readStateVariable( commandLine, name );
                if ( path.has_value() == false )
                    return reject( path.error() );
                if ( path->empty() )
                    continue;
                expected<void> allowed = AutomationUserDataRoot::validateStatePath( name, *path, listPersonFolder );
                if ( allowed.has_value() == false )
                    return reject( allowed.error() );
            }
        }
        SW_LOG_INFO_ID( "AutomationUserData.Root", "[Automation] user data root: %#", _root.empty() ? "(the OS user folder - allowed on purpose)" : _root.c_str() );
        return SubsystemInitResult::Succeeded;
    }

    SubsystemInitResult AutomationUserDataSubsystem::reject( const Error& error )
    {
        SW_LOG_ERROR_ID( "AutomationUserData.RootRejected", "[Automation] %#: %#", error.message(), error.detail() );
        // 시작할 수 없는 자동화 실행 — 초기화 실패(17)가 아니라 로드 오류(11)로 끝낸다(`App::getInitFailureExitCode`)
        engine::getSubsystem<QuitRequestSubsystem>().request( ProcessExitCode::LoadError );
        return SubsystemInitResult::Failed;
    }
} // namespace sw
