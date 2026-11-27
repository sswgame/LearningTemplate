#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/DiskIOForbiddenScope.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/PlatformFileSystem.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/string_splitter.h"

namespace sw
{
    namespace
    {
        /** @brief 프로세스에 하나인 파일 쓰기 카운터 묶음입니다(정적 가변 변수 한 칸으로 묶어 둔다 — `FileUtil` 은 정적 함수 묶음이라 소유 객체가 없다).
         *  @details 감싸는 클래스 밖에 둔다 — 안에 두면 기본 멤버 초기화가 감싸는 클래스 정의가 끝나기 전에 필요해 `static inline` 멤버를 만들 수 없다. */
        struct FileWriteCounters
        {
            /** @brief 임시 파일 이름을 겹치지 않게 하는 번호입니다(같은 프로세스의 여러 스레드가 같은 파일을 동시에 저장해도 서로 밟지 않게). */
            atomic<uint32> _tempFileSerial{ 0 };
            /** @brief 파일 · 폴더를 만든 횟수입니다(`FileUtil::getCreationEpoch`). */
            atomic<uint64> _creationEpoch{ 0 };
            /** @brief 파일 · 폴더를 지운 횟수입니다(`FileUtil::getRemovalEpoch`). */
            atomic<uint64> _removalEpoch{ 0 };
        };

        struct FileUtilInternal
        {
            /** @brief 디스크 입구의 실패 결과입니다(이유는 입구가 로그로 이미 남겼다 — 부르는 쪽은 종류와 대상으로 가른다). */
            static unexpected<Error> failIO( const utf8* pOperation, string_view path ) { return unexpected( Error{ ErrorKind::ExternalFailure, pOperation, path } ); }
            /** @brief 원자적 쓰기의 결과를 디스크 입구 결과로 옮깁니다. 거절(쓰기 정책 · 읽기 전용 대상)은 `AccessDenied`, 그 밖의 실패는 `ExternalFailure` 다. */
            static expected<void> toWriteResult( FileWriteResult result, const utf8* pOperation, string_view path )
            {
                if ( result == FileWriteResult::Written )
                    return {};
                if ( result == FileWriteResult::Refused )
                    return unexpected( Error{ ErrorKind::AccessDenied, pOperation, path } );
                return failIO( pOperation, path );
            }
            /** @brief 있는 대상을 바꿔도 되는지 봅니다 — 없는 대상을 지우는 정리는 바꾸는 것이 아니라 값이다. */
            static expected<void> requireChangeAllowed( const AbsolutePath& path ) { return FileUtil::exists( path ) ? FileWritePolicy::requireWriteAllowed( path ) : expected<void>{}; }
            /** @brief 안쪽 단계의 bool 결과를 디스크 입구 결과로 옮깁니다. */
            static expected<void> toIOResult( bool bSucceeded, const utf8* pOperation, string_view path )
            {
                if ( bSucceeded )
                    return {};
                return failIO( pOperation, path );
            }

            static inline FileWriteCounters s_writeCounters{};

            /**
             * @brief 폴더 @p directory 안에서 이름이 @p component 와 대소문자만 다른 항목의 디스크 표기를 찾습니다.
             * @details 이름만 대소문자가 다른 항목이 여럿이어도 같은 답이 나오게, 소문자가 같은 항목 중 정렬 순으로 앞선 것을 고른다.
             * @return 찾으면 true 이고 @p outName 이 디스크 표기입니다. 폴더를 열지 못했거나 항목이 없으면 false 입니다.
             */
            [[nodiscard]] static bool findEntryIgnoringCase( const DiskPath& directory, string_view component, string& outName )
            {
                const PathKey lowerComponent = PathText::normalizePath( component );
                outName.clear();
                (void)FileUtil::forEachDirectoryEntry( directory, false, [&outName, &lowerComponent]( const DirectoryEntry& entry )
                {
                    const size_t      nameStart = entry._path.rfind( '/' );
                    const string_view name      = nameStart == string_view::npos ? entry._path : entry._path.substr( nameStart + 1 );
                    if ( PathText::normalizePath( name ) == lowerComponent && ( outName.empty() || name < string_view( outName ) ) )
                        outName = string( name );
                    return true;
                } ); // 폴더를 열지 못하면 항목이 없는 것과 같다 — 아래가 outName 이 비었는지로 가른다
                return outName.empty() == false;
            }

            /** @brief 파일 · 폴더를 만들었음을 세대에 올립니다. 이 파일의 입구만 부른다(바깥은 `recordExternalChanges`). */
            static void bumpCreationEpoch() { s_writeCounters._creationEpoch.fetch_add( 1, std::memory_order_release ); }
            /** @brief 파일 · 폴더를 지웠음을 세대에 올립니다. 이 파일의 입구만 부른다. */
            static void bumpRemovalEpoch() { s_writeCounters._removalEpoch.fetch_add( 1, std::memory_order_release ); }

            /** @brief 실패한 쓰기의 임시 파일을 지웁니다. 지우지 못하면 경고합니다 — 원본 옆에 `.tmp<pid>_<번호>` 가 남습니다. */
            static void discardTempFile( const AbsolutePath& tempPath )
            {
                if ( FileUtil::removeFile( tempPath ).has_value() == false )
                    SW_LOG_WARNING_ID( "FileUtil.FailedRemoveTemporaryFile", "Failed to remove the temporary file %# - delete it by hand", tempPath.c_str() );
            }

            /**
             * @brief @p fileName 을 원자적으로 씁니다: 같은 폴더의 임시 파일에 다 쓰고, 쓰기 · 닫기 결과를 확인한 뒤 원본 경로로 교체합니다.
             * @details 주의: 원본을 "wb" 로 열면 그 순간 길이 0 이 됩니다. 그 파일에 바로 쓰면서 `fwrite` · `fclose` 결과를 보지 않으면, 디스크가
             *          차거나 백신이 파일을 잡거나 쓰는 도중 죽을 때 씬 · 에셋이 빈 파일로 남는데 저장은 성공으로 보입니다. 4 KB 보다
             *          작은 쓰기는 stdio 버퍼에 머물다 `fclose` 에서야 디스크로 가므로, 가득 찬 디스크는 `fclose` 만 알려 줍니다.
             *          언리얼 `FFileHelper::SaveArrayToFile` 과 같은 방식(임시 파일 → 이름 바꾸기)입니다.
             *          @p durability 가 `Durable` 이면 닫기 전에 내용을, 바꿔 끼운 뒤 폴더 항목을 저장 장치까지 내린다 — 전원이 나가도 옛 것이거나 새 것이다.
             */
            [[nodiscard]] static FileWriteResult writeAtomically( const AbsolutePath& fileName, const void* pData, size_t size, FileSyncMode durability,
                                                                  FileCreateAccess access = FileCreateAccess::Default )
            {
                const FileWriteResult result = writeAtomicallyQuiet( fileName, pData, size, durability, access );
                if ( result == FileWriteResult::WriteFailed )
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

            /** @brief `writeAtomically` 의 본체입니다 — 실패를 로그 없이 결과로 돌려준다(게이트 거절은 `FileWritePolicy::requireWriteAllowed` 가 남긴다). 설명은 `writeAtomically`. */
            [[nodiscard]] static FileWriteResult writeAtomicallyQuiet( const AbsolutePath& fileName, const void* pData, size_t size, FileSyncMode durability,
                                                                       FileCreateAccess access = FileCreateAccess::Default )
            {
                requireDiskIOAllowed( fileName.str() );
                AbsolutePath tempPath;
                if ( prepareAtomicWrite( fileName, tempPath ) == false )
                    return FileWriteResult::Refused;

                FILE* pFile = access == FileCreateAccess::OwnerOnly ? PlatformFileUtil::createOwnerOnlyFile( tempPath ) : PlatformFileUtil::openFile( tempPath, "wb" );
                if ( pFile == nullptr )
                    return FileWriteResult::WriteFailed;

                const size_t written          = ( size > 0 ) ? std::fwrite( pData, 1, size, pFile ) : 0;
                const bool   bFlushed         = std::fflush( pFile ) == 0 && ( durability == FileSyncMode::Fast || PlatformFileUtil::flushToStorage( pFile ) );
                const bool   bClosed          = std::fclose( pFile ) == 0;
                const bool   bWriteIncomplete = written != size || bFlushed == false || bClosed == false;
                if ( bWriteIncomplete )
                {
                    discardTempFile( tempPath );
                    return FileWriteResult::WriteFailed;
                }
                return replaceAtomicallyQuiet( tempPath, fileName, durability );
            }

            /** @brief 거절 · 교체 실패를 오류로 남깁니다(로그 있는 입구 `writeAtomically` · `AtomicFileWriter` · `FileUtil::replaceFile` 이 함께 쓴다). 쓰기 실패는 부르는 쪽이 크기와 함께 남긴다. */
            static void logWriteResult( FileWriteResult result, const AbsolutePath& fileName )
            {
                // 읽기 전용이 아닌 거절은 쓰기 게이트(`FileWritePolicy::requireWriteAllowed`)가 이미 남겼다
                if ( result == FileWriteResult::Refused && FileUtil::isReadOnlyFile( fileName ) )
                    SW_LOG_ERROR_ID( "File.WriteReadOnly", "Refused to replace the read-only file %# - make it writable (check it out) first", fileName.str() );
                else if ( result == FileWriteResult::ReplaceFailed )
                    SW_LOG_ERROR_ID( "File.WriteFailed", "Failed to replace %# with the newly written file — the original file was left untouched", fileName.str() );
            }

            /**
             * @brief 원자적 쓰기의 앞 절반입니다. 쓰기 게이트 · 읽기 전용을 보고 같은 폴더의 임시 경로를 정합니다(로그는 `beginAtomicWrite` 가 남긴다).
             * @return 쓸 수 없는 대상이면 false 입니다(게이트 거절은 `FileWritePolicy::requireWriteAllowed` 가 남긴다).
             */
            [[nodiscard]] static bool prepareAtomicWrite( const AbsolutePath& filePath, AbsolutePath& outTempPath )
            {
                if ( FileWritePolicy::requireWriteAllowed( filePath ).has_value() == false )
                    return false;
                // 읽기 전용 대상은 어느 플랫폼에서도 바꿔 끼우지 않는다 — POSIX `rename` 은 대상 권한을 보지 않아 버전 관리 잠금(git LFS lockable)이 조용히 뚫리고,
                // Windows 는 바꿔 끼우기가 져 아래 재시도(20 ms × 10)를 헛되이 잔다. 언리얼 `IFileManager::Move` 도 읽기 전용 대상은 덮지 않는다(EvenIfReadOnly 를 따로 받는다).
                if ( FileUtil::isReadOnlyFile( filePath ) )
                    return false;
                // 부모 폴더는 쓰기가 만든다 — 부르는 쪽마다 먼저 만들게 하면 빠뜨린 자리가 첫 실행에서만 진다. 게이트 뒤라 거절된 쓰기가 빈 폴더를 남기지 않는다.
                if ( FileUtil::ensureParentDirectoryExists( filePath ).has_value() == false )
                    return false;
                outTempPath = FileUtil::makeWriteTempPath( filePath );
                return true;
            }

            /** @brief `prepareAtomicWrite` 에 거절 로그를 더한 것입니다(`AtomicFileWriter` · `FileUtil::replaceFile` 이 쓴다). */
            [[nodiscard]] static bool beginAtomicWrite( const AbsolutePath& fileName, AbsolutePath& outTempPath )
            {
                if ( prepareAtomicWrite( fileName, outTempPath ) )
                    return true;
                logWriteResult( FileWriteResult::Refused, fileName );
                return false;
            }

            /** @brief 원자적 쓰기의 뒤 절반입니다 — 다 쓰고 닫은 임시 파일을 대상과 바꿔 끼웁니다. 못 바꾸면 임시 파일을 지우고 `ReplaceFailed` 입니다(로그 없음). */
            [[nodiscard]] static FileWriteResult replaceAtomicallyQuiet( const AbsolutePath& tempPath, const AbsolutePath& filePath, FileSyncMode durability )
            {
                // 다른 프로세스(파일 감시 · 백신 · 에디터)가 대상을 잠깐 쥐고 있으면 Windows 의 바꿔치기가 실패한다. 잠깐 기다렸다 다시 한다.
                constexpr uint32 kReplaceAttemptCount = 10;
                for ( uint32 attemptIndex = 0; attemptIndex < kReplaceAttemptCount; ++attemptIndex )
                {
                    if ( PlatformFileUtil::replaceFile( tempPath, filePath ) )
                    {
                        if ( durability == FileSyncMode::Durable && PlatformFileUtil::flushDirectoryToStorage( filePath.getParent() ) == false )
                            SW_LOG_WARNING_ID( "File.DirectoryFlushFailed", "Replaced %# but could not flush its folder entry to storage", filePath.c_str() );
                        bumpCreationEpoch();
                        PlatformFileUtil::recordFileWritten( filePath );
                        return FileWriteResult::Written;
                    }
                    ThreadUtil::sleepForMilliseconds( 20 );
                }
                discardTempFile( tempPath );
                return FileWriteResult::ReplaceFailed;
            }

            /** @brief `writeFile` · `writeFileDurable` 의 본체입니다 — 크기를 확인하고 원자적으로 씁니다. */
            [[nodiscard]] static FileWriteResult writeBytes( const AbsolutePath& fileName, const uint8* pData, const uint64 size, const FileSyncMode durability,
                                                             const FileCreateAccess access = FileCreateAccess::Default )
            {
                if ( size == 0 || pData == nullptr )
                    return FileWriteResult::WriteFailed;
                // 32 비트 대상(wasm32)은 size_t 가 uint64 보다 좁다 — 메모리에 있는 버퍼라 넘을 수 없지만, 넘는 값이 오면 잘라 쓰지 않고 거절한다.
                if constexpr ( sizeof( size_t ) < sizeof( uint64 ) )
                {
                    if ( size > static_cast<uint64>( std::numeric_limits<size_t>::max() ) )
                    {
                        SW_LOG_ERROR_ID( "File.WriteTooLarge", "Writing %# refused: %# bytes do not fit this target's address space", fileName.str(), size );
                        return FileWriteResult::WriteFailed;
                    }
                }
                return FileUtilInternal::writeAtomically( fileName, pData, static_cast<size_t>( size ), durability, access );
            }

            /**
             * @brief 파일의 [offset, offset + maxReadCount) 를 @p outBuffer 에 읽습니다(버퍼 크기는 실제로 읽은 만큼입니다). 실패하면 로그를 남기고 false 입니다.
             * @details `readFile` · `readTextFile` 의 본체입니다. OS 핸들로 열기 · 크기 · 위치 지정 읽기 · 닫기다(`PlatformFileUtil` 의 네이티브 핸들 - 비동기 IO 와 같은 입구).
             *          stdio(`fopen` → 끝으로 이동 → 위치 질의 → 되감기 → `fread`)보다 시스템 호출이 적고, Windows 는 UTF-16 으로 연다(좁은 문자 `fopen` 은 ANSI 코드 페이지로 읽는다).
             *          공유는 읽기 · 쓰기 · 지우기를 막지 않는다 - 읽는 동안에도 저장(`writeAtomically`)이 이 파일을 새 파일로 바꿔 끼울 수 있다.
             */
            template <typename BufferType>
            [[nodiscard]] static OptionalFileRead readRange( const DiskPath& fileName, uint64 offset, uint64 maxReadCount, BufferType& outBuffer, bool bMissingIsError )
            {
                requireDiskIOAllowed( fileName.str() );
                const NativeFileHandle handle = PlatformFileUtil::openNativeFileForRead( fileName );
                if ( handle == kInvalidNativeFileHandle )
                {
                    // 열지 못한 뒤 없으면 "없음" 이다(그 사이 지워진 것도 없음이다). 있는데 못 열었으면(권한 · 잠금) 늘 오류다.
                    if ( bMissingIsError == false && FileUtil::exists( fileName ) == false )
                        return OptionalFileRead::Missing;
                    SW_LOG_ERROR_ID( "File.NotFound", "File not found: %#", fileName.str() );
                    return OptionalFileRead::Failed;
                }

                const int64 fileSize = PlatformFileUtil::getNativeFileSize( handle );
                if ( fileSize < 0 )
                {
                    PlatformFileUtil::closeNativeFile( handle );
                    SW_LOG_ERROR_ID( "FileUtil.FailedQuerySize", "Failed to query size of: %#", fileName.str() );
                    return OptionalFileRead::Failed;
                }
                const uint64 uFileSize = static_cast<uint64>( fileSize );
                if ( offset > uFileSize )
                {
                    PlatformFileUtil::closeNativeFile( handle );
                    SW_LOG_ERROR_ID( "File.ReadPastEnd", "Read offset %# exceeds size %# of: %#", offset, uFileSize, fileName.str() );
                    return OptionalFileRead::Failed;
                }

                const uint64 dataSize = MathUtil::min( uFileSize - offset, maxReadCount );
                outBuffer.resize( static_cast<size_t>( dataSize ) );
                size_t     readBytes = 0;
                const bool bRead     = PlatformFileUtil::readNativeFileAt( handle, offset, outBuffer.data(), static_cast<size_t>( dataSize ), readBytes );
                PlatformFileUtil::closeNativeFile( handle );
                // 측정한 크기만큼 읽지 못했으면 실패다: 읽기 오류이거나, 읽는 도중 누가 파일을 줄였다(에디터 저장 · 핫 리로드). 버퍼를 줄이고
                // true 를 돌려주면 잘린 JSON · XML · 설정이 "정상으로 읽은 것" 이 되고, 체크섬이 없는 호출부는 알 길이 없다.
                if ( bRead == false || readBytes != static_cast<size_t>( dataSize ) )
                {
                    outBuffer.clear();
                    SW_LOG_ERROR_ID( "FileUtil.ShortReadBytes", "Short read (%# of %# bytes) from: %#", readBytes, dataSize, fileName.str() );
                    return OptionalFileRead::Failed;
                }
                return OptionalFileRead::Read;
            }

            /** @brief `readTextFile` · `readOptionalTextFile` 의 본체입니다 - 읽고, 연 횟수를 세고, UTF-8 BOM 을 뗀다. @p bMissingIsError 만 다르다. */
            [[nodiscard]] static OptionalFileRead readText( const DiskPath& fileName, string& outText, bool bMissingIsError )
            {
                const OptionalFileRead result = readRange( fileName, 0, std::numeric_limits<uint64>::max(), outText, bMissingIsError );
                if ( result != OptionalFileRead::Read )
                    return result;
                PlatformFileUtil::recordFileOpenedForRead( fileName, outText.size() ); // 디스크 흉내 지연은 위치 지정 읽기가 이미 냈다

                // BOM 판정의 기준은 skipUTF8Bom 이다. 여기서 바이트를 따로 세면 한쪽만 고쳤을 때 읽기 경로와 질의 경로가 서로 다른 답을 준다.
                const string_view withoutBom = StringUtil::skipUTF8Bom( outText );
                if ( withoutBom.size() != outText.size() )
                    outText.erase( 0, outText.size() - withoutBom.size() );
                return OptionalFileRead::Read;
            }
            /** @brief 재귀 순회가 폴더마다 쓰는 상태입니다. */
            struct WalkContext
            {
                string                _directory; ///< `/` 구분, 끝에 구분자 없음
                bool                  _bRecursive{ SW_FALSE };
                DirectoryEntryVisitFn _visit{ nullptr };
                void*                 _pContext{ nullptr };
                bool                  _bStopped{ SW_FALSE }; ///< 콜백이 멈췄다
            };

            /** @brief 폴더 안 이름들을 모으는 상태입니다. */
            struct CollectContext
            {
                vector<string> _listName;
                vector<uint8>  _listDirectory; ///< `_listName` 과 같은 순서, 링크가 아닌 폴더면 1
            };

            /** @brief 경로를 구간으로 나눕니다(빈 구간 제외). 글을 가리키는 뷰라 @p path 가 살아 있는 동안만 유효합니다. */
            static vector<string_view> splitComponents( const string& path )
            {
                vector<string_view> listComponent;
                size_t              begin = 0;
                while ( begin < path.size() )
                {
                    size_t end = path.find( '/', begin );
                    if ( end == string::npos )
                        end = path.size();
                    if ( end > begin )
                        listComponent.push_back( string_view{ path.data() + begin, end - begin } );
                    begin = end + 1;
                }
                return listComponent;
            }

            /** @brief 두 경로 구간이 같은지입니다(Windows 는 대소문자 무시 — 영문자만 접는다). */
            static bool isSameComponent( string_view left, string_view right )
            {
                if ( left.size() != right.size() )
                    return false;
                for ( size_t index = 0; index < left.size(); ++index )
                {
                    if ( PlatformFileSystem::kPathsAreCaseInsensitive )
                    {
                        if ( StringUtil::toLowerChar( left[index] ) != StringUtil::toLowerChar( right[index] ) )
                            return false;
                    }
                    else if ( left[index] != right[index] )
                    {
                        return false;
                    }
                }
                return true;
            }

            /** @brief 폴더 하나와 그 아래를 만듭니다. 이 호출이 하나라도 만들었으면 true 입니다(이미 있거나 다른 스레드가 먼저 만들었으면 false). */
            static bool createDirectoryTree( const AbsolutePath& path )
            {
                if ( PlatformFileSystem::createDirectory( path.str() ) )
                    return true;
                if ( FileUtil::isDirectory( path ) )
                    return false;
                const AbsolutePath parent = path.getParent();
                if ( parent.empty() || parent == path )
                    return false;
                const bool bParentCreated = createDirectoryTree( parent );
                return PlatformFileSystem::createDirectory( path.str() ) || bParentCreated;
            }

            static bool collectChild( void* pContext, string_view name, const PlatformFileSystem::FileStatus& status )
            {
                CollectContext& context = *static_cast<CollectContext*>( pContext );
                context._listName.push_back( string{ name } );
                context._listDirectory.push_back( status._kind == PlatformFileSystem::FileKind::Directory && status._bLink == false ? 1 : 0 );
                return true;
            }

            /** @brief 폴더 안을 비우고 폴더 자신도 지웁니다(링크는 따라가지 않고 링크만 지운다). 지운 항목 수를 돌려줍니다. */
            static size_t removeTree( const string& directory )
            {
                CollectContext collected;
                (void)PlatformFileSystem::forEachChild( directory, collectChild, &collected ); // 못 열면 폴더 지우기가 실패로 알린다 - 이유는 호출한 쪽이 로그
                size_t removedCount = 0;
                for ( size_t index = 0; index < collected._listName.size(); ++index )
                {
                    string child = directory;
                    child.push_back( '/' );
                    child.append( collected._listName[index] );
                    if ( collected._listDirectory[index] != 0 )
                        removedCount += removeTree( child );
                    else if ( PlatformFileSystem::removeEntry( child ) )
                        ++removedCount;
                }
                if ( PlatformFileSystem::removeEntry( directory ) )
                    ++removedCount;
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
                const bool bOpened = PlatformFileSystem::forEachChild( walk._directory, collectWalkChild, &listChild );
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
                WalkContext& walk       = *static_cast<WalkContext*>( pContext );
                const bool   bDirectory = status._kind == PlatformFileSystem::FileKind::Directory;
                string       path       = walk._directory;
                path.push_back( '/' );
                path.append( name.data(), name.size() );

                DirectoryEntry entry{};
                entry._path       = string_view{ path };
                entry._bDirectory = bDirectory;
                if ( status._kind == PlatformFileSystem::FileKind::File )
                    entry._fileStat = FileStat{ status._size, static_cast<uint64>( status._writeTicks ) };
                if ( walk._visit( walk._pContext, entry ) == false )
                {
                    walk._bStopped = SW_TRUE;
                    return false;
                }
                if ( walk._bRecursive && bDirectory && status._bLink == false )
                {
                    WalkContext child;
                    child._directory  = path;
                    child._bRecursive = SW_TRUE;
                    child._visit      = walk._visit;
                    child._pContext   = walk._pContext;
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

    expected<void> FileUtil::ensureParentDirectoryExists( const AbsolutePath& filePath )
    {
        // 구분자 정규화까지 `ensureDirectoryExists` 와 같게 한다.
        return ensureDirectoryExists( filePath.getParent() );
    }

    AbsolutePath FileUtil::getExecutablePath()
    {
        // 실행 파일 경로를 못 얻으면 어느 루트도 정할 수 없다. 빈 글을 받은 쪽마다 따로 실패하지 않도록 빈 글로 물러나지 않고 멈춘다.
        string executablePath;
        if ( PlatformFileSystem::getExecutablePath( executablePath ) == false || executablePath.empty() )
            reportFatalError( "The executable path could not be queried from the OS" );
        return toDiskPath( executablePath );
    }

    bool FileUtil::getFileStat( const DiskPath& fileName, FileStat& outStat )
    {
        // 크기와 시각을 한 번의 조회로 얻는다(`getFileSize` · `getFileWriteTime` 두 번이 아니라). 폴더는 false 다.
        PlatformFileSystem::FileStatus status;
        if ( PlatformFileSystem::queryStatus( fileName.str(), status ) == false || status._kind != PlatformFileSystem::FileKind::File )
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

    expected<void> FileUtil::writeFile( const AbsolutePath& fileName, const uint8* pData, const uint64 size )
    {
        return FileUtilInternal::toWriteResult( FileUtilInternal::writeBytes( fileName, pData, size, FileSyncMode::Fast ), "writeFile", fileName.str() );
    }

    FileWriteResult FileUtil::tryWriteFile( const AbsolutePath& fileName, const uint8* pData, const uint64 size )
    {
        if ( size == 0 || pData == nullptr || size > static_cast<uint64>( std::numeric_limits<size_t>::max() ) )
            return FileWriteResult::WriteFailed;
        return FileUtilInternal::writeAtomicallyQuiet( fileName, pData, static_cast<size_t>( size ), FileSyncMode::Fast );
    }

    expected<void> FileUtil::writeFileDurable( const AbsolutePath& fileName, const uint8* pData, const uint64 size )
    {
        return FileUtilInternal::toWriteResult( FileUtilInternal::writeBytes( fileName, pData, size, FileSyncMode::Durable ), "writeFileDurable", fileName.str() );
    }

    expected<void> FileUtil::writeOwnerOnlyFileDurable( const AbsolutePath& fileName, const uint8* pData, const uint64 size )
    {
        return FileUtilInternal::toWriteResult( FileUtilInternal::writeBytes( fileName, pData, size, FileSyncMode::Durable, FileCreateAccess::OwnerOnly ), "writeOwnerOnlyFileDurable",
                                                fileName.str() );
    }

    expected<void> FileUtil::readFile( const DiskPath& fileName, vector<uint8>& outBytes, const uint64 offset, const uint64 maxReadCount )
    {
        if ( FileUtilInternal::readRange( fileName, offset, maxReadCount, outBytes, true ) != OptionalFileRead::Read )
            return FileUtilInternal::failIO( "readFile", fileName.str() );
        PlatformFileUtil::recordFileOpenedForRead( fileName, outBytes.size() ); // 디스크 흉내 지연은 위치 지정 읽기가 이미 냈다
        return {};
    }

    expected<void> FileUtil::readStreamTextFile( const DiskPath& fileName, string& outText, const uint64 maxBytes )
    {
        outText.clear();
        FileUtilInternal::requireDiskIOAllowed( fileName.str() );
        FILE* pFile = PlatformFileUtil::openFile( fileName, "rb" );
        if ( pFile == nullptr )
        {
            SW_LOG_ERROR_ID( "File.NotFound", "File not found: %#", fileName.str() );
            return FileUtilInternal::failIO( "readStreamTextFile", fileName.str() );
        }
        // 크기를 재지 않고 끝(EOF)까지 덩이로 읽는다 — 의사 파일은 크기를 0 으로 알린다.
        utf8 arrChunk[constant::buffer::kMax4096];
        bool bWithinLimit = true;
        while ( bWithinLimit )
        {
            const size_t readBytes = std::fread( arrChunk, 1, sizeof( arrChunk ), pFile );
            if ( readBytes == 0 )
                break;
            bWithinLimit = outText.size() + readBytes <= maxBytes;
            if ( bWithinLimit )
                outText.append( arrChunk, readBytes );
        }
        const bool bReadError = std::ferror( pFile ) != 0;
        std::fclose( pFile );
        if ( bReadError || bWithinLimit == false )
        {
            outText.clear();
            SW_LOG_ERROR_ID( "FileUtil.FailedReadEnd", "Failed to read %# to the end (%#)", fileName.str(), bReadError ? "read error" : "larger than the limit" );
            return FileUtilInternal::failIO( "readStreamTextFile", fileName.str() );
        }
        PlatformFileUtil::recordFileOpenedForRead( fileName, outText.size() );
        return {};
    }

    expected<void> FileUtil::readTextFile( const DiskPath& fileName, string& outText )
    {
        return FileUtilInternal::toIOResult( FileUtilInternal::readText( fileName, outText, true ) == OptionalFileRead::Read, "readTextFile", fileName.str() );
    }

    OptionalFileRead FileUtil::readOptionalTextFile( const DiskPath& fileName, string& outText )
    {
        return FileUtilInternal::readText( fileName, outText, false );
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

    expected<void> FileUtil::writeTextFile( const AbsolutePath& fileName, string_view text )
    {
        return FileUtilInternal::toWriteResult( FileUtilInternal::writeAtomically( fileName, text.data(), text.size(), FileSyncMode::Fast ), "writeTextFile", fileName.str() );
    }

    expected<void> FileUtil::writeTextFileDurable( const AbsolutePath& fileName, string_view text )
    {
        return FileUtilInternal::toWriteResult( FileUtilInternal::writeAtomically( fileName, text.data(), text.size(), FileSyncMode::Durable ), "writeTextFileDurable", fileName.str() );
    }

    expected<void> FileUtil::appendTextFile( const AbsolutePath& fileName, string_view text )
    {
        if ( const expected<void> allowed = FileWritePolicy::requireWriteAllowed( fileName ); allowed.has_value() == false )
            return allowed;
        FileUtilInternal::requireDiskIOAllowed( fileName.str() );
        if ( ensureParentDirectoryExists( fileName ).has_value() == false )
            return FileUtilInternal::failIO( "appendTextFile", fileName.str() );
        FILE* pFile = PlatformFileUtil::openFile( fileName, "ab" );
        if ( pFile == nullptr )
            return FileUtilInternal::failIO( "appendTextFile", fileName.str() );
        const size_t written = text.empty() ? 0 : std::fwrite( text.data(), 1, text.size(), pFile );
        const bool   bClosed = std::fclose( pFile ) == 0;
        PlatformFileUtil::recordFileWritten( fileName ); // 끊긴 덧붙이기도 내용을 바꿨다
        if ( written != text.size() || bClosed == false )
            return FileUtilInternal::failIO( "appendTextFile", fileName.str() );
        FileUtilInternal::bumpCreationEpoch();
        return {};
    }

    expected<void> FileUtil::appendTextFileDurable( const AbsolutePath& fileName, string_view text )
    {
        if ( const expected<void> allowed = FileWritePolicy::requireWriteAllowed( fileName ); allowed.has_value() == false )
            return allowed;
        FileUtilInternal::requireDiskIOAllowed( fileName.str() );
        if ( ensureParentDirectoryExists( fileName ).has_value() == false )
            return FileUtilInternal::failIO( "appendTextFileDurable", fileName.str() );
        const bool bCreated = exists( fileName ) == false;
        FILE*      pFile    = PlatformFileUtil::openFile( fileName, "ab" );
        if ( pFile == nullptr )
            return FileUtilInternal::failIO( "appendTextFileDurable", fileName.str() );
        const size_t written  = text.empty() ? 0 : std::fwrite( text.data(), 1, text.size(), pFile );
        const bool   bFlushed = std::fflush( pFile ) == 0 && PlatformFileUtil::flushToStorage( pFile ); // 버퍼를 비운 뒤 저장 장치까지 내린다
        const bool   bClosed  = std::fclose( pFile ) == 0;
        PlatformFileUtil::recordFileWritten( fileName ); // 끊긴 덧붙이기도 내용을 바꿨다
        if ( written != text.size() || bFlushed == false || bClosed == false )
            return FileUtilInternal::failIO( "appendTextFileDurable", fileName.str() );
        FileUtilInternal::bumpCreationEpoch();
        // 새 파일이면 그 이름이 든 폴더 항목도 내린다. 파일의 fsync 는 폴더 항목을 내리지 않는다(POSIX fsync(2)).
        return FileUtilInternal::toIOResult( bCreated == false || PlatformFileUtil::flushDirectoryToStorage( fileName.getParent() ), "appendTextFileDurable", fileName.str() );
    }

    expected<void> FileUtil::flushToStorage( const AbsolutePath& path )
    {
        if ( isDirectory( path ) )
            return FileUtilInternal::toIOResult( PlatformFileUtil::flushDirectoryToStorage( path ), "flushToStorage", path.str() );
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
        for ( const AbsolutePath& path : listPath )
        {
            if ( const expected<void> allowed = FileUtilInternal::requireChangeAllowed( path ); allowed.has_value() == false )
                return allowed;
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
        AbsolutePath current = root.join( {} );
        size_t       start   = 0;
        while ( start < lowerRelative.size() )
        {
            size_t end = lowerRelative.find( '/', start );
            if ( end == string_view::npos )
                end = lowerRelative.size();
            const string_view component = lowerRelative.substr( start, end - start );
            start                       = end + 1;
            if ( component.empty() )
                continue;
            string match;
            if ( FileUtilInternal::findEntryIgnoringCase( current, component, match ) == false )
                return {};
            current = current.join( match );
        }
        return current;
    }

    AbsolutePath FileUtil::makePathIgnoringCase( const AbsolutePath& root, string_view relative )
    {
        AbsolutePath current  = root.join( {} );
        bool         bPresent = true; // 앞 성분까지 디스크에 있다 — 없는 성분 아래는 있을 수 없어 더 훑지 않는다
        size_t       start    = 0;
        while ( start < relative.size() )
        {
            size_t end = relative.find_first_of( "/\\", start );
            if ( end == string_view::npos )
                end = relative.size();
            const string_view component = relative.substr( start, end - start );
            start                       = end + 1;
            if ( component.empty() )
                continue;
            string match;
            if ( bPresent && FileUtilInternal::findEntryIgnoringCase( current, component, match ) )
            {
                current = current.join( match );
                continue;
            }
            bPresent = false;
            current  = current.join( component );
        }
        return current;
    }

    template <typename PathType>
    bool FileUtil::collectFilesInto( const DiskPath& directory, const string_view* pFilterExtension, const size_t filterCount, vector<PathType>& outListFilePath, const bool bRecursive,
                                     const StopToken& stopToken )
    {
        if ( isDirectory( directory ) == false )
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
        const bool bWalked  = forEachDirectoryEntry( directory, bRecursive, [&outListFilePath, &isWanted, stopToken]( const DirectoryEntry& entry )
         {
            if ( stopToken.isStopRequested() )
                return false;
            if ( entry._bDirectory || isWanted( entry._path ) == false )
                return true;
            outListFilePath.push_back( PathType{ string( entry._path ) } ); // 절대 폴더 아래의 `/` 구분 항목이라 다시 검사하지 않는다
            return true;
        } );
        const bool bStopped = stopToken.isStopRequested();
        if ( bWalked == false && bStopped == false )
            SW_LOG_WARNING_ID( "FileUtil.CollectingFilesUnderStopped", "Collecting files under '%#' stopped partway - the list is incomplete", directory.str() );
        return bWalked;
    }

    template <typename PathType>
    bool FileUtil::collectFoldersInto( const DiskPath& directory, vector<PathType>& outListFolder, const bool bRecursive )
    {
        if ( isDirectory( directory ) == false )
            return false;

        const bool bWalked = forEachDirectoryEntry( directory, bRecursive, [&outListFolder]( const DirectoryEntry& entry )
        {
            if ( entry._bDirectory )
                outListFolder.push_back( PathType{ string( entry._path ) } );
            return true;
        } );
        if ( bWalked == false )
            SW_LOG_WARNING_ID( "FileUtil.CollectingFoldersUnderStopped", "Collecting folders under '%#' stopped partway - the list is incomplete", directory.str() );
        return bWalked;
    }

    bool FileUtil::collectFiles( const AbsolutePath& directory, string_view filterExtension, vector<AbsolutePath>& outListFilePath, const bool bRecursive, const StopToken& stopToken )
    {
        return collectFilesInto( directory, &filterExtension, filterExtension.empty() ? 0u : 1u, outListFilePath, bRecursive, stopToken );
    }

    bool FileUtil::collectFiles( const DiskPath& directory, string_view filterExtension, vector<DiskPath>& outListFilePath, const bool bRecursive, const StopToken& stopToken )
    {
        return collectFilesInto( directory, &filterExtension, filterExtension.empty() ? 0u : 1u, outListFilePath, bRecursive, stopToken );
    }

    bool FileUtil::collectFiles( const AbsolutePath& directory, const string_view* pFilterExtension, const size_t filterCount, vector<AbsolutePath>& outListFilePath, const bool bRecursive,
                                 const StopToken& stopToken )
    {
        return collectFilesInto( directory, pFilterExtension, filterCount, outListFilePath, bRecursive, stopToken );
    }

    bool FileUtil::collectFiles( const DiskPath& directory, const string_view* pFilterExtension, const size_t filterCount, vector<DiskPath>& outListFilePath, const bool bRecursive,
                                 const StopToken& stopToken )
    {
        return collectFilesInto( directory, pFilterExtension, filterCount, outListFilePath, bRecursive, stopToken );
    }

    bool FileUtil::collectFolders( const AbsolutePath& directory, vector<AbsolutePath>& outListFolder, const bool bRecursive )
    {
        return collectFoldersInto( directory, outListFolder, bRecursive );
    }

    bool FileUtil::collectFolders( const DiskPath& directory, vector<DiskPath>& outListFolder, const bool bRecursive )
    {
        return collectFoldersInto( directory, outListFolder, bRecursive );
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
        const vector<string_view> listRoot = FileUtilInternal::splitComponents( absoluteRoot );
        const vector<string_view> listPath = FileUtilInternal::splitComponents( absolutePath );

        size_t commonCount = 0;
        while ( commonCount < listRoot.size() && commonCount < listPath.size() && FileUtilInternal::isSameComponent( listRoot[commonCount], listPath[commonCount] ) )
            ++commonCount;
        if ( PlatformFileSystem::kPathsAreCaseInsensitive && commonCount == 0 )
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

    optional<AbsolutePath> FileUtil::requireAbsolutePath( string_view path )
    {
        // 빈 글도 절대가 아니다 - `canAcceptPathInput` 은 빈 글을 통과시키므로(열기 실패로 드러난다) 여기서 따로 거절한다.
        if ( path.empty() || PlatformFileUtil::canAcceptPathInput( path ) == false )
        {
            if ( path.empty() )
                SW_LOG_ERROR_ID( "File.RelativePath", "An empty path was given where an absolute disk path is required" );
            return nullopt;
        }
        return AbsolutePath::tryMake( path );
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

    bool FileUtil::makeAbsolutePath( string_view path, string& outResult )
    {
        return PlatformFileSystem::makeAbsolute( path, outResult );
    }

    optional<AbsolutePath> FileUtil::makeCanonicalPath( const AbsolutePath& path )
    {
        string canonical;
        return PlatformFileSystem::makeCanonical( path.str(), canonical ) ? AbsolutePath::tryMake( canonical ) : nullopt;
    }

    expected<void> FileUtil::ensureDirectoryExists( const AbsolutePath& directoryPath )
    {
        if ( directoryPath.empty() || isDirectory( directoryPath ) )
            return {};

        const AbsolutePath directory = directoryPath.join( {} );
        // 새 폴더도 새 자리라 이름 규칙(콘텐츠 트리는 소문자)을 지난다. 자동화 쓰기 게이트는 보지 않는다. 이미 있는 폴더에 흔히 부르는 입구다(`FileWritePolicy::bindWriteFilter`).
        if ( const expected<void> allowed = FileWritePolicy::requireCreateAllowed( directory ); allowed.has_value() == false )
            return allowed;
        if ( FileUtilInternal::createDirectoryTree( directory ) )
            FileUtilInternal::bumpCreationEpoch(); // 폴더를 만들었다(없는 폴더를 기억한 캐시가 버린다)
        // 성공은 "폴더가 있는가" 로만 가른다. 병렬 쿠킹 · 임포트가 같은 폴더를 동시에 만들 때 다른 스레드가 먼저 만든 경쟁은 실패가 아니다.
        // 같은 이름의 파일이 막고 있으면 여전히 실패다.
        if ( isDirectory( directory ) == false )
        {
            SW_LOG_ERROR_ID( "File.CreateDirectoryFailed", "Could not create directory '%#': %#", directoryPath.str(), PlatformFileSystem::describeLastError().c_str() );
            return FileUtilInternal::failIO( "ensureDirectoryExists", directoryPath.str() );
        }
        return {};
    }

    AbsolutePath FileUtil::reserveUniquePath( const AbsolutePath& basePath, string_view extension, bool bDirectory, uint32 maxAttempt, string_view numberSeparator )
    {
        if ( basePath.empty() || ensureParentDirectoryExists( basePath ).has_value() == false )
            return {};
        for ( uint32 attempt = 1; attempt <= maxAttempt; ++attempt )
        {
            AbsolutePath path = basePath;
            if ( attempt > 1 )
            {
                utf8 arrNumber[constant::buffer::kMax64];
                formatstring( arrNumber, constant::buffer::kMax64, "%#%#", numberSeparator, attempt );
                path = path.appendSuffix( arrNumber );
            }
            path = path.appendSuffix( extension );
            if ( FileWritePolicy::requireWriteAllowed( path ).has_value() == false )
                return {};
            if ( bDirectory )
            {
                // createDirectory 는 이 호출이 만들었을 때만 true 다 - 이미 있으면(다른 프로세스가 먼저 잡았으면) 다음 번호로.
                if ( PlatformFileSystem::createDirectory( path.str() ) )
                {
                    FileUtilInternal::bumpCreationEpoch();
                    return path;
                }
                if ( exists( path ) == false )
                {
                    SW_LOG_ERROR_ID( "File.CreateDirectoryFailed", "Could not create directory '%#': %#", path.str(), PlatformFileSystem::describeLastError().c_str() );
                    return {};
                }
                continue;
            }
            // "x"(C11): 이미 있으면 열지 않는다 - 만들기와 있는지 보기가 한 시스템 호출이다.
            FILE* pFile = PlatformFileUtil::openFile( path, "wbx" );
            if ( pFile != nullptr )
            {
                std::fclose( pFile );
                FileUtilInternal::bumpCreationEpoch();
                PlatformFileUtil::recordFileWritten( path );
                return path;
            }
            if ( exists( path ) == false )
            {
                SW_LOG_ERROR_ID( "File.CreateFailed", "Could not create file '%#'", path.str() );
                return {};
            }
        }
        SW_LOG_ERROR_ID( "File.CreateFailed", "Every name from '%#%#' to suffix %#%# is taken", basePath.str(), extension, numberSeparator, maxAttempt );
        return {};
    }

    bool FileUtil::exists( const DiskPath& path )
    {
        PlatformFileSystem::FileStatus status;
        return PlatformFileSystem::queryStatus( path.str(), status );
    }

    bool FileUtil::isDirectory( const DiskPath& path )
    {
        PlatformFileSystem::FileStatus status;
        return PlatformFileSystem::queryStatus( path.str(), status ) && status._kind == PlatformFileSystem::FileKind::Directory;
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
        if ( PlatformFileSystem::getCurrentDirectory( current ) == false )
        {
            SW_LOG_WARNING_ID( "FileUtil.CouldNotReadCurrent", "Could not read the current directory: %#", PlatformFileSystem::describeLastError().c_str() );
            return {};
        }
        return toDiskPath( current );
    }

    expected<void> FileUtil::setCurrentPath( const DiskPath& path )
    {
        if ( PlatformFileSystem::setCurrentDirectory( path.str() ) == false )
        {
            SW_LOG_WARNING_ID( "FileUtil.CouldNotChangeCurrent", "Could not change the current directory to '%#': %#", path.str(), PlatformFileSystem::describeLastError().c_str() );
            return FileUtilInternal::failIO( "setCurrentPath", path.str() );
        }
        return {};
    }

    bool FileUtil::tryGetFileTimestamp( const DiskPath& fileName, uint64& outSeconds )
    {
        // 있는지 따로 묻지 않는다 - 묻고 나서 읽는 사이에 지워지면(파일 감시 · 핫 리로드) 어긋난다. 한 번 묻는다.
        PlatformFileSystem::FileStatus status;
        if ( PlatformFileSystem::queryStatus( fileName.str(), status ) == false )
            return false;
        outSeconds = static_cast<uint64>( status._writeTicks / kFileTimeTicksPerSecond );
        return true;
    }

    uint64 FileUtil::getCurrentFileTimestamp()
    {
        return static_cast<uint64>( getCurrentFileWriteTime() / kFileTimeTicksPerSecond );
    }

    bool FileUtil::getFileWriteTime( const DiskPath& path, int64& outTicks )
    {
        outTicks = 0;
        PlatformFileSystem::FileStatus status;
        if ( PlatformFileSystem::queryStatus( path.str(), status ) == false )
            return false;
        outTicks = status._writeTicks;
        return true;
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

    bool FileUtil::tryGetFileSize( const DiskPath& fileName, uint64& outSize )
    {
        // 크기만 알면 되므로 파일을 열지 않는다.
        PlatformFileSystem::FileStatus status;
        if ( PlatformFileSystem::queryStatus( fileName.str(), status ) == false || status._kind != PlatformFileSystem::FileKind::File )
            return false;
        outSize = status._size;
        return true;
    }

    expected<void> FileUtil::copyFile( const DiskPath& source, const AbsolutePath& destination )
    {
        if ( const expected<void> allowed = FileWritePolicy::requireWriteAllowed( destination ); allowed.has_value() == false )
            return allowed;
        if ( PlatformFileSystem::copyFileOverwrite( source.str(), destination.str() ) == false )
        {
            SW_LOG_ERROR_ID( "FileUtil.CopyFileFailed", "copyFile '%#' -> '%#' failed: %#", source.str(), destination.str(), PlatformFileSystem::describeLastError().c_str() );
            return FileUtilInternal::failIO( "copyFile", destination.str() );
        }
        FileUtilInternal::bumpCreationEpoch();              // 복사는 대상 파일을 만든다(없는 파일을 기억한 캐시가 버린다)
        PlatformFileUtil::recordFileWritten( destination ); // 복사는 원본의 쓰기 시각을 옮길 수 있다 — 도장만으로는 대상이 바뀐 것을 모른다
        return {};
    }

    AbsolutePath FileUtil::makeWriteTempPath( const AbsolutePath& targetPath )
    {
        const uint64 processID = static_cast<uint64>( Process::getCurrentProcessID() );
        // 같은 폴더에 둔다. 다른 볼륨(시스템 임시 폴더)이면 이름 바꾸기가 원자적이지 않고 복사가 된다.
        StringBuilder<constant::buffer::kMax64> tempPathBuilder;
        tempPathBuilder.append( ".tmp" )
            .append( processID )
            .append( '_' )
            .append( FileUtilInternal::s_writeCounters._tempFileSerial.fetch_add( 1, std::memory_order_relaxed ) );
        return targetPath.appendSuffix( tempPathBuilder.view() );
    }

    expected<void> FileUtil::replaceFile( const AbsolutePath& tempPath, const AbsolutePath& targetPath )
    {
        AbsolutePath unusedTempPath;
        if ( FileUtilInternal::beginAtomicWrite( targetPath, unusedTempPath ) == false )
        {
            (void)tryRemoveFile( tempPath );
            return FileUtilInternal::toWriteResult( FileWriteResult::Refused, "replaceFile", targetPath.str() ); // 쓰기 정책 · 읽기 전용 대상이 막았다
        }
        const FileWriteResult result = FileUtilInternal::replaceAtomicallyQuiet( tempPath, targetPath, FileSyncMode::Fast );
        FileUtilInternal::logWriteResult( result, targetPath );
        return FileUtilInternal::toWriteResult( result, "replaceFile", targetPath.str() );
    }

    bool FileUtil::isAbandonedWriteTemp( const DiskPath& diskPath )
    {
        // 이름 규칙은 writeAtomically 가 짓는다: <원본>.tmp<pid>_<번호>
        const string_view path   = diskPath.str();
        const size_t      marker = path.rfind( ".tmp" );
        if ( marker == string_view::npos )
            return false;
        const string_view tail       = path.substr( marker + 4 );
        const size_t      underscore = tail.find( '_' );
        if ( underscore == string_view::npos )
            return false;
        uint64 processID = 0;
        uint64 serial    = 0;
        if ( StringUtil::parseUint64( tail.substr( 0, underscore ), processID ) == false || StringUtil::parseUint64( tail.substr( underscore + 1 ), serial ) == false )
            return false;
        return Process::isProcessAlive( static_cast<int32>( processID ) ) == false;
    }

    expected<void> FileUtil::removeFile( const AbsolutePath& path )
    {
        if ( path.empty() )
            return {};
        if ( const expected<void> allowed = FileUtilInternal::requireChangeAllowed( path ); allowed.has_value() == false )
            return allowed;
        if ( PlatformFileSystem::removeEntry( path.str() ) )
        {
            FileUtilInternal::bumpRemovalEpoch(); // 지웠다(있는 파일을 기억한 캐시가 버린다)
            PlatformFileUtil::recordFileWritten( path );
        }
        if ( exists( path ) == false )
            return {};
        SW_LOG_WARNING_ID( "FileUtil.CouldNotRemove", "Could not remove '%#': %#", path.str(), PlatformFileSystem::describeLastError().c_str() );
        return FileUtilInternal::failIO( "removeFile", path.str() );
    }

    bool FileUtil::tryRemoveFile( const AbsolutePath& path )
    {
        if ( path.empty() )
            return true;
        if ( FileUtilInternal::requireChangeAllowed( path ).has_value() == false )
            return false;
        if ( PlatformFileSystem::removeEntry( path.str() ) )
        {
            FileUtilInternal::bumpRemovalEpoch();
            PlatformFileUtil::recordFileWritten( path );
        }
        return exists( path ) == false;
    }

    expected<void> FileUtil::renamePath( const AbsolutePath& from, const AbsolutePath& to )
    {
        if ( from.empty() || to.empty() || exists( to ) )
            return FileUtilInternal::failIO( "renamePath", from.str() );
        if ( const expected<void> allowed = FileWritePolicy::requireWriteAllowed( from ); allowed.has_value() == false )
            return allowed;
        if ( const expected<void> allowed = FileWritePolicy::requireWriteAllowed( to ); allowed.has_value() == false )
            return allowed;
        if ( PlatformFileUtil::replaceFile( from, to ) == false ) // 폴더는 대상이 없을 때 옮겨진다(MoveFileExW · rename)
            return FileUtilInternal::failIO( "renamePath", from.str() );
        FileUtilInternal::bumpRemovalEpoch(); // 옛 경로는 낡았다
        PlatformFileUtil::recordFileWritten( from );
        PlatformFileUtil::recordFileWritten( to ); // 이름 바꾸기는 쓰기 시각을 그대로 옮긴다 — 도장만으로는 대상이 바뀐 것을 모른다
        return {};
    }

    expected<void> FileUtil::removeDirectory( const AbsolutePath& path )
    {
        if ( path.empty() )
            return {};
        if ( const expected<void> allowed = FileUtilInternal::requireChangeAllowed( path ); allowed.has_value() == false )
            return allowed;

        // 링크(정션 포함)는 링크만 지운다. 끊어진 링크는 질의가 없는 것으로 답하므로 그때도 항목 하나 지우기를 해 본다(없으면 조용히 실패한다).
        PlatformFileSystem::FileStatus status;
        const bool                     bFound         = PlatformFileSystem::queryStatus( path.str(), status );
        const string                   directory      = PathText::trimTrailingSlashes( path.str() );
        const bool                     bRealDirectory = bFound && status._kind == PlatformFileSystem::FileKind::Directory && status._bLink == false;
        const size_t                   removedCount   = bRealDirectory ? FileUtilInternal::removeTree( directory ) : ( PlatformFileSystem::removeEntry( directory ) ? 1 : 0 );
        if ( removedCount > 0 )
        {
            FileUtilInternal::bumpRemovalEpoch(); // 일부만 지웠어도 지운 항목의 옛 경로는 낡았다
            PlatformFileUtil::recordFileWritten( path );
        }
        if ( isDirectory( path ) == false )
            return {};
        SW_LOG_WARNING_ID( "FileUtil.CouldNotRemoveDirectory", "Could not remove directory '%#': %#", path.str(), PlatformFileSystem::describeLastError().c_str() );
        return FileUtilInternal::failIO( "removeDirectory", path.str() );
    }

    AbsolutePath FileUtil::getTempDirectory()
    {
        string temp;
        if ( PlatformFileSystem::getTempDirectory( temp ) == false )
            return {};
        return toDiskPath( PathText::trimTrailingSlashes( temp ) ); // OS 가 준 끝 구분자는 여기서 한 규칙으로 뗀다(드라이브 루트는 남긴다)
    }

    bool FileUtil::forEachDirectoryEntry( const DiskPath& directory, const bool bRecursive, const DirectoryEntryVisitFn visit, void* pContext )
    {
        if ( visit == nullptr || directory.empty() )
            return false;

        FileUtilInternal::WalkContext walk;
        walk._directory  = PathText::trimTrailingSlashes( directory.str() );
        walk._bRecursive = bRecursive;
        walk._visit      = visit;
        walk._pContext   = pContext;
        return FileUtilInternal::walkSorted( walk );
    }
} // namespace sw

namespace sw
{
    AtomicFileWriter::AtomicFileWriter()
        : _pFile{ nullptr }
        , _filePath{}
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
            return unexpected( Error{ ErrorKind::InvalidArgument, "atomic file writer is already open", _filePath.str() } );
        FileUtilInternal::requireDiskIOAllowed( filePath.str() );
        if ( FileUtilInternal::beginAtomicWrite( filePath, _tempPath ) == false )
            return unexpected( Error{ ErrorKind::ExternalFailure, "target cannot be written", filePath.str() } );
        _filePath = filePath;
        _pFile    = PlatformFileUtil::openFile( _tempPath, "wb" );
        if ( _pFile == nullptr )
            return unexpected( Error{ ErrorKind::ExternalFailure, "temporary file cannot be opened", _tempPath.str() } );
        _size = 0;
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

    expected<void> AtomicFileWriter::commit()
    {
        if ( _pFile == nullptr )
            return unexpected( Error{ ErrorKind::InvalidArgument, "atomic file writer is not open" } );
        const AbsolutePath    filePath = _filePath;
        const FileWriteResult result   = tryCommit();
        if ( result == FileWriteResult::WriteFailed )
            return unexpected( Error{ ErrorKind::ExternalFailure, "flush or close failed - the original file was left untouched", filePath.str() } );
        if ( result == FileWriteResult::ReplaceFailed )
        {
            FileUtilInternal::logWriteResult( result, filePath );
            return unexpected( Error{ ErrorKind::ExternalFailure, "replacing the target failed - the original file was left untouched", filePath.str() } );
        }
        return {};
    }

    FileWriteResult AtomicFileWriter::tryCommit()
    {
        if ( _pFile == nullptr )
            return FileWriteResult::WriteFailed;
        // 4 KB 보다 작은 쓰기는 stdio 버퍼에 머물다 fclose 에서야 디스크로 가므로, 가득 찬 디스크는 flush · close 만 알려 준다(`writeAtomically` 와 같다).
        const bool bFlushed         = std::fflush( _pFile ) == 0;
        const bool bClosed          = std::fclose( _pFile ) == 0;
        _pFile                      = nullptr;
        const AbsolutePath tempPath = std::move( _tempPath );
        const AbsolutePath filePath = std::move( _filePath );
        _tempPath                   = {};
        _filePath                   = {};
        if ( bFlushed == false || bClosed == false )
        {
            FileUtilInternal::discardTempFile( tempPath );
            return FileWriteResult::WriteFailed;
        }
        return FileUtilInternal::replaceAtomicallyQuiet( tempPath, filePath, FileSyncMode::Fast );
    }

    void AtomicFileWriter::discard()
    {
        if ( _pFile == nullptr )
            return;
        (void)std::fclose( _pFile ); // 버리는 파일이다 — 닫기 실패는 지우기가 드러낸다
        _pFile = nullptr;
        FileUtilInternal::discardTempFile( _tempPath );
        _tempPath = {};
        _filePath = {};
        _size     = 0;
    }
} // namespace sw
