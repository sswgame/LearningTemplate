#include "pch.h"

#include "Engine/Data/Content/AssetIO.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIDKey.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Content/AssetReadRemapper.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Data/Content/IGameplayReadListener.h"
#include "Engine/Data/Content/Pack/PackManager.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"

namespace sw
{
    namespace
    {
        struct AssetIOInternal
        {
            /**
             * @brief 에셋 @p id 를 통째로 읽었습니다. 해시는 지문이 적히거나 @p pOutContentHash 를 받을 때만 셉니다. 쿠킹 세션 안인데 작업 밖의 읽기면 false 입니다.
             * @details 읽기 입구가 본 것은 두 기록 — 쿠킹 작업의 입력(`CookJob`)과 읽기 지문(`AssetReadTrace`) — 에 `record*` · `readDiskFile` 에서만 함께 적는다.
             *          입구마다 둘을 나란히 부르면 입구를 더할 때 한쪽을 빠뜨리고, 컴파일 · 테스트는 잡지 않는다.
             */
            [[nodiscard]] static bool recordContent( const AssetID& id, const vector<uint8>& bytes, uint64* pOutContentHash )
            {
                if ( pOutContentHash != nullptr || AssetReadTrace::isRecording() )
                {
                    const uint64 contentHash = ContentHash::computeBytesHash( bytes );
                    AssetReadTrace::recordContent( id, contentHash );
                    if ( pOutContentHash != nullptr )
                        *pOutContentHash = contentHash;
                }
                return CookJob::recordReadInput( id, bytes.data(), bytes.size() );
            }

            /** @brief 에셋 @p id 가 있는지 봤습니다. "없음" 도 입력입니다 — 그 파일이 생기면 다시 굽고 지문이 낡습니다(있으면 뒤따르는 읽기가 내용을 적는다). */
            static void recordPresence( const AssetID& id, bool bFound )
            {
                if ( bFound == false )
                    CookJob::recordMissingRead( id );
                AssetReadTrace::recordPresence( id, bFound );
            }

            /** @brief 디스크 파일을 읽고 두 기록에 적습니다(디스크 입구 둘의 몸통). 디스크 경로는 에셋 id 로 되짚지 않아 지문은 늘 낡습니다. */
            [[nodiscard]] static bool readDiskFile( const DiskPath& filePath, vector<uint8>& outBytes )
            {
                SW_DEV_CALL( _gameplayRead, onSyncReadStarted() );
                const bool bRead = FileUtil::readFile( filePath, outBytes ).has_value();
                SW_DEV_CALL( _gameplayRead, onSyncReadFinished( filePath.str() ) );
                AssetReadTrace::recordUntracked();
                if ( bRead == false )
                {
                    CookJob::recordMissingDiskRead( filePath );
                    return false;
                }
                return CookJob::recordDiskReadInput( filePath, outBytes.data(), outBytes.size() );
            }

            /**
             * @brief 마운트된 팩을 든 매니저입니다. 에셋 매니저가 소유하고 엔진 범위에 건 것을 서브시스템 칸으로 읽는다(선택 칸, `AssetManager.cpp` 의 등록).
             *        엔진 범위가 없으면(엔진 없이 도는 도구 · 쿠커 · 테스트) nullptr 이고, 그때는 마운트된 팩이 없다.
             */
            static const PackManager* findPackManager() { return engine::EngineScopeUtil::findSubsystem<PackManager>(); }

            static const IContentFileSource& getFileSource() { return engine::EngineScopeUtil::getSubsystem<AssetPaths>().getFileSource(); }

            /**
             * @brief 에셋 id 가 아닌 OS 경로를 에셋 입구에 넣었으면 오류를 남기고 true 입니다.
             * @details 디스크 파일은 디스크 입구(`AssetIO::readTextFile` · `readBinaryFile`, 로더의 `*FromDiskFile`)로 읽고, 루트 밖 폴더를 에셋으로 읽어야 하면
             *          `AssetPaths::mountDiskDomain` 으로 붙인다. 개발 구성이 OS 경로를 받아 주면 잘못 넣은 호출이 배포 테스트에서야 드러난다.
             */
            static bool rejectOSPath( string_view relativePath )
            {
                if ( PathUtil::isAbsolutePath( relativePath ) == false )
                    return false;
                SW_LOG_ERROR_ID( "AssetIO.OSPathRejected", "'%#' is an OS path, not an asset id - read disk files through AssetIO::readTextFile / readBinaryFile or a loader's "
                                                           "*FromDiskFile entry, or mount the folder with AssetPaths::mountDiskDomain",
                                 relativePath );
                return true;
            }

            /**
             * @brief 경로 교체 표가 칸(`AssetReadRemapper`)에 건 함수가 지금 태그로 고른 id 입니다. 바꾸지 않으면 @p relativePath 그대로입니다. @p storage 는 바꾼 id 를 든다.
             * @details 쿠킹 작업 안에서는 바꾸지 않는다 — 교체는 읽을 때 정하고, 쿠커가 기계의 언어로 다른 파일을 읽으면 쿠킹본이 기계마다 달라진다.
             */
            static string_view remapForRead( string_view relativePath, string& storage )
            {
                const AssetReadRemapper* const pRemapper    = engine::EngineScopeUtil::findSubsystem<AssetReadRemapper>();
                const bool                     bRemapActive = pRemapper != nullptr && CookJob::isInsideJob() == false;
                if ( bRemapActive && pRemapper->tryResolve( relativePath, storage ) )
                    return storage;
                return relativePath;
            }

            /**
             * @brief 에셋 하나를 찾아 읽습니다. 텍스트 · 바이너리 · 크기 · 해시 · 존재 확인이 이 순서 하나를 씁니다 — 두 벌이면 한쪽만 고쳐 서로 다른 파일을 읽게 됩니다.
             * @param readFromDisk 디스크 절대 경로에서 읽는 방법.
             * @param readFromPack 마운트된 팩에서 읽는 방법(팩 매니저 · 키 · 읽은 자리를 받을 곳을 받는다. null 이면 담지 않는다).
             * @details OS 경로는 오류로 거절한다(`rejectOSPath`). 낱개 파일을 허용하거나 붙인 디스크 도메인(`AssetPaths::mountDiskDomain`)이면 패치 팩, 낱개 파일
             *          순으로 먼저 보고, 그다음 마운트된 팩을 본다. 붙인 도메인은 팩에 없으므로 팩을 보지 않는다. 풀지 못한 id 를 작업 폴더 기준 경로로 다시 열지 않는다.
             */
            template <typename TReadFromDisk, typename TReadFromPack>
            [[nodiscard]] static bool readAssetCommon( string_view requestedPath, AssetReadOrigin* pOutOrigin,
                                                       const TReadFromDisk& readFromDisk, const TReadFromPack& readFromPack )
            {
                if ( requestedPath.empty() || rejectOSPath( requestedPath ) )
                    return false;
                string            remappedPath;
                const string_view relativePath = remapForRead( requestedPath, remappedPath );
                const AssetPaths& assetPaths   = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
                // 이 호스트가 읽지 않는 에셋 종류(전용 서버의 텍스처 · 셰이더 바이너리 · 오디오)는 없는 것으로 친다 — 서버 팩에는 들어 있지도 않다.
                if ( assetPaths.isExcludedForHost( relativePath ) )
                    return false;
                if ( PathUtil::hasParentComponent( relativePath ) )
                {
                    SW_LOG_WARNING_ID( "AssetIO.RefusingAssetIdWould", "Refusing asset id '%#' — '..' would leave the content root", relativePath );
                    return false;
                }

                const PackManager* pPackManager = findPackManager();
                const bool         bDiskDomain  = assetPaths.isMountedDiskDomainID( relativePath );
                if ( AssetIO::getContentSource() == ContentSource::Source || bDiskDomain )
                {
                    // 패치 팩(모드의 덮어쓰기)은 낱개 파일 위에 선다(`PackManager::hasPatchFile`) — 팩만 읽는 구성은 아래 팩 우선순위가 이미 그렇다.
                    if ( pPackManager != nullptr && pPackManager->hasPatchPacks() )
                    {
                        const string patchedKey = PathUtil::normalizePath( relativePath ).str();
                        if ( pPackManager->hasPatchFile( patchedKey ) && readFromPack( *pPackManager, patchedKey, pOutOrigin ) )
                            return true;
                    }
                    const optional<DiskPath> looseFile     = assetPaths.findLooseFile( relativePath );
                    const bool               bHasLoosePath = looseFile.has_value() && looseFile->empty() == false;
                    if ( bHasLoosePath && getFileSource().isFile( *looseFile ) )
                    {
                        if ( pOutOrigin != nullptr )
                            *pOutOrigin = AssetReadOrigin::makeLooseFile( *looseFile );
                        return readFromDisk( *looseFile );
                    }
                }
                if ( bDiskDomain )
                    return false;

                // 마운트된 팩에서 O(1) 해시로 찾아 압축을 풀어 읽는다(엔진 밖이면 마운트된 팩이 없다)
                const string normalizedKey = PathUtil::normalizePath( relativePath ).str();
                return pPackManager != nullptr && readFromPack( *pPackManager, normalizedKey, pOutOrigin );
            }

            /** @brief `AssetIO::collectAssets` 의 몸통입니다(읽기 기록 앞). */
            [[nodiscard]] static ReadResult collectAssetsUnrecorded( const AssetID& folderID, string_view extension, vector<AssetID>& outListID )
            {
                const string_view relativeFolder = folderID.view();
                outListID.clear();
                const bool bNotAssetID = relativeFolder.empty() || PathUtil::isAbsolutePath( relativeFolder ) || PathUtil::hasParentComponent( relativeFolder );
                if ( bNotAssetID )
                {
                    SW_LOG_ERROR_ID( "AssetIO.CannotListAssetFolder", "Cannot list '%#' - an asset folder is a relative asset id without '..'", relativeFolder );
                    return ReadResult::Invalid;
                }
                const string      folder{ PathRules::trimTrailingSlashes( PathUtil::normalizeSeparators( relativeFolder ) ) };
                const AssetPaths& assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();

                // 찾는 순서는 읽기와 같다 — 낱개 파일을 허용하면 디스크가 먼저(같은 이름이면 그 표기가 남는다), 그다음 우선순위 순서의 팩.
                vector<string>     listCandidate;
                bool               bFolderFound = false;
                const PackManager* pPackManager = findPackManager();
                if ( AssetIO::getContentSource() == ContentSource::Source || assetPaths.isMountedDiskDomainID( folder ) )
                {
                    // 검색 순서의 모든 도메인 폴더를 합친다 — 팩 나열과 같은 합집합(같은 이름은 아래 정렬에서 앞선 표기가 남는다).
                    vector<DiskPath> listDiskFolder;
                    assetPaths.collectLooseFolders( folder, listDiskFolder );
                    for ( const DiskPath& diskFolder : listDiskFolder )
                    {
                        vector<DiskPath> listDiskFile;
                        if ( getFileSource().collectFiles( diskFolder, listDiskFile ) == false )
                        {
                            SW_LOG_ERROR_ID( "AssetIO.CannotListAssetFolder2", "Cannot list the asset folder '%#' (%#)", folder, diskFolder.str() );
                            return ReadResult::Invalid;
                        }
                        bFolderFound = true;
                        for ( const DiskPath& filePath : listDiskFile )
                        {
                            listCandidate.push_back( PathUtil::joinPath( folder, PathUtil::getFileNamePart( filePath.str() ) ) );
                        }
                    }
                }
                const size_t diskCount = listCandidate.size();
                if ( pPackManager != nullptr )
                    pPackManager->collectFolderEntries( folder, listCandidate );
                bFolderFound = bFolderFound || listCandidate.size() > diskCount;
                if ( bFolderFound == false )
                    return ReadResult::Missing;

                // (접은 열쇠, 표기) — 열쇠로 안정 정렬해 같은 열쇠의 첫 표기(디스크 · 높은 우선순위 팩)를 남긴다.
                vector<pair<AssetIDKey, string>> listKeyed;
                listKeyed.reserve( listCandidate.size() );
                for ( string& path : listCandidate )
                {
                    const bool bSkip = ( extension.empty() == false && StringUtil::endsWith( path, extension, TextCase::IgnoreCase ) == false ) || assetPaths.isExcludedForHost( path );
                    if ( bSkip == false )
                        listKeyed.emplace_back( AssetIDKey( path ), std::move( path ) );
                }
                VectorUtil::sort<SortStability::Stable>( listKeyed, []( const pair<AssetIDKey, string>& lhs, const pair<AssetIDKey, string>& rhs )
                { return lhs.first < rhs.first; } );
                for ( size_t index = 0; index < listKeyed.size(); ++index )
                {
                    if ( index == 0 || listKeyed[index].first != listKeyed[index - 1].first )
                        outListID.emplace_back( listKeyed[index].second );
                }
                return ReadResult::Read;
            }
        };
    } // namespace

    ContentSource AssetIO::getContentSource()
    {
        const PackManager* pPackManager = AssetIOInternal::findPackManager();
        return pPackManager != nullptr ? pPackManager->getContentSource() : kBuildContentSource;
    }

    bool AssetIO::usesSource()
    {
        return getContentSource() == ContentSource::Source || CookJob::isInsideJob();
    }

    bool AssetIO::readTextAsset( const AssetID& id, string& outText, AssetReadOrigin* pOutOrigin, uint64* pOutContentHash )
    {
        const string_view relativePath = id.view();
        vector<uint8>     bytes; // 해시와 쿠킹 입력은 파일의 바이트로 센다. BOM 을 뗀 글로 세면 디스크 해시(`ContentHash::computeFile`)와 어긋난다
        SW_DEV_CALL( _gameplayRead, onSyncReadStarted() );
        const bool bRead = AssetIOInternal::readAssetCommon(
            relativePath, pOutOrigin,
            [&bytes]( const DiskPath& absPath )
        { return AssetIOInternal::getFileSource().readFile( absPath, ByteRange::whole(), bytes ); },
            [&bytes]( const PackManager& packManager, string_view key, AssetReadOrigin* pOutPackOrigin )
        { return packManager.readFile( key, ByteRange::whole(), bytes, pOutPackOrigin ); } );
        SW_DEV_CALL( _gameplayRead, onSyncReadFinished( relativePath ) );
        // 쿠킹 작업 안의 읽기는 그 작업의 입력이다. 쿠킹 세션 안인데 작업 밖이면 기록이 빠지므로 읽기가 실패한다(`CookJob`).
        if ( bRead == false )
        {
            AssetIOInternal::recordPresence( id, false );
            return false;
        }
        StringUtil::assignTextWithoutBom( outText, bytes );
        return AssetIOInternal::recordContent( id, bytes, pOutContentHash );
    }

    bool AssetIO::readTextAssetOrLog( const AssetID& id, const utf8* pWhat, string& outText )
    {
        if ( readTextAsset( id, outText ) )
            return true;
        SW_LOG_ERROR_ID( "AssetIO.TextAssetUnreadable", "%# '%#' 를 읽지 못했다", pWhat, id.view() );
        return false;
    }

    bool AssetIO::readTextFile( const DiskPath& filePath, string& outText )
    {
        vector<uint8> bytes; // 기록은 BOM 을 떼기 전 바이트로 한다(`readTextAsset` 와 같다)
        if ( AssetIOInternal::readDiskFile( filePath, bytes ) == false )
            return false;
        StringUtil::assignTextWithoutBom( outText, bytes );
        return true;
    }

    bool AssetIO::readBinaryFile( const AbsolutePath& filePath, vector<uint8>& outBytes )
    {
        return AssetIOInternal::readDiskFile( filePath, outBytes );
    }

    bool AssetIO::readBinaryAsset( const AssetID& id, ByteRange range, vector<uint8>& outBytes )
    {
        const bool bWhole = range.isWhole();
        if ( bWhole == false && CookJob::isInsideJob() )
        {
            SW_LOG_ERROR_ID( "AssetIO.RangeReadDuringCooking", "'%#' was read by range during cooking - a range cannot be recorded as a cook input; cookers read whole files", id.view() );
            outBytes.clear();
            return false;
        }
        SW_DEV_CALL( _gameplayRead, onSyncReadStarted() );
        const bool bRead = AssetIOInternal::readAssetCommon(
            id.view(), nullptr,
            [&outBytes, range]( const DiskPath& absPath )
        { return AssetIOInternal::getFileSource().readFile( absPath, range, outBytes ); },
            [&outBytes, range]( const PackManager& packManager, string_view key, AssetReadOrigin* )
        { return packManager.readFile( key, range, outBytes ); } );
        SW_DEV_CALL( _gameplayRead, onSyncReadFinished( id.view() ) );
        if ( bRead == false )
        {
            outBytes.clear();
            if ( bWhole )
                AssetIOInternal::recordPresence( id, false );
            else
                AssetReadTrace::recordUntracked(); // 없는 것과 구간이 파일 끝을 넘은 것을 가르지 못한다
            return false;
        }
        // 구간은 내용 해시를 만들 수 없다(쿠킹 기록과 같은 까닭) — 구간을 읽은 결과는 다시 대조하지 못한다.
        if ( bWhole == false )
        {
            AssetReadTrace::recordUntracked();
            return true;
        }
        return AssetIOInternal::recordContent( id, outBytes, nullptr );
    }

    bool AssetIO::readBinaryAssetBytes( const AssetID& id, const utf8* pWhat, vector<uint8>& outBytes )
    {
        if ( readBinaryAsset( id, ByteRange::whole(), outBytes ) )
            return true;
        if ( pWhat != nullptr )
            SW_LOG_ERROR_ID( "AssetIO.BinaryAssetUnreadable", "%# '%#' 를 읽지 못했다", pWhat, id.view() );
        return false;
    }

    Error AssetIO::makeUnreadableBinaryError( const AssetID& id, const utf8* pWhat )
    {
        Error error{ Error::Type::NotFound, "바이너리 에셋을 읽지 못했다" };
        if ( pWhat != nullptr )
            error.appendDetail( pWhat ).appendDetail( " " );
        error.appendDetail( id.view() );
        return error;
    }

    AsyncReadHandle AssetIO::readBinaryAssetAsync( const AssetID& id, ByteRange range, Priority priority, const AssetReadCompleteDelegate& onComplete )
    {
        const string_view     relativePath = id.view();
        AsyncFileIOSubsystem& io           = engine::EngineScopeUtil::getSubsystem<AsyncFileIOSubsystem>();
        AsyncReadHandle       handle;
        // 완료가 다른 스레드에서 오므로 쿠킹 작업의 입력으로 기록할 수 없다 — 쿠킹 중이면 걸지 않는다.
        if ( CookJob::allowAsyncRead( id ) == false )
            return handle;
        AssetReadTrace::recordUntracked(); // 같은 까닭으로 읽기 기록도 내용을 받지 못한다
        // 찾는 순서는 동기 읽기와 같은 함수 하나다 — 두 벌이면 한쪽만 고쳐 동기와 비동기가 다른 파일을 읽는다.
        (void)AssetIOInternal::readAssetCommon(
            relativePath, nullptr,
            [&io, &handle, range, priority, &onComplete]( const DiskPath& absPath )
        {
            // 받은 완료(델리게이트 64 B)는 캡처에 담지 못해 요청과 같이 사는 공유 칸에 둔다(요청마다 한 번, 요청이 이미 할당한다).
            handle = AssetIOInternal::getFileSource().readAsync( io, absPath, range, priority,
                                                                 SW_DELEGATE_LAMBDA( AsyncReadCompleteDelegate, [pOnComplete = make_shared<const AssetReadCompleteDelegate>( onComplete )]( AsyncReadResult& result )
            {
                if ( pOnComplete->isBound() )
                    ( *pOnComplete )( result.hasSucceeded(), result._bytes );
            } ) );
            return handle.isValid();
        },
            [&io, &handle, range, priority, &onComplete]( const PackManager& packManager, string_view key, AssetReadOrigin* )
        {
            handle = packManager.readAsync( io, key, range, priority, onComplete );
            return handle.isValid();
        } );
        return handle;
    }

    optional<uint64> AssetIO::findAssetSize( const AssetID& id )
    {
        optional<uint64> size;
        // 찾았는지는 `size` 가 말한다.
        (void)AssetIOInternal::readAssetCommon(
            id.view(), nullptr,
            [&size]( const DiskPath& absPath )
        {
            const AsyncFileHandle file = AssetIOInternal::getFileSource().open( absPath );
            if ( file.isValid() == false )
                return false;
            size = file.getSize();
            return true;
        },
            [&size]( const PackManager& packManager, string_view key, AssetReadOrigin* )
        {
            size = packManager.findFileSize( key );
            return size.has_value();
        } );
        AssetReadTrace::recordUntracked(); // 크기는 내용에 달렸는데 내용을 읽지 않았다
        return size;
    }

    optional<uint64> AssetIO::findContentHash( const AssetID& id )
    {
        optional<uint64> contentHash;
        // 찾았는지는 `contentHash` 가 말한다.
        (void)AssetIOInternal::readAssetCommon(
            id.view(), nullptr,
            [&contentHash]( const DiskPath& absPath )
        {
            // 도장이 그대로면 파일을 열지 않는다. 캐시가 없는 호스트와 디스크가 아닌 파일 원천(캐시가 그 경로를 열지 못한다)은 바이트를 읽어 센다.
            ContentHashCacheSubsystem* const pHashCache = engine::EngineScopeUtil::findSubsystem<ContentHashCacheSubsystem>();
            if ( pHashCache != nullptr )
            {
                const expected<uint64> cachedHash = pHashCache->loadFileHash( absPath );
                if ( cachedHash.has_value() )
                {
                    contentHash = *cachedHash;
                    return true;
                }
            }
            vector<uint8> bytes;
            if ( AssetIOInternal::getFileSource().readFile( absPath, ByteRange::whole(), bytes ) == false )
                return false;
            contentHash = ContentHash::computeBytesHash( bytes );
            return true;
        },
            [&contentHash]( const PackManager& packManager, string_view key, AssetReadOrigin* )
        {
            vector<uint8> bytes;
            SW_DEV_CALL( _gameplayRead, onSyncReadStarted() ); // 팩은 바이트를 다 읽어야 해시를 안다. 낱개 파일은 도장만 본다
            const bool bRead = packManager.readFile( key, ByteRange::whole(), bytes );
            SW_DEV_CALL( _gameplayRead, onSyncReadFinished( key ) );
            if ( bRead == false )
                return false;
            contentHash = ContentHash::computeBytesHash( bytes );
            return true;
        } );
        return contentHash;
    }

    bool AssetIO::hasAsset( const AssetID& id )
    {
        // 찾는 규칙은 읽기와 같은 한 곳(`readAssetCommon`)이다. 낱개 파일은 찾았으면 있음(파일만, 폴더는 아니다), 팩은 항목이 있으면 있음이다.
        const bool bFound = AssetIOInternal::readAssetCommon(
            id.view(), nullptr, []( const DiskPath& )
        { return true; }, []( const PackManager& packManager, string_view key, AssetReadOrigin* )
        { return packManager.hasFile( key ); } );
        AssetIOInternal::recordPresence( id, bFound ); // 층 파일처럼 있을 때만 읽는 에셋이 나중에 생기면 다시 굽는다
        return bFound;
    }

    ReadResult AssetIO::collectAssets( const AssetID& folderID, string_view extension, vector<AssetID>& outListID )
    {
        const ReadResult listing = AssetIOInternal::collectAssetsUnrecorded( folderID, extension, outListID );
        AssetReadTrace::recordListing( folderID, extension, listing, outListID ); // 파일이 생기거나 사라지면 나열에 기댄 결과가 달라진다
        return listing;
    }
} // namespace sw
