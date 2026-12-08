#include "pch.h"

#include "Core/File/FileSession.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/Log/Logger.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

namespace sw
{
    namespace
    {
        struct FileSessionInternal
        {
            static constexpr const utf8* kRootFolderName = "Sessions";
            static constexpr string_view kTempExtension  = ".tmp";
            static constexpr utf8        kBeginMark      = '+';
            static constexpr utf8        kEndMark        = '-';

            /** @brief 기록 한 줄(`<표시><경로>\n`)을 덧붙입니다. */
            [[nodiscard]] static bool appendLine( int64 journalHandle, utf8 mark, string_view path )
            {
                string line;
                line.reserve( path.size() + 2 );
                line.append( 1, mark ).append( path ).append( 1, '\n' );
                return PlatformFileUtil::writeNativeFile( journalHandle, line.data(), line.size() );
            }

            /**
             * @brief 끝난 세션 @p sessionFolder 의 기록에서 끝나지 않은 임시를 지웁니다. 다 지웠으면 기록 파일도 지우고 true 입니다.
             * @details 지우지 못한 임시(쓰기 게이트 거절 · 권한)가 있으면 기록을 남긴다 — 세션 폴더가 남아 다음 회수가 다시 본다.
             */
            static bool removeRecordedTempFiles( const AbsolutePath& sessionFolder )
            {
                const AbsolutePath journalPath = sessionFolder.join( FileSession::kWriteJournalFileName );
                string             text;
                const ReadResult   read = FileUtil::readOptionalTextFile( journalPath, text );
                if ( read == ReadResult::Missing )
                    return true;
                if ( read == ReadResult::Invalid )
                    return false; // 읽기가 이유를 남겼다
                vector<string_view> listOpen;
                size_t              lineStart = 0;
                // 줄 바꿈으로 끝나지 않은 마지막 줄은 덧붙이다 끊긴 줄이다 — 그 임시는 줄을 다 쓴 뒤에 만드므로 아직 없다
                for ( size_t lineEnd = text.find( '\n' ); lineEnd != string::npos; lineEnd = text.find( '\n', lineStart ) )
                {
                    const string_view line{ text.data() + lineStart, lineEnd - lineStart };
                    lineStart = lineEnd + 1;
                    if ( line.size() < 2 )
                        continue;
                    const string_view path = line.substr( 1 );
                    if ( line.front() == kBeginMark )
                        listOpen.push_back( path );
                    else if ( line.front() == kEndMark )
                        (void)VectorUtil::removeValue( listOpen, path );
                }
                bool bAllRemoved = true;
                for ( const string_view recordedPath : listOpen )
                {
                    const optional<AbsolutePath> tempPath = AbsolutePath::tryMake( recordedPath );
                    if ( tempPath.has_value() == false || FileUtil::isRegularFile( *tempPath ) == false )
                        continue; // 바꿔 끼웠거나 지웠다
                    if ( FileUtil::tryRemoveFile( *tempPath ) == false )
                    {
                        bAllRemoved = false;
                        continue;
                    }
                    // 정보 줄이다 — 다른 프로세스의 크래시 잔재라 아무 테스트 · 시나리오 도중에나 나온다(원본은 그대로다)
                    SW_LOG_INFO_ID( "FileSession.AbandonedTempRemoved", "Removed the temp file of a write an ended process did not finish: %#", recordedPath );
                }
                return bAllRemoved && FileUtil::tryRemoveFile( journalPath );
            }

            /** @brief 폴더 바로 아래 항목 수입니다. 열지 못하면 0 이 아닌 값(지우지 않는 쪽)입니다. */
            static size_t countEntries( const AbsolutePath& folder )
            {
                size_t     count   = 0;
                const bool bListed = FileUtil::forEachFolderEntry( folder, ScanDepth::TopOnly, [&count]( const FolderEntry& )
                {
                    ++count;
                    return true;
                } );
                return bListed ? count : std::numeric_limits<size_t>::max();
            }

            static FileSession& openProcessSession()
            {
                // 정적 소멸 뒤의 쓰기도 기록해야 해 내리지 않는다
                FileSession* const pSession = make_unique<FileSession>().release();
                if constexpr ( FileSession::kHasProcessFileLock )
                {
                    const AbsolutePath   root   = FileSession::getDefaultRoot();
                    const expected<void> opened = pSession->open( root );
                    if ( opened.has_value() )
                    {
                        FileSession::recoverAbandoned( root );
                        return *pSession;
                    }
                    // 소스 트리는 세션 폴더에 파일 트랜잭션 저널 · 저장 잠금 장부 · 자동 저장 넘겨받기를 둔다(에디터 데이터를 지키는 기록이라 멈춘다).
                    // 배포본에서 잃는 것은 크래시 뒤 `.tmp` 회수뿐이라 기동을 막지 않는다.
                    if ( ProcessRoots::get()._bSourceTree == 1 )
                        reportFatalError( "FileSession: could not open the process file session under '%#': %# (%#)", root.str(), opened.error().message(), opened.error().detail() );
                    SW_LOG_ERROR_ID( "FileSession.NotRecorded", "Could not open the process file session under '%#': %# (%#) - atomic writes go on unrecorded, so a crash can leave their temp files",
                                     root.str(), opened.error().message(), opened.error().detail() );
                }
                return *pSession; // 주인이 끝났는지 가릴 수 없는 플랫폼은 기록해도 거둘 수 없다
            }
        };
    } // namespace

    FileSession::FileSession()
        : _mutex{}
        , _folder{}
        , _id{ HexUtil::encodeUint64( SecureRandom::nextUint64() ) }
        , _listOpenTemp{}
        , _tempSerial{ 0 }
        , _lockHandle{ kInvalidNativeFileHandle }
        , _journalHandle{ kInvalidNativeFileHandle }
    {
    }

    FileSession::~FileSession()
    {
        close();
    }

    FileSession& FileSession::get()
    {
        static FileSession& s_session = FileSessionInternal::openProcessSession();
        return s_session;
    }

    AbsolutePath FileSession::getDefaultRoot()
    {
        return makeRoot( ProcessRoots::get() );
    }

    AbsolutePath FileSession::makeRoot( const ProcessRoots& roots )
    {
        if ( roots._bSourceTree == 1 )
            return roots._derivedData.join( FileSessionInternal::kRootFolderName );
        // 게임 이름 없는 데이터 폴더(`<사용자 데이터 뿌리>/default`)의 부모가 게임 폴더들의 뿌리다
        const AbsolutePath dataFolder = UserDataPath::findDataFolder( {} );
        return dataFolder.empty() ? AbsolutePath{} : dataFolder.getParent().join( FileSessionInternal::kRootFolderName );
    }

    expected<void> FileSession::open( const AbsolutePath& root )
    {
        if ( isOpen() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the file session is already open", _folder.str() } );
        if ( root.empty() )
            return unexpected( Error{ ErrorKind::NotFound, "the file session root is unknown (no user data folder)" } );
        string             id     = HexUtil::encodeUint64( SecureRandom::nextUint64() );
        const AbsolutePath folder = root.join( id );
        if ( FileUtil::exists( folder ) )
            return unexpected( Error{ ErrorKind::Conflict, "the new session id names an existing folder", folder.str() } ); // 남의 세션 폴더를 실패 정리로 지우지 않는다
        if ( FileUtil::ensureFolderExists( folder ).has_value() == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not create the session folder", folder.str() } );
        const int64 lockHandle = PlatformFileUtil::createExclusiveFile( folder.join( kLockFileName ) );
        if ( lockHandle == kInvalidNativeFileHandle )
        {
            (void)FileUtil::removeFolder( folder );
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not create and lock the session lock file", folder.str() } );
        }
        const int64 journalHandle = PlatformFileUtil::createExclusiveFile( folder.join( kWriteJournalFileName ) ); // 주인만 쓴다 — 회수는 주인이 끝난 뒤에 읽는다
        if ( PlatformFileUtil::writeNativeFile( lockHandle, id.data(), id.size() ) == false || journalHandle == kInvalidNativeFileHandle )
        {
            PlatformFileUtil::closeNativeFile( journalHandle );
            PlatformFileUtil::closeNativeFile( lockHandle );
            (void)FileUtil::removeFolder( folder );
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not write the session lock or journal", folder.str() } );
        }
        ScopedLock<mutex> lock{ _mutex };
        _folder        = folder;
        _id            = std::move( id );
        _lockHandle    = lockHandle;
        _journalHandle = journalHandle;
        return {};
    }

    void FileSession::close()
    {
        ScopedLock<mutex> lock{ _mutex };
        PlatformFileUtil::closeNativeFile( _journalHandle );
        PlatformFileUtil::closeNativeFile( _lockHandle );
        _journalHandle = kInvalidNativeFileHandle;
        _lockHandle    = kInvalidNativeFileHandle;
        _listOpenTemp.clear();
    }

    bool FileSession::isOpen() const
    {
        return _lockHandle != kInvalidNativeFileHandle;
    }

    expected<AbsolutePath> FileSession::beginTemp( const AbsolutePath& targetPath )
    {
        using Internal = FileSessionInternal;
        // 줄 바꿈이 든 경로는 기록을 두 줄로 쪼개 회수가 엉뚱한 경로를 지우게 한다
        if ( targetPath.str().find( '\n' ) != string::npos )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a path with a line break cannot be recorded in the file session journal", targetPath.str() } );
        AbsolutePath tempPath;
        bool         bRecorded = false;
        {
            // 줄을 다 쓴 뒤 임시를 만든다 — 회수가 기록에 없는 임시를 보는 틈이 없다. 기록 비우기(`endTemp`)와 덧붙이기가 섞이지 않게 잠금 안에서 쓴다.
            ScopedLock<mutex>                       lock{ _mutex };
            StringBuilder<constant::buffer::kMax64> suffix;
            suffix.append( '.' ).append( _id ).append( '_' ).append( _tempSerial++ ).append( Internal::kTempExtension );
            tempPath = targetPath.appendSuffix( suffix.view() );
            if ( isOpen() == false )
                return tempPath; // 기록 없이 도는 세션(`get` 이 열지 못했다)
            bRecorded = Internal::appendLine( _journalHandle, Internal::kBeginMark, tempPath.str() );
            if ( bRecorded )
                _listOpenTemp.push_back( tempPath );
        }
        if ( bRecorded == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not record the temp file in the file session journal", tempPath.str() } );
        return tempPath;
    }

    void FileSession::endTemp( const AbsolutePath& tempPath )
    {
        using Internal = FileSessionInternal;
        ScopedLock<mutex> lock{ _mutex };
        if ( VectorUtil::removeValue( _listOpenTemp, tempPath ) == 0 )
            return;
        // 덧붙이기 · 비우기에 지면 줄이 남을 뿐이다 — 회수는 지금 있는 파일만 지우고, 바꿔 끼운 임시는 이미 없다
        if ( _listOpenTemp.empty() )
            (void)PlatformFileUtil::truncateNativeFile( _journalHandle );
        else
            (void)Internal::appendLine( _journalHandle, Internal::kEndMark, tempPath.str() );
    }

    void FileSession::discardTemp( const AbsolutePath& tempPath )
    {
        if ( FileUtil::tryRemoveFile( tempPath ) )
            endTemp( tempPath );
    }

    void FileSession::recoverAbandonedWith( const AbsolutePath& root, const RecordRecoverFn recoverRecords, void* const pContext )
    {
        if constexpr ( kHasProcessFileLock == false )
            return; // 잠금이 늘 잡혀 살아 있는 세션(자기 것 포함)을 끝난 세션으로 거둔다
        vector<AbsolutePath> listFolder;
        (void)FileUtil::collectFolders( root, listFolder, ScanDepth::TopOnly ); // 뿌리가 없으면 거둘 세션도 없다
        for ( const AbsolutePath& folder : listFolder )
        {
            const AbsolutePath lockPath = folder.join( kLockFileName );
            const int64        claim    = PlatformFileUtil::tryOpenExclusiveFile( lockPath );
            if ( claim == kInvalidNativeFileHandle )
                continue; // 주인이 살아 있거나 다른 회수가 쥐었거나 잠금 파일이 없다(만드는 중 · 세션 폴더가 아니다)
            if ( PlatformFileUtil::getNativeFileSize( claim ) <= 0 )
            {
                PlatformFileUtil::closeNativeFile( claim ); // 만드는 중이다(잠근 뒤 id 를 적기 전)
                continue;
            }
            const bool bRecordedTempRemoved = FileSessionInternal::removeRecordedTempFiles( folder );
            if ( recoverRecords != nullptr )
                recoverRecords( pContext, folder );
            // 잠금 파일은 쥔 채 지운다 — 놓은 뒤 지우면 그 틈에 다른 회수가 잡아 같은 폴더를 거둔다
            const bool bOnlyLockLeft = bRecordedTempRemoved && FileSessionInternal::countEntries( folder ) == 1 && FileUtil::tryRemoveFile( lockPath );
            PlatformFileUtil::closeNativeFile( claim );
            if ( bOnlyLockLeft )
                (void)FileUtil::removeFolder( folder ); // 못 지우면 removeFolder 가 알린다 — 빈 폴더는 다음 회수가 잠금 파일이 없는 폴더로 건너뛴다
        }
    }
} // namespace sw
