#include "pch.h"

#include "Editor/Common/Asset/EditorFileTransaction.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/EditorContentScan.h"

namespace sw::editor
{
    namespace
    {
        struct EditorFileTransactionInternal
        {
            /** @brief 저널 첫 줄의 형식 판입니다. 다른 판의 저널은 되돌리지 않고 남긴다(옛 실행 파일이 쓴 것을 잘못 읽지 않게). */
            static constexpr string_view kHeader         = "SWFJ1";
            static constexpr string_view kExtension      = ".journal";
            static constexpr string_view kFolderName     = "FileJournal";
            static constexpr uint32      kMaxUniqueName  = 10000;
            static constexpr size_t      kPartCount      = 4; ///< 줄의 칸 수(종류 · 경로 · 대상 · 백업)
            static constexpr utf8        kFieldSeparator = '\t';

            /** @brief 단계 종류의 저널 글자입니다. */
            static utf8 toCode( EditorFileTransaction::StepKind kind )
            {
                switch ( kind )
                {
                    case EditorFileTransaction::StepKind::Move:
                        return 'M';
                    case EditorFileTransaction::StepKind::Overwrite:
                        return 'W';
                    case EditorFileTransaction::StepKind::Remove:
                        return 'D';
                    case EditorFileTransaction::StepKind::Fill:
                        return 'F';
                }
                return '?';
            }

            static bool fromCode( utf8 code, EditorFileTransaction::StepKind& outKind )
            {
                switch ( code )
                {
                    case 'M':
                    {
                        outKind = EditorFileTransaction::StepKind::Move;
                        return true;
                    }
                    case 'W':
                    {
                        outKind = EditorFileTransaction::StepKind::Overwrite;
                        return true;
                    }
                    case 'D':
                    {
                        outKind = EditorFileTransaction::StepKind::Remove;
                        return true;
                    }
                    case 'F':
                    {
                        outKind = EditorFileTransaction::StepKind::Fill;
                        return true;
                    }
                    default:
                    {
                        return false;
                    }
                }
            }

            /** @brief 저널 칸에 쓸 수 없는 글자(칸 · 줄 구분)가 있으면 true 입니다. */
            static bool hasSeparator( string_view text ) { return text.find( kFieldSeparator ) != string_view::npos || text.find( '\n' ) != string_view::npos; }

            /** @brief 옮깁니다. 같은 볼륨이면 이름 바꾸기, 다른 볼륨이면 복사 뒤 원본 지우기다. 지면 대상을 지워 원본만 남긴다. */
            [[nodiscard]] static bool relocate( const AbsolutePath& from, const AbsolutePath& to )
            {
                if ( FileUtil::renamePath( from, to ).has_value() )
                    return true;
                if ( FileUtil::exists( to ) || FileUtil::copyFile( from, to ).has_value() == false )
                    return false;
                if ( FileUtil::removeFile( from ).has_value() )
                    return true;
                (void)FileUtil::tryRemoveFile( to ); // 원본이 남았으니 사본을 회수한다
                return false;
            }

            /** @brief 백업 파일 @p backup 을 @p path 자리에 되돌립니다. 몇 번 해도 같다(백업이 없으면 이미 되돌렸거나 백업 전에 멈췄다). */
            [[nodiscard]] static bool restoreBackup( const AbsolutePath& backup, const AbsolutePath& path )
            {
                if ( FileUtil::isRegularFile( backup ) == false )
                    return true;
                return FileUtil::removeFile( path ).has_value() && relocate( backup, path );
            }

            /** @brief 단계 하나를 되돌립니다. 디스크 상태만 보고 판정한다 — 단계가 반쯤 됐거나 안 됐어도, 이미 되돌렸어도 맞다. */
            [[nodiscard]] static bool undoStep( const EditorFileTransaction::Step& step )
            {
                switch ( step._kind )
                {
                    case EditorFileTransaction::StepKind::Move:
                    {
                        const bool bSource = FileUtil::exists( step._path );
                        const bool bTarget = FileUtil::exists( step._target );
                        if ( bTarget && bSource )
                            return FileUtil::removeFile( step._target ).has_value(); // 복사는 끝났고 원본 지우기 전에 멈췄다
                        if ( bTarget )
                            return relocate( step._target, step._path );
                        return true;
                    }
                    case EditorFileTransaction::StepKind::Overwrite:
                    {
                        if ( step._backup.empty() )
                            return FileUtil::removeFile( step._path ).has_value(); // 없던 파일을 만들었다
                        return restoreBackup( step._backup, step._path );
                    }
                    case EditorFileTransaction::StepKind::Remove:
                    {
                        return restoreBackup( step._backup, step._path );
                    }
                    case EditorFileTransaction::StepKind::Fill:
                    {
                        bool bRemoved = true;
                        for ( const AbsolutePath& created : collectFilled( step ) )
                        {
                            bRemoved = FileUtil::removeFile( created ).has_value() && bRemoved;
                        }
                        return bRemoved;
                    }
                }
                return false;
            }

            /** @brief 자취 키입니다(확장자를 뗀 소문자 `/` 경로 — `ModelImporter` 의 옆 폴더 자취와 같은 꼴). */
            static string makeFootprint( string_view path ) { return StringUtil::toLower( PathText::normalizeSeparators( PathText::removeExtension( path ) ).c_str() ); }

            /** @brief @p path 가 @p listKeep 가운데 한 자취(`<자취>.<확장자>` 또는 `<자취>/` 아래)의 것이면 true 입니다. */
            static bool isKept( const string& path, const vector<string>& listKeep )
            {
                if ( VectorUtil::contains( listKeep, makeFootprint( path ) ) )
                    return true;
                const string key = StringUtil::toLower( PathText::normalizeSeparators( path ).c_str() );
                for ( size_t slash = key.rfind( '/' ); slash != string::npos && slash > 0; slash = key.rfind( '/', slash - 1 ) )
                {
                    if ( VectorUtil::contains( listKeep, key.substr( 0, slash ) ) )
                        return true;
                }
                return false;
            }

            /** @brief Fill 단계의 폴더 아래에서 이 트랜잭션이 만든 파일(자취 밖)입니다. 폴더가 없으면 빈 목록입니다. */
            static vector<AbsolutePath> collectFilled( const EditorFileTransaction::Step& step )
            {
                vector<AbsolutePath> listFile;
                if ( FileUtil::isFolder( step._path ) )
                    (void)EditorContentScan::collectFiles( step._path, "", listFile, ScanDepth::Recursive ); // 도중에 멈춘 목록은 훑기가 알린다 — 남은 파일은 다음 되돌리기가 지운다
                VectorUtil::removeIf( listFile, [&step]( const AbsolutePath& path )
                { return isKept( path.str(), step._listKeep ); } );
                return listFile;
            }

            /**
             * @brief 단계들이 바꾼 파일 내용과 폴더 항목을 저장 장치까지 내립니다. 저널을 지우기(커밋 · 되돌리기 끝) 전에 부른다 — 빠른 쓰기가 남긴 변경이 저널보다 늦게 내려가
             *        전원이 나간 뒤 저널 없이 반쯤 바뀐 상태가 남지 않게 한다.
             */
            [[nodiscard]] static bool flushSteps( const vector<EditorFileTransaction::Step>& listStep )
            {
                vector<string> listFolder;
                bool           bFlushed  = true;
                const auto     addFolder = [&listFolder]( const AbsolutePath& path )
                {
                    if ( path.empty() == false )
                        VectorUtil::addUnique( listFolder, path.getParent().str() );
                };
                for ( const EditorFileTransaction::Step& step : listStep )
                {
                    addFolder( step._path );
                    addFolder( step._target );
                    addFolder( step._backup );
                    if ( step._kind == EditorFileTransaction::StepKind::Overwrite )
                        bFlushed = FileUtil::flushToStorage( step._path ).has_value() && bFlushed;
                    if ( step._kind != EditorFileTransaction::StepKind::Fill )
                        continue;
                    for ( const AbsolutePath& created : collectFilled( step ) )
                    {
                        bFlushed = FileUtil::flushToStorage( created ).has_value() && bFlushed;
                        addFolder( created );
                    }
                }
                for ( const string& folder : listFolder )
                {
                    bFlushed = FileUtil::flushToStorage( AbsolutePath{ FileUtil::toDiskPath( folder ) } ).has_value() && bFlushed;
                }
                return bFlushed;
            }

            /** @brief 단계를 내린 뒤 저널을 지우고 그 지우기를 내립니다. 그 순간이 끝 기록이다. */
            [[nodiscard]] static bool finishJournal( const vector<EditorFileTransaction::Step>& listStep, const AbsolutePath& journalPath )
            {
                if ( flushSteps( listStep ) == false )
                {
                    SW_LOG_ERROR_ID( "EditorFileTransaction.FlushFailed", "The changes of the file journal '%#' could not be flushed to storage - the journal is kept", journalPath.str() );
                    return false;
                }
                return FileUtil::removeFile( journalPath ).has_value() && FileUtil::flushToStorage( journalPath.getParent() ).has_value();
            }

            /** @brief 단계들을 거꾸로 되돌리고 되돌리지 못한 경로를 돌려줍니다. */
            static vector<string> undoSteps( const vector<EditorFileTransaction::Step>& listStep )
            {
                vector<string> listStuck;
                for ( size_t index = listStep.size(); index > 0; --index )
                {
                    const EditorFileTransaction::Step& step = listStep[index - 1];
                    if ( undoStep( step ) == false )
                        listStuck.push_back( step._path.str() );
                }
                return listStuck;
            }

            /** @brief 저널 줄 하나를 만듭니다(`<종류>\t<경로>\t<대상>\t<백업>\n`). */
            static string makeLine( const EditorFileTransaction::Step& step )
            {
                string line;
                line.append( 1, toCode( step._kind ) );
                line.append( 1, kFieldSeparator );
                line.append( step._path.str() );
                line.append( 1, kFieldSeparator );
                line.append( step._target.str() );
                line.append( 1, kFieldSeparator );
                line.append( step._backup.str() );
                for ( const string& keep : step._listKeep )
                {
                    line.append( 1, kFieldSeparator );
                    line.append( keep );
                }
                line.append( 1, '\n' );
                return line;
            }

            /** @brief 칸 하나를 경로로 읽습니다. 빈 칸은 빈 경로입니다. 절대 경로가 아니면 false 입니다. */
            [[nodiscard]] static bool readPathField( string_view field, AbsolutePath& outPath )
            {
                if ( field.empty() )
                {
                    outPath = AbsolutePath{};
                    return true;
                }
                if ( AbsolutePath::isStrictAbsolute( field ) == false )
                    return false;
                outPath = AbsolutePath{ FileUtil::toDiskPath( field ) };
                return true;
            }

            /** @brief 저널 글을 단계 목록으로 읽습니다. 끝 줄바꿈이 없는 마지막 줄은 덧붙이다 끊긴 줄이라 버린다(그 단계는 시작하지 않았다). 머리가 다르거나 줄이 틀리면 false 입니다. */
            [[nodiscard]] static bool parseJournal( string_view text, vector<EditorFileTransaction::Step>& outListStep )
            {
                const size_t headerEnd = text.find( '\n' );
                if ( headerEnd == string_view::npos )
                    return text.empty() || StringUtil::startsWith( kHeader, text ); // 머리를 적다 멈췄다 — 단계가 없다
                const string_view header = text.substr( 0, headerEnd );
                if ( StringUtil::startsWith( header, kHeader ) == false )
                    return false;
                for ( size_t cursor = headerEnd + 1; cursor < text.size(); )
                {
                    const size_t lineEnd = text.find( '\n', cursor );
                    if ( lineEnd == string_view::npos )
                        break; // 끊긴 마지막 줄
                    const string_view line = text.substr( cursor, lineEnd - cursor );
                    cursor                 = lineEnd + 1;
                    vector<string_view> listPart;
                    for ( size_t start = 0;; )
                    {
                        const size_t separator = line.find( kFieldSeparator, start );
                        listPart.push_back( line.substr( start, separator == string_view::npos ? string_view::npos : separator - start ) );
                        if ( separator == string_view::npos )
                            break;
                        start = separator + 1;
                    }
                    EditorFileTransaction::Step step;
                    const bool                  bRead = listPart.size() >= kPartCount && listPart[0].size() == 1 && fromCode( listPart[0][0], step._kind ) &&
                                       ( listPart.size() == kPartCount || step._kind == EditorFileTransaction::StepKind::Fill ) && readPathField( listPart[1], step._path ) &&
                                       readPathField( listPart[2], step._target ) && readPathField( listPart[3], step._backup ) && step._path.empty() == false;
                    if ( bRead == false )
                        return false;
                    for ( size_t partIndex = kPartCount; partIndex < listPart.size(); ++partIndex )
                    {
                        step._listKeep.push_back( string( listPart[partIndex] ) );
                    }
                    outListStep.push_back( std::move( step ) );
                }
                return true;
            }

            /** @brief 저널 · 백업 이름(`<pid>` · `<pid>_<번호>`)에서 쓴 프로세스 id 를 읽습니다. 규칙과 다르면 false 입니다. */
            [[nodiscard]] static bool readOwnerProcessID( string_view fileName, int32& outProcessID )
            {
                size_t digitEnd = 0;
                while ( digitEnd < fileName.size() && '0' <= fileName[digitEnd] && fileName[digitEnd] <= '9' )
                {
                    ++digitEnd;
                }
                uint64 processID = 0;
                if ( digitEnd == 0 || StringUtil::parseUint64( fileName.substr( 0, digitEnd ), processID ) == false )
                    return false;
                outProcessID = static_cast<int32>( processID );
                return true;
            }

            /** @brief 저널 경로의 백업 폴더입니다(확장자를 뺀 같은 이름). */
            static AbsolutePath makeBackupFolder( const AbsolutePath& journalPath ) { return journalPath.removeExtension(); }
        };
    } // namespace

    AbsolutePath EditorFileTransaction::getDefaultJournalRoot()
    {
        return ProcessRoots::get()._derivedData.join( EditorFileTransactionInternal::kFolderName );
    }

    uint32 EditorFileTransaction::recoverAbandoned( const AbsolutePath& journalRoot )
    {
        using Internal = EditorFileTransactionInternal;
        if ( FileUtil::isFolder( journalRoot ) == false )
            return 0;
        vector<AbsolutePath> listJournal;
        if ( FileUtil::collectFiles( journalRoot, Internal::kExtension, listJournal, ScanDepth::TopOnly ) == false )
            SW_LOG_ERROR_ID( "EditorFileTransaction.JournalsNotListed", "Unfinished file journals under '%#' could not all be listed - the rest are recovered at the next start", journalRoot.str() );
        uint32 recoveredCount = 0;
        for ( const AbsolutePath& journalPath : listJournal )
        {
            int32 ownerProcessID = 0;
            if ( Internal::readOwnerProcessID( PathText::getFileNamePart( journalPath.str() ), ownerProcessID ) == false || Process::isProcessAlive( ownerProcessID ) )
                continue; // 쓴 프로세스가 살아 있다(다른 에디터 · 도구가 쓰는 중) — 남의 트랜잭션을 되돌리지 않는다
            if ( recoverJournal( journalPath ) )
                ++recoveredCount;
        }
        // 커밋은 저널을 먼저 지우고 백업을 지운다 — 그 사이에 멈추면 저널 없는 백업 폴더가 남는다(되돌릴 것이 없다).
        vector<AbsolutePath> listFolder;
        if ( FileUtil::collectFolders( journalRoot, listFolder, ScanDepth::TopOnly ) )
        {
            for ( const AbsolutePath& folder : listFolder )
            {
                int32      ownerProcessID = 0;
                const bool bAbandoned     = Internal::readOwnerProcessID( PathText::getFileNamePart( folder.str() ), ownerProcessID ) && Process::isProcessAlive( ownerProcessID ) == false;
                if ( bAbandoned && FileUtil::isRegularFile( folder.appendSuffix( Internal::kExtension ) ) == false )
                    (void)FileUtil::removeFolder( folder );
            }
        }
        return recoveredCount;
    }

    bool EditorFileTransaction::recoverJournal( const AbsolutePath& journalPath )
    {
        using Internal = EditorFileTransactionInternal;
        string text;
        if ( FileUtil::readOptionalTextFile( journalPath, text ) == ReadResult::Invalid )
            return false; // 읽기가 이유를 남겼다
        vector<Step> listStep;
        if ( Internal::parseJournal( text, listStep ) == false )
        {
            SW_LOG_ERROR_ID( "EditorFileTransaction.JournalUnreadable", "The unfinished file journal '%#' could not be read - it is kept, check those files by hand", journalPath.str() );
            return false;
        }
        const vector<string> listStuck = Internal::undoSteps( listStep );
        if ( listStuck.empty() == false )
        {
            SW_LOG_ERROR_ID( "EditorFileTransaction.RecoveryIncomplete", "Rolling back the unfinished file journal '%#' left %# file(s) as they are (first '%#') - it is retried at the next start",
                             journalPath.str(), listStuck.size(), listStuck.front() );
            return false;
        }
        if ( Internal::finishJournal( listStep, journalPath ) == false )
            return false;
        (void)FileUtil::removeFolder( Internal::makeBackupFolder( journalPath ) ); // 남으면 다음 기동의 정리가 지운다
        SW_LOG_WARNING_ID( "EditorFileTransaction.Recovered", "Rolled back an interrupted file operation (%# step(s), journal '%#')", listStep.size(), journalPath.str() );
        return true;
    }

    EditorFileTransaction::EditorFileTransaction( const AbsolutePath& journalRoot, string_view label )
        : _journalRoot{ journalRoot }
        , _journalPath{}
        , _backupFolder{}
        , _label{ label }
        , _listStep{}
        , _listTouched{}
        , _bOpen{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    EditorFileTransaction::~EditorFileTransaction()
    {
        if ( _bOpen == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "EditorFileTransaction.LeftOpen", "The file operation '%#' ended without commit or rollback - its journal '%#' is rolled back at the next start", _label,
                             _journalPath.str() );
        }
    }

    bool EditorFileTransaction::begin()
    {
        using Internal = EditorFileTransactionInternal;
        SW_ASSERT( _bOpen == SW_FALSE );
        StringBuilder<constant::buffer::kMax64> ownerName;
        ownerName.appendFormat( "%#", Process::getCurrentProcessID() );
        // 번호는 저널이 아니라 백업 폴더를 배타적으로 만들어 잡는다. 커밋 · 되돌리기는 저널을 지운 뒤 이 폴더를 마지막에 지우므로 그때까지 같은 번호가
        // 다른 트랜잭션에 나가지 않는다. 저널 파일로 잡으면 저널을 지운 순간 그 번호가 다시 나가, 아직 끝나지 않은 쪽이 남의 저널 · 백업 폴더를 제 것으로 지운다.
        if ( FileUtil::ensureFolderExists( _journalRoot ).has_value() )
        {
            for ( ;; )
            {
                _backupFolder = FileUtil::reserveUniquePath( _journalRoot.join( ownerName.view() ), {}, FileEntryKind::Folder, Internal::kMaxUniqueName, "_" );
                if ( _backupFolder.empty() || FileUtil::exists( _backupFolder.appendSuffix( Internal::kExtension ) ) == false )
                    break;
                // 같은 pid 를 썼던 죽은 프로세스의 저널이다. 이 폴더는 그 저널 몫으로 두고(그 저널을 되돌리는 쪽이 지운다) 다음 번호를 잡는다.
            }
        }
        if ( _backupFolder.empty() == false )
            _journalPath = _backupFolder.appendSuffix( Internal::kExtension );
        string header{ Internal::kHeader };
        header.append( 1, Internal::kFieldSeparator );
        header.append( _label );
        header.append( 1, '\n' );
        // 머리를 내린 뒤 저널 · 백업 폴더 이름이 든 폴더 항목도 내린다(POSIX fsync(2): 파일의 fsync 는 폴더 항목을 내리지 않는다).
        const bool bStarted = _journalPath.empty() == false && Internal::hasSeparator( _label ) == false && FileUtil::writeFile( _journalPath, header, FileWriteParams{ FileWritePlacement::Append, FileSyncMode::Durable } ).has_value() &&
                              FileUtil::flushToStorage( _journalRoot ).has_value();
        if ( bStarted == false )
        {
            SW_LOG_ERROR_ID( "EditorFileTransaction.JournalNotStarted", "The file operation '%#' could not start its journal under '%#' - nothing was changed", _label, _journalRoot.str() );
            if ( _journalPath.empty() == false )
                (void)FileUtil::removeFile( _journalPath );
            (void)FileUtil::removeFolder( _backupFolder ); // 저널 다음에 지운다 — 번호를 내놓는 것은 마지막이다
            _journalPath  = AbsolutePath{};
            _backupFolder = AbsolutePath{};
            return false;
        }
        _bOpen = SW_TRUE;
        return true;
    }

    bool EditorFileTransaction::record( const Step& step )
    {
        using Internal = EditorFileTransactionInternal;
        SW_ASSERT( _bOpen == SW_TRUE );
        bool bWritable = Internal::hasSeparator( step._path.str() ) == false && Internal::hasSeparator( step._target.str() ) == false;
        for ( const string& keep : step._listKeep )
        {
            bWritable = bWritable && keep.empty() == false && Internal::hasSeparator( keep ) == false;
        }
        // 줄은 단계가 디스크를 바꾸기 전에 저장 장치까지 내린다(쓰기 앞 기록) — 전원이 나가도 바뀐 것은 모두 줄이 있다.
        if ( _bOpen == SW_FALSE || bWritable == false || FileUtil::writeFile( _journalPath, Internal::makeLine( step ), FileWriteParams{ FileWritePlacement::Append, FileSyncMode::Durable } ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorFileTransaction.StepNotRecorded", "The file operation '%#' could not record its step for '%#' - the step was not done", _label, step._path.str() );
            return false;
        }
        _listStep.push_back( step );
        return true;
    }

    AbsolutePath EditorFileTransaction::makeBackupPath() const
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "%#", _listStep.size() );
        return _backupFolder.join( name.view() );
    }

    bool EditorFileTransaction::move( const AbsolutePath& from, const AbsolutePath& to )
    {
        if ( FileUtil::exists( to ) )
            return false; // 되돌리기가 대상을 지우므로 있던 파일 위로는 옮기지 않는다
        Step step;
        step._kind   = StepKind::Move;
        step._path   = from;
        step._target = to;
        if ( record( step ) == false || FileUtil::ensureParentFolderExists( to ).has_value() == false )
            return false;
        return EditorFileTransactionInternal::relocate( from, to ) && FileUtil::flushToStorage( to.getParent() ).has_value() && FileUtil::flushToStorage( from.getParent() ).has_value();
    }

    bool EditorFileTransaction::prepareOverwrite( const AbsolutePath& path )
    {
        if ( VectorUtil::contains( _listTouched, path.str() ) )
            return true; // 이 트랜잭션이 이미 백업했다 — 다시 백업하면 원본이 아니라 바꾼 글이 백업된다
        Step step;
        step._kind = StepKind::Overwrite;
        step._path = path;
        if ( FileUtil::isRegularFile( path ) )
            step._backup = makeBackupPath();
        if ( record( step ) == false )
            return false;
        _listTouched.push_back( path.str() );
        if ( step._backup.empty() )
            return true;
        // 백업은 다 쓴 뒤 이름을 바꿔 둔다 — 복사 도중에 멈추면 되돌리기가 반쪽 백업으로 원본을 덮는다.
        // 원본을 바꾸기 전에 백업 내용과 그 이름을 내린다 — 전원이 나간 뒤 백업 없이 바뀐 원본만 남지 않게.
        const AbsolutePath partial = step._backup.appendSuffix( ".part" );
        if ( FileUtil::ensureFolderExists( _backupFolder ).has_value() && FileUtil::copyFile( path, partial ).has_value() && FileUtil::flushToStorage( partial ).has_value() && FileUtil::renamePath( partial, step._backup ).has_value() &&
             FileUtil::flushToStorage( _backupFolder ).has_value() )
            return true;
        (void)FileUtil::tryRemoveFile( partial );
        SW_LOG_ERROR_ID( "EditorFileTransaction.BackupFailed", "The file operation '%#' could not back up '%#' - it was not changed", _label, path.str() );
        return false;
    }

    bool EditorFileTransaction::remove( const AbsolutePath& path )
    {
        if ( FileUtil::exists( path ) == false )
            return true;
        Step step;
        step._kind   = StepKind::Remove;
        step._path   = path;
        step._backup = makeBackupPath();
        if ( record( step ) == false || FileUtil::ensureFolderExists( _backupFolder ).has_value() == false )
            return false;
        // 옮긴 이름을 내린다 — 같은 자리에 새로 쓰는 파일보다 백업이 늦게 내려가지 않게.
        return EditorFileTransactionInternal::relocate( path, step._backup ) && FileUtil::flushToStorage( _backupFolder ).has_value() && FileUtil::flushToStorage( path.getParent() ).has_value();
    }

    bool EditorFileTransaction::recordFill( const AbsolutePath& folder, vector<string> listKeep )
    {
        Step step;
        step._kind     = StepKind::Fill;
        step._path     = folder;
        step._listKeep = std::move( listKeep );
        return record( step );
    }

    bool EditorFileTransaction::setAside( const AbsolutePath& path )
    {
        if ( FileUtil::exists( path ) )
            return remove( path );       // 되돌리기는 새로 쓴 파일을 지우고 백업을 돌려놓는다
        return prepareOverwrite( path ); // 없던 자리 — 되돌리기가 새로 쓴 파일을 지운다
    }

    bool EditorFileTransaction::commit()
    {
        SW_ASSERT( _bOpen == SW_TRUE );
        if ( EditorFileTransactionInternal::finishJournal( _listStep, _journalPath ) == false )
        {
            // 저널이 남으면 다음 기동이 끝난 연산을 되돌린다 — 지금 되돌려 두 쪽을 맞춘다.
            (void)rollback();
            return false;
        }
        _bOpen = SW_FALSE;
        (void)FileUtil::removeFolder( _backupFolder ); // 남으면 다음 기동의 정리가 지운다(저널 없는 백업 폴더)
        return true;
    }

    vector<string> EditorFileTransaction::rollback()
    {
        SW_ASSERT( _bOpen == SW_TRUE );
        vector<string> listStuck = EditorFileTransactionInternal::undoSteps( _listStep );
        if ( listStuck.empty() && EditorFileTransactionInternal::finishJournal( _listStep, _journalPath ) )
        {
            _bOpen = SW_FALSE;
            (void)FileUtil::removeFolder( _backupFolder );
            return listStuck;
        }
        // 되돌리지 못한 것이 있으면 저널을 남긴다 — 다음 기동이 다시 되돌린다.
        _bOpen = SW_FALSE;
        SW_LOG_ERROR_ID( "EditorFileTransaction.RollbackIncomplete", "Rolling back '%#' left %# file(s) - its journal '%#' is retried at the next start", _label, listStuck.size(),
                         _journalPath.str() );
        return listStuck;
    }
} // namespace sw::editor
