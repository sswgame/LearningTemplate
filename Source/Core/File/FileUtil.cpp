#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/DiskIOForbiddenScope.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/PlatformFileSystem.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    namespace
    {
        /** @brief 원자적 쓰기 단계의 결과입니다. 공개 입구는 `toWriteResult` 로 `Error` 종류로 옮긴다. */
        enum class AtomicWriteResult : uint8
        {
            Written,       ///< 바꿔 끼웠다
            Refused,       ///< 쓰기 게이트(`FileWritePolicy::validateWriteAllowed` — 거절은 그쪽이 오류를 남긴다)나 읽기 전용 대상이 막았다
            WriteFailed,   ///< 임시 파일을 열거나 다 쓰지 못했다(디스크 가득 · 권한)
            ReplaceFailed, ///< 임시 파일은 썼는데 대상과 바꿔 끼우지 못했다(다른 프로세스 · 스레드가 쥐고 있거나 막 바꿨다)
        };

        /** @brief 프로세스에 하나인 파일 쓰기 카운터 묶음입니다(정적 가변 변수 한 칸으로 묶어 둔다 — `FileUtil` 은 정적 함수 묶음이라 소유 객체가 없다).
         *  @details 감싸는 클래스 밖에 둔다 — 안에 두면 기본 멤버 초기화가 감싸는 클래스 정의가 끝나기 전에 필요해 `static inline` 멤버를 만들 수 없다. */
        struct FileWriteCounters
        {
            /** @brief 파일 · 폴더를 만든 횟수입니다(`FileUtil::getCreationEpoch`). */
            atomic<uint64> _creationEpoch{ 0 };
            /** @brief 파일 · 폴더를 지운 횟수입니다(`FileUtil::getRemovalEpoch`). */
            atomic<uint64> _removalEpoch{ 0 };
        };

        struct FileUtilInternal
        {
            /** @brief 디스크 입구의 실패 결과입니다(이유는 입구가 로그로 이미 남겼다 — 부르는 쪽은 종류와 대상으로 가른다). */
            static unexpected<Error> failIO( const utf8* pOperation, string_view path ) { return unexpected( Error{ ErrorKind::ExternalFailure, pOperation, path } ); }
            /** @brief 원자적 쓰기의 결과를 디스크 입구 결과로 옮깁니다. 거절(쓰기 정책 · 읽기 전용 대상)은 `AccessDenied`, 교체에 진 것은 `Conflict`, 그 밖의 실패는 `ExternalFailure` 다. */
            static expected<void> toWriteResult( AtomicWriteResult result, const utf8* pOperation, string_view path )
            {
                if ( result == AtomicWriteResult::Written )
                    return {};
                if ( result == AtomicWriteResult::Refused )
                    return unexpected( Error{ ErrorKind::AccessDenied, pOperation, path } );
                if ( result == AtomicWriteResult::ReplaceFailed )
                    return unexpected( Error{ ErrorKind::Conflict, pOperation, path } );
                return failIO( pOperation, path );
            }
            /** @brief 경로에 항목이 있는지입니다. 끊어진 링크도 항목이다(지우기 · 옮기기의 대상). 없는 대상을 지우는 정리는 바꾸는 것이 아니라 값이다. */
            static bool hasEntry( const AbsolutePath& path )
            {
                PlatformFileSystem::FileStatus status{};
                return PlatformFileSystem::queryStatus( path.str(), status ) || status._bLink;
            }
            /** @brief 바꿀 자리 @p path 를 엽니다(`FileWriteTarget::open`). 정책 거절(`AccessDenied`)은 그대로, 그 밖의 실패는 @p pOperation 의 디스크 실패입니다. */
            static expected<FileWriteTarget> openTarget( const AbsolutePath& path, const utf8* pOperation )
            {
                expected<FileWriteTarget> target = FileWriteTarget::open( path );
                if ( target.has_value() || target.error().kind() == ErrorKind::AccessDenied )
                    return target;
                return failIO( pOperation, path.str() );
            }
            /** @brief 안쪽 단계의 bool 결과를 디스크 입구 결과로 옮깁니다. */
            static expected<void> toIOResult( bool bSucceeded, const utf8* pOperation, string_view path )
            {
                if ( bSucceeded )
                    return {};
                return failIO( pOperation, path );
            }

            static inline FileWriteCounters s_writeCounters{};

            /**
             * @brief 폴더 @p folder 안에서 이름이 @p component 와 대소문자만 다른 항목의 디스크 표기를 찾습니다.
             * @details 이름만 대소문자가 다른 항목이 여럿이어도 같은 답이 나오게, 소문자가 같은 항목 중 정렬 순으로 앞선 것을 고른다.
             * @return 찾으면 true 이고 @p outName 이 디스크 표기입니다. 폴더를 열지 못했거나 항목이 없으면 false 입니다.
             */
            [[nodiscard]] static bool findEntryIgnoringCase( const DiskPath& folder, string_view component, string& outName )
            {
                const PathKey lowerComponent = PathText::normalizePath( component );
                outName.clear();
                (void)FileUtil::forEachFolderEntry( folder, ScanDepth::TopOnly, [&outName, &lowerComponent]( const FolderEntry& entry )
                {
                    const string_view name      = PathText::getFileNamePart( entry._path );
                    const bool        bSameName = PathText::normalizePath( name ) == lowerComponent;
                    const bool        bEarlier  = outName.empty() || name < string_view( outName );
                    if ( bSameName && bEarlier )
                        outName = string( name );
                    return true;
                } ); // 폴더를 열지 못하면 항목이 없는 것과 같다 — 아래가 outName 이 비었는지로 가른다
                return outName.empty() == false;
            }

            /** @brief 디스크에 없는 성분을 만났을 때 `walkPathIgnoringCase` 가 하는 일입니다. */
            enum class MissingPartPolicy : uint8
            {
                Fail,   ///< 빈 경로를 돌려준다(`findPathIgnoringCase`)
                Append, ///< 그 성분부터는 받은 철자 그대로 잇는다(`makePathIgnoringCase`)
            };

            /** @brief @p root 아래 @p relative 의 성분(@p separators 로 나눈다)마다 대소문자만 다른 디스크 항목의 철자를 따라 내려갑니다. */
            static AbsolutePath walkPathIgnoringCase( const AbsolutePath& root, string_view relative, string_view separators, MissingPartPolicy missing )
            {
                AbsolutePath current  = root.join( {} );
                bool         bPresent = true; // 앞 성분까지 디스크에 있다 — 없는 성분 아래는 있을 수 없어 더 훑지 않는다
                for ( const string_view component : StringUtil::split( relative, separators, StringUtil::kSplitDropEmpty ) )
                {
                    string match;
                    if ( bPresent && findEntryIgnoringCase( current, component, match ) )
                    {
                        current = current.join( match );
                        continue;
                    }
                    if ( missing == MissingPartPolicy::Fail )
                        return {};
                    bPresent = false;
                    current  = current.join( component );
                }
                return current;
            }

            /** @brief 파일 · 폴더를 만들었음을 세대에 올립니다. 이 파일의 입구만 부른다(바깥은 `recordExternalChanges`). */
            static void bumpCreationEpoch() { s_writeCounters._creationEpoch.fetch_add( 1, std::memory_order_release ); }
            /** @brief 파일 · 폴더를 지웠음을 세대에 올립니다. 이 파일의 입구만 부른다. */
            static void bumpRemovalEpoch() { s_writeCounters._removalEpoch.fetch_add( 1, std::memory_order_release ); }

            /**
             * @brief 연 자리 @p target 의 파일을 지웁니다. 지웠거나 이미 없으면 true 입니다. 지우지 못한 까닭은 @p failureLog 가 Log 일 때만 경고로 남긴다.
             * @details 성공은 OS 답으로 판정한다. 지운 뒤 경로를 다시 보면 그 사이에 같은 이름을 새로 만든 다른 스레드 · 프로세스의 파일(`reserveUniquePath` 가 바로 다시 준 이름)을 내 실패로 읽는다.
             */
            [[nodiscard]] static bool removeTargetFile( const FileWriteTarget& target, FileFailureLog failureLog )
            {
                if ( target.hasParent() && PlatformFileSystem::removeChild( target.getFolder(), target.getName() ) )
                {
                    bumpRemovalEpoch(); // 지웠다(있는 파일을 기억한 캐시가 버린다)
                    PlatformFileUtil::recordFileWritten( target.getPath() );
                    return true;
                }
                const string                   reason = PlatformFileSystem::describeLastError(); // 있는지 보는 질의가 마지막 오류를 덮기 전에 읽는다
                PlatformFileSystem::FileStatus status{};
                if ( target.hasParent() == false || PlatformFileSystem::queryChildStatus( target.getFolder(), target.getName(), status ) == false )
                    return true; // 이미 없다
                if ( failureLog == FileFailureLog::Log )
                    SW_LOG_WARNING_ID( "FileUtil.CouldNotRemove", "Could not remove '%#': %#", target.getPath().str(), reason.c_str() );
                return false;
            }

            /**
             * @brief `FileUtil::copyFile` 두 판의 몸통입니다. 쥔 폴더 안 임시 이름으로 복사한 뒤 대상과 바꿔 끼운다. 대상 자리의 파일은 @p mode 를 따른다.
             * @details `FailIfExists` 는 덮지 않는 이름 바꾸기 하나라 확인 뒤 생긴 파일도 덮지 않는다. 같은 파일로의 복사는 진다(`CopyFileW` 와 같다).
             */
            static expected<void> copyFile( const DiskPath& source, const AbsolutePath& destination, const PlatformFileUtil::ReplaceMode mode )
            {
                const expected<FileWriteTarget> target = openTarget( destination, "copyFile" );
                if ( target.has_value() == false )
                    return unexpected( target.error() );
                const expected<void> copied = copyIntoTarget( source, *target, mode );
                if ( copied.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "FileUtil.CopyFileFailed", "copyFile '%#' -> '%#' failed: %#", source.str(), destination.str(), copied.error() );
                    return failIO( "copyFile", destination.str() );
                }
                bumpCreationEpoch();                                // 복사는 대상 파일을 만든다(없는 파일을 기억한 캐시가 버린다)
                PlatformFileUtil::recordFileWritten( destination ); // 복사는 원본의 쓰기 시각을 옮길 수 있다 — 도장만으로는 대상이 바뀐 것을 모른다
                return {};
            }

            /** @brief `copyFile` 의 디스크 단계입니다. 쥔 폴더 안 임시 이름으로 복사한 뒤 대상과 바꿔 끼운다. 오류의 문장 · 대상이 로그에 실을 까닭이다. */
            static expected<void> copyIntoTarget( const DiskPath& source, const FileWriteTarget& target, const PlatformFileUtil::ReplaceMode mode )
            {
                string realSource;
                if ( PlatformFileSystem::makeCanonical( source.str(), realSource ) && PathText::isSameDiskPath( realSource, target.getRealPath().str() ) )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the destination is the source" } );
                // 읽기 전용 대상은 덮지 않는다(POSIX 이름 바꾸기는 대상 권한을 보지 않는다 — `prepareAtomicWrite` 와 같다). 대상 폴더는 만들지 않는다.
                if ( target.hasParent() == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the destination folder does not exist" } );
                if ( FileUtil::isReadOnlyFile( target.getRealPath() ) )
                    return unexpected( Error{ ErrorKind::AccessDenied, "the destination is read-only" } );
                const expected<AbsolutePath> recordedTemp = FileSession::get().beginTemp( target.getPath() );
                if ( recordedTemp.has_value() == false )
                    return unexpected( recordedTemp.error() );
                const string tempName{ PathText::getFileNamePart( recordedTemp->str() ) };
                if ( PlatformFileSystem::copyFileToChild( source.str(), target.getFolder(), tempName ) &&
                     PlatformFileSystem::renameChild( target.getFolder(), tempName, target.getFolder(), target.getName(), mode == PlatformFileUtil::ReplaceMode::Replace ) )
                {
                    FileSession::get().endTemp( *recordedTemp );
                    return {};
                }
                const Error failure{ ErrorKind::ExternalFailure, "copying into the temporary file or swapping it in failed", PlatformFileSystem::describeLastError() };
                discardTempFile( target, *recordedTemp );
                return unexpected( failure );
            }

            /**
             * @brief 실패한 쓰기의 임시 파일(`FileSession::beginTemp`)을 @p target 이 쥔 폴더 기준으로 지우고 세션 기록에서 닫습니다.
             * @details 지우지 못하면 경고하고 기록에 남긴다 — 이 프로세스가 끝난 뒤 회수가 지운다. 임시는 대상과 같은 폴더에 있다(`beginTemp` 는 이름 뒤에 덧붙인다).
             */
            static void discardTempFile( const FileWriteTarget& target, const AbsolutePath& tempPath )
            {
                const string                   tempName{ PathText::getFileNamePart( tempPath.str() ) };
                PlatformFileSystem::FileStatus status{};
                if ( PlatformFileSystem::removeChild( target.getFolder(), tempName ) )
                {
                    bumpRemovalEpoch();
                }
                else if ( PlatformFileSystem::queryChildStatus( target.getFolder(), tempName, status ) )
                {
                    SW_LOG_WARNING_ID( "FileUtil.FailedRemoveTemporaryFile", "Failed to remove the temporary file %# - the next start removes it", tempPath.c_str() );
                    return;
                }
                FileSession::get().endTemp( tempPath );
            }

            /**
             * @brief @p fileName 을 원자적으로 씁니다: 같은 폴더의 임시 파일에 다 쓰고, 쓰기 · 닫기 결과를 확인한 뒤 원본 경로로 교체합니다.
             * @details 주의: 원본을 "wb" 로 열면 그 순간 길이 0 이 됩니다. 그 파일에 바로 쓰면서 `fwrite` · `fclose` 결과를 보지 않으면, 디스크가
             *          차거나 백신이 파일을 잡거나 쓰는 도중 죽을 때 씬 · 에셋이 빈 파일로 남는데 저장은 성공으로 보입니다. 4 KB 보다
             *          작은 쓰기는 stdio 버퍼에 머물다 `fclose` 에서야 디스크로 가므로, 가득 찬 디스크는 `fclose` 만 알려 줍니다.
             *          언리얼 `FFileHelper::SaveArrayToFile` 과 같은 방식(임시 파일 → 이름 바꾸기)입니다.
             *          @p durability 가 `Durable` 이면 닫기 전에 내용을, 바꿔 끼운 뒤 폴더 항목을 저장 장치까지 내린다 — 전원이 나가도 옛 것이거나 새 것이다.
             */
            [[nodiscard]] static AtomicWriteResult writeAtomically( const AbsolutePath& fileName, const void* pData, size_t size, FileSyncMode durability,
                                                                    FileCreateAccess access, FileFailureLog failureLog )
            {
                const AtomicWriteResult result = writeAtomicallyQuiet( fileName, pData, size, durability, access );
                if ( failureLog == FileFailureLog::Quiet )
                    return result;
                if ( result == AtomicWriteResult::WriteFailed )
                    SW_LOG_ERROR_ID( "File.WriteFailed", "Failed to write %# bytes to %# — the original file was left untouched", size, fileName.str() );
                else
                    logWriteResult( result, fileName );
                return result;
            }

            /** @brief 디스크 IO 를 금지한 구간(`DiskIOForbiddenScope` — 렌더 스레드의 패킷 실행)에서 파일 @p path 를 만지면 단언합니다. */
            static void requireDiskIOAllowed( [[maybe_unused]] string_view path )
            {
                SW_LOG_ASSERT( DiskIOForbiddenScope::isActive() == false, "Disk IO inside a section that forbids it (render thread packet): %#", path );
            }

            /** @brief `writeAtomically` 의 본체입니다 — 실패를 로그 없이 결과로 돌려준다(게이트 거절은 `FileWritePolicy::validateWriteAllowed` 가 남긴다). 설명은 `writeAtomically`. */
            [[nodiscard]] static AtomicWriteResult writeAtomicallyQuiet( const AbsolutePath& fileName, const void* pData, size_t size, FileSyncMode durability,
                                                                         FileCreateAccess access = FileCreateAccess::Default )
            {
                requireDiskIOAllowed( fileName.str() );
                const optional<FileWriteTarget> target = prepareAtomicWrite( fileName );
                if ( target.has_value() == false )
                    return AtomicWriteResult::Refused;
                const expected<AbsolutePath> recordedTemp = FileSession::get().beginTemp( fileName );
                if ( recordedTemp.has_value() == false )
                    return AtomicWriteResult::WriteFailed;
                const AbsolutePath& tempPath = *recordedTemp;

                FILE* pFile = createTempFile( *target, tempPath, access );
                if ( pFile == nullptr )
                {
                    discardTempFile( *target, tempPath );
                    return AtomicWriteResult::WriteFailed;
                }

                const size_t written          = ( size > 0 ) ? std::fwrite( pData, 1, size, pFile ) : 0;
                const bool   bFlushed         = std::fflush( pFile ) == 0 && ( durability == FileSyncMode::Fast || PlatformFileUtil::flushToStorage( pFile ) );
                const bool   bClosed          = std::fclose( pFile ) == 0;
                const bool   bWriteIncomplete = written != size || bFlushed == false || bClosed == false;
                if ( bWriteIncomplete )
                {
                    discardTempFile( *target, tempPath );
                    return AtomicWriteResult::WriteFailed;
                }
                return replaceAtomicallyQuiet( *target, tempPath, durability );
            }

            /** @brief @p target 이 쥔 폴더 안에 임시 @p tempPath 를 없던 파일로 만들어 엽니다(링크를 따라가지 않는다). 실패하면 nullptr 입니다. */
            [[nodiscard]] static FILE* createTempFile( const FileWriteTarget& target, const AbsolutePath& tempPath, const FileCreateAccess access )
            {
                const uint32 posixMode = access == FileCreateAccess::OwnerOnly ? PlatformFileSystem::kOwnerOnlyFileMode : PlatformFileSystem::kDefaultFileMode;
                return PlatformFileSystem::createChildFile( target.getFolder(), PathText::getFileNamePart( tempPath.str() ), posixMode );
            }

            /** @brief 거절 · 교체 실패를 오류로 남깁니다(로그 있는 입구 `writeAtomically` · `AtomicFileWriter` · `FileUtil::replaceFile` 이 함께 쓴다). 쓰기 실패는 부르는 쪽이 크기와 함께 남긴다. */
            static void logWriteResult( AtomicWriteResult result, const AbsolutePath& fileName )
            {
                // 읽기 전용이 아닌 거절은 쓰기 게이트(`FileWritePolicy::validateWriteAllowed`)가 이미 남겼다
                if ( result == AtomicWriteResult::Refused && FileUtil::isReadOnlyFile( fileName ) )
                    SW_LOG_ERROR_ID( "File.WriteReadOnly", "Refused to replace the read-only file %# - make it writable (check it out) first", fileName.str() );
                else if ( result == AtomicWriteResult::ReplaceFailed )
                    SW_LOG_ERROR_ID( "File.WriteFailed", "Failed to replace %# with the newly written file — the original file was left untouched", fileName.str() );
            }

            /**
             * @brief 쓰기 대상을 열고(`FileWriteTarget::open` — 쓰기 정책) 없는 부모 폴더를 그 핸들 기준으로 만듭니다. 원자적 쓰기 · 덧붙이기의 앞 절반이다.
             * @details 부모 폴더는 쓰기가 만든다 — 부르는 쪽마다 먼저 만들게 하면 빠뜨린 자리가 첫 실행에서만 진다. 판정 뒤라 거절된 쓰기가 빈 폴더를 남기지 않는다.
             *          길을 막는 항목(파일 · 끊어진 링크)이 있으면 그 폴더를 오류로 남긴다. 정책 거절은 `FileWritePolicy::validateWriteAllowed` 가 남긴다.
             */
            [[nodiscard]] static expected<FileWriteTarget> openWriteTarget( const AbsolutePath& filePath, const utf8* pOperation )
            {
                expected<FileWriteTarget> target = openTarget( filePath, pOperation );
                if ( target.has_value() == false )
                {
                    if ( target.error().kind() != ErrorKind::AccessDenied )
                        SW_LOG_ERROR_ID( "File.CreateDirectoryFailed", "Could not open or create the folder of '%#' - a file or a link that cannot be opened is in the way", filePath.str() );
                    return target;
                }
                const expected<bool> created = target->createMissingParents();
                if ( created.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "File.CreateDirectoryFailed", "Could not create directory '%#' for '%#': %#", created.error().detail(), filePath.str(),
                                     PlatformFileSystem::describeLastError().c_str() );
                    return failIO( pOperation, filePath.str() );
                }
                if ( *created )
                    bumpCreationEpoch(); // 폴더를 만들었다(없는 폴더를 기억한 캐시가 버린다)
                return target;
            }

            /**
             * @brief 원자적 쓰기의 앞 절반입니다. 대상을 열어 정책 · 읽기 전용을 보고 부모 폴더를 만듭니다(로그는 `beginAtomicWrite` 가 남긴다). 임시는 그 뒤 `FileSession::beginTemp` 가 짓는다.
             * @return 쓸 수 없는 대상이면 빈 값입니다(정책 거절은 `FileWritePolicy::validateWriteAllowed` 가 남긴다).
             */
            [[nodiscard]] static optional<FileWriteTarget> prepareAtomicWrite( const AbsolutePath& filePath )
            {
                expected<FileWriteTarget> target = openWriteTarget( filePath, "writeFile" );
                if ( target.has_value() == false )
                    return nullopt;
                // 읽기 전용 대상은 어느 플랫폼에서도 바꿔 끼우지 않는다 — POSIX `rename` 은 대상 권한을 보지 않아 버전 관리 잠금(git LFS lockable)이 조용히 뚫리고,
                // Windows 는 바꿔 끼우기가 져 아래 재시도(20 ms × 10)를 헛되이 잔다. 언리얼 `IFileManager::Move` 도 읽기 전용 대상은 덮지 않는다(EvenIfReadOnly 를 따로 받는다).
                if ( FileUtil::isReadOnlyFile( target->getRealPath() ) )
                    return nullopt;
                return std::move( *target );
            }

            /** @brief `prepareAtomicWrite` 에 거절 로그를 더한 것입니다(`AtomicFileWriter` · `FileUtil::replaceFile` 이 쓴다). */
            [[nodiscard]] static optional<FileWriteTarget> beginAtomicWrite( const AbsolutePath& fileName )
            {
                optional<FileWriteTarget> target = prepareAtomicWrite( fileName );
                if ( target.has_value() == false )
                    logWriteResult( AtomicWriteResult::Refused, fileName );
                return target;
            }

            /**
             * @brief 원자적 쓰기의 뒤 절반입니다 — 다 쓰고 닫은 임시 파일을 @p target 이 쥔 폴더 안에서 대상과 바꿔 끼웁니다. 못 바꾸면 임시 파일을 지우고 `ReplaceFailed` 입니다(로그 없음).
             * @details 임시와 대상 모두 판정 때 연 폴더 핸들 기준이라 그 사이 경로의 링크를 바꿔도 판정한 폴더 밖에 쓰이지 않는다.
             */
            [[nodiscard]] static AtomicWriteResult replaceAtomicallyQuiet( const FileWriteTarget& target, const AbsolutePath& tempPath, FileSyncMode durability )
            {
                const string_view tempName = PathText::getFileNamePart( tempPath.str() );
                // 다른 프로세스(파일 감시 · 백신 · 에디터)가 대상을 잠깐 쥐고 있으면 Windows 의 바꿔치기가 실패한다. 그 실패만 잠깐 기다렸다 다시 한다 —
                // 폴더 대상 · 권한 · 다른 파일 시스템 같은 실패는 다시 해도 같아 200 ms 를 헛되이 자지 않는다.
                constexpr uint32 kReplaceAttemptCount = 10;
                for ( uint32 attemptIndex = 0; attemptIndex < kReplaceAttemptCount; ++attemptIndex )
                {
                    if ( PlatformFileSystem::renameChild( target.getFolder(), tempName, target.getFolder(), target.getName(), true ) )
                    {
                        FileSession::get().endTemp( tempPath );
                        if ( durability == FileSyncMode::Durable && PlatformFileSystem::flushHeldFolder( target.getFolder() ) == false )
                            SW_LOG_WARNING_ID( "File.DirectoryFlushFailed", "Replaced %# but could not flush its folder entry to storage", target.getPath().c_str() );
                        bumpCreationEpoch();
                        PlatformFileUtil::recordFileWritten( target.getPath() );
                        return AtomicWriteResult::Written;
                    }
                    if ( PlatformFileSystem::isLastErrorTransientLock() == false ) // 실패 바로 뒤에 묻는다(다른 호출이 마지막 오류를 덮기 전에)
                        break;
                    ThreadUtil::sleep( Duration::fromMilliseconds( 20 ) );
                }
                discardTempFile( target, tempPath );
                return AtomicWriteResult::ReplaceFailed;
            }

            /** @brief 바이트 `writeFile` 의 바꿔 끼우기 본체입니다. 크기를 확인하고 원자적으로 씁니다. */
            [[nodiscard]] static AtomicWriteResult writeBytes( const AbsolutePath& fileName, const uint8* pData, const uint64 size, const FileWriteParams params )
            {
                if ( size == 0 || pData == nullptr )
                    return AtomicWriteResult::WriteFailed;
                // 32 비트 대상(wasm32)은 size_t 가 uint64 보다 좁다 — 메모리에 있는 버퍼라 넘을 수 없지만, 넘는 값이 오면 잘라 쓰지 않고 거절한다.
                if constexpr ( sizeof( size_t ) < sizeof( uint64 ) )
                {
                    if ( size > static_cast<uint64>( std::numeric_limits<size_t>::max() ) )
                    {
                        SW_LOG_ERROR_ID( "File.WriteTooLarge", "Writing %# refused: %# bytes do not fit this target's address space", fileName.str(), size );
                        return AtomicWriteResult::WriteFailed;
                    }
                }
                return FileUtilInternal::writeAtomically( fileName, pData, static_cast<size_t>( size ), params.getSync(), params.getAccess(), params.getFailureLog() );
            }

            /**
             * @brief `writeFile` 의 덧붙이기 본체입니다. 쓰기 · 닫기 결과를 확인합니다.
             * @details `Durable` 은 돌아오기 전에 내용을, 새로 만든 파일이면 폴더 항목도 내린다. 되돌리기 기록(쓰기 앞 기록)처럼 다음 디스크 변경보다 먼저 남아야 하는 줄의 자리다.
             *          순서는 POSIX `fsync(2)`(파일 뒤 폴더 — 파일의 fsync 는 폴더 항목을 내리지 않는다), Windows `_commit`(`FlushFileBuffers`)이다. 끊긴 마지막 줄은 읽는 쪽이 버린다.
             */
            [[nodiscard]] static expected<void> appendBytes( const AbsolutePath& fileName, const void* pData, const size_t size, const FileSyncMode durability )
            {
                requireDiskIOAllowed( fileName.str() );
                const expected<FileWriteTarget> target = openWriteTarget( fileName, "writeFile" );
                if ( target.has_value() == false )
                    return unexpected( target.error() );
                PlatformFileSystem::FileStatus status{};
                const bool                     bDurable = durability == FileSyncMode::Durable;
                const bool                     bCreated = bDurable && PlatformFileSystem::queryChildStatus( target->getFolder(), target->getName(), status ) == false;
                FILE*                          pFile    = PlatformFileSystem::openChildForAppend( target->getFolder(), target->getName() );
                if ( pFile == nullptr )
                    return failIO( "writeFile", fileName.str() );
                const size_t written  = size == 0 ? 0 : std::fwrite( pData, 1, size, pFile );
                const bool   bFlushed = bDurable == false || ( std::fflush( pFile ) == 0 && PlatformFileUtil::flushToStorage( pFile ) ); // 버퍼를 비운 뒤 저장 장치까지 내린다
                const bool   bClosed  = std::fclose( pFile ) == 0;
                PlatformFileUtil::recordFileWritten( fileName ); // 끊긴 덧붙이기도 내용을 바꿨다
                const bool bStored = bFlushed && bClosed;
                if ( written != size || bStored == false )
                    return failIO( "writeFile", fileName.str() );
                bumpCreationEpoch();
                // 새 파일이면 그 이름이 든 폴더 항목도 내린다. 파일의 fsync 는 폴더 항목을 내리지 않는다(POSIX fsync(2)).
                return toIOResult( bCreated == false || PlatformFileSystem::flushHeldFolder( target->getFolder() ), "writeFile", fileName.str() );
            }

            /**
             * @brief 파일의 @p range 를 @p outBuffer 에 읽습니다. 구간이 파일 끝을 넘거나 짧게 읽히면 로그를 남기고 실패입니다.
             * @details `readFile` · `readTextFile` 의 본체입니다. OS 핸들로 열기 · 크기 · 위치 지정 읽기 · 닫기다(`PlatformFileUtil` 의 네이티브 핸들 - 비동기 IO 와 같은 입구).
             *          stdio(`fopen` → 끝으로 이동 → 위치 질의 → 되감기 → `fread`)보다 시스템 호출이 적고, Windows 는 UTF-16 으로 연다(좁은 문자 `fopen` 은 ANSI 코드 페이지로 읽는다).
             *          공유는 읽기 · 쓰기 · 지우기를 막지 않는다 - 읽는 동안에도 저장(`writeAtomically`)이 이 파일을 새 파일로 바꿔 끼울 수 있다.
             */
            template <typename BufferType>
            [[nodiscard]] static ReadResult readRange( const DiskPath& fileName, ByteRange range, BufferType& outBuffer, bool bMissingIsError, uint64 maxBytes )
            {
                requireDiskIOAllowed( fileName.str() );
                const NativeFileHandle handle = PlatformFileUtil::openNativeFileForRead( fileName );
                if ( handle == kInvalidNativeFileHandle )
                {
                    // 열지 못한 뒤 없으면 "없음" 이다(그 사이 지워진 것도 없음이다). 있는데 못 열었으면(권한 · 잠금) 늘 오류다.
                    if ( bMissingIsError == false && FileUtil::exists( fileName ) == false )
                        return ReadResult::Missing;
                    SW_LOG_ERROR_ID( "File.NotFound", "File not found: %#", fileName.str() );
                    return ReadResult::Invalid;
                }

                const int64 fileSize = PlatformFileUtil::getNativeFileSize( handle );
                if ( fileSize < 0 )
                {
                    PlatformFileUtil::closeNativeFile( handle );
                    SW_LOG_ERROR_ID( "FileUtil.FailedQuerySize", "Failed to query size of: %#", fileName.str() );
                    return ReadResult::Invalid;
                }
                const uint64 uFileSize = static_cast<uint64>( fileSize );
                uint64       dataSize  = 0;
                if ( range.resolveSize( uFileSize, dataSize ) == false )
                {
                    PlatformFileUtil::closeNativeFile( handle );
                    SW_LOG_ERROR_ID( "File.ReadPastEnd", "Read range [%#, +%#) exceeds size %# of: %#", range._offset, range._size, uFileSize, fileName.str() );
                    return ReadResult::Invalid;
                }
                // 상한은 연 핸들로 잰 크기에 건다. 미리 따로 재면 그 사이 파일이 자라도 통째로 할당한다.
                if ( dataSize > maxBytes )
                {
                    PlatformFileUtil::closeNativeFile( handle );
                    SW_LOG_ERROR_ID( "File.ReadOverLimit", "Read of %# bytes exceeds the limit %# for: %#", dataSize, maxBytes, fileName.str() );
                    return ReadResult::Invalid;
                }

                // 곧 읽기가 전부 덮으므로 바이트 버퍼는 0 으로 채우지 않는다(큰 파일을 읽기 전에 메모리를 한 번 더 훑지 않게). 글은 덮어쓸 크기 바꾸기가 없다.
                if constexpr ( std::is_same_v<BufferType, string> )
                    outBuffer.resize( static_cast<size_t>( dataSize ) );
                else
                    VectorUtil::resizeForOverwrite( outBuffer, static_cast<size_t>( dataSize ) );
                size_t     readBytes = 0;
                const bool bRead     = PlatformFileUtil::readNativeFileAt( handle, range._offset, outBuffer.data(), static_cast<size_t>( dataSize ), readBytes );
                PlatformFileUtil::closeNativeFile( handle );
                // 측정한 크기만큼 읽지 못했으면 실패다: 읽기 오류이거나, 읽는 도중 누가 파일을 줄였다(에디터 저장 · 핫 리로드). 버퍼를 줄이고
                // true 를 돌려주면 잘린 JSON · XML · 설정이 "정상으로 읽은 것" 이 되고, 체크섬이 없는 호출부는 알 길이 없다.
                if ( bRead == false || readBytes != static_cast<size_t>( dataSize ) )
                {
                    outBuffer.clear();
                    SW_LOG_ERROR_ID( "FileUtil.ShortReadBytes", "Short read (%# of %# bytes) from: %#", readBytes, dataSize, fileName.str() );
                    return ReadResult::Invalid;
                }
                return ReadResult::Read;
            }

            /** @brief `readTextFile` · `readOptionalTextFile` 의 본체입니다 - 읽고, 연 횟수를 세고, UTF-8 BOM 을 뗀다. @p bMissingIsError 만 다르다. */
            [[nodiscard]] static ReadResult readText( const DiskPath& fileName, string& outText, bool bMissingIsError, uint64 maxBytes )
            {
                const ReadResult result = readRange( fileName, ByteRange::whole(), outText, bMissingIsError, maxBytes );
                if ( result != ReadResult::Read )
                    return result;
                PlatformFileUtil::recordFileOpenedForRead( fileName, outText.size() ); // 디스크 흉내 지연은 위치 지정 읽기가 이미 냈다

                // BOM 판정의 기준은 skipUTF8Bom 이다. 여기서 바이트를 따로 세면 한쪽만 고쳤을 때 읽기 경로와 질의 경로가 서로 다른 답을 준다.
                const string_view withoutBom = StringUtil::skipUTF8Bom( outText );
                if ( withoutBom.size() != outText.size() )
                    outText.erase( 0, outText.size() - withoutBom.size() );
                return ReadResult::Read;
            }
            /** @brief 재귀 순회가 폴더마다 쓰는 상태입니다. */
            struct WalkContext
            {
                string             _folder; ///< `/` 구분, 끝에 구분자 없음
                ScanDepth          _depth{ ScanDepth::TopOnly };
                FolderEntryVisitFn _visit{ nullptr };
                void*              _pContext{ nullptr };
                bool               _bStopped{ SW_FALSE }; ///< 콜백이 멈췄다
            };

            /** @brief 폴더 안 이름들을 모으는 상태입니다. */
            struct CollectContext
            {
                vector<string> _listName;
                vector<uint8>  _listFolder; ///< `_listName` 과 같은 순서, 링크가 아닌 폴더면 1
            };

            static bool collectChild( void* pContext, string_view name, const PlatformFileSystem::FileStatus& status )
            {
                CollectContext& context = *static_cast<CollectContext*>( pContext );
                context._listName.push_back( string{ name } );
                context._listFolder.push_back( status._kind == PlatformFileSystem::FileKind::Folder && status._bLink == false ? 1 : 0 );
                return true;
            }

            /**
             * @brief 연 폴더 @p folder 안을 비웁니다(폴더 자신은 남긴다). 하위 폴더는 링크를 따라가지 않고 열어 그 핸들 기준으로 지우고, 링크는 링크만 지운다. 지운 항목 수입니다.
             * @details 지우는 도중 하위 폴더를 링크로 바꿔도 열기가 지므로(`O_NOFOLLOW` · 재분석 지점 거절) 그 링크가 가리키는 쪽은 비우지 않는다.
             */
            static size_t removeTree( const HeldFolder& folder )
            {
                CollectContext collected;
                (void)PlatformFileSystem::forEachHeldChild( folder, collectChild, &collected ); // 못 열면 폴더 지우기가 실패로 알린다 - 이유는 호출한 쪽이 로그
                size_t removedCount = 0;
                for ( size_t index = 0; index < collected._listName.size(); ++index )
                {
                    const string& name = collected._listName[index];
                    HeldFolder    child;
                    if ( collected._listFolder[index] != 0 && PlatformFileSystem::openHeldChildFolder( folder, name, child ) )
                    {
                        removedCount += removeTree( child );
                        PlatformFileSystem::closeHeldFolder( child );
                    }
                    if ( PlatformFileSystem::removeChild( folder, name ) )
                        ++removedCount;
                }
                return removedCount;
            }

            /** @brief 폴더 바로 아래 항목 하나입니다(`walkSorted` 가 이름 순으로 줄 세운다). */
            struct WalkChild
            {
                string                         _name;
                PlatformFileSystem::FileStatus _status{};
            };

            static bool collectWalkChild( void* pContext, string_view name, const PlatformFileSystem::FileStatus& status )
            {
                static_cast<vector<WalkChild>*>( pContext )->push_back( WalkChild{ string{ name }, status } );
                return true;
            }

            /**
             * @brief 폴더 하나의 항목을 이름의 바이트 순으로 걷습니다. OS 가 주는 순서(NTFS 이름 순, ext4 해시 순)에 기대면 같은 트리가 플랫폼마다 다른 목록이 되어
             *        첫 일치를 고르는 쪽(Quick Open)이 갈렸다 — 훑는 모든 길이 이 한 곳을 지나 순서를 정한다(언리얼 `IterateDirectory` 는 순서를 정하지 않아 부른 쪽이 정렬한다).
             * @return 폴더를 열 수 있었으면 true(콜백이 멈춘 것도 포함)입니다.
             */
            static bool walkSorted( WalkContext& walk )
            {
                vector<WalkChild> listChild;
                // 도중에 멈춘 폴더도 모은 데까지 걷는다(부분 목록과 false — 전과 같은 계약이다)
                const bool bOpened = PlatformFileSystem::forEachChild( walk._folder, collectWalkChild, &listChild );
                VectorUtil::sort( listChild, []( const WalkChild& lhs, const WalkChild& rhs )
                { return lhs._name < rhs._name; } );
                for ( const WalkChild& child : listChild )
                {
                    if ( walkChild( &walk, child._name, child._status ) == false )
                        break;
                }
                return bOpened;
            }

            static bool walkChild( void* pContext, string_view name, const PlatformFileSystem::FileStatus& status )
            {
                WalkContext& walk    = *static_cast<WalkContext*>( pContext );
                const bool   bFolder = status._kind == PlatformFileSystem::FileKind::Folder;
                string       path    = walk._folder;
                path.push_back( '/' );
                path.append( name.data(), name.size() );

                FolderEntry entry{};
                entry._path      = string_view{ path };
                entry._bFolder   = bFolder;
                entry._bReadOnly = status._kind == PlatformFileSystem::FileKind::File && status._bReadOnly;
                if ( status._kind == PlatformFileSystem::FileKind::File )
                    entry._fileStat = FileStat{ status._size, static_cast<uint64>( status._writeTicks ) };
                if ( walk._visit( walk._pContext, entry ) == false )
                {
                    walk._bStopped = SW_TRUE;
                    return false;
                }
                const bool bRealFolder = bFolder && status._bLink == false;
                if ( walk._depth == ScanDepth::Recursive && bRealFolder )
                {
                    WalkContext child;
                    child._folder   = path;
                    child._depth    = ScanDepth::Recursive;
                    child._visit    = walk._visit;
                    child._pContext = walk._pContext;
                    // 들어갈 수 없는 하위 폴더는 멈추지 않고 건너뛴다(권한 없음).
                    (void)walkSorted( child );
                    if ( child._bStopped )
                    {
                        walk._bStopped = SW_TRUE;
                        return false;
                    }
                }
                return true;
            }
        };
    } // namespace

    expected<void> FileUtil::ensureParentFolderExists( const AbsolutePath& filePath )
    {
        // 구분자 정규화까지 `ensureFolderExists` 와 같게 한다.
        return ensureFolderExists( filePath.getParent() );
    }

    AbsolutePath FileUtil::getExecutablePath()
    {
        // 실행 파일 경로를 못 얻으면 어느 루트도 정할 수 없다. 빈 글을 받은 쪽마다 따로 실패하지 않도록 빈 글로 물러나지 않고 멈춘다.
        string executablePath;
        if ( PlatformFileSystem::getExecutablePath( executablePath ) == false || executablePath.empty() )
            reportFatalError( "The executable path could not be queried from the OS" );
        return toDiskPath( executablePath );
    }

    bool FileUtil::getFileStat( const DiskPath& fileName, FileStat& outStat, const FileStatTarget target )
    {
        // 있는지 따로 묻지 않고 한 번 묻는다. 묻고 나서 읽는 사이에 지워지면(파일 감시 · 핫 리로드) 어긋난다.
        PlatformFileSystem::FileStatus status;
        if ( PlatformFileSystem::queryStatus( fileName.str(), status ) == false )
            return false;
        if ( target == FileStatTarget::FileOnly && status._kind != PlatformFileSystem::FileKind::File )
            return false;
        outStat._sizeBytes = status._size;
        outStat._writeTime = static_cast<uint64>( status._writeTicks );
        return true;
    }

    uint64 FileUtil::getCreationEpoch()
    {
        return FileUtilInternal::s_writeCounters._creationEpoch.load( std::memory_order_acquire );
    }

    uint64 FileUtil::getRemovalEpoch()
    {
        return FileUtilInternal::s_writeCounters._removalEpoch.load( std::memory_order_acquire );
    }

    void FileUtil::recordExternalChanges()
    {
        FileUtilInternal::bumpCreationEpoch();
        FileUtilInternal::bumpRemovalEpoch();
    }

    expected<void> FileUtil::writeFile( const AbsolutePath& fileName, const uint8* pData, const uint64 size, const FileWriteParams params )
    {
        if ( params.getPlacement() == FileWritePlacement::Append )
        {
            const bool bMissingData = pData == nullptr && size != 0;
            if ( size > static_cast<uint64>( std::numeric_limits<size_t>::max() ) || bMissingData )
                return FileUtilInternal::failIO( "writeFile", fileName.str() );
            return FileUtilInternal::appendBytes( fileName, pData, static_cast<size_t>( size ), params.getSync() );
        }
        return FileUtilInternal::toWriteResult( FileUtilInternal::writeBytes( fileName, pData, size, params ), "writeFile", fileName.str() );
    }

    expected<void> FileUtil::writeFile( const AbsolutePath& fileName, const string_view text, const FileWriteParams params )
    {
        if ( params.getPlacement() == FileWritePlacement::Append )
            return FileUtilInternal::appendBytes( fileName, text.data(), text.size(), params.getSync() );
        return FileUtilInternal::toWriteResult( FileUtilInternal::writeAtomically( fileName, text.data(), text.size(), params.getSync(), params.getAccess(), params.getFailureLog() ),
                                                "writeFile", fileName.str() );
    }

    expected<void> FileUtil::readFile( const DiskPath& fileName, vector<uint8>& outBytes, const ByteRange range, const uint64 maxBytes )
    {
        if ( FileUtilInternal::readRange( fileName, range, outBytes, true, maxBytes ) != ReadResult::Read )
            return FileUtilInternal::failIO( "readFile", fileName.str() );
        PlatformFileUtil::recordFileOpenedForRead( fileName, outBytes.size() ); // 디스크 흉내 지연은 위치 지정 읽기가 이미 냈다
        return {};
    }

    expected<void> FileUtil::readTextFile( const DiskPath& fileName, string& outText )
    {
        return FileUtilInternal::toIOResult( FileUtilInternal::readText( fileName, outText, true, kNoReadLimit ) == ReadResult::Read, "readTextFile", fileName.str() );
    }

    ReadResult FileUtil::readOptionalTextFile( const DiskPath& fileName, string& outText, const uint64 maxBytes )
    {
        return FileUtilInternal::readText( fileName, outText, false, maxBytes );
    }

    bool FileUtil::writeCrashFile( const utf8* pPath, const void* pData, size_t size )
    {
        const NativeFileHandle handle = PlatformFileUtil::createNativeFileForWrite( pPath );
        if ( handle == kInvalidNativeFileHandle )
            return false;
        const bool bWritten = PlatformFileUtil::writeNativeFile( handle, pData, size );
        PlatformFileUtil::closeNativeFile( handle );
        return bWritten;
    }

    expected<void> FileUtil::flushToStorage( const AbsolutePath& path )
    {
        if ( isFolder( path ) )
            return FileUtilInternal::toIOResult( PlatformFileUtil::flushFolderToStorage( path ), "flushToStorage", path.str() );
        if ( isRegularFile( path ) == false )
            return {};
        FileUtilInternal::requireDiskIOAllowed( path.str() );
        FILE* pFile = PlatformFileUtil::openFile( path, "ab" ); // 내리기에는 쓰기 권한 핸들이 든다(FlushFileBuffers). 덧붙이지 않으니 내용은 그대로다
        if ( pFile == nullptr )
            return FileUtilInternal::failIO( "flushToStorage", path.str() );
        const bool bFlushed = PlatformFileUtil::flushToStorage( pFile );
        const bool bClosed  = std::fclose( pFile ) == 0;
        return FileUtilInternal::toIOResult( bFlushed && bClosed, "flushToStorage", path.str() );
    }

    expected<void> FileUtil::moveToRecycleBin( const vector<AbsolutePath>& listPath )
    {
        // 휴지통은 셸 API 가 경로로 옮긴다(핸들 기준 꼴이 없다). 판정은 같은 입구(`FileWriteTarget::open`)를 지나되, 판정 뒤 링크를 바꾸는 경합은 이 입구에만 남는다.
        for ( const AbsolutePath& path : listPath )
        {
            if ( FileUtilInternal::hasEntry( path ) == false )
                continue;
            const expected<FileWriteTarget> target = FileUtilInternal::openTarget( path, "moveToRecycleBin" );
            if ( target.has_value() == false )
                return unexpected( target.error() );
        }
        const bool bMoved = PlatformFileUtil::moveToRecycleBin( listPath );
        FileUtilInternal::bumpRemovalEpoch(); // 일부만 옮겼어도 옮긴 항목의 옛 경로는 낡았다
        for ( const AbsolutePath& path : listPath )
        {
            PlatformFileUtil::recordFileWritten( path );
        }
        return FileUtilInternal::toIOResult( bMoved, "moveToRecycleBin", string_view{} );
    }

    AbsolutePath FileUtil::findPathIgnoringCase( const AbsolutePath& root, string_view lowerRelative )
    {
        return FileUtilInternal::walkPathIgnoringCase( root, lowerRelative, "/", FileUtilInternal::MissingPartPolicy::Fail );
    }

    AbsolutePath FileUtil::makePathIgnoringCase( const AbsolutePath& root, string_view relative )
    {
        return FileUtilInternal::walkPathIgnoringCase( root, relative, PathRules::kSeparators, FileUtilInternal::MissingPartPolicy::Append );
    }

    template <typename PathType>
    bool FileUtil::collectFilesInto( const DiskPath& folder, const string_view* pFilterExtension, const size_t filterCount, vector<PathType>& outListFilePath, const ScanDepth depth,
                                     const StopToken& stopToken )
    {
        if ( isFolder( folder ) == false )
            return false;

        const auto isWanted = [pFilterExtension, filterCount]( string_view path )
        {
            for ( size_t index = 0; index < filterCount; ++index )
            {
                if ( PathText::hasExtension( path, pFilterExtension[index] ) )
                    return true;
            }
            return filterCount == 0;
        };
        const bool bWalked  = forEachFolderEntry( folder, depth, [&outListFilePath, &isWanted, stopToken]( const FolderEntry& entry )
         {
            if ( stopToken.isStopRequested() )
                return false;
            if ( entry._bFolder || isWanted( entry._path ) == false )
                return true;
            outListFilePath.push_back( PathType{ string( entry._path ) } ); // 절대 폴더 아래의 `/` 구분 항목이라 다시 검사하지 않는다
            return true;
        } );
        const bool bStopped = stopToken.isStopRequested();
        if ( bWalked == false && bStopped == false )
            SW_LOG_WARNING_ID( "FileUtil.CollectingFilesUnderStopped", "Collecting files under '%#' stopped partway - the list is incomplete", folder.str() );
        return bWalked;
    }

    template <typename PathType>
    bool FileUtil::collectFoldersInto( const DiskPath& folder, vector<PathType>& outListFolder, const ScanDepth depth )
    {
        if ( isFolder( folder ) == false )
            return false;

        const bool bWalked = forEachFolderEntry( folder, depth, [&outListFolder]( const FolderEntry& entry )
        {
            if ( entry._bFolder )
                outListFolder.push_back( PathType{ string( entry._path ) } );
            return true;
        } );
        if ( bWalked == false )
            SW_LOG_WARNING_ID( "FileUtil.CollectingFoldersUnderStopped", "Collecting folders under '%#' stopped partway - the list is incomplete", folder.str() );
        return bWalked;
    }

    bool FileUtil::collectFiles( const AbsolutePath& folder, string_view filterExtension, vector<AbsolutePath>& outListFilePath, const ScanDepth depth, const StopToken& stopToken )
    {
        return collectFilesInto( folder, &filterExtension, filterExtension.empty() ? 0u : 1u, outListFilePath, depth, stopToken );
    }

    bool FileUtil::collectFiles( const DiskPath& folder, string_view filterExtension, vector<DiskPath>& outListFilePath, const ScanDepth depth, const StopToken& stopToken )
    {
        return collectFilesInto( folder, &filterExtension, filterExtension.empty() ? 0u : 1u, outListFilePath, depth, stopToken );
    }

    bool FileUtil::collectFiles( const AbsolutePath& folder, const string_view* pFilterExtension, const size_t filterCount, vector<AbsolutePath>& outListFilePath, const ScanDepth depth,
                                 const StopToken& stopToken )
    {
        return collectFilesInto( folder, pFilterExtension, filterCount, outListFilePath, depth, stopToken );
    }

    bool FileUtil::collectFiles( const DiskPath& folder, const string_view* pFilterExtension, const size_t filterCount, vector<DiskPath>& outListFilePath, const ScanDepth depth,
                                 const StopToken& stopToken )
    {
        return collectFilesInto( folder, pFilterExtension, filterCount, outListFilePath, depth, stopToken );
    }

    bool FileUtil::collectFolders( const AbsolutePath& folder, vector<AbsolutePath>& outListFolder, const ScanDepth depth )
    {
        return collectFoldersInto( folder, outListFolder, depth );
    }

    bool FileUtil::collectFolders( const DiskPath& folder, vector<DiskPath>& outListFolder, const ScanDepth depth )
    {
        return collectFoldersInto( folder, outListFolder, depth );
    }

} // namespace sw

namespace sw
{
    bool FileUtil::makeRelativePath( const DiskPath& rootDir, const DiskPath& path, string& outResult )
    {
        if ( rootDir.empty() || path.empty() )
            return false; // 둘 다 엄격한 절대 경로다(형식이 막는다) — 빈 경로만 거절한다

        // 글 연산이다(링크를 풀지 않는다). `.` · `..` 는 절대화가 정리한다.
        string absoluteRoot;
        string absolutePath;
        if ( PlatformFileSystem::makeAbsolute( rootDir.str(), absoluteRoot ) == false || PlatformFileSystem::makeAbsolute( path.str(), absolutePath ) == false )
            return false;
        const vector<string_view> listRoot = StringUtil::split( absoluteRoot, "/", StringUtil::kSplitDropEmpty );
        const vector<string_view> listPath = StringUtil::split( absolutePath, "/", StringUtil::kSplitDropEmpty );

        const size_t shorterCount = std::min( listRoot.size(), listPath.size() );
        size_t       commonCount  = 0;
        while ( commonCount < shorterCount && PathText::isSameDiskPath( listRoot[commonCount], listPath[commonCount] ) )
        {
            ++commonCount;
        }
        if ( PathRules::kPathsAreCaseInsensitive && commonCount == 0 )
            return false; // 드라이브 · 서버가 다르면 상대 경로가 없다

        outResult.clear();
        for ( size_t index = commonCount; index < listRoot.size(); ++index )
        {
            if ( outResult.empty() == false )
                outResult.push_back( '/' );
            outResult.append( ".." );
        }
        for ( size_t index = commonCount; index < listPath.size(); ++index )
        {
            if ( outResult.empty() == false )
                outResult.push_back( '/' );
            outResult.append( listPath[index].data(), listPath[index].size() );
        }
        if ( outResult.empty() )
            outResult = ".";
        return true;
    }

    AbsolutePath FileUtil::toDiskPath( string_view text )
    {
        // 빈 글은 그대로 빈 경로 - `canAcceptPathInput` 이 상대 경로에 `File.RelativePath` 를 남긴다(OS 경계와 같은 오류 하나).
        if ( text.empty() == false && PlatformFileUtil::canAcceptPathInput( text ) )
        {
            optional<AbsolutePath> path = AbsolutePath::tryMake( text );
            if ( path.has_value() )
                return std::move( *path );
        }
        return AbsolutePath{ string{} };
    }

    optional<AbsolutePath> FileUtil::makeCanonicalPath( const AbsolutePath& path )
    {
        string canonical;
        return PlatformFileSystem::makeCanonical( path.str(), canonical ) ? AbsolutePath::tryMake( canonical ) : nullopt;
    }

    optional<AbsolutePath> FileUtil::resolveRealPath( const AbsolutePath& path )
    {
        vector<string> listMissing; // 디스크에 없는 마디, 끝에서부터
        AbsolutePath   existing = path;
        while ( existing.empty() == false )
        {
            optional<AbsolutePath> realPath = makeCanonicalPath( existing );
            if ( realPath.has_value() )
            {
                for ( auto iter = listMissing.rbegin(); iter != listMissing.rend(); ++iter )
                {
                    realPath = realPath->join( *iter );
                }
                return realPath->empty() ? nullopt : realPath;
            }
            // 있는데 풀지 못했거나 끊어진 링크다 — 그 자리에 만들면 링크가 가리키는 쪽에 생기니 길이 없다고 본다.
            PlatformFileSystem::FileStatus status{};
            if ( PlatformFileSystem::queryStatus( existing.str(), status ) || status._bLink )
                return nullopt;
            listMissing.emplace_back( PathText::getFileNamePart( existing.str() ) );
            existing = existing.getParent();
        }
        return nullopt;
    }

    bool FileUtil::isPathUnderFolder( const AbsolutePath& folder, const AbsolutePath& path )
    {
        const bool bEitherEmpty = folder.empty() || path.empty();
        if ( bEitherEmpty || PathText::isPathUnderRoot( folder.str(), path.str(), RootInclusion::ExcludeRoot ) == false )
            return false;
        // 글 판정과 링크를 푼 판정이 모두 참이어야 한다. 풀 수 없으면 거절한다(허용 판정이라 닫힌 쪽으로 진다).
        const optional<AbsolutePath> realFolder = resolveRealPath( folder );
        const optional<AbsolutePath> realPath   = resolveRealPath( path );
        return realFolder.has_value() && realPath.has_value() && PathText::isPathUnderRoot( realFolder->str(), realPath->str(), RootInclusion::ExcludeRoot );
    }

    expected<void> FileUtil::ensureFolderExists( const AbsolutePath& folderPath )
    {
        if ( folderPath.empty() || isFolder( folderPath ) )
            return {};

        // 새 폴더도 쓰기 입구와 같은 길이다. 쓰기 정책(게이트 · 새 이름 규칙)을 지난 대상의 쥔 폴더 기준으로 없는 마디를 만들어, 판정 뒤 조상을 바꿔치기해도 밖에 만들지 않는다.
        const expected<FileWriteTarget> target = FileUtilInternal::openWriteTarget( folderPath, "ensureFolderExists" );
        if ( target.has_value() == false )
            return unexpected( target.error() );
        if ( PlatformFileSystem::createChildFolder( target->getFolder(), target->getName() ) )
            FileUtilInternal::bumpCreationEpoch(); // 폴더를 만들었다(없는 폴더를 기억한 캐시가 버린다)
        // 성공은 "쥔 폴더 안 그 이름이 폴더인가" 로만 가른다. 병렬 쿠킹 · 임포트가 같은 폴더를 동시에 만들 때 다른 스레드가 먼저 만든 경쟁은 실패가 아니다.
        // 같은 이름의 파일이 막고 있으면 여전히 실패다.
        const string                   reason = PlatformFileSystem::describeLastError(); // 있는지 보는 질의가 마지막 오류를 덮기 전에 읽는다
        PlatformFileSystem::FileStatus status{};
        if ( PlatformFileSystem::queryChildStatus( target->getFolder(), target->getName(), status ) == false || status._kind != PlatformFileSystem::FileKind::Folder )
        {
            SW_LOG_ERROR_ID( "File.CreateDirectoryFailed", "Could not create directory '%#': %#", folderPath.str(), reason.c_str() );
            return FileUtilInternal::failIO( "ensureFolderExists", folderPath.str() );
        }
        return {};
    }

    AbsolutePath FileUtil::reserveUniquePath( const AbsolutePath& basePath, string_view extension, const FileEntryKind kind, uint32 maxAttempt, string_view numberSeparator )
    {
        if ( basePath.empty() )
            return {};
        // 만들기가 실패했는데 그 이름이 없으면 막 지워지는 중인 같은 이름(Windows 의 지우기 대기 항목은 만들기를 액세스 거부로 막는다)이거나 그새 지워진 것이다.
        // 그 이름은 남이 쥐고 있는 것과 같으니 다음 번호로 간다. 부모 폴더 권한처럼 계속되는 실패는 모든 번호가 지므로 끝의 오류가 마지막 OS 답과 함께 알린다.
        string lastError;
        for ( uint32 attempt = 1; attempt <= maxAttempt; ++attempt )
        {
            AbsolutePath path = basePath;
            if ( attempt > 1 )
            {
                StringBuilder<constant::buffer::kMax64> numberText;
                numberText.appendFormat( "%#%#", numberSeparator, attempt );
                path = path.appendSuffix( numberText.c_str() );
            }
            path = path.appendSuffix( extension );
            // 판정 때 연 폴더 안에 만든다 — 판정 뒤 경로의 링크를 바꿔도 판정한 폴더 밖에 생기지 않는다.
            const expected<FileWriteTarget> target = FileUtilInternal::openWriteTarget( path, "reserveUniquePath" );
            if ( target.has_value() == false )
                return {};
            PlatformFileSystem::FileStatus status{};
            if ( kind == FileEntryKind::Folder )
            {
                // 이 호출이 만들었을 때만 true 다 - 이미 있으면(다른 프로세스가 먼저 잡았으면) 다음 번호로.
                if ( PlatformFileSystem::createChildFolder( target->getFolder(), target->getName() ) )
                {
                    FileUtilInternal::bumpCreationEpoch();
                    return path;
                }
                if ( PlatformFileSystem::queryChildStatus( target->getFolder(), target->getName(), status ) == false )
                    lastError = PlatformFileSystem::describeLastError();
                continue;
            }
            // 이미 있으면(링크 포함) 열지 않는다 - 만들기와 있는지 보기가 한 시스템 호출이다.
            FILE* pFile = PlatformFileSystem::createChildFile( target->getFolder(), target->getName(), PlatformFileSystem::kDefaultFileMode );
            if ( pFile != nullptr )
            {
                (void)std::fclose( pFile );
                FileUtilInternal::bumpCreationEpoch();
                PlatformFileUtil::recordFileWritten( path );
                return path;
            }
            if ( PlatformFileSystem::queryChildStatus( target->getFolder(), target->getName(), status ) == false )
                lastError = PlatformFileSystem::describeLastError();
        }
        SW_LOG_ERROR_ID( "File.CreateFailed", "Could not reserve any name from '%#%#' to suffix %#%# - every one is taken or could not be created (last error: %#)", basePath.str(), extension,
                         numberSeparator, maxAttempt, lastError.empty() ? "none" : lastError.c_str() );
        return {};
    }

    bool FileUtil::isReservedNameBefore( string_view left, string_view right )
    {
        const auto isDigit = []( utf8 character )
        { return '0' <= character && character <= '9'; };
        const auto takeDigits = [&isDigit]( string_view text, size_t& inoutIndex )
        {
            const size_t begin = inoutIndex;
            while ( inoutIndex < text.size() && isDigit( text[inoutIndex] ) )
            {
                ++inoutIndex;
            }
            string_view digits = text.substr( begin, inoutIndex - begin );
            while ( digits.size() > 1 && digits.front() == '0' )
            {
                digits.remove_prefix( 1 );
            }
            return digits;
        };
        size_t leftIndex  = 0;
        size_t rightIndex = 0;
        while ( leftIndex < left.size() && rightIndex < right.size() )
        {
            if ( isDigit( left[leftIndex] ) && isDigit( right[rightIndex] ) )
            {
                // 앞 0 을 뗀 숫자 묶음은 길이 → 글자 순이 수의 크기 순이다(넘침 없이 견준다).
                const string_view leftDigits  = takeDigits( left, leftIndex );
                const string_view rightDigits = takeDigits( right, rightIndex );
                if ( leftDigits.size() != rightDigits.size() )
                    return leftDigits.size() < rightDigits.size();
                if ( leftDigits != rightDigits )
                    return leftDigits < rightDigits;
                continue;
            }
            if ( left[leftIndex] != right[rightIndex] )
                return left[leftIndex] < right[rightIndex];
            ++leftIndex;
            ++rightIndex;
        }
        return left.size() - leftIndex < right.size() - rightIndex; // 앞이 같으면 짧은 쪽(꼬리 없는 이름)이 앞이다
    }

    AbsolutePath FileUtil::findLatestReservedFolder( const AbsolutePath& root )
    {
        vector<AbsolutePath> listFolder;
        if ( collectFolders( root, listFolder, ScanDepth::TopOnly ) == false || listFolder.empty() )
            return {};
        return *std::max_element( listFolder.begin(), listFolder.end(), []( const AbsolutePath& left, const AbsolutePath& right )
        { return isReservedNameBefore( PathText::getFileNamePart( left.str() ), PathText::getFileNamePart( right.str() ) ); } );
    }

    bool FileUtil::exists( const DiskPath& path )
    {
        PlatformFileSystem::FileStatus status;
        return PlatformFileSystem::queryStatus( path.str(), status );
    }

    bool FileUtil::isFolder( const DiskPath& path )
    {
        PlatformFileSystem::FileStatus status;
        return PlatformFileSystem::queryStatus( path.str(), status ) && status._kind == PlatformFileSystem::FileKind::Folder;
    }

    bool FileUtil::isRegularFile( const DiskPath& path )
    {
        PlatformFileSystem::FileStatus status;
        return PlatformFileSystem::queryStatus( path.str(), status ) && status._kind == PlatformFileSystem::FileKind::File;
    }

    bool FileUtil::isReadOnlyFile( const DiskPath& fileName )
    {
        PlatformFileSystem::FileStatus status;
        return PlatformFileSystem::queryStatus( fileName.str(), status ) && status._kind == PlatformFileSystem::FileKind::File && status._bReadOnly;
    }

    expected<void> FileUtil::setWritable( const AbsolutePath& path, const bool bWritable )
    {
        if ( PlatformFileSystem::setWritable( path.str(), bWritable ) == false )
        {
            SW_LOG_WARNING_ID( "FileUtil.CouldNotMake", "Could not make '%#' %#: %#", path.str(), bWritable ? "writable" : "read-only", PlatformFileSystem::describeLastError().c_str() );
            return FileUtilInternal::failIO( "setWritable", path.str() );
        }
        return {};
    }

    AbsolutePath FileUtil::getCurrentPath()
    {
        string current;
        if ( PlatformFileSystem::getCurrentFolder( current ) == false )
        {
            SW_LOG_WARNING_ID( "FileUtil.CouldNotReadCurrent", "Could not read the current directory: %#", PlatformFileSystem::describeLastError().c_str() );
            return {};
        }
        return toDiskPath( current );
    }

    expected<void> FileUtil::setCurrentPath( const DiskPath& path )
    {
        if ( PlatformFileSystem::setCurrentFolder( path.str() ) == false )
        {
            SW_LOG_WARNING_ID( "FileUtil.CouldNotChangeCurrent", "Could not change the current directory to '%#': %#", path.str(), PlatformFileSystem::describeLastError().c_str() );
            return FileUtilInternal::failIO( "setCurrentPath", path.str() );
        }
        return {};
    }

    expected<void> FileUtil::setFileWriteTime( const AbsolutePath& path, const int64 ticks )
    {
        if ( PlatformFileSystem::setWriteTicks( path.str(), ticks ) == false )
        {
            SW_LOG_WARNING_ID( "FileUtil.CouldNotSetWrite", "Could not set the write time of '%#': %#", path.str(), PlatformFileSystem::describeLastError().c_str() );
            return FileUtilInternal::failIO( "setFileWriteTime", path.str() );
        }
        PlatformFileUtil::recordFileWritten( path ); // 내용은 그대로지만 도장이 바뀌었다 — 옛 시각으로 되돌리면 다른 내용의 옛 도장과 겹칠 수 있다
        return {};
    }

    int64 FileUtil::getCurrentFileWriteTime()
    {
        return PlatformFileSystem::getNowTicks();
    }

    FileTimeMilliseconds FileUtil::toFileTimeMilliseconds( int64 ticks )
    {
        return FileTimeMilliseconds{ ticks / ( kFileTimeTicksPerSecond / constant::time::kMillisecondsPerSecond ) };
    }

    expected<void> FileUtil::copyFile( const DiskPath& source, const AbsolutePath& destination )
    {
        return FileUtilInternal::copyFile( source, destination, PlatformFileUtil::ReplaceMode::Replace );
    }

    expected<void> FileUtil::copyFileWithoutOverwrite( const DiskPath& source, const AbsolutePath& destination )
    {
        return FileUtilInternal::copyFile( source, destination, PlatformFileUtil::ReplaceMode::FailIfExists );
    }

    expected<void> FileUtil::replaceFile( const AbsolutePath& tempPath, const AbsolutePath& targetPath )
    {
        const optional<FileWriteTarget> target = FileUtilInternal::beginAtomicWrite( targetPath );
        // 임시는 대상과 같은 폴더에 있어야 쥔 폴더 안에서 바꿔 끼운다(`FileSession::beginTemp` 는 이름 뒤에 덧붙인다).
        if ( target.has_value() == false || PathText::getFolderPart( tempPath.str() ) != PathText::getFolderPart( targetPath.str() ) ) // 뷰로 견준다(부모 경로 둘을 짓지 않는다)
        {
            FileSession::get().discardTemp( tempPath );
            return FileUtilInternal::toWriteResult( AtomicWriteResult::Refused, "replaceFile", targetPath.str() ); // 쓰기 정책 · 읽기 전용 대상이 막았다
        }
        const AtomicWriteResult result = FileUtilInternal::replaceAtomicallyQuiet( *target, tempPath, FileSyncMode::Fast );
        FileUtilInternal::logWriteResult( result, targetPath );
        return FileUtilInternal::toWriteResult( result, "replaceFile", targetPath.str() );
    }

    expected<void> FileUtil::removeFile( const AbsolutePath& path )
    {
        if ( path.empty() || FileUtilInternal::hasEntry( path ) == false )
            return {};
        const expected<FileWriteTarget> target = FileUtilInternal::openTarget( path, "removeFile" );
        if ( target.has_value() == false )
            return unexpected( target.error() );
        return removeFile( *target );
    }

    expected<void> FileUtil::removeFile( const FileWriteTarget& target )
    {
        if ( FileUtilInternal::removeTargetFile( target, FileFailureLog::Log ) )
            return {};
        return FileUtilInternal::failIO( "removeFile", target.getPath().str() );
    }

    bool FileUtil::tryRemoveFile( const AbsolutePath& path )
    {
        if ( path.empty() || FileUtilInternal::hasEntry( path ) == false )
            return true;
        const expected<FileWriteTarget> target = FileWriteTarget::open( path );
        return target.has_value() && FileUtilInternal::removeTargetFile( *target, FileFailureLog::Quiet );
    }

    expected<void> FileUtil::renamePath( const AbsolutePath& from, const AbsolutePath& to )
    {
        if ( from.empty() || to.empty() )
            return FileUtilInternal::failIO( "renamePath", from.str() );
        const expected<FileWriteTarget> source = FileUtilInternal::openTarget( from, "renamePath" );
        if ( source.has_value() == false )
            return unexpected( source.error() );
        const expected<FileWriteTarget> target = FileUtilInternal::openTarget( to, "renamePath" );
        if ( target.has_value() == false )
            return unexpected( target.error() );
        // 대상이 있는지는 옮기는 호출이 함께 본다. 따로 본 뒤 옮기면 그 사이 생긴 이름(`reserveUniquePath` 가 잡은 이름)을 덮는다. 대상 폴더는 만들지 않는다.
        const bool bMoved = source->hasParent() && target->hasParent() &&
                            PlatformFileSystem::renameChild( source->getFolder(), source->getName(), target->getFolder(), target->getName(), false );
        if ( bMoved == false )
            return FileUtilInternal::failIO( "renamePath", from.str() );
        FileUtilInternal::bumpRemovalEpoch(); // 옛 경로는 낡았다
        PlatformFileUtil::recordFileWritten( from );
        PlatformFileUtil::recordFileWritten( to ); // 이름 바꾸기는 쓰기 시각을 그대로 옮긴다 — 도장만으로는 대상이 바뀐 것을 모른다
        return {};
    }

    expected<void> FileUtil::removeFolder( const AbsolutePath& path )
    {
        if ( path.empty() || FileUtilInternal::hasEntry( path ) == false )
            return {};
        const expected<FileWriteTarget> target = FileUtilInternal::openTarget( path, "removeFolder" );
        if ( target.has_value() == false )
            return unexpected( target.error() );
        return removeFolder( *target );
    }

    expected<void> FileUtil::removeFolder( const FileWriteTarget& target )
    {
        // 링크(정션 포함)는 링크만 지운다 — 쥔 폴더 안의 이름을 링크 자체로 묻고, 진짜 폴더만 따라가지 않고 열어 그 안을 비운다.
        PlatformFileSystem::FileStatus status{};
        const bool                     bFound       = target.hasParent() && PlatformFileSystem::queryChildStatus( target.getFolder(), target.getName(), status );
        const bool                     bRealFolder  = bFound && status._kind == PlatformFileSystem::FileKind::Folder && status._bLink == false;
        size_t                         removedCount = 0;
        HeldFolder                     folder;
        if ( bRealFolder && PlatformFileSystem::openHeldChildFolder( target.getFolder(), target.getName(), folder ) )
        {
            removedCount = FileUtilInternal::removeTree( folder );
            PlatformFileSystem::closeHeldFolder( folder ); // 폴더 자신을 지우기 전에 닫는다(Windows 는 연 핸들이 지우기를 미룬다)
        }
        const bool bRemovedSelf = bFound && PlatformFileSystem::removeChild( target.getFolder(), target.getName() );
        if ( bRemovedSelf )
            ++removedCount;
        if ( removedCount > 0 )
        {
            FileUtilInternal::bumpRemovalEpoch(); // 일부만 지웠어도 지운 항목의 옛 경로는 낡았다
            PlatformFileUtil::recordFileWritten( target.getPath() );
        }
        // 성공은 OS 의 지우기 답으로 정한다(`removeFile` 과 같다). 지운 뒤 경로를 다시 물으면 그새 다른 스레드가 같은 이름으로 만든 폴더(풀린 번호를 잡은 트랜잭션)를 못 지운 것으로 본다.
        const string reason       = PlatformFileSystem::describeLastError(); // 있는지 보는 질의가 마지막 오류를 덮기 전에 읽는다
        const bool   bStillFolder = bFound && PlatformFileSystem::queryChildStatus( target.getFolder(), target.getName(), status ) && status._kind == PlatformFileSystem::FileKind::Folder;
        if ( bRemovedSelf || bStillFolder == false )
            return {};
        SW_LOG_WARNING_ID( "FileUtil.CouldNotRemoveDirectory", "Could not remove directory '%#': %#", target.getPath().str(), reason.c_str() );
        return FileUtilInternal::failIO( "removeFolder", target.getPath().str() );
    }

    AbsolutePath FileUtil::getTempFolder()
    {
        string temp;
        if ( PlatformFileSystem::getTempFolder( temp ) == false )
            return {};
        return toDiskPath( PathText::trimTrailingSlashes( temp ) ); // OS 가 준 끝 구분자는 여기서 한 규칙으로 뗀다(드라이브 루트는 남긴다)
    }

    bool FileUtil::forEachFolderEntry( const DiskPath& folder, const ScanDepth depth, const FolderEntryVisitFn visit, void* pContext )
    {
        if ( visit == nullptr || folder.empty() )
            return false;

        FileUtilInternal::WalkContext walk;
        walk._folder   = PathText::trimTrailingSlashes( folder.str() );
        walk._depth    = depth;
        walk._visit    = visit;
        walk._pContext = pContext;
        return FileUtilInternal::walkSorted( walk );
    }
} // namespace sw

namespace sw
{
    AtomicFileWriter::AtomicFileWriter()
        : _pFile{ nullptr }
        , _target{}
        , _tempPath{}
        , _size{ 0 }
    {
    }

    AtomicFileWriter::~AtomicFileWriter()
    {
        discard();
    }

    expected<void> AtomicFileWriter::open( const AbsolutePath& filePath )
    {
        if ( _pFile != nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "atomic file writer is already open", _target->getPath().str() } );
        FileUtilInternal::requireDiskIOAllowed( filePath.str() );
        optional<FileWriteTarget> target = FileUtilInternal::beginAtomicWrite( filePath );
        if ( target.has_value() == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "target cannot be written", filePath.str() } );
        expected<AbsolutePath> recordedTemp = FileSession::get().beginTemp( filePath );
        if ( recordedTemp.has_value() == false )
            return unexpected( recordedTemp.error() );
        _pFile = FileUtilInternal::createTempFile( *target, *recordedTemp, FileCreateAccess::Default );
        if ( _pFile == nullptr )
        {
            FileUtilInternal::discardTempFile( *target, *recordedTemp );
            return unexpected( Error{ ErrorKind::ExternalFailure, "temporary file cannot be opened", recordedTemp->str() } );
        }
        _target   = std::move( *target );
        _tempPath = std::move( *recordedTemp );
        _size     = 0;
        return {};
    }

    expected<void> AtomicFileWriter::append( const uint8* pData, size_t size )
    {
        if ( _pFile == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "atomic file writer is not open" } );
        if ( size > 0 && std::fwrite( pData, 1, size, _pFile ) != size )
        {
            const string tempPath = _tempPath.str();
            discard();
            return unexpected( Error{ ErrorKind::ExternalFailure, "write failed (disk full?)", tempPath } );
        }
        _size += size;
        return {};
    }

    bool AtomicFileWriter::markSparse()
    {
        return _pFile != nullptr && PlatformFileUtil::markSparse( _pFile );
    }

    expected<void> AtomicFileWriter::appendZeros( uint64 size )
    {
        if ( _pFile == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "atomic file writer is not open" } );
        if ( size == 0 )
            return {};
        // 파일 오프셋은 int64 다. 그 끝을 넘는 길이는 `_size + size` 가 감겨 앞쪽에 쓰게 된다.
        if ( size > static_cast<uint64>( std::numeric_limits<int64>::max() ) - _size )
            return unexpected( Error{ ErrorKind::InvalidArgument, "zero run would pass the int64 file offset limit", _tempPath.str() } );
        // 표시하지 못하는 볼륨이면 건너뛴 구간을 OS 가 0 으로 채운다 — 내용은 같고 디스크만 쓴다.
        (void)PlatformFileUtil::markSparse( _pFile );
        // 건너뛴 끝의 마지막 바이트를 써야 파일이 그 길이가 된다(끝 너머 seek 만으로는 늘지 않는다).
        const uint8 zero     = 0;
        const bool  bWritten = PlatformFileUtil::seekTo( _pFile, static_cast<int64>( _size + size - 1 ), SEEK_SET ) && std::fwrite( &zero, 1, 1, _pFile ) == 1;
        if ( bWritten == false )
        {
            const string tempPath = _tempPath.str();
            discard();
            return unexpected( Error{ ErrorKind::ExternalFailure, "seek or write failed (disk full?)", tempPath } );
        }
        _size += size;
        return {};
    }

    expected<void> AtomicFileWriter::writeAt( uint64 offset, const uint8* pData, size_t size )
    {
        if ( _pFile == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "atomic file writer is not open" } );
        if ( offset > _size || size > _size - offset )
            return unexpected( Error{ ErrorKind::InvalidArgument, "writeAt goes past the written end", _tempPath.str() } );
        const bool bWritten = PlatformFileUtil::seekTo( _pFile, static_cast<int64>( offset ), SEEK_SET ) && ( size == 0 || std::fwrite( pData, 1, size, _pFile ) == size ) &&
                              PlatformFileUtil::seekTo( _pFile, static_cast<int64>( _size ), SEEK_SET );
        if ( bWritten == false )
        {
            const string tempPath = _tempPath.str();
            discard();
            return unexpected( Error{ ErrorKind::ExternalFailure, "seek or write failed", tempPath } );
        }
        return {};
    }

    expected<void> AtomicFileWriter::commit( const FileFailureLog failureLog )
    {
        if ( _pFile == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "atomic file writer is not open" } );
        // 4 KB 보다 작은 쓰기는 stdio 버퍼에 머물다 fclose 에서야 디스크로 가므로, 가득 찬 디스크는 flush · close 만 알려 준다(`writeAtomically` 와 같다).
        const bool bFlushed            = std::fflush( _pFile ) == 0;
        const bool bClosed             = std::fclose( _pFile ) == 0;
        _pFile                         = nullptr;
        const AbsolutePath    tempPath = std::move( _tempPath );
        const FileWriteTarget target   = std::move( *_target );
        _tempPath                      = {};
        _target.reset();
        if ( bFlushed == false || bClosed == false )
        {
            FileUtilInternal::discardTempFile( target, tempPath );
            return unexpected( Error{ ErrorKind::ExternalFailure, "flush or close failed - the original file was left untouched", target.getPath().str() } );
        }
        const AtomicWriteResult result = FileUtilInternal::replaceAtomicallyQuiet( target, tempPath, FileSyncMode::Fast );
        if ( result == AtomicWriteResult::Written )
            return {};
        if ( failureLog == FileFailureLog::Log )
            FileUtilInternal::logWriteResult( result, target.getPath() );
        return unexpected( Error{ ErrorKind::Conflict, "replacing the target failed - the original file was left untouched", target.getPath().str() } );
    }

    void AtomicFileWriter::discard()
    {
        if ( _pFile == nullptr )
            return;
        (void)std::fclose( _pFile ); // 버리는 파일이다 — 닫기 실패는 지우기가 드러낸다
        _pFile = nullptr;
        FileUtilInternal::discardTempFile( *_target, _tempPath );
        _tempPath = {};
        _target.reset();
        _size = 0;
    }
} // namespace sw
