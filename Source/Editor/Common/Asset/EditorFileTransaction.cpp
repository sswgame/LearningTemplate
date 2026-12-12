#include "pch.h"

#include "Editor/Common/Asset/EditorFileTransaction.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Asset/EditorAssetWriteAccess.h"
#include "Editor/Common/Asset/EditorContentScan.h"

namespace sw::editor
{
    namespace
    {
        struct EditorFileTransactionInternal
        {
            /** @brief 저널 첫 줄의 형식 판입니다. 다른 판의 저널은 되돌리지 않고 남긴다(옛 실행 파일이 쓴 것을 잘못 읽지 않게). */
            static constexpr string_view kHeader               = "SWFJ1";
            static constexpr string_view kExtension            = ".journal";
            static constexpr string_view kBackupFolderBaseName = "transaction";
            static constexpr uint32      kMaxUniqueName        = 10000;
            static constexpr size_t      kPartCount            = 4; ///< 줄의 칸 수(종류 · 경로 · 대상 · 백업)
            static constexpr utf8        kFieldSeparator       = '\t';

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
                if ( FileUtil::copyFileWithoutOverwrite( from, to ).has_value() == false )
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

            /** @brief Fill 단계의 폴더 아래에서 이 트랜잭션이 만든 파일(자취 밖)입니다. 폴더가 없으면 빈 목록입니다. */
            static vector<AbsolutePath> collectFilled( const EditorFileTransaction::Step& step )
            {
                vector<AbsolutePath> listFile;
                if ( FileUtil::isFolder( step._path ) )
                    (void)EditorContentScan::collectFiles( step._path, "", listFile, ScanDepth::Recursive ); // 도중에 멈춘 목록은 훑기가 알린다 — 남은 파일은 다음 되돌리기가 지운다
                if ( listFile.empty() )
                    return listFile;
                unordered_set<string> uniqueKeep;
                for ( const string& keep : step._listKeep )
                {
                    uniqueKeep.insert( keep );
                }
                VectorUtil::removeIf( listFile, [&uniqueKeep]( const AbsolutePath& path )
                { return EditorFileTransaction::findFootprintHit( path.str(), uniqueKeep ) != EditorFileTransaction::FootprintHit::None; } );
                return listFile;
            }

            /**
             * @brief 단계들이 바꾼 파일 내용과 폴더 항목을 저장 장치까지 내립니다. 저널을 지우기(커밋 · 되돌리기 끝) 전에 부른다 — 빠른 쓰기가 남긴 변경이 저널보다 늦게 내려가
             *        전원이 나간 뒤 저널 없이 반쯤 바뀐 상태가 남지 않게 한다.
             */
            [[nodiscard]] static bool flushSteps( const vector<EditorFileTransaction::Step>& listStep )
            {
                vector<AbsolutePath>  listFolder;
                unordered_set<string> uniqueFolder;
                bool                  bFlushed  = true;
                const auto            addFolder = [&listFolder, &uniqueFolder]( const AbsolutePath& path )
                {
                    if ( path.empty() )
                        return;
                    AbsolutePath parent = path.getParent();
                    if ( uniqueFolder.insert( parent.str() ).second )
                        listFolder.push_back( std::move( parent ) );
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
                for ( const AbsolutePath& folder : listFolder )
                {
                    bFlushed = FileUtil::flushToStorage( folder ).has_value() && bFlushed;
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
                const string_view body    = text.substr( headerEnd + 1 );
                const size_t      lastEnd = body.rfind( '\n' );
                if ( lastEnd == string_view::npos )
                    return true; // 끝난 줄이 없다(끊긴 마지막 줄뿐)
                for ( const string_view line : StringUtil::split( body.substr( 0, lastEnd ), "\n" ) )
                {
                    const vector<string_view>   listPart = StringUtil::split( line, string_view( &kFieldSeparator, 1 ) );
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

            /** @brief 저널 경로의 백업 폴더입니다(확장자를 뺀 같은 이름). */
            static AbsolutePath makeBackupFolder( const AbsolutePath& journalPath ) { return journalPath.removeExtension(); }

            /**
             * @brief 주인이 끝난 파일 세션 @p sessionFolder 의 저널을 모두 되돌립니다(`FileSession::recoverAbandoned` 가 그 세션의 잠금을 쥔 채 부른다).
             * @details 다 되돌렸으면 저널 폴더를 통째로 지운다. 커밋은 저널을 지운 뒤 백업을 지우므로 그 사이에 멈춘 백업 폴더가 저널 없이 남는다(되돌릴 것이 없다).
             *          하나라도 남으면 폴더를 두고, 세션 폴더도 남아 다음 기동이 다시 한다.
             */
            static void recoverJournalFolder( const AbsolutePath& sessionFolder )
            {
                const AbsolutePath journalRoot = sessionFolder.join( EditorFileTransaction::kJournalFolderName );
                if ( FileUtil::isFolder( journalRoot ) == false )
                    return;
                vector<AbsolutePath> listJournal;
                if ( FileUtil::collectFiles( journalRoot, kExtension, listJournal, ScanDepth::TopOnly ) == false )
                {
                    SW_LOG_ERROR_ID( "EditorFileTransaction.JournalsNotListed", "Unfinished file journals under '%#' could not all be listed - the rest are recovered at the next start", journalRoot.str() );
                    return;
                }
                bool bAllRecovered = true;
                for ( const AbsolutePath& journalPath : listJournal )
                {
                    bAllRecovered = EditorFileTransaction::recoverJournal( journalPath ) && bAllRecovered;
                }
                if ( bAllRecovered )
                    (void)FileUtil::removeFolder( journalRoot ); // 못 지우면 removeFolder 가 알린다. 남은 백업은 되돌릴 것이 없어 다음 회수가 다시 지운다
            }
        };
    } // namespace

    AbsolutePath EditorFileTransaction::getDefaultJournalRoot()
    {
        return FileSession::get().getFolder().join( kJournalFolderName );
    }

    void EditorFileTransaction::recoverAbandoned()
    {
        FileSession::recoverAbandoned( FileSession::getDefaultRoot(), &EditorFileTransactionInternal::recoverJournalFolder );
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

    string EditorFileTransaction::makeFootprint( string_view path )
    {
        return PathText::normalizePath( PathText::removeExtension( path ) ).str();
    }

    EditorFileTransaction::FootprintHit EditorFileTransaction::findFootprintHit( string_view path, const unordered_set<string>& uniqueFootprint )
    {
        const PathKey key     = PathText::normalizePath( path );
        bool          bInside = false;
        PathRules::forEachAncestorFolder( key.view(), [&uniqueFootprint, &bInside]( string_view folder )
        {
            bInside = ContainerUtil::contains( uniqueFootprint, folder );
            return bInside == false;
        } );
        if ( bInside )
            return FootprintHit::Folder;
        // 접은 경로에서 뗀 확장자는 `makeFootprint` 와 같은 글이다. 접기는 글자만 바꾸고 `.` · 구분자 자리를 옮기지 않는다.
        return ContainerUtil::contains( uniqueFootprint, PathText::removeExtension( key.view() ) ) ? FootprintHit::File : FootprintHit::None;
    }

    EditorFileTransaction::EditorFileTransaction( const AbsolutePath& journalRoot, string_view label )
        : _journalRoot{ journalRoot }
        , _journalPath{}
        , _backupFolder{}
        , _label{ label }
        , _listStep{}
        , _uniqueTouched{}
        , _listWritten{}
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
        // 번호는 저널이 아니라 백업 폴더를 배타적으로 만들어 잡는다. 커밋 · 되돌리기는 저널을 지운 뒤 이 폴더를 마지막에 지우므로 그때까지 같은 번호가
        // 다른 트랜잭션에 나가지 않는다. 저널 파일로 잡으면 저널을 지운 순간 그 번호가 다시 나가, 아직 끝나지 않은 쪽이 남의 저널 · 백업 폴더를 제 것으로 지운다.
        if ( FileUtil::ensureFolderExists( _journalRoot ).has_value() )
        {
            for ( ;; )
            {
                _backupFolder = FileUtil::reserveUniquePath( _journalRoot.join( Internal::kBackupFolderBaseName ), {}, FileEntryKind::Folder, Internal::kMaxUniqueName, "_" );
                if ( _backupFolder.empty() || FileUtil::exists( _backupFolder.appendSuffix( Internal::kExtension ) ) == false )
                    break;
                // 백업 폴더 없이 남은 같은 이름의 저널에는 덧붙여 섞지 않는다. 그 저널 몫으로 두고 다음 번호를 잡는다.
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

    bool EditorFileTransaction::record( Step step )
    {
        using Internal = EditorFileTransactionInternal;
        SW_ASSERT( _bOpen == SW_TRUE );
        bool bWritable = Internal::hasSeparator( step._path.str() ) == false && Internal::hasSeparator( step._target.str() ) == false;
        for ( const string& keep : step._listKeep )
        {
            bWritable = bWritable && keep.empty() == false && Internal::hasSeparator( keep ) == false;
        }
        // 줄은 단계가 디스크를 바꾸기 전에 저장 장치까지 내린다(쓰기 앞 기록) — 전원이 나가도 바뀐 것은 모두 줄이 있다.
        const bool bRecorded = _bOpen != SW_FALSE && bWritable && FileUtil::writeFile( _journalPath, Internal::makeLine( step ), FileWriteParams{ FileWritePlacement::Append, FileSyncMode::Durable } ).has_value();
        if ( bRecorded == false )
        {
            SW_LOG_ERROR_ID( "EditorFileTransaction.StepNotRecorded", "The file operation '%#' could not record its step for '%#' - the step was not done", _label, step._path.str() );
            return false;
        }
        _listStep.push_back( std::move( step ) );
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
        if ( record( std::move( step ) ) == false || FileUtil::ensureParentFolderExists( to ).has_value() == false )
            return false;
        return EditorFileTransactionInternal::relocate( from, to ) && FileUtil::flushToStorage( to.getParent() ).has_value() && FileUtil::flushToStorage( from.getParent() ).has_value();
    }

    bool EditorFileTransaction::prepareOverwrite( const AbsolutePath& path )
    {
        // 같은 파일은 이 OS 의 디스크 비교 규칙으로 가른다. 글 그대로 견주면 Windows 에서 대소문자만 다른 두 표기가 두 번 백업된다.
        ComparableDiskPath touched = PathText::makeComparableDiskPath( path.str() );
        if ( ContainerUtil::contains( _uniqueTouched, touched.view() ) )
            return true; // 이 트랜잭션이 이미 백업했다 — 다시 백업하면 원본이 아니라 바꾼 글이 백업된다
        Step step;
        step._kind = StepKind::Overwrite;
        step._path = path;
        if ( FileUtil::isRegularFile( path ) )
            step._backup = makeBackupPath();
        if ( record( std::move( step ) ) == false )
            return false;
        _uniqueTouched.emplace( std::move( touched ).str() );
        const AbsolutePath& backup = _listStep.back()._backup;
        if ( backup.empty() )
            return true;
        // 백업은 다 쓴 뒤 이름을 바꿔 둔다 — 복사 도중에 멈추면 되돌리기가 반쪽 백업으로 원본을 덮는다.
        // 원본을 바꾸기 전에 백업 내용과 그 이름을 내린다 — 전원이 나간 뒤 백업 없이 바뀐 원본만 남지 않게.
        const AbsolutePath partial    = backup.appendSuffix( ".part" );
        const bool         bHasBackup = FileUtil::ensureFolderExists( _backupFolder ).has_value() && FileUtil::copyFile( path, partial ).has_value() && FileUtil::flushToStorage( partial ).has_value() &&
                                FileUtil::renamePath( partial, backup ).has_value() && FileUtil::flushToStorage( _backupFolder ).has_value();
        if ( bHasBackup )
            return true;
        (void)FileUtil::tryRemoveFile( partial );
        SW_LOG_ERROR_ID( "EditorFileTransaction.BackupFailed", "The file operation '%#' could not back up '%#' - it was not changed", _label, path.str() );
        return false;
    }

    bool EditorFileTransaction::prepareWrite( AssetWriter& writer, const DiskPath& path )
    {
        if ( prepareOverwrite( EditorAssetWriteAccess::toWritablePath( path ) ) == false )
            return false;
        _listWritten.push_back( WrittenFile{ &writer, path } );
        return true;
    }

    bool EditorFileTransaction::finishWrite( const DiskPath& path, AssetWriteResult written )
    {
        if ( written == AssetWriteResult::Failed ) // 거절은 쓰기 문이 이미 알렸다
            SW_LOG_ERROR_ID( "EditorFileTransaction.WriteFailed", "'%#' could not be written", path.str() );
        return written == AssetWriteResult::Written;
    }

    bool EditorFileTransaction::remove( const AbsolutePath& path )
    {
        if ( FileUtil::exists( path ) == false )
            return true;
        Step step;
        step._kind   = StepKind::Remove;
        step._path   = path;
        step._backup = makeBackupPath();
        if ( record( std::move( step ) ) == false || FileUtil::ensureFolderExists( _backupFolder ).has_value() == false )
            return false;
        // 옮긴 이름을 내린다 — 같은 자리에 새로 쓰는 파일보다 백업이 늦게 내려가지 않게.
        return EditorFileTransactionInternal::relocate( path, _listStep.back()._backup ) && FileUtil::flushToStorage( _backupFolder ).has_value() && FileUtil::flushToStorage( path.getParent() ).has_value();
    }

    bool EditorFileTransaction::recordFill( const AbsolutePath& folder, vector<string> listKeep )
    {
        Step step;
        step._kind     = StepKind::Fill;
        step._path     = folder;
        step._listKeep = std::move( listKeep );
        return record( std::move( step ) );
    }

    bool EditorFileTransaction::setAside( const AbsolutePath& path )
    {
        if ( FileUtil::exists( path ) )
            return remove( path );       // 되돌리기는 새로 쓴 파일을 지우고 백업을 돌려놓는다
        return prepareOverwrite( path ); // 없던 자리 — 되돌리기가 새로 쓴 파일을 지운다
    }

    EditorFileTransaction::Finish EditorFileTransaction::finish( bool bAllDone )
    {
        SW_ASSERT( _bOpen == SW_TRUE );
        if ( bAllDone && EditorFileTransactionInternal::finishJournal( _listStep, _journalPath ) )
        {
            _bOpen = SW_FALSE;
            (void)FileUtil::removeFolder( _backupFolder ); // 남으면 다음 기동의 정리가 지운다(저널 없는 백업 폴더)
            return Finish::Committed;
        }
        // 저널을 지우지 못해도 되돌린다. 저널이 남으면 다음 기동이 끝난 연산을 되돌리므로 지금 되돌려 두 쪽을 맞춘다.
        return rollback().empty() ? Finish::RolledBack : Finish::Incomplete;
    }

    vector<string> EditorFileTransaction::rollback()
    {
        SW_ASSERT( _bOpen == SW_TRUE );
        vector<string> listStuck = EditorFileTransactionInternal::undoSteps( _listStep );
        for ( const WrittenFile& written : _listWritten )
        {
            written._pWriter->capture( written._path );
        }
        if ( listStuck.empty() && EditorFileTransactionInternal::finishJournal( _listStep, _journalPath ) )
        {
            _bOpen = SW_FALSE;
            (void)FileUtil::removeFolder( _backupFolder );
            return listStuck;
        }
        // 되돌리지 못한 것이 있으면 저널을 남긴다 — 다음 기동이 다시 되돌린다.
        _bOpen = SW_FALSE;
        StringBuilder<constant::buffer::kMax1024> stuckText;
        for ( const string& stuck : listStuck )
        {
            stuckText.appendFormat( "%#%#", stuckText.size() == 0 ? "" : ", ", stuck );
        }
        SW_LOG_ERROR_ID( "EditorFileTransaction.RollbackIncomplete", "Rolling back '%#' left %# file(s) - fix by hand or let the next start retry its journal '%#': %#", _label,
                         listStuck.size(), _journalPath.str(), stuckText.view() );
        return listStuck;
    }
} // namespace sw::editor
