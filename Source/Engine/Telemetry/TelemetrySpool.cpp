#include "pch.h"

#include "Engine/Telemetry/TelemetrySpool.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/PathKey.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/PathRemoval.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

namespace sw
{
    namespace
    {
        struct TelemetrySpoolInternal
        {
            static bool isSpoolFile( string_view path )
            {
                const string name{ PathText::getFileNamePart( path ) };
                return StringUtil::startsWith( name, TelemetrySpool::kFilePrefix ) && StringUtil::endsWith( name, TelemetrySpool::kExtension );
            }

            /**
             * @brief 지난 실행이 남긴 파일 하나와 정렬 열쇠입니다. 순서는 시각(초), 같으면 경로입니다.
             * @details 시각은 정렬 전에 한 번 읽는다. 비교 안에서 읽으면 정렬 도중 다른 프로세스가 쓰거나 지운 파일의 값이 바뀌어 순서가 엇갈린다(std::sort 에서 정의되지 않은 동작).
             */
            struct LeftoverFile
            {
                uint64       _writeSeconds{ 0 }; ///< 그 사이 지워진 파일은 0 으로 맨 앞에 선다. 다음 정리가 목록에서 뺀다
                AbsolutePath _path{};

                static bool less( const LeftoverFile& lhs, const LeftoverFile& rhs )
                {
                    if ( lhs._writeSeconds != rhs._writeSeconds )
                        return lhs._writeSeconds < rhs._writeSeconds;
                    return lhs._path < rhs._path;
                }
            };
        };
    } // namespace

    TelemetrySpool::TelemetrySpool()
        : _mutex{}
        , _progress{}
        , _folder{}
        , _context{}
        , _stats{}
        , _listClosedFile{}
        , _currentFile{}
        , _nullUploader{}
        , _pUploader{ &_nullUploader }
        , _pUploadingWith{ nullptr }
        , _uploadBackoff{ ExponentialBackoff::createWithRandomSeed( Duration::zero() ) } // 이 값은 쓰이지 않는다 — 실패가 시작될 때 그 일의 설정 값으로 다시 만든다
        , _uploadRetryAtSeconds{ 0.0 }
        , _currentFileBytes{ 0 }
        , _completedJob{ 0 }
        , _fileIndex{ 0 }
        , _currentFileEvents{ 0 }
        , _bUploadConsent{ SW_FALSE }
        , _buildID{}
        , _worker{}
    {
        // 스풀 쓰기 · 올리기는 디스크 · 망에서 막히므로 작업 풀이 아니라 전용 스레드다(docs/agents/CppStyle.md — 크래시 보고 올리기와 같은 자리).
        _worker.start( EngineThreadAccess::getKey(), "TelemetrySpool", SW_DELEGATE_METHOD( DedicatedWorker<TelemetrySpoolJob>::ProcessDelegate, &TelemetrySpool::processJob, this ) );
    }

    TelemetrySpool::~TelemetrySpool()
    {
        _worker.stop();
    }

    void TelemetrySpool::begin( const AbsolutePath& folder, const TelemetryContext& context )
    {
        using Internal                = TelemetrySpoolInternal;
        const AbsolutePath folderPath = folder.join( {} );

        // 지난 실행이 닫지 못하고 남긴 파일까지 이어 받는다 — 동의가 켜지면 올리고, 동의가 꺼지면 지우기 일이 지운다. 폴더 읽기는 잠금 밖이다.
        vector<AbsolutePath> listLeftover;
        vector<AbsolutePath> listFile;
        if ( FileUtil::isFolder( folderPath ) && FileUtil::collectFiles( folderPath, "", listFile, ScanDepth::TopOnly ) )
        {
            vector<Internal::LeftoverFile> listSorted;
            for ( const AbsolutePath& path : listFile )
            {
                // 폴더 안 링크가 밖 파일을 가리키면 이어 받지 않는다 — 올리기는 이 목록의 파일을 읽어 보낸다.
                if ( Internal::isSpoolFile( path.str() ) == false || FileUtil::isPathUnderFolder( folderPath, path ) == false )
                    continue;
                FileStat     stat{};
                const uint64 writeSeconds = FileUtil::getFileStat( path, stat, FileStatTarget::FileOrFolder ) ? stat._writeTime / static_cast<uint64>( FileUtil::kFileTimeTicksPerSecond ) : 0;
                listSorted.push_back( Internal::LeftoverFile{ writeSeconds, path } );
            }
            VectorUtil::sort( listSorted, &Internal::LeftoverFile::less );
            listLeftover.reserve( listSorted.size() );
            for ( Internal::LeftoverFile& leftover : listSorted )
            {
                listLeftover.push_back( std::move( leftover._path ) );
            }
        }

        ScopedLock<mutex> lock{ _mutex };
        _folder  = folderPath;
        _context = context;
        _stats   = TelemetrySpoolStats{};
        _listClosedFile.swap( listLeftover );
        _currentFile       = {};
        _currentFileBytes  = 0;
        _currentFileEvents = 0;
        _fileIndex         = 0;
        _uploadBackoff.reset();
        _uploadRetryAtSeconds = 0.0;
        _bUploadConsent       = SW_FALSE;
    }

    bool TelemetrySpool::submit( TelemetrySpoolJob& job )
    {
        return _worker.submit( job );
    }

    void TelemetrySpool::wait( uint64 jobID, const ITelemetryUploader* pReleasedUploader )
    {
        UniqueLock<mutex> lock{ _mutex };
        for ( ;; )
        {
            const bool bUploaderBusy = pReleasedUploader != nullptr && _pUploadingWith == pReleasedUploader;
            if ( _completedJob >= jobID && bUploaderBusy == false )
                break;
            _progress.wait( lock );
        }
        // 기다림과 바꾸기를 한 잠금 안에서 — 그 사이 다른 일이 이 업로더로 보내기 시작할 수 없다.
        if ( pReleasedUploader != nullptr && _pUploader == pReleasedUploader )
            _pUploader = &_nullUploader;
    }

    void TelemetrySpool::setUploader( ITelemetryUploader& uploader )
    {
        ScopedLock<mutex> lock{ _mutex };
        _pUploader = &uploader;
    }

    bool TelemetrySpool::isUploader( const ITelemetryUploader& uploader ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _pUploader == &uploader;
    }

    void TelemetrySpool::setUploadConsent( bool bConsent )
    {
        ScopedLock<mutex> lock{ _mutex };
        _bUploadConsent = bConsent ? SW_TRUE : SW_FALSE;
    }

    void TelemetrySpool::setBuildID( string buildID )
    {
        ScopedLock<mutex> lock{ _mutex };
        _buildID = std::move( buildID );
    }

    void TelemetrySpool::collectFiles( vector<AbsolutePath>& outListFilePath ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outListFilePath = _listClosedFile;
        if ( _currentFile.empty() == false )
            outListFilePath.push_back( _currentFile );
    }

    TelemetrySpoolStats TelemetrySpool::readStats() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _stats;
    }

    void TelemetrySpool::processJob( TelemetrySpoolJob& job, bool /*bStopping*/ )
    {
        // 정지 중에 꺼낸 일도 끝까지 한다(받은 사건을 잃지 않는다) — 주인의 shutdown 이 이미 기다려 실제로는 남은 일이 없다
        {
            // 디스크 쓰기는 스풀 잠금 아래다 — 이 잠금은 워커와 조회만 잡고 게임 루프(`record` · `update`)는 잡지 않는다.
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            if ( job._kind == TelemetrySpoolJobKind::RemoveAll )
            {
                removeFilesLocked();
            }
            else
            {
                writeLinesLocked( job );
                if ( job._kind == TelemetrySpoolJobKind::Close )
                    closeCurrentFileLocked();
                enforceLimitsLocked( job._settings );
            }
        }
        if ( job._kind != TelemetrySpoolJobKind::RemoveAll )
            uploadClosedFiles( job );
        {
            ScopedLock<mutex> lock{ _mutex };
            _completedJob = job._jobID;
        }
        _progress.notify_all();
    }

    string TelemetrySpool::makeContextLineLocked( int32 schemaVersion ) const
    {
        JSONDocument    doc;
        const JSONValue root = doc.makeObject();
        root.set( "type" ).setString( "context" );
        root.set( "schema" ).setInt( schemaVersion );
        root.set( "session" ).setString( _context._sessionID );
        root.set( "build" ).setString( _context._buildConfig );
        root.set( "platform" ).setString( _context._platform );
        root.set( "buildID" ).setString( _buildID );
        root.set( "game" ).setString( _context._game );
        root.set( "file" ).setUint( _fileIndex );
        return root.describe(); // 이벤트 줄과 같은 규칙(U+FFFD)
    }

    AbsolutePath TelemetrySpool::makeFilePathLocked( uint32 fileIndex ) const
    {
        StringBuilder<constant::buffer::kMax256> name;
        name.appendFormat( "%#%#_%#%#", kFilePrefix, _context._sessionID.c_str(), Fmt( fileIndex, Format().width( 4 ).zeroPad() ), kExtension );
        return _folder.join( name.view() );
    }

    void TelemetrySpool::writeLinesLocked( const TelemetrySpoolJob& job )
    {
        if ( job._listLine.empty() )
            return;
        if ( FileUtil::ensureFolderExists( _folder ).has_value() == false )
        {
            SW_LOG_WARNING_ID( "Telemetry.TelemetrySpoolFolderCannot", "Telemetry spool folder '%#' cannot be created - %# events dropped", _folder.c_str(), static_cast<uint32>( job._listLine.size() ) );
            return;
        }
        const uint64 maxFileBytes = job._settings._maxFileBytes;
        string       chunk;
        // 덧붙이는 JSONL 이라 슬롯 단위 통째 쓰기(로컬 저장 슬롯, GameFramework)에 맞지 않고 Engine 이 볼 수도 없다.
        const auto appendChunk = [this, &chunk]() SW_REQUIRES_LOCK( _mutex )
        {
            if ( chunk.empty() )
                return;
            if ( FileUtil::writeFile( _currentFile, chunk, FileWriteParams{ FileWritePlacement::Append } ).has_value() )
            {
                _currentFileBytes += chunk.size();
            }
            else
            {
                SW_LOG_WARNING_ID( "Telemetry.TelemetrySpoolFileCannot", "Telemetry spool file '%#' cannot be written", _currentFile.c_str() );
                // 첫 쓰기가 실패한 파일은 버린다 — 이어 쓰면 context 줄 없는 파일이 된다.
                if ( _currentFileBytes == 0 )
                    _currentFile = {};
            }
            chunk.clear();
        };
        for ( const string& line : job._listLine )
        {
            const uint64 lineBytes = line.size() + 1;
            const bool   bFull     = _currentFileEvents > 0 && _currentFileBytes + chunk.size() + lineBytes > maxFileBytes;
            if ( bFull )
            {
                // 이 줄을 넣으면 상한을 넘는다 — 모은 것을 쓰고 파일을 닫은 뒤 새 파일로.
                appendChunk();
                closeCurrentFileLocked();
                ++_stats._rotatedFiles;
            }
            if ( _currentFile.empty() )
            {
                _currentFile       = makeFilePathLocked( _fileIndex );
                _currentFileBytes  = 0;
                _currentFileEvents = 0;
                chunk += makeContextLineLocked( job._schemaVersion );
                chunk += '\n';
            }
            chunk += line;
            chunk += '\n';
            ++_currentFileEvents;
        }
        appendChunk();
    }

    void TelemetrySpool::closeCurrentFileLocked()
    {
        if ( _currentFile.empty() )
            return;
        _listClosedFile.push_back( _currentFile );
        _currentFile       = {};
        _currentFileBytes  = 0;
        _currentFileEvents = 0;
        ++_fileIndex;
    }

    void TelemetrySpool::enforceLimitsLocked( const TelemetryPipelineSettings& settings )
    {
        uint64 totalBytes = _currentFileBytes;
        for ( const AbsolutePath& path : _listClosedFile )
        {
            uint64   byteCount = 0;
            FileStat pathStat{};
            if ( FileUtil::getFileStat( path, pathStat ) ) // 그 사이 지워진 파일은 차지하는 바이트가 없다
                byteCount = pathStat._sizeBytes;
            totalBytes += byteCount;
        }
        // 지금 파일은 지우지 않는다 — 상한을 넘는 만큼 가장 오래된 닫힌 파일부터(보내지 못한 채) 버린다.
        // 버릴 앞쪽 개수를 먼저 정한 뒤 한꺼번에 지우고 한 번에 목록에서 뺀다(맨 앞을 하나씩 빼면 개수의 제곱으로 옮긴다).
        size_t dropCount = 0;
        while ( dropCount < _listClosedFile.size() )
        {
            const uint32 fileCount = static_cast<uint32>( _listClosedFile.size() - dropCount ) + ( _currentFile.empty() ? 0u : 1u );
            const bool   bOver     = fileCount > settings._maxFiles || totalBytes > settings._maxTotalBytes;
            if ( bOver == false )
                break;
            uint64   oldestBytes = 0;
            FileStat oldestStat{};
            if ( FileUtil::getFileStat( _listClosedFile[dropCount], oldestStat ) ) // 그 사이 지워졌으면 뺄 것이 없다
                oldestBytes = oldestStat._sizeBytes;
            totalBytes -= MathUtil::min( totalBytes, oldestBytes );
            ++dropCount;
        }
        if ( dropCount == 0 )
            return;
        vector<uint8> listRemoved; // 실패는 removeFile 이 경고로 남긴다
        (void)engine::removePaths( span<const AbsolutePath>( _listClosedFile.data(), dropCount ), engine::PathRemoval::File, listRemoved );
        _listClosedFile.erase( _listClosedFile.begin(), _listClosedFile.begin() + static_cast<ptrdiff_t>( dropCount ) );
        _stats._droppedFiles += static_cast<uint32>( dropCount );
    }

    void TelemetrySpool::uploadClosedFiles( const TelemetrySpoolJob& job )
    {
        for ( ;; )
        {
            TelemetryUploadBatch batch;
            ITelemetryUploader*  pUploader = nullptr;
            {
                ScopedLock<mutex> lock{ _mutex };
                if ( _listClosedFile.empty() || job._nowSeconds < _uploadRetryAtSeconds )
                    return; // 보낼 것이 없거나 물러서는 중이다
                batch._filePath  = _listClosedFile.front();
                batch._sessionID = _context._sessionID;
                pUploader        = _pUploader;
                _pUploadingWith  = pUploader; // 업로더를 떼는 쪽(`wait`)이 이 보내기가 끝나길 기다린다
            }
            // 잠금 밖 — 파일 읽기와 보내기. 끝점이 느려도 게임 스레드는 기다리지 않는다(목록을 바꾸는 것은 이 스레드뿐이라 맨 앞 파일은 그대로다).
            // 지난 실행 · 다른 프로세스가 남긴 파일이라 상한(전체 스풀 상한 — 상한 정리가 그보다 큰 파일을 먼저 지운다)을 두고 읽는다. 넘으면 읽지 못한 파일로 친다.
            const bool            bRead    = FileUtil::readOptionalTextFile( batch._filePath, batch._content, job._settings._maxTotalBytes ) == ReadResult::Read;
            TelemetryUploadResult result   = TelemetryUploadResult::Kept;
            bool                  bConsent = false;
            {
                // 읽는 동안 동의를 거뒀을 수 있다 — 보내기 직전에 다시 본다. 거뒀으면 보내지 않고 두고(Kept), 뒤에 선 지우기 일이 지운다.
                ScopedLock<mutex> lock{ _mutex };
                bConsent = _bUploadConsent == SW_TRUE;
            }
            if ( bRead && bConsent )
            {
                const uint32 lineCount = StringUtil::countChar( batch._content, '\n' );
                batch._eventCount      = lineCount > 0 ? lineCount - 1 : 0; // 첫 줄은 문맥
                result                 = pUploader->upload( batch );
            }
            bool bNext = false;
            {
                const ScopedDeferredLog deferredLog;
                ScopedLock<mutex>       lock{ _mutex };
                _pUploadingWith = nullptr;
                if ( bRead == false )
                {
                    _listClosedFile.erase( _listClosedFile.begin() ); // 지워졌거나 상한을 넘는 파일 — 목록에서만 뺀다(남은 파일은 다음 실행의 상한 정리가 지운다)
                    bNext = true;
                }
                else if ( result == TelemetryUploadResult::Sent )
                {
                    _uploadBackoff.reset();
                    (void)FileUtil::removeFile( batch._filePath ); // 실패는 removeFile 이 경고로 남긴다
                    _listClosedFile.erase( _listClosedFile.begin() );
                    ++_stats._uploadedFiles;
                    bNext = true;
                }
                else if ( result == TelemetryUploadResult::Failed )
                {
                    // 실패가 이어지는 동안 두 배씩 물러선다(지터) — 끝점이 죽었을 때 flush 마다 시한만큼 매달리지 않고, 복구 직후 클라이언트가 한꺼번에 몰리지 않는다.
                    if ( _uploadBackoff.getNextDelay() == Duration::zero() )
                        _uploadBackoff = ExponentialBackoff::createWithRandomSeed( job._settings._uploadRetry );
                    _uploadRetryAtSeconds = job._nowSeconds + _uploadBackoff.takeDelay( job._settings._uploadRetryMax ).toSeconds();
                }
                // Kept(기본 업로더) — 보내지 않고 둔다. 순서를 지켜 다음 일에 이 파일부터.
            }
            _progress.notify_all();
            if ( bNext == false )
                return;
        }
    }

    void TelemetrySpool::removeFilesLocked()
    {
        vector<AbsolutePath> listFile = _listClosedFile;
        if ( _currentFile.empty() == false )
            listFile.push_back( _currentFile );
        VectorUtil::removeIf( listFile, []( const AbsolutePath& path )
        { return FileUtil::exists( path ) == false; } );
        vector<uint8> listRemoved;
        _stats._removedFiles += engine::removePaths( listFile, engine::PathRemoval::File, listRemoved );
        _listClosedFile.clear();
        if ( _currentFile.empty() == false )
            ++_fileIndex;
        _currentFile       = {};
        _currentFileBytes  = 0;
        _currentFileEvents = 0;
    }
} // namespace sw
