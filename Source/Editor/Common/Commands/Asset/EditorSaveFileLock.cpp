#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorSaveFileLock.h"

#include "Core/Container/unordered_map.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/EditorAssetWriteKey.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSaveFileLockInternal
        {
            /** @brief 이 프로세스의 장부입니다(파일 세션 폴더 안 — 백엔드마다 프로세스를 띄우는 체인도 프로세스마다 따로다). 한 줄에 경로 하나. */
            static AbsolutePath getLockRecordPath() { return FileSession::get().getFolder().join( EditorSaveFileLock::kLockRecordFileName ); }

            /** @brief 장부 @p lockRecordPath 의 파일을 모두 쓰기 가능으로 돌리고 장부를 지웁니다. 장부가 없으면 할 일이 없다. */
            static void restoreLockedFiles( const AbsolutePath& lockRecordPath )
            {
                string lockRecord;
                if ( FileUtil::readOptionalTextFile( lockRecordPath, lockRecord ) != ReadResult::Read )
                    return; // 없거나 못 읽었다(못 읽은 것은 읽기가 알렸다)
                for ( const string_view line : StringUtil::split( lockRecord, "\n", StringUtil::kSplitDropEmpty ) )
                {
                    const AbsolutePath path = FileUtil::toDiskPath( line );
                    if ( path.empty() == false && FileUtil::isRegularFile( path ) )
                        (void)FileUtil::setWritable( path, true );
                }
                SW_LOG_INFO_ID( "EditorSaveFileLock.RestoredLeftovers", "Made the files of a lock ledger left by an earlier run writable again (%#)", lockRecordPath.str() );
                (void)FileUtil::removeFile( lockRecordPath );
            }

            /** @brief 주인이 끝난 파일 세션 @p sessionFolder 의 장부를 풉니다(`FileSession::recoverAbandoned` 가 그 세션의 잠금을 쥔 채 부른다). */
            static void restoreSessionLockedFiles( const AbsolutePath& sessionFolder ) { restoreLockedFiles( sessionFolder.join( EditorSaveFileLock::kLockRecordFileName ) ); }
        };
    } // namespace

    EditorSaveFileLock::~EditorSaveFileLock()
    {
        release();
    }

    void EditorSaveFileLock::release()
    {
        if ( _listLockedText.empty() )
            return;
        for ( const auto& [path, savedText] : _listLockedText )
        {
            if ( FileUtil::isRegularFile( path ) )
                (void)FileUtil::setWritable( path, true ); // 못 풀면 setWritable 이 경로와 이유를 남긴다
        }
        _listLockedText.clear();
        (void)FileUtil::removeFile( EditorSaveFileLockInternal::getLockRecordPath() ); // 못 지우면 removeFile 이 알린다 — 다음 releaseStaleLocks 가 이미 쓰기 가능한 파일을 다시 풀 뿐이다
    }

    expected<void> EditorSaveFileLock::lock( const vector<DiskPath>& listSavePath )
    {
        releaseStaleLocks();
        release();
        // 장부를 먼저 적는다 — 잠근 뒤 프로세스가 죽어도 다음 실행이 무엇을 풀지 안다.
        StringBuilder<constant::buffer::kMax1024> lockRecord;
        for ( const DiskPath& path : listSavePath )
        {
            lockRecord.appendFormat( "%#\n", path.str() );
        }
        const AbsolutePath lockRecordPath = EditorSaveFileLockInternal::getLockRecordPath();
        if ( FileUtil::writeFile( lockRecordPath, lockRecord.view() ).has_value() == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "could not write the lock ledger", lockRecordPath.str() } );
        for ( const DiskPath& savePath : listSavePath )
        {
            const AbsolutePath path = EditorAssetWriteKey::toWritablePath( savePath ); // 버전 관리의 잠금 흉내다 — 내용은 쓰지 않고 속성만 바꾼다
            string             text;
            const bool         bExists = FileUtil::isRegularFile( path );
            if ( bExists && FileUtil::readTextFile( path, text ).has_value() == false )
            {
                release();
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not read a file to lock", path.str() } );
            }
            _listLockedText.emplace_back( path, bExists ? optional<string>{ std::move( text ) } : nullopt );
            if ( bExists && FileUtil::setWritable( path, false ).has_value() == false )
            {
                release();
                return unexpected( Error{ ErrorKind::ExternalFailure, "could not make a file read-only", path.str() } );
            }
        }
        return {};
    }

    optional<AbsolutePath> EditorSaveFileLock::unlock()
    {
        optional<AbsolutePath> changedPath;
        for ( const auto& [path, savedText] : _listLockedText )
        {
            const bool bExists = FileUtil::isRegularFile( path );
            if ( bExists )
                (void)FileUtil::setWritable( path, true ); // 견주기보다 먼저 푼다
            string     text;
            const bool bSame = savedText.has_value() ? ( bExists && FileUtil::readTextFile( path, text ).has_value() && text == *savedText ) : bExists == false;
            if ( bSame == false && changedPath.has_value() == false )
                changedPath = path;
        }
        release();
        return changedPath;
    }

    void EditorSaveFileLock::releaseStaleLocks()
    {
        using Internal = EditorSaveFileLockInternal;
        Internal::restoreLockedFiles( Internal::getLockRecordPath() );
        // 살아 있는 다른 프로세스의 장부는 그 세션의 잠금을 잡을 수 없어 건드리지 않는다
        FileSession::recoverAbandoned( FileSession::getDefaultRoot(), &Internal::restoreSessionLockedFiles );
    }
} // namespace sw::editor
