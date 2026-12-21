#include "pch.h"

#include "Editor/Common/Job/EditorExternalToolJob.h"

#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/EditorThreadAccess.h"

namespace sw::editor
{
    EditorExternalToolJob::EditorExternalToolJob()
        : EditorBackgroundJob{}
        , _thread{}
        , _pProcess{}
        , _pLiveOutput{ sw::make_shared<EditorExternalToolLiveOutput>() }
    {
    }

    EditorExternalToolJob::~EditorExternalToolJob()
    {
        cancelAndWait();
    }

    bool EditorExternalToolJob::request( ProcessCommand command, string_view workingFolder )
    {
        if ( isPending() )
            return false;
        if ( _thread.joinable() )
            _thread.join();

        EditorExternalToolInput input;
        input._command          = std::move( command );
        input._workingFolder    = string{ workingFolder };
        const uint32 generation = beginRequest( std::move( input ) );
        _pProcess               = sw::make_shared<Process>();
        _pLiveOutput            = sw::make_shared<EditorExternalToolLiveOutput>();
        _thread                 = sw::thread( EditorThreadAccess::getKey(), "ExternalToolJob", &EditorExternalToolJob::runJob, _pState, _pProcess, _pLiveOutput, generation );
        return true;
    }

    void EditorExternalToolJob::cancelAndWait()
    {
        // 정지 요청을 먼저 올린다 — 스레드가 아직 띄우기 전이면 `isRunning` 이 거짓이라 끊지 못하고, 띄운 뒤 그 요청을 보고 스스로 끊는다(`runJob`).
        _thread.request_stop();
        if ( _pProcess != nullptr && _pProcess->isRunning() )
            (void)_pProcess->terminate();
        if ( _thread.joinable() )
            _thread.join();
        _pProcess.reset();
    }

    void EditorExternalToolJob::takeLines( vector<string>& inoutListLine )
    {
        ScopedLock<mutex> lock{ _pLiveOutput->_mutex };
        for ( string& line : _pLiveOutput->_listLine )
        {
            inoutListLine.push_back( std::move( line ) );
        }
        _pLiveOutput->_listLine.clear();
    }

    void EditorExternalToolJob::runJob( const shared_ptr<State>& pState, const shared_ptr<Process>& pProcess, const shared_ptr<EditorExternalToolLiveOutput>& pLiveOutput, uint32 generation,
                                        const StopToken& cancelToken )
    {
        EditorExternalToolInput input;
        if ( tryGetInput( pState, generation, input ) == false )
            return;

        // 이 잡은 태스크 관리자가 아니라 자기 스레드에서 돈다 — 종료 신호를 읽으면 도구를 끝내고 돌아간다(소멸자의 `cancelAndWait` 와 같은 `terminate`).
        const StopToken stopToken = getStopSignal( pState );
        if ( stopToken.isStopRequested() || cancelToken.isStopRequested() )
            return;
        EditorExternalToolResult result;
        ProcessParams            params;
        params._workingFolder = input._workingFolder;
        params._releaseMode   = ProcessReleaseMode::Terminate; // 놓는 것이 곧 취소다 — `cancelAndWait` 의 terminate 는 끝나기를 기다리지 않아, 바로 놓으면 아직 도는 자식으로 보인다
        result._bLaunched     = pProcess->launch( input._command, params );
        if ( result._bLaunched )
        {
            // 띄우는 사이에 온 취소(`cancelAndWait`)는 그때 도는 자식이 없어 끊지 못했다 — 여기서 끊는다. 줄을 기다리기 전에 봐야 조용한 도구에 막히지 않는다.
            if ( cancelToken.isStopRequested() )
            {
                (void)pProcess->terminate();
                return;
            }
            string line;
            while ( pProcess->readOutputLine( line ) )
            {
                if ( stopToken.isStopRequested() || cancelToken.isStopRequested() )
                {
                    (void)pProcess->terminate();
                    return; // 도구를 끝냈다 — 잘린 출력을 결과로 싣지 않는다
                }
                const auto isLineEnd = []( utf8 character )
                { return character == '\r' || character == '\n'; };
                while ( line.empty() == false && isLineEnd( line.back() ) )
                {
                    line.pop_back();
                }
                result._listLine.push_back( line );
                ScopedLock<mutex> lock{ pLiveOutput->_mutex };
                pLiveOutput->_listLine.push_back( std::move( line ) ); // 도는 동안 게임 스레드가 가져간다(`takeLines`). 줄은 다음 읽기가 다시 채운다
            }
            const expected<int32> waited = pProcess->waitForExit();
            if ( waited.has_value() )
            {
                result._exitCode = *waited;
            }
            else // 종료 코드는 없음으로 두고 까닭을 출력 끝 줄에 남긴다
            {
                StringBuilder<constant::buffer::kMax256> lineBuilder;
                lineBuilder.appendFormat( "[editor] could not wait for the tool: %#", waited.error() );
                result._listLine.push_back( lineBuilder.toString() );
            }
            // 끝난 도구가 파일을 만들거나 지웠을 수 있다 — 이 프로세스의 경로 캐시가 옛 "없음" · "있음" 을 돌려주지 않게 알린다(`Process` 는 `File` 보다 아래 층이다).
            FileUtil::recordExternalChanges();
        }
        publish( pState, generation, std::move( result ) );
    }
} // namespace sw::editor
