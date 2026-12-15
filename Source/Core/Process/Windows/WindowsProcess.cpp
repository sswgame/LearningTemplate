#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Process/JobObjectLimit.h"
#include "Core/Process/Process.h"
#include "Core/Process/StandardInputReader.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
    #include "Core/Base/Windows/ScopedWindowsHandle.h"

    #include <DbgHelp.h>
    #include <cstdlib>
    #include <shellapi.h>
    #include <shlobj.h>
    #include <thread>

namespace sw
{
    namespace
    {
        struct WindowsProcessInternal
        {
            /** @brief 절대 경로 실행 파일을 `CreateProcessW` 의 응용 프로그램 이름(UTF-16, 구분자 `\`)으로 바꿉니다. */
            static wstring toApplicationName( const string& executable )
            {
                string nativePath{ executable };
                StringUtil::replaceChar( nativePath, '/', '\\' );
                return StringUtil::utf8ToUTF16( nativePath.c_str() );
            }

            /**
             * @brief 명령의 실행 파일을 `CreateProcessW` 의 응용 프로그램 이름(전체 경로)으로 정합니다. 이름 명령은 `ProcessCommand::findInSearchPath` 로 찾습니다. 못 찾으면 빈 글입니다.
             * @details 응용 프로그램 이름 없이 명령줄만 주면 `CreateProcessW` 는 실행 파일 폴더 → 작업 폴더 → 시스템 폴더 → PATH 순으로 찾는다(작업 폴더의 `git.exe` 가 먼저 돈다).
             *          확장자가 없으면 `.exe` 를 붙인다(`CreateProcessW` 와 같은 규칙).
             */
            static wstring resolveApplicationName( const ProcessCommand& command )
            {
                if ( command._bSearchPath == false )
                    return toApplicationName( command._executable );
                if ( command._executable.empty() || command._executable.find_first_of( "\\/" ) != string::npos )
                    return {};
                string candidate = command._executable;
                if ( candidate.find( '.' ) == string::npos )
                    candidate += ".exe";
                string pathValue;
                if ( Process::tryReadEnvironmentNonEmpty( "PATH", pathValue ) == false )
                    return {};
                const string fullPath = ProcessCommand::findInSearchPath( candidate, pathValue, []( const string& path )
                {
                    const DWORD attributes = GetFileAttributesW( StringUtil::utf8ToUTF16( path.c_str() ).c_str() );
                    return attributes != INVALID_FILE_ATTRIBUTES && ( attributes & FILE_ATTRIBUTE_DIRECTORY ) == 0;
                } );
                return fullPath.empty() ? wstring{} : StringUtil::utf8ToUTF16( fullPath.c_str() );
            }

            /**
             * @brief 자식의 표준 출력 · 입력에 쓰는 파이프 끝 넷입니다. 쓰는 끝 · 읽는 끝 중 자식에게 줄 끝은 `closeChildEnds` 로 부모가 닫습니다.
             *        `launch` 가 `Process` 로 넘기지 않은 끝은 이 객체가 사라질 때 닫힌다(실패 경로마다 닫는 줄을 두지 않는다).
             */
            struct StdPipes
            {
                ScopedWindowsHandle _outRead;
                ScopedWindowsHandle _outWrite;
                ScopedWindowsHandle _inRead;
                ScopedWindowsHandle _inWrite;

                /**
                 * @brief 자식에게 넘긴 끝(표준 출력의 쓰는 끝, 표준 입력의 읽는 끝)을 닫습니다. 띄운 뒤 부모는 쓸모가 없다.
                 * @details 부모가 쓰는 끝을 쥐고 있으면 자식이 끝나도 읽는 쪽이 EOF 를 받지 못한다. 그래서 띄운 바로 뒤에 닫는다.
                 */
                void closeChildEnds()
                {
                    _outWrite.reset();
                    _inRead.reset();
                }
            };

            /**
             * @brief 이 프로세스의 환경에 @p listEntry 를 덮어쓴 UTF-16 환경 블록(`이름=값\0` 들 뒤에 `\0` 하나 더)을 만듭니다.
             * @details 이름은 대소문자를 가리지 않고 같게 본다(Windows 규칙). 블록은 이름 순(대소문자 무시)으로 정렬한다(`CreateProcessW` 문서가 권하는 모양).
             * @return 이름이 비었거나 `=` 를 품은 항목이 있으면 false 입니다(블록은 건드리지 않는다).
             */
            static bool makeEnvironmentBlock( const vector<ProcessEnvironmentEntry>& listEntry, vector<utf16>& outListBlock )
            {
                vector<wstring> listLine;
                LPWCH           pBase = GetEnvironmentStringsW();
                if ( pBase != nullptr )
                {
                    for ( const utf16* pLine = pBase; *pLine != L'\0'; pLine += wcslen( pLine ) + 1 )
                    {
                        listLine.emplace_back( pLine );
                    }
                    FreeEnvironmentStringsW( pBase );
                }
                for ( const ProcessEnvironmentEntry& entry : listEntry )
                {
                    if ( entry._name.empty() || entry._name.find( '=' ) != string::npos )
                        return false;
                    const wstring   name = StringUtil::utf8ToUTF16( entry._name.c_str() );
                    vector<wstring> listKept;
                    for ( const wstring& line : listLine )
                    {
                        const bool bLongEnough  = line.size() > name.size();
                        const bool bNameMatches = bLongEnough && _wcsnicmp( line.c_str(), name.c_str(), name.size() ) == 0;
                        const bool bSameName    = bNameMatches && line[name.size()] == L'=';
                        if ( bSameName == false )
                            listKept.push_back( line );
                    }
                    string text = entry._name; // 고정 버퍼로 지으면 긴 값(PATH 확장)이 말없이 잘린 채 자식에게 간다
                    text += '=';
                    text += entry._value;
                    listKept.push_back( StringUtil::utf8ToUTF16( text.c_str() ) );
                    listLine = std::move( listKept );
                }
                VectorUtil::sort( listLine, []( const wstring& left, const wstring& right )
                {
                    return _wcsicmp( left.c_str(), right.c_str() ) < 0;
                } );
                outListBlock.clear();
                for ( const wstring& line : listLine )
                {
                    outListBlock.insert( outListBlock.end(), line.c_str(), line.c_str() + line.size() + 1 );
                }
                if ( outListBlock.empty() )
                    outListBlock.push_back( L'\0' ); // 항목이 하나도 없는 블록도 널 두 개로 끝난다
                outListBlock.push_back( L'\0' );
                return true;
            }

            /**
             * @brief 표준 출력 파이프와, 표준 입력 파이프(@p bPipeStandardInput) 또는 NUL 을 엽니다. 비워 두면 자식은 표준 입력 핸들이 없다.
             *        실패하면 연 것을 닫고 false 입니다.
             */
            [[nodiscard]] static bool createStdPipes( bool bPipeStandardInput, StdPipes& outPipes )
            {
                SECURITY_ATTRIBUTES saAttribute{};
                saAttribute.nLength              = sizeof( SECURITY_ATTRIBUTES );
                saAttribute.bInheritHandle       = TRUE;
                saAttribute.lpSecurityDescriptor = nullptr;

                // `CreatePipe` 는 맨 핸들 둘을 채운다. 받자마자 소유 형식에 넘긴다.
                HANDLE hRead{ nullptr };
                HANDLE hWrite{ nullptr };
                if ( CreatePipe( &hRead, &hWrite, &saAttribute, 0 ) == FALSE )
                {
                    SW_LOG_ERROR_ID( "WindowsProcess.CreatePipeFailed", "CreatePipe failed!" );
                    return false;
                }
                outPipes._outRead.reset( hRead );
                outPipes._outWrite.reset( hWrite );
                SetHandleInformation( outPipes._outRead.get(), HANDLE_FLAG_INHERIT, 0 );

                // 표준 입력: 파이프(쓰는 끝은 이 프로세스만) 또는 NUL.
                if ( bPipeStandardInput )
                {
                    if ( CreatePipe( &hRead, &hWrite, &saAttribute, 0 ) == FALSE )
                    {
                        outPipes = StdPipes{};
                        SW_LOG_ERROR_ID( "WindowsProcess.CreatePipeStdinFailed", "CreatePipe (stdin) failed!" );
                        return false;
                    }
                    outPipes._inRead.reset( hRead );
                    outPipes._inWrite.reset( hWrite );
                    SetHandleInformation( outPipes._inWrite.get(), HANDLE_FLAG_INHERIT, 0 );
                }
                else
                {
                    // 열지 못하면 빈 핸들로 남고 자식은 표준 입력 없이 뜬다
                    outPipes._inRead.reset( CreateFileW( L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &saAttribute, OPEN_EXISTING, 0, nullptr ) );
                }
                return true;
            }

            /**
             * @brief 자식이 물려받는 핸들을 이 파이프 하나로 못박는 속성 목록입니다. `bInheritHandles = TRUE` 만 주면 이 프로세스의 *상속 가능한 핸들
             *        전부* 가 넘어간다. 두 스레드가 거의 동시에 자식을 띄우면 서로의 파이프 쓰기 끝을 물려받고, 그러면 한쪽의 읽기는 자기 자식이
             *        끝나도 EOF 를 못 받고 남의 자식이 끝날 때까지 막힌다(Microsoft 가 권하는 방법이 이 속성 목록이다).
             * @details 속성 목록은 핸들 배열을 복사하지 않고 가리킨다 — 배열이 `CreateProcessW` 까지 살아 있어야 한다. 그래서 배열과 목록을 한 객체가
             *          함께 들고 복사 · 이동을 막는다(배열을 만든 함수의 지역 변수로 두었더니 함수가 끝난 뒤 목록이 사라진 배열을 가리켜 모든 자식 띄우기가 졌다).
             */
            struct InheritedHandleList
            {
                HANDLE                       _arrHandle[2]{ nullptr, nullptr };
                vector<uint8>                _attributeBytes;
                LPPROC_THREAD_ATTRIBUTE_LIST _pAttributeList{ nullptr };

                InheritedHandleList()                                        = default;
                InheritedHandleList( const InheritedHandleList& )            = delete;
                InheritedHandleList& operator=( const InheritedHandleList& ) = delete;
                ~InheritedHandleList()
                {
                    if ( _pAttributeList != nullptr )
                        DeleteProcThreadAttributeList( _pAttributeList );
                }

                /** @brief @p pipes 의 자식 쪽 끝만 물려주는 목록을 만듭니다. 만들지 못하면 false 이고 목록은 비어 있습니다. */
                [[nodiscard]] bool initialize( const StdPipes& pipes )
                {
                    _arrHandle[0]                   = pipes._outWrite.get();
                    _arrHandle[1]                   = pipes._inRead.get();
                    const DWORD inheritedHandleSize = static_cast<DWORD>( sizeof( HANDLE ) * ( pipes._inRead.isValid() ? 2 : 1 ) );
                    SIZE_T      attributeListSize   = 0;
                    InitializeProcThreadAttributeList( nullptr, 1, 0, &attributeListSize );
                    _attributeBytes.resize( attributeListSize );
                    LPPROC_THREAD_ATTRIBUTE_LIST pList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>( _attributeBytes.data() );
                    if ( InitializeProcThreadAttributeList( pList, 1, 0, &attributeListSize ) == FALSE )
                        return false;
                    if ( UpdateProcThreadAttribute( pList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, static_cast<void*>( _arrHandle ), inheritedHandleSize, nullptr, nullptr ) == FALSE )
                    {
                        DeleteProcThreadAttributeList( pList );
                        return false;
                    }
                    _pAttributeList = pList;
                    return true;
                }
            };

            /**
             * @brief 셸 호출(`ShellExecuteW` · `SHOpenFolderAndSelectItems`) 동안 이 스레드의 COM 을 엽니다. Microsoft 가 셸 호출 앞에 요구한다.
             * @details 이미 다른 모델로 열린 스레드(`RPC_E_CHANGED_MODE`)는 그대로 쓰고 닫지 않는다 — 연 쪽이 닫는다.
             */
            struct ScopedShellCom
            {
                HRESULT _result;

                ScopedShellCom()
                    : _result{ CoInitializeEx( nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE ) }
                {
                }
                ScopedShellCom( const ScopedShellCom& )            = delete;
                ScopedShellCom& operator=( const ScopedShellCom& ) = delete;
                ~ScopedShellCom()
                {
                    if ( SUCCEEDED( _result ) )
                        CoUninitialize();
                }
            };
        };
    } // namespace

    void Process::shutdown()
    {
        // 닫는 차례가 계약이다: 표준 입력의 쓰는 끝(자식이 EOF 를 받는다) → 출력의 읽는 끝(출력에 막힌 자식이 풀린다) → 자식을 거둔 뒤 스레드 · 프로세스 → Job.
        // 칸이 크로스 플랫폼 `void*` 라 소유 형식을 멤버로 들지 못한다(`ScopedWindowsHandle::closeAndClear` 설명).
        closeInput();
        ScopedWindowsHandle::closeAndClear( _pStdOutRead );

        // POSIX 와 같은 계약 — 도는 자식은 `_releaseMode` 대로 죽이거나 끝날 때까지 기다린 뒤 놓는다(Windows 는 좀비가 없지만 두 플랫폼이 같은 일을 한다).
        if ( _pNativeHandle != nullptr && WaitForSingleObject( static_cast<HANDLE>( _pNativeHandle ), 0 ) == WAIT_TIMEOUT )
        {
            if ( _releaseMode == ProcessReleaseMode::Terminate || _bEndWithParent ) // 부모와 함께 끝낼 자식은 기다리지 않고 트리째 끝낸다 — POSIX 와 같은 순서
            {
                (void)terminate();
            }
            else
            {
                SW_LOG_WARNING_ID( "Process.WaitingOnRelease", "Releasing a running child (pid %#) - waiting for it to exit; call terminate() first or launch with ProcessReleaseMode::Terminate",
                                   _processID.load() );
            }
            (void)WaitForSingleObject( static_cast<HANDLE>( _pNativeHandle ), INFINITE );
        }

        ScopedWindowsHandle::closeAndClear( _pNativeThread );
        ScopedWindowsHandle::closeAndClear( _pNativeHandle );

        // 자식은 위에서 끝났다. Job 핸들을 닫으면 부모와 함께 끝낼 자식(`_bEndWithParent`, KILL_ON_JOB_CLOSE)은 트리째 끝나고, 그 밖의 Job 은 핸들만 닫는다(떼어 띄운 손자는 살린다).
        ScopedWindowsHandle::closeAndClear( _pNativeJob );

        _bufferedOutput.clear();
        _processID.store( 0 );
        _bEndWithParent = false;
    }

    bool Process::launch( const ProcessCommand& command, const ProcessParams& params )
    {
        using Internal = WindowsProcessInternal;
        shutdown();

        if ( command._executable.empty() )
        {
            SW_LOG_ERROR_ID( "Process.NoExecutable", "Process launch needs an executable" );
            return false;
        }

        // 환경 덮어쓰기는 파이프를 열기 전에 만든다 — 이름이 잘못되면 닫을 것이 없는 채로 실패한다.
        vector<utf16> listEnvironmentBlock;
        if ( params._listEnvironment.empty() == false && Internal::makeEnvironmentBlock( params._listEnvironment, listEnvironmentBlock ) == false )
        {
            SW_LOG_ERROR_ID( "Process.InvalidEnvironmentName", "Process launch got an environment entry with an empty name or '=' in the name" );
            return false;
        }

        Internal::StdPipes pipes;
        if ( Internal::createStdPipes( params._bPipeStandardInput, pipes ) == false )
            return false;

        const string commandString = command.toCommandLine();
        wstring      wsCommandLine = StringUtil::utf8ToUTF16( commandString.c_str() );
        wstring      wsBuildDir    = StringUtil::utf8ToUTF16( params._workingFolder.c_str() );

        Internal::InheritedHandleList inheritedHandles;
        if ( inheritedHandles.initialize( pipes ) == false )
        {
            SW_LOG_ERROR_ID( "WindowsProcess.FailedRestrictInheritedHandles", "Failed to restrict inherited handles for: %#", commandString.c_str() );
            return false;
        }

        STARTUPINFOEXW startupInfo{};
        startupInfo.StartupInfo.cb         = sizeof( STARTUPINFOEXW );
        startupInfo.StartupInfo.hStdError  = pipes._outWrite.get();
        startupInfo.StartupInfo.hStdOutput = pipes._outWrite.get();
        startupInfo.StartupInfo.hStdInput  = pipes._inRead.get();
        startupInfo.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        startupInfo.lpAttributeList = inheritedHandles._pAttributeList;

        // 정상 종료 요청(`requestStop` — 콘솔 그룹에 Ctrl+Break)을 받을 자식은 이 프로세스의 콘솔을 나눠 써야 한다. CREATE_NO_WINDOW 는 숨은 새 콘솔을
        // 만들어 이벤트가 닿지 않는다. 이 프로세스에 콘솔이 없으면(서비스 · 창 앱) 나눠 쓸 것이 없으니 그대로 숨긴다 — 새 콘솔 창이 뜨지 않게.
        DWORD      consoleProcessID = 0;
        const bool bShareConsole    = params._bNewProcessGroup && GetConsoleProcessList( &consoleProcessID, 1 ) != 0;
        // 멈춘 채 띄워 Job 에 넣은 뒤 돌린다 — 넣기 전에 돌면 그 사이 띄운 손자가 Job 밖에 남는다.
        const DWORD creationFlags = CREATE_SUSPENDED | ( params._bCreateWindow || bShareConsole ? 0 : CREATE_NO_WINDOW ) | EXTENDED_STARTUPINFO_PRESENT |
                                    ( params._bNewProcessGroup ? CREATE_NEW_PROCESS_GROUP : 0 ) | ( listEnvironmentBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT );

        PROCESS_INFORMATION pi{};
        // 실행 파일은 늘 전체 경로로 넘긴다 — 명령줄만 주면 작업 폴더까지 뒤진다(`resolveApplicationName`). 못 찾았으면 띄우지 않은 것으로 간다.
        const wstring wsApplication = WindowsProcessInternal::resolveApplicationName( command );
        const BOOL    bCreated      = wsApplication.empty() ? FALSE : CreateProcessW( wsApplication.c_str(), wsCommandLine.data(), nullptr, nullptr, TRUE, creationFlags,
                                                                              listEnvironmentBlock.empty() ? nullptr : listEnvironmentBlock.data(), // nullptr 이면 이 프로세스의 환경을 그대로 물려준다
                                                                              params._workingFolder.empty() ? nullptr : wsBuildDir.c_str(), &startupInfo.StartupInfo, &pi );

        pipes.closeChildEnds();

        if ( bCreated == FALSE )
        {
            SW_LOG_ERROR_ID( "Process.LaunchFailed", "Failed to launch command: %#", commandString.c_str() );
            return false;
        }
        // 아래 실패 경로는 return 만 한다. 지역 소유 핸들이 Job → 스레드 → 프로세스 → 남은 파이프 끝 차례로 닫힌다.
        ScopedWindowsHandle process{ pi.hProcess };
        ScopedWindowsHandle thread{ pi.hThread };

        // 자식 트리를 Job 하나로 묶는다(`terminate` — POSIX 의 프로세스 그룹과 같은 뜻). 묶지 못하면 손자를 멈출 수 없으니 띄우지 않은 것으로 돌린다.
        ScopedWindowsHandle job{ CreateJobObjectW( nullptr, nullptr ) };
        // 부모와 함께 끝낼 자식은 Job 의 마지막 핸들이 닫힐 때 트리째 끝낸다 — 이 프로세스가 죽으면 OS 가 핸들을 닫는다(감사 E-15). 걸지 못하면 띄우지 않는다(고아를 남기지 않는다).
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        const bool bLimitSet                   = params._bEndWithParent == false || ( job.isValid() && SetInformationJobObject( job.get(), JobObjectExtendedLimitInformation, &limit, sizeof( limit ) ) != FALSE );
        const bool bJobReady                   = job.isValid() && bLimitSet;
        if ( bJobReady == false || AssignProcessToJobObject( job.get(), process.get() ) == FALSE )
        {
            const DWORD error = GetLastError();
            TerminateProcess( process.get(), 1 );
            SW_LOG_ERROR_ID( "WindowsProcess.JobAssignFailed", "Failed to put the child in a job object (error %#): %#", static_cast<uint32>( error ), commandString.c_str() );
            return false;
        }
        ResumeThread( thread.get() );

        // 소유가 이 `Process` 의 칸으로 넘어간다(`shutdown` · `waitForExit` · `closeInput` 이 닫는다).
        _pNativeJob       = job.release();
        _pNativeHandle    = process.release();
        _pNativeThread    = thread.release();
        _pStdOutRead      = pipes._outRead.release();
        _pStdInWrite      = pipes._inWrite.release();
        _bNewProcessGroup = params._bNewProcessGroup;
        _releaseMode      = params._releaseMode;
        _bEndWithParent   = params._bEndWithParent;
        _processID.store( static_cast<int32>( pi.dwProcessId ) );

        return true;
    }

    optional<DetachedProcessID> Process::launchDetached( const ProcessCommand& command, const ProcessParams& params )
    {
        if ( params._bEndWithParent )
        {
            SW_LOG_ERROR_ID( "Process.DetachedEndWithParent", "A detached process cannot end with its parent - launch it attached" );
            return nullopt;
        }
        if ( command._executable.empty() )
        {
            SW_LOG_ERROR_ID( "Process.NoExecutable", "Detached process launch needs an executable" );
            return nullopt;
        }
        if ( params._listEnvironment.empty() == false )
        {
            SW_LOG_ERROR_ID( "Process.DetachedEnvironment", "Detached process launch does not take environment overrides - use Process::launch" );
            return nullopt;
        }
        const string  commandString = command.toCommandLine();
        wstring       wsCommandLine = StringUtil::utf8ToUTF16( commandString.c_str() );
        const wstring wsFolder      = StringUtil::utf8ToUTF16( params._workingFolder.c_str() );

        STARTUPINFOW startupInfo{};
        startupInfo.cb = sizeof( STARTUPINFOW );

        // 핸들을 하나도 물려주지 않는다(bInheritHandles = FALSE) — 띄운 프로그램이 이 프로세스의 파이프 · 파일을 붙들지 않는다.
        PROCESS_INFORMATION pi{};
        const wstring       wsApplication = WindowsProcessInternal::resolveApplicationName( command );
        const BOOL          bCreated      = wsApplication.empty() ? FALSE : CreateProcessW( wsApplication.c_str(), wsCommandLine.data(), nullptr, nullptr, FALSE, params._bCreateWindow ? 0 : CREATE_NO_WINDOW, nullptr, params._workingFolder.empty() ? nullptr : wsFolder.c_str(), &startupInfo, &pi );
        if ( bCreated == FALSE )
        {
            SW_LOG_ERROR_ID( "Process.LaunchDetachedFailed", "Failed to launch detached command: %#", commandString.c_str() );
            return nullopt;
        }

        // 분리 실행은 핸들을 들지 않는다. 돌아가면서 닫는다(스레드 → 프로세스)
        const ScopedWindowsHandle process{ pi.hProcess };
        const ScopedWindowsHandle thread{ pi.hThread };
        return DetachedProcessID{ static_cast<uint32>( pi.dwProcessId ) };
    }

    bool Process::waitForDetachedExit( DetachedProcessID id, uint32 timeoutMilliseconds )
    {
        const ScopedWindowsHandle process{ OpenProcess( SYNCHRONIZE, FALSE, static_cast<DWORD>( id._value ) ) };
        if ( process.isValid() == false )
            return GetLastError() == ERROR_INVALID_PARAMETER; // 그 id 의 프로세스가 없다 — 이미 끝났다
        return WaitForSingleObject( process.get(), timeoutMilliseconds ) == WAIT_OBJECT_0;
    }

    bool Process::launchURLPlatform( string_view url )
    {
        const WindowsProcessInternal::ScopedShellCom com;
        const wstring                                wideURL = StringUtil::utf8ToUTF16( string( url ).c_str() );
        // cmd 를 거치지 않고 스킴의 연결 처리기를 찾는다. 입구(`launchURL`)가 http(s) 만 통과시키므로 브라우저만 뜬다. 32 이하는 오류 코드다(ShellExecute 의 옛 계약).
        const INT_PTR result = reinterpret_cast<INT_PTR>( ShellExecuteW( nullptr, L"open", wideURL.c_str(), nullptr, nullptr, SW_SHOWNORMAL ) );
        if ( result <= 32 )
        {
            SW_LOG_ERROR_ID( "WindowsProcess.ShellExecuteWFailedURL", "ShellExecuteW failed (%#) for URL: %#", static_cast<int64>( result ), string( url ) );
            return false;
        }
        return true;
    }

    bool Process::showInFileManager( string_view filePath )
    {
        // 탐색기는 백슬래시 경로만 고른다(슬래시면 ILCreateFromPathW 가 못 찾는다).
        string windowsPath( filePath );
        for ( utf8& character : windowsPath )
        {
            if ( character == '/' )
                character = '\\';
        }
        const WindowsProcessInternal::ScopedShellCom com;
        const wstring                                widePath = StringUtil::utf8ToUTF16( windowsPath.c_str() );
        PIDLIST_ABSOLUTE                             pItem    = ILCreateFromPathW( widePath.c_str() );
        if ( pItem == nullptr )
        {
            SW_LOG_ERROR_ID( "WindowsProcess.ILCreateFromPathWFailed", "ILCreateFromPathW failed for: %#", windowsPath );
            return false;
        }
        const HRESULT result = SHOpenFolderAndSelectItems( pItem, 0, nullptr, 0 );
        ILFree( pItem );
        if ( FAILED( result ) )
        {
            SW_LOG_ERROR_ID( "WindowsProcess.SHOpenFolderAndSelectItemsFailedHRESULT", "SHOpenFolderAndSelectItems failed (HRESULT %#) for: %#", static_cast<uint32>( result ), windowsPath );
            return false;
        }
        return true;
    }

    size_t Process::readOutputBytes( utf8* pBuffer, size_t capacity )
    {
        DWORD bytesRead = 0;
        if ( ReadFile( static_cast<HANDLE>( _pStdOutRead ), pBuffer, static_cast<DWORD>( capacity ), &bytesRead, nullptr ) == FALSE )
            return 0; // 쓰는 쪽이 닫혔다(ERROR_BROKEN_PIPE) — 끝
        return static_cast<size_t>( bytesRead );
    }

    expected<int32> Process::waitForExit()
    {
        if ( _pNativeHandle == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "there is no child process to wait for" } );

        if ( WaitForSingleObject( static_cast<HANDLE>( _pNativeHandle ), INFINITE ) != WAIT_OBJECT_0 )
            return unexpected( Error{ ErrorKind::ExternalFailure, "WaitForSingleObject failed on the child process" } );

        DWORD      exitCode  = 0;
        const BOOL bExitCode = GetExitCodeProcess( static_cast<HANDLE>( _pNativeHandle ), &exitCode );
        // POSIX 와 같은 계약으로 자식을 놓는다 — 두 번째 `waitForExit` 은 오류, `getProcessID` 는 0. Job 은 남긴다(`terminate` 가 떼어 둔 손자를 끝낼 수 있게).
        ScopedWindowsHandle::closeAndClear( _pNativeHandle );
        ScopedWindowsHandle::closeAndClear( _pNativeThread );
        _processID.store( 0 );
        if ( bExitCode == FALSE )
            return unexpected( Error{ ErrorKind::ExternalFailure, "GetExitCodeProcess failed on the child process" } );
        return static_cast<int32>( exitCode );
    }

    bool Process::terminate( int32 exitCode )
    {
        if ( _pNativeJob == nullptr )
            return false;

        return TerminateJobObject( static_cast<HANDLE>( _pNativeJob ), static_cast<UINT>( exitCode ) ) != FALSE;
    }

    bool Process::writeInput( string_view text )
    {
        if ( _pStdInWrite == nullptr )
            return false;
        size_t written = 0;
        while ( written < text.size() )
        {
            DWORD chunk = 0;
            if ( WriteFile( static_cast<HANDLE>( _pStdInWrite ), text.data() + written, static_cast<DWORD>( text.size() - written ), &chunk, nullptr ) == FALSE )
                return false;
            written += chunk;
        }
        return true;
    }

    void Process::closeInput()
    {
        ScopedWindowsHandle::closeAndClear( _pStdInWrite );
    }

    bool Process::requestStop()
    {
        const int32 processID = _processID.load();
        // Ctrl+Break 는 콘솔 그룹에 간다 — 새 그룹으로 띄운 자식이 아니면 이 프로세스(와 같은 콘솔의 모두)가 받는다.
        return _bNewProcessGroup && processID > 0 && GenerateConsoleCtrlEvent( CTRL_BREAK_EVENT, static_cast<DWORD>( processID ) ) != FALSE;
    }

    #if !defined( SW_SHIPPING )
    expected<string> Process::requestDump( string_view dumpPath )
    {
        const int32 processID = _processID.load();
        if ( _pNativeHandle == nullptr || processID <= 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the child process is not running - nothing to dump" } );
        const string path{ dumpPath };
        // 파일 층(`PlatformFileUtil`)은 이 층 위라 OS 에 바로 연다(구분자는 실행 파일 이름과 같은 규칙으로 바꾼다).
        ScopedWindowsHandle file{ CreateFileW( WindowsProcessInternal::toApplicationName( path ).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr ) };
        if ( file.isValid() == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not create the dump file", path } );
        // 남의 프로세스라 스냅샷이 필요 없다(자기 덤프의 로더 교착은 덤프하는 스레드가 덤프되는 프로세스 안에 있을 때의 일이다 — `WindowsCrashHandler`).
        constexpr MINIDUMP_TYPE kDumpType = static_cast<MINIDUMP_TYPE>( MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory );
        const BOOL              bWritten  = MiniDumpWriteDump( static_cast<HANDLE>( _pNativeHandle ), static_cast<DWORD>( processID ), file.get(), kDumpType, nullptr, nullptr, nullptr );
        const DWORD             dumpError = bWritten != FALSE ? ERROR_SUCCESS : GetLastError();
        file.reset(); // 돌려주기 전에 닫는다(부른 쪽이 그 경로를 바로 읽는다)
        if ( bWritten == FALSE )
        {
            fixed_string<constant::buffer::kMax1024> detail;
            detail.assignFormatTruncated( "%# (error %#)", path, static_cast<uint32>( dumpError ) );
            return unexpected( Error{ ErrorKind::ExternalFailure, "MiniDumpWriteDump failed on the child process", detail.view() } );
        }
        return path;
    }
    #endif

    bool Process::isRunning() const
    {
        if ( _pNativeHandle == nullptr )
            return false;

        // 종료 코드로 묻지 않는다. `STILL_ACTIVE` 의 값이 259 라서, 259 로 끝난 자식은 영원히 실행 중으로 보인다
        // (`cmd /c exit 259` 로 재현된다). 핸들 자체가 신호 상태인지 묻는 것이 올바른 방법이다.
        return WaitForSingleObject( static_cast<HANDLE>( _pNativeHandle ), 0 ) == WAIT_TIMEOUT;
    }

    bool Process::waitForAnyExit( const vector<const Process*>& listProcess, Duration timeout )
    {
        HANDLE arrHandle[MAXIMUM_WAIT_OBJECTS];
        DWORD  handleCount = 0;
        for ( const Process* pProcess : listProcess )
        {
            if ( pProcess->_pNativeHandle == nullptr )
                return true; // 띄우지 않았거나 이미 거뒀다
            if ( handleCount < MAXIMUM_WAIT_OBJECTS )
                arrHandle[handleCount++] = static_cast<HANDLE>( pProcess->_pNativeHandle );
        }
        if ( handleCount == 0 )
            return false;
        constexpr int64 kMaxWaitMilliseconds = 0x7fffffff;                                                    // INFINITE(0xFFFFFFFF)와 겹치지 않게 자른다
        const int64     timeoutMilli         = timeout > Duration::zero() ? timeout.toMilliseconds() + 1 : 0; // 밀리초 아래를 올림한다
        const DWORD     waited               = WaitForMultipleObjects( handleCount, arrHandle, FALSE, static_cast<DWORD>( timeoutMilli < kMaxWaitMilliseconds ? timeoutMilli : kMaxWaitMilliseconds ) );
        return waited < WAIT_OBJECT_0 + handleCount; // 시한(WAIT_TIMEOUT) · 실패(WAIT_FAILED)는 그보다 크다
    }

    int32 Process::getCurrentProcessID()
    {
        return static_cast<int32>( GetCurrentProcessId() );
    }

    void Process::exitImmediately( int32 exitCode )
    {
        TerminateProcess( GetCurrentProcess(), static_cast<UINT>( exitCode ) );
        // TerminateProcess 는 자기 프로세스면 돌아오지 않는다 — 돌아왔으면(거절) 표준 즉시 종료로 끝낸다.
        std::_Exit( exitCode );
    }

    string Process::getHostName()
    {
        utf16 arrBuffer[MAX_COMPUTERNAME_LENGTH + 1]{};
        DWORD length = static_cast<DWORD>( MAX_COMPUTERNAME_LENGTH + 1 );
        if ( GetComputerNameW( arrBuffer, &length ) == FALSE )
            return {};
        return StringUtil::utf16ToUTF8( arrBuffer );
    }

    uint32 Process::getUsableProcessorCount()
    {
        uint32    count       = 0;
        DWORD_PTR processMask = 0;
        DWORD_PTR systemMask  = 0;
        if ( GetProcessAffinityMask( GetCurrentProcess(), &processMask, &systemMask ) != FALSE )
        {
            for ( uint64 mask = static_cast<uint64>( processMask ); mask != 0; mask &= mask - 1 )
            {
                ++count;
            }
        }
        // Job 의 친화도 한도는 프로세스 친화도 마스크에 이미 들어 있어 따로 읽지 않는다
        if ( count == 0 )
            count = std::thread::hardware_concurrency();
        const optional<uint32> jobLimit = JobObjectLimit::readProcessorLimit();
        if ( jobLimit.has_value() && *jobLimit < count )
            count = *jobLimit;
        return count == 0 ? 1 : count;
    }

    optional<uint64> Process::readMemoryLimit()
    {
        return JobObjectLimit::readMemoryLimit();
    }

    #if !defined( SW_SHIPPING )
    bool Process::isDebuggerPresent()
    {
        return IsDebuggerPresent() != FALSE;
    }
    #endif
} // namespace sw

// ------------------------------------------------------------------------------
// Process — 환경 변수
// ------------------------------------------------------------------------------

namespace sw
{
    namespace
    {
        struct WindowsProcessEnvironmentInternal
        {
            /** @brief 읽는 동안 다른 스레드가 값을 바꿔 길이가 달라지면 다시 읽는 횟수의 상한입니다. */
            static constexpr uint32 kMaxReadAttempts = 4;

            static bool isValidName( string_view name ) { return name.empty() == false && name.find( '=' ) == string_view::npos; }
        };
    } // namespace

    bool Process::tryReadEnvironment( string_view name, string& outValue )
    {
        using Internal = WindowsProcessEnvironmentInternal;
        outValue.clear();
        if ( Internal::isValidName( name ) == false )
            return false;
        const wstring wideName = StringUtil::utf8ToUTF16( string{ name }.c_str() );
        for ( uint32 attempt = 0; attempt < Internal::kMaxReadAttempts; ++attempt )
        {
            // 값이 빈 변수도 0 을 돌려준다 — 오류 코드를 먼저 지워 "없음"(ERROR_ENVVAR_NOT_FOUND)과 가른다.
            SetLastError( ERROR_SUCCESS );
            const DWORD required = GetEnvironmentVariableW( wideName.c_str(), nullptr, 0 );
            if ( required == 0 )
                return GetLastError() != ERROR_ENVVAR_NOT_FOUND; // 빈 값이면 true
            vector<utf16> listBuffer( static_cast<size_t>( required ), L'\0' );
            // 빈 값이면 길이는 1(끝의 널)이고 읽은 글자 수는 0 이다 — 0 은 "그 사이 지워짐"(ERROR_ENVVAR_NOT_FOUND)일 때만 실패다.
            SetLastError( ERROR_SUCCESS );
            const DWORD written = GetEnvironmentVariableW( wideName.c_str(), listBuffer.data(), required );
            if ( written == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND )
                return false;
            if ( written >= required )
                continue;                                            // 그 사이 길어졌다 — 다시 길이를 잰다
            outValue = StringUtil::utf16ToUTF8( listBuffer.data() ); // 끝의 널은 API 가 적었다
            return true;
        }
        return false;
    }

    bool Process::trySetEnvironment( string_view name, string_view value )
    {
        if ( WindowsProcessEnvironmentInternal::isValidName( name ) == false )
            return false;
        const wstring wideName  = StringUtil::utf8ToUTF16( string{ name }.c_str() );
        const wstring wideValue = StringUtil::utf8ToUTF16( string{ value }.c_str() );
        // OS 환경과 CRT 복사본을 함께 바꾼다 — CRT 의 `getenv` 를 읽는 서드파티 코드(Tracy 클라이언트)는 복사본을 본다.
        // `_wputenv_s` 는 빈 값을 "지우기"로 읽어 옛 값이 복사본에 남지 않게 한다. 마지막에 OS 환경을 최종 값(빈 값 포함)으로 맞춘다.
        const bool bCRTSet = _wputenv_s( wideName.c_str(), wideValue.c_str() ) == 0;
        const bool bOSSet  = SetEnvironmentVariableW( wideName.c_str(), wideValue.c_str() ) != FALSE;
        return bCRTSet && bOSSet;
    }

    bool Process::tryUnsetEnvironment( string_view name )
    {
        if ( WindowsProcessEnvironmentInternal::isValidName( name ) == false )
            return false;
        const wstring wideName = StringUtil::utf8ToUTF16( string{ name }.c_str() );
        // 없던 변수를 지울 때 `SetEnvironmentVariableW` 는 ERROR_ENVVAR_NOT_FOUND 로 실패한다 — 지워진 상태가 목적이므로 성공으로 본다.
        const bool bOSCleared = SetEnvironmentVariableW( wideName.c_str(), nullptr ) != FALSE || GetLastError() == ERROR_ENVVAR_NOT_FOUND;
        return bOSCleared && _wputenv_s( wideName.c_str(), L"" ) == 0;
    }
} // namespace sw

// ------------------------------------------------------------------------------
// ThreadCrashStack
// ------------------------------------------------------------------------------

namespace sw
{
    namespace
    {
        struct WindowsThreadCrashStackInternal
        {
            /**
             * @brief 넘친 뒤 핸들러가 쓸 스택 영역입니다(`SetThreadStackGuarantee`).
             * @details 스택 오버플로는 스택이 바닥난 채로 필터에 들어옵니다. 영역이 없으면 필터의 첫 호출에서 다시 넘쳐 아무것도 남지 않습니다
             *          (실측: 덤프 0 바이트). 미니덤프 · 심볼 변환 · 8 KB 문자열 버퍼가 차례로 들어가는 크기입니다 — 실측으로 64 KB 에서 덤프가 온전합니다.
             */
            static constexpr ULONG kStackGuaranteeBytes = 64 * 1024;
        };
    } // namespace
} // namespace sw

namespace sw
{
    void ThreadCrashStack::initializeCurrentThread()
    {
        ULONG guaranteeBytes = WindowsThreadCrashStackInternal::kStackGuaranteeBytes;
        SetThreadStackGuarantee( &guaranteeBytes );
    }

    void ThreadCrashStack::releaseCurrentThread()
    {
    }
} // namespace sw

// ------------------------------------------------------------------------------
// StandardInputReader
// ------------------------------------------------------------------------------

namespace sw
{
    namespace
    {
        struct WindowsStandardInputReaderInternal
        {
            /** @brief 표준 입력 핸들이 무엇인가 — 기다리는 방법이 종류마다 다르다. */
            enum class InputKind : uint8
            {
                None,    ///< 핸들이 없다(서비스) — 바로 EOF
                Console, ///< 콘솔 — 키 입력을 기다렸다 읽는다
                Pipe,    ///< 파이프 — 쌓인 바이트를 들여다보고 읽는다(읽기가 막히면 멈춤 요청을 못 본다)
                File,    ///< 파일 · NUL — 끝까지 읽는다
            };

            static InputKind classify( HANDLE hInput )
            {
                if ( hInput == nullptr || hInput == INVALID_HANDLE_VALUE )
                    return InputKind::None;
                const DWORD fileType = GetFileType( hInput );
                DWORD       mode     = 0;
                if ( fileType == FILE_TYPE_CHAR && GetConsoleMode( hInput, &mode ) != FALSE )
                    return InputKind::Console;
                if ( fileType == FILE_TYPE_PIPE )
                    return InputKind::Pipe;
                return InputKind::File;
            }

            /** @brief 콘솔에 친 글자를 되돌려 보여 줍니다. 입력 레코드를 직접 읽으면 콘솔이 메아리를 하지 않는다. 표준 출력이 콘솔이 아니면(돌림) 실패하고 메아리만 빠진다. */
            static void echo( HANDLE hOutput, const utf16* pText, DWORD count )
            {
                DWORD written = 0;
                (void)WriteConsoleW( hOutput, pText, count, &written, nullptr );
            }

            /**
             * @brief 키 입력 하나(@p character)를 줄 조각 @p inoutLine 에 엮습니다. Enter 는 개행, Backspace 는 이 줄의 마지막 글자 지우기, 글자 없는 키(화살표 · Shift)는 버린다.
             * @details 서로게이트 쌍은 두 레코드로 온다. 앞 절반은 @p inoutPendingHigh 에 두었다가 뒤 절반과 이어 바꾼다(따로 바꾸면 쌍이 깨진다).
             */
            static void appendConsoleCharacter( utf16 character, string& inoutLine, utf16& inoutPendingHigh, HANDLE hOutput )
            {
                if ( character == 0 )
                    return;
                if ( character == L'\r' )
                {
                    inoutLine.push_back( '\n' );
                    echo( hOutput, L"\r\n", 2 );
                    return;
                }
                if ( character == L'\b' )
                {
                    const bool bLineHasCharacter = inoutLine.empty() == false && inoutLine.back() != '\n';
                    if ( bLineHasCharacter )
                    {
                        inoutLine.resize( StringUtil::backOffToUTF8CharacterStart( inoutLine.data(), inoutLine.size() - 1 ) );
                        echo( hOutput, L"\b \b", 3 );
                    }
                    return;
                }
                utf16        arrUnits[3]{};
                const size_t prefixCount   = inoutPendingHigh != 0 ? 1 : 0;
                arrUnits[0]                = inoutPendingHigh;
                arrUnits[prefixCount]      = character;
                inoutPendingHigh           = 0;
                const size_t completeCount = StringUtil::findUTF16CompleteLength( arrUnits, prefixCount + 1 );
                if ( completeCount < prefixCount + 1 )
                    inoutPendingHigh = arrUnits[completeCount];
                if ( completeCount == 0 )
                    return;
                arrUnits[completeCount] = L'\0';
                inoutLine += StringUtil::utf16ToUTF8( arrUnits );
                echo( hOutput, arrUnits, static_cast<DWORD>( completeCount ) );
            }
        };
    } // namespace

    bool StandardInputReader::readLinePlatform( const StopToken& stopToken, string& outLine )
    {
        const HANDLE                                        hInput = GetStdHandle( STD_INPUT_HANDLE );
        const WindowsStandardInputReaderInternal::InputKind kind   = WindowsStandardInputReaderInternal::classify( hInput );
        for ( ;; )
        {
            if ( Process::takeBufferedLine( _partialLine, false, outLine ) )
                return true;
            if ( stopToken.isStopRequested() )
                return false;
            bool bEndOfInput = false;
            switch ( kind )
            {
                case WindowsStandardInputReaderInternal::InputKind::None:
                {
                    bEndOfInput = true;
                    break;
                }
                case WindowsStandardInputReaderInternal::InputKind::Console:
                {
                    // Enter 까지 막히는 ReadConsoleW 를 쓰지 않는다. 그 읽기는 `stop` 의 취소가 듣지 않아 Enter 없이 두면 종료가 5 초 뒤 치명 오류로 멈췄다.
                    // 신호가 선 뒤 쌓인 입력 레코드만 읽어 줄을 직접 엮으므로 막히지 않고, 멈춤 요청은 대기 시한(100 ms)마다 본다.
                    if ( WaitForSingleObject( hInput, 100 ) != WAIT_OBJECT_0 )
                        continue;
                    INPUT_RECORD arrRecord[64];
                    DWORD        recordCount = 0;
                    if ( ReadConsoleInputW( hInput, arrRecord, static_cast<DWORD>( SW_COUNT_OF( arrRecord ) ), &recordCount ) == FALSE )
                    {
                        bEndOfInput = true;
                        break;
                    }
                    const HANDLE hOutput = GetStdHandle( STD_OUTPUT_HANDLE );
                    for ( DWORD recordIndex = 0; recordIndex < recordCount; ++recordIndex )
                    {
                        const INPUT_RECORD& record = arrRecord[recordIndex];
                        if ( record.EventType != KEY_EVENT || record.Event.KeyEvent.bKeyDown == FALSE )
                            continue; // 포커스 · 마우스 · 창 크기 · 키 뗌
                        for ( WORD repeatIndex = 0; repeatIndex < record.Event.KeyEvent.wRepeatCount; ++repeatIndex )
                        {
                            WindowsStandardInputReaderInternal::appendConsoleCharacter( record.Event.KeyEvent.uChar.UnicodeChar, _partialLine, _pendingHighSurrogate, hOutput );
                        }
                    }
                    break;
                }
                case WindowsStandardInputReaderInternal::InputKind::Pipe:
                {
                    // 바이트가 오거나 쓰는 쪽이 닫을 때까지 막힌다(파이프는 쌓인 만큼만 돌려준다). 멈춤은 `stop` 이 이 읽기를 취소해 깨운다(`cancelReadPlatform`).
                    utf8  arrBuffer[512];
                    DWORD readCount = 0;
                    if ( ReadFile( hInput, arrBuffer, static_cast<DWORD>( sizeof( arrBuffer ) ), &readCount, nullptr ) == FALSE )
                    {
                        if ( GetLastError() == ERROR_OPERATION_ABORTED )
                            continue;       // 취소됐다 — 고리 머리가 멈춤 요청을 본다
                        bEndOfInput = true; // 쓰는 쪽이 닫았다(ERROR_BROKEN_PIPE)
                        break;
                    }
                    if ( readCount == 0 )
                    {
                        bEndOfInput = true;
                        break;
                    }
                    _partialLine.append( arrBuffer, readCount );
                    break;
                }
                case WindowsStandardInputReaderInternal::InputKind::File:
                {
                    utf8  arrBuffer[512];
                    DWORD readCount = 0;
                    if ( ReadFile( hInput, arrBuffer, sizeof( arrBuffer ), &readCount, nullptr ) == FALSE || readCount == 0 )
                    {
                        bEndOfInput = true;
                        break;
                    }
                    _partialLine.append( arrBuffer, readCount );
                    break;
                }
            }
            if ( bEndOfInput )
            {
                if ( Process::takeBufferedLine( _partialLine, true, outLine ) )
                    return true; // 개행 없는 마지막 줄도 명령이다
                _endOfInput.store( 1 );
                return false;
            }
        }
    }

    void StandardInputReader::cancelReadPlatform()
    {
        // 막히는 것은 파이프 읽기뿐이다. 콘솔은 쌓인 입력 레코드만 읽고 대기 시한마다 멈춤 요청을 보며, 파일 읽기는 막히지 않는다.
        const HANDLE hInput = GetStdHandle( STD_INPUT_HANDLE );
        if ( WindowsStandardInputReaderInternal::classify( hInput ) == WindowsStandardInputReaderInternal::InputKind::Pipe )
            (void)CancelIoEx( hInput, nullptr ); // 걸린 읽기가 없으면 ERROR_NOT_FOUND 다 — `stop` 이 읽기 스레드가 끝날 때까지 다시 부른다
    }
} // namespace sw

#endif
