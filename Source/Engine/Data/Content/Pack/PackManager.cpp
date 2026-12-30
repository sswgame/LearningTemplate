#include "pch.h"

#include "Engine/Data/Content/Pack/PackManager.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/expected.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Content/AssetSearchOrder.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct PackManagerInternal
        {
            /**
             * @brief 팩 @p mounted 가 도메인 팩이고 @p relativePath 가 그 마운트 도메인 아래(`<도메인>/…`)면 도메인을 뗀 나머지, 아니면 빈 글입니다.
             * @details 도메인은 팩이 적은 마운트 도메인 그대로 맞춘다(이름 목록이 필요 없다).
             */
            [[nodiscard]] static string_view findPathInDomainPack( const PackManager::MountedPack& mounted, string_view relativePath )
            {
                return mounted._domainName.empty() ? string_view{} : AssetPaths::findUnderDomain( relativePath, mounted._domainName );
            }

            /** @brief @p relativePath 를 전체 키 그대로 찾아야 하면 true 입니다 — 마운트된 도메인 팩 아래의 키다. */
            [[nodiscard]] static bool isFullKey( const vector<PackManager::MountedPack>& listMountedPack, string_view relativePath )
            {
                return ContainerUtil::containsIf( listMountedPack, [relativePath]( const PackManager::MountedPack& mounted )
                { return findPathInDomainPack( mounted, relativePath ).empty() == false; } );
            }

            /**
             * @brief 전체 경로 해시 @p pathHash 를 지운 패치 팩 중 가장 우선순위가 높은 것의 인덱스입니다. 지운 팩이 없으면 비어 있습니다.
             * @details 그 인덱스보다 앞(우선순위가 높은) 팩만 그 경로를 줄 수 있다 — 패치보다 아래 팩의 같은 경로는 없는 것이다.
             */
            [[nodiscard]] static optional<size_t> findRemovingPackIndex( const vector<PackManager::MountedPack>& listMountedPack, uint64 pathHash )
            {
                return VectorUtil::findIndexIf( listMountedPack, [pathHash]( const PackManager::MountedPack& pack )
                { return std::binary_search( pack._listRemovedPathHash.begin(), pack._listRemovedPathHash.end(), pathHash ); } );
            }

            /** @brief @p pathHash 를 줄 수 있는 팩의 끝(그 앞 팩만 줄 수 있다)입니다. 지운 패치가 없으면 모든 팩이 줄 수 있다. */
            static size_t computeProvidingPackLimit( const vector<PackManager::MountedPack>& listMountedPack, uint64 pathHash )
            {
                const optional<size_t> removingIndex = findRemovingPackIndex( listMountedPack, pathHash );
                return removingIndex.has_value() ? *removingIndex : listMountedPack.size();
            }

            /** @brief @p packIndex 번째 팩의 @p pathHash 를 더 높은 패치가 지우지 않았으면 true 입니다. */
            static bool isPathVisibleInPack( const vector<PackManager::MountedPack>& listMountedPack, uint64 pathHash, size_t packIndex )
            {
                return packIndex < computeProvidingPackLimit( listMountedPack, pathHash );
            }

            /**
             * @brief 전체 경로 @p relativePath 를 그대로 가진 팩 중 @p acceptPack 이 받는 것마다 `visit( mounted, pathHash, relativePath )` 을 부릅니다(우선순위 순).
             * @details 더 높은 패치가 지운 경로는 그 아래에서 찾지 않습니다. 방문자가 true 를 반환하면 멈추고 true 입니다. 잠금은 부르는 쪽이 쥡니다.
             */
            template <typename FAcceptPack, typename VisitFn>
            static bool visitFullKeyEntries( const vector<PackManager::MountedPack>& listMountedPack, string_view relativePath, const FAcceptPack& acceptPack, VisitFn&& visit )
            {
                const uint64 pathHash  = PackReader::makePathHash( relativePath );
                const size_t packLimit = computeProvidingPackLimit( listMountedPack, pathHash );
                for ( size_t packIndex = 0; packIndex < packLimit; ++packIndex )
                {
                    const PackManager::MountedPack& mounted  = listMountedPack[packIndex];
                    const bool                      bHasFile = mounted._pReader != nullptr && acceptPack( mounted ) && mounted._pReader->hasFile( pathHash );
                    if ( bHasFile && visit( mounted, pathHash, relativePath ) )
                        return true;
                }
                return false;
            }

            /**
             * @brief 경로를 가진 팩을 찾아 `visit( mounted, pathHash, pathInPack )` 을 부릅니다. 방문자가 true 를 반환하면 멈춥니다.
             * @details 두 단계입니다. 전체 경로의 해시로 모든 팩을 보고(산출물은 이 단계에서 맞는다), 그다음 경로가 마운트 도메인으로 시작하면(`engine/…`) 그 도메인 팩에서
             *          나머지 경로로 봅니다. `hasFile` · `readFile` · `readTextFile` 이 함께 씁니다. 잠금은 부르는 쪽이 쥡니다.
             * @return 방문자가 true 를 반환한 적이 있으면 true 입니다.
             */
            template <typename VisitFn>
            static bool visitPacksWithFullKey( const vector<PackManager::MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                if ( visitFullKeyEntries( listMountedPack, relativePath, []( const PackManager::MountedPack& )
                { return true; }, visit ) )
                    return true;

                const size_t packLimit = computeProvidingPackLimit( listMountedPack, PackReader::makePathHash( relativePath ) );
                for ( size_t packIndex = 0; packIndex < packLimit; ++packIndex )
                {
                    const PackManager::MountedPack& mounted = listMountedPack[packIndex];
                    const string_view               subPath = findPathInDomainPack( mounted, relativePath );
                    if ( mounted._pReader == nullptr || subPath.empty() )
                        continue;
                    const uint64 subHash = PackReader::makePathHash( subPath );
                    if ( mounted._pReader->hasFile( subHash ) && visit( mounted, subHash, subPath ) )
                        return true;
                }
                return false;
            }

            /** @brief 도메인 없는 팩(패치 팩)의 수입니다. 잠금은 부르는 쪽이 쥡니다. */
            static uint32 countPatchPacks( const vector<PackManager::MountedPack>& listMountedPack )
            {
                uint32 count = 0;
                for ( const PackManager::MountedPack& mounted : listMountedPack )
                {
                    if ( mounted._domainName.empty() && mounted._pReader != nullptr )
                        ++count;
                }
                return count;
            }

            /**
             * @brief 패치 팩(도메인 없음)만 전체 경로 @p relativePath 로 찾아 `visit` 을 부릅니다. 더 높은 패치가 지운 경로는 그 아래에서 찾지 않습니다. 잠금은 부르는 쪽이 쥡니다.
             */
            template <typename VisitFn>
            static bool visitPatchPacksWithFullKey( const vector<PackManager::MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                return visitFullKeyEntries( listMountedPack, relativePath, []( const PackManager::MountedPack& mounted )
                { return mounted._domainName.empty(); }, visit );
            }

            /** @brief 항목 끝까지가 아닌 범위 읽기가 4 GB 를 넘지 않으면 true 입니다. 넘으면 오류를 남깁니다(항목 원본 크기는 32 비트라 끝까지 읽기는 넘을 수 없다). */
            static bool validateRangeSize( string_view relativePath, const ByteRange& range )
            {
                if ( range._size == ByteRange::kToEnd || range._size <= UINT32_MAX )
                    return true;
                SW_LOG_ERROR_ID( "PackManager.RangeReadTooLarge", "Pack range read of '%#' asks %# bytes - a range is at most 4 GB", relativePath, range._size );
                return false;
            }

            /**
             * @brief 경로를 가진 팩을 찾아 `visit( mounted, pathHash, pathInPack )` 을 부릅니다. 방문자가 true 를 반환하면 멈춥니다. 잠금은 부르는 쪽이 쥡니다.
             * @details 도메인이 붙은 키(`engine/…` · `game/…`)는 그대로 찾는다(`visitPacksWithFullKey`). 도메인 없는 키(`textures/x.dds`)는 도메인 팩의 우선순위 순서로
             *          `<도메인>/<키>` 전체 키를 만들어 같은 규칙으로 찾는다 - 그래야 패치 팩(전체 경로로 담는다)의 교체와 지움 목록이 도메인 없는 읽기에도 보인다.
             *          예전에는 도메인 없는 키가 도메인 팩의 도메인을 뗀 항목에 바로 맞아, 패치가 바꾸거나 지운 파일을 옛 것으로 읽었다.
             *          방문자가 받는 `pathInPack` 은 이 호출 안에서만 유효하다(만든 키를 가리킬 수 있다).
             */
            template <typename VisitFn>
            static bool visitPacksWithFile( const vector<PackManager::MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                if ( isFullKey( listMountedPack, relativePath ) )
                    return visitPacksWithFullKey( listMountedPack, relativePath, visit );
                // 붙은 도메인 팩이 없는 도메인의 키(`mods/<id>/…`, 소스 구성의 `game/…`)는 패치 팩(전체 경로로 담는다)에서 그대로 찾는다.
                // 예전에는 이 키가 도메인 없는 키로만 다뤄져 도메인 팩이 하나도 없으면 패치 팩의 항목을 찾지 못했다. 도메인 팩은 보지 않는다 — 그 항목은 도메인을 뗀 경로라
                // 도메인 없는 키가 다른 도메인의 항목에 맞는다.
                if ( visitPatchPacksWithFullKey( listMountedPack, relativePath, visit ) )
                    return true;
                // 도메인 없는 키 - 도메인 팩마다(우선순위 순, 한 도메인 한 번) 전체 키로 찾는다.
                // 찾기마다 도메인 목록을 만들지 않는다(`_vfsMutex` 아래다). 팩은 수십 개라 앞 팩을 다시 훑는 것이 싸다.
                for ( auto it = listMountedPack.begin(); it != listMountedPack.end(); ++it )
                {
                    const string& domain      = it->_domainName;
                    const bool    bDomainPack = domain.empty() == false && it->_pReader != nullptr;
                    if ( bDomainPack == false )
                        continue; // 패치 팩(도메인 없음)은 전체 키 찾기에서 본다
                    const bool bTried = std::any_of( listMountedPack.begin(), it, [&domain]( const PackManager::MountedPack& earlier )
                    { return earlier._pReader != nullptr && earlier._domainName == domain; } );
                    if ( bTried )
                        continue;
                    const string fullKey = PathUtil::joinPath( domain, relativePath );
                    if ( visitPacksWithFullKey( listMountedPack, fullKey, visit ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    bool PackManager::FolderScan::readFolder( const IContentFileSource& source, const AbsolutePath& packsFolder, FolderScan& outScan )
    {
        outScan = FolderScan{};
        if ( packsFolder.empty() || source.isFolder( packsFolder ) == false )
            return false;

        // 일부 팩만 마운트하면 빠진 팩의 파일이 아래 팩 판으로 조용히 바뀐다. 다 훑지 못하면 아무것도 마운트하지 않는다.
        vector<DiskPath> listRootFile;
        bool             bListed = source.collectFiles( packsFolder, listRootFile );
        for ( const string& folder : AssetPaths::collectReferenceDomains() )
        {
            const AbsolutePath domainFolder = packsFolder.join( folder );
            if ( bListed && source.isFolder( domainFolder ) )
                bListed = source.collectFiles( domainFolder, outScan._listDomainFile );
        }
        if ( bListed == false )
        {
            SW_LOG_ERROR_ID( "PackManager.PackFolderCouldNot", "Pack folder '%#' could not be listed completely - no pack is mounted", packsFolder.str() );
            return false;
        }
        if ( outScan._listDomainFile.empty() )
            return false;
        outScan._packsFolder = packsFolder;

        // 패치 목록을 하나라도 못 읽으면 설치본이 어느 판인지 모르므로 아무것도 마운트하지 않는다.
        for ( const DiskPath& candidatePath : listRootFile )
        {
            const string& candidate = candidatePath.str();
            if ( StringUtil::endsWith( candidate, PackPatchManifest::kExtension, TextCase::IgnoreCase ) )
            {
                vector<uint8> bytes;
                if ( source.readFile( candidatePath, ByteRange::whole(), bytes ) == false )
                {
                    SW_LOG_ERROR_ID( "PackManager.PackPatchManifestCould", "Pack patch manifest could not be read: %#", candidate );
                    return false;
                }
                PackPatchManifest manifest;
                if ( manifest.readFromBytes( bytes.data(), bytes.size(), candidate ) == false )
                    return false;
                outScan._listPatchManifest.push_back( std::move( manifest ) );
            }
        }
        if ( outScan._listPatchManifest.empty() )
            return true;

        // 패치가 있을 때만 설치된 빌드를 묻는다. 파일이 없으면 비워 두고, 패치를 얹는 마운트가 오류로 멈춘다(`PackManager::mountPackFolder`).
        const DiskPath recordPath = packsFolder.join( PackBuildRecord::kFileName );
        if ( source.isFile( recordPath ) == false )
            return true;
        vector<uint8>   recordBytes;
        PackBuildRecord record;
        if ( source.readFile( recordPath, ByteRange::whole(), recordBytes ) == false || record.readFromBytes( recordBytes.data(), recordBytes.size(), recordPath.str() ) == false )
            return false;
        outScan._installedBuild = std::move( record );
        return true;
    }

    PackManager::PackManager( const IContentFileSource& fileSource )
        : _fileSource{ fileSource }
        , _vfsMutex{}
        , _listMountedPack{}
        , _dlcValidator{}
        , _contentSource{ kBuildContentSource }
        , _patchPackCount{ 0 }
        , _patchTrust{ SW_DELEGATE_METHOD( Delegate<void()>, &PackManager::releaseDigestProviders, this ) }
        , _chunkManifest{}
        , _packsFolder{}
    {
    }

    PackManager::~PackManager()
    {
        unmountAll();
    }

    bool PackManager::tryGetSiblingOverlapLocked( const DiskPath& packPath, const string& mountDomain, const vector<uint64>& listPathHash, DiskPath& outSiblingPath, uint64& outPathHash ) const
    {
        if ( mountDomain.empty() )
            return false; // 패치 팩은 형제가 아니다 — 뒤가 이긴다
        for ( const MountedPack& mounted : _listMountedPack )
        {
            // 같은 파일을 다시 붙이는 것은 형제가 아니다(앞 마운트를 바꿔 끼운다).
            const bool bSibling = mounted._pReader != nullptr && mounted._domainName == mountDomain && mounted._pReader->isPackPath( packPath ) == false;
            if ( bSibling == false )
                continue;
            for ( const uint64 pathHash : listPathHash )
            {
                if ( mounted._pReader->hasFile( pathHash ) )
                {
                    outSiblingPath = mounted._pReader->getPackPath();
                    outPathHash    = pathHash;
                    return true;
                }
            }
        }
        return false;
    }

    bool PackManager::mountPack( const DiskPath& packFilePath, int32 priority )
    {
        return mountReader( packFilePath, priority, vector<uint64>{}, false, nullptr );
    }

    bool PackManager::isInstalledPackPath( const DiskPath& packPath ) const
    {
        const DiskPath folder = packPath.getParent();
        if ( folder.isSamePath( _packsFolder ) || folder.isSamePath( _packsFolder.join( PackFolderLayout::kChunkFolder ) ) )
            return true;
        const vector<string> listDomainFolder = AssetPaths::collectReferenceDomains();
        return ContainerUtil::containsIf( listDomainFolder, [this, &folder]( const string& domainFolder )
        { return folder.isSamePath( _packsFolder.join( domainFolder ) ); } );
    }

    bool PackManager::mountChunkPack( string_view packFileName )
    {
        const PackChunkPackFile* pPack = _chunkManifest.findPackFile( packFileName );
        if ( pPack == nullptr )
        {
            SW_LOG_ERROR_ID( "PackManager.ChunkPackNotListed", "Chunk pack '%#' is not in the chunk manifest - not mounted", packFileName );
            return false;
        }
        const AbsolutePath packPath = makeChunkPackPath( pPack->_fileName );
        // 신뢰 상태는 사본으로 본다(`verifyPatchSignatures` 와 같은 규칙). 제공자가 내려간 뒤에는 서명 채널의 청크를 신뢰 없이 붙이지 않는다.
        const PatchTrustWatch::State state = _patchTrust.getState();
        if ( state._bRetired == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "PackManager.ChunkTrustProviderRetired", "Chunk pack '%#' cannot be checked - the crypto provider is gone", packPath.str() );
            return false;
        }
        if ( state._trust.has_value() == false )
            return mountPack( packPath );
        const PackIndexTrust indexTrust{ state._trust->getProvider(), pPack->_indexSHA256 };
        return mountReader( packPath, 0, vector<uint64>{}, false, &indexTrust );
    }

    bool PackManager::mountPatchPack( const DiskPath& packFilePath, int32 priority, const vector<string>& listRemovedPath, const PackIndexTrust* pTrust )
    {
        vector<uint64> listRemovedPathHash;
        listRemovedPathHash.reserve( listRemovedPath.size() );
        for ( const string& removedPath : listRemovedPath )
        {
            listRemovedPathHash.push_back( PackReader::makePathHash( removedPath ) );
        }
        VectorUtil::sort( listRemovedPathHash );
        return mountReader( packFilePath, priority, std::move( listRemovedPathHash ), true, pTrust );
    }

    bool PackManager::mountReader( const DiskPath& packFilePath, int32 priority, vector<uint64> listRemovedPathHash, const bool bPatch, const PackIndexTrust* pTrust )
    {
        if ( packFilePath.empty() )
            return false;

        // 리더가 제공자를 쥐기 전에 구독한다. 연 뒤에 구독하면 그 사이 내려간 제공자를 리더가 계속 쥔다.
        if ( pTrust != nullptr && _patchTrust.follow( pTrust->getProvider() ) == false )
            return false;
        shared_ptr<PackReader> pReader = sw::make_shared<PackReader>();
        if ( pReader->open( _fileSource, packFilePath, pTrust ) == false )
        {
            SW_LOG_ERROR_ID( "PackManager.FailedOpenMountPack", "Failed to open and mount pack: %#", packFilePath.str() );
            return false;
        }
        // 도메인은 팩이 적은 것이다(파일 이름 추측 아님). 도메인 팩은 도메인이, 패치 팩은 없어야 한다 - 항목 경로의 뜻이 다르다.
        string mountDomain = pReader->getMountDomain();
        if ( mountDomain.empty() != bPatch )
        {
            SW_LOG_ERROR_ID( "Pack.MountDomainMismatch", "Pack %# has mount domain '%#' but is mounted as a %# pack - domain packs name their domain, patch packs have none", packFilePath.str(), mountDomain,
                             bPatch ? "patch" : "domain" );
            return false;
        }

        // 패치 팩은 도메인이 없어 덮을 차례를 스스로 말하지 못한다 — 패치 사슬 · 모드 순서를 아는 쪽이 밝힌다(`mountPatchChain` · `ModSession`).
        if ( bPatch && priority <= 0 )
        {
            SW_LOG_ERROR_ID( "Pack.PatchNoPriority", "Patch pack %# needs an explicit priority above the packs it covers (its file name does not set one) - not mounted", packFilePath.str() );
            return false;
        }
        // 도메인 팩의 기본 차례는 팩 헤더 칸이다(쿠커가 설정의 검색 차례로 적는다 — `AssetSearchOrder`). 파일 이름 · 도메인 이름으로 짐작하지 않는다.
        const int32 effectivePriority = priority > 0 ? priority : pReader->getHeader()._mountPriority;
        if ( effectivePriority <= 0 )
        {
            SW_LOG_ERROR_ID( "Pack.NoPriority", "Pack %# (domain '%#') has no mount priority - list the domain in EngineConfig.json _listAssetSearchPriority and cook it again, or mount it with a priority",
                             packFilePath.str(), mountDomain );
            return false;
        }

        // DLC 소유권을 확인한다. 확인할 수단(소유권 검사기)이 없으면 붙이지 않는다 — 예전에는 검사기가 없으면 통과해, 유료 DLC 팩이 누구에게나 붙었다.
        const uint32 dlcAppID = pReader->getDLCAppID();
        if ( dlcAppID > 0 )
        {
            DLCEntitlementDelegate dlcValidator;
            {
                scoped_lock<mutex> lock{ _vfsMutex };
                dlcValidator = _dlcValidator;
            }
            if ( dlcValidator.isBound() == false )
            {
                SW_LOG_ERROR_ID( "PackManager.NoDLCValidator", "DLC pack %# (DLC AppID %#) needs an entitlement validator (setDLCEntitlementValidator) - not mounted", packFilePath.str(), dlcAppID );
                return false;
            }
            if ( dlcValidator( dlcAppID ) == false )
            {
                SW_LOG_INFO_ID( "PackManager.DLCPackNotOwned", "DLC 팩 %# 은 붙이지 않는다 - 이 플레이어는 DLC AppID %# 을 사지 않았다", packFilePath.str(), dlcAppID ); // 본편만 산 플레이어의 정상 상태다
                return false;
            }
        }

        // 같은 도메인의 형제 팩(나눈 팩 · 청크)은 항목이 겹치지 않는다 — 겹치면 어느 쪽이 이길지 조용히 정하지 않고 거절한다(뒤가 이기는 것은 패치뿐이다).
        // 검사와 붙이기는 같은 잠금 안이다 — 두 형제를 동시에 붙여도 서로를 놓치지 않는다. 경로 해시는 잠금 밖에서 모으고, 로그는 잠금을 놓은 뒤 쓴다.
        vector<uint64> listPathHash;
        if ( mountDomain.empty() == false )
            pReader->collectPathHashes( listPathHash );
        DiskPath               overlapSiblingPath;
        uint64                 overlapPathHash = 0;
        shared_ptr<PackReader> pReplaced; // 바꿔 끼운 앞 리더. 모든 파일 찾기가 지나는 잠금 안에서 마지막 참조를 놓지 않는다(`unmountPack` 과 같은 까닭)
        {
            unique_lock<mutex> lock{ _vfsMutex };
            if ( tryGetSiblingOverlapLocked( packFilePath, mountDomain, listPathHash, overlapSiblingPath, overlapPathHash ) )
            {
                lock.unlock();
                PackReader::FileEntry entry;
                (void)pReader->tryGetFileEntry( overlapPathHash, entry );
                SW_LOG_ERROR_ID( "PackManager.SiblingPacksOverlap", "Pack %# and %# both hold '%#' in domain '%#' - sibling packs of a domain must not overlap (cook the packs again)",
                                 packFilePath.str(), overlapSiblingPath.str(), entry._relativePath, mountDomain );
                return false;
            }

            // 여는 사이 제공자가 내려갔으면 붙이지 않는다. 그 알림은 목록에 없던 이 리더를 비우지 못했다.
            if ( pTrust != nullptr && _patchTrust.isFollowing( pTrust->getProvider() ) == false )
            {
                lock.unlock();
                SW_LOG_ERROR_ID( "PackManager.TrustProviderRetiredWhileOpening", "Pack %# was opened while its crypto provider went away - not mounted", packFilePath.str() );
                return false;
            }

            // 이미 마운트되어 있으면 이전 팩을 뺀다
            for ( auto it = _listMountedPack.begin(); it != _listMountedPack.end(); ++it )
            {
                if ( it->_pReader != nullptr && it->_pReader->isPackPath( packFilePath ) )
                {
                    pReplaced = std::move( it->_pReader );
                    _listMountedPack.erase( it );
                    break;
                }
            }

            MountedPack mounted{};
            mounted._domainName          = std::move( mountDomain );
            mounted._priority            = effectivePriority;
            mounted._pReader             = std::move( pReader );
            mounted._listRemovedPathHash = std::move( listRemovedPathHash );

            _listMountedPack.push_back( std::move( mounted ) );

            // 우선순위 내림차순으로 정렬한다(높은 priority 가 앞)
            VectorUtil::sort<SortStability::Stable>( _listMountedPack, Descending<&MountedPack::_priority>{} );
            refreshPatchPackCount();
        }
        pReplaced.reset(); // 다른 읽기가 쥐고 있지 않으면 여기서(잠금 밖) 닫히고 찾기 표가 풀린다. 쥔 읽기는 끝까지 앞 리더로 읽는다

        SW_LOG_INFO_ID( "PackManager.MountedPackPriority", "Mounted pack: %# (Priority: %#)", packFilePath.str(), effectivePriority );
        return true;
    }

    bool PackManager::unmountPack( const DiskPath& packFilePath )
    {
        if ( packFilePath.empty() )
            return false;

        shared_ptr<PackReader> pUnmounted;
        {
            scoped_lock<mutex> lock{ _vfsMutex };
            for ( auto it = _listMountedPack.begin(); it != _listMountedPack.end(); ++it )
            {
                if ( it->_pReader != nullptr && it->_pReader->isPackPath( packFilePath ) )
                {
                    pUnmounted = std::move( it->_pReader );
                    _listMountedPack.erase( it );
                    refreshPatchPackCount();
                    break;
                }
            }
        }
        if ( pUnmounted == nullptr )
            return false;
        // 파일을 닫고 찾기 표(팩 항목 수만큼)를 푸는 일과 로그는 잠금을 놓은 뒤에 한다 — 모든 파일 찾기가 이 잠금을 지난다.
        pUnmounted->close();
        SW_LOG_INFO_ID( "PackManager.UnmountedPack", "Unmounted pack: %#", packFilePath.str() );
        return true;
    }

    void PackManager::unmountAll()
    {
        vector<MountedPack> listUnmounted; // 잠금을 놓은 뒤 닫고 푼다(`unmountPack`)
        {
            scoped_lock<mutex> lock{ _vfsMutex };
            listUnmounted.swap( _listMountedPack );
            refreshPatchPackCount();
        }
        for ( MountedPack& mounted : listUnmounted )
        {
            if ( mounted._pReader != nullptr )
                mounted._pReader->close();
        }
    }

    bool PackManager::hasFile( string_view relativePath ) const
    {
        if ( relativePath.empty() )
            return false;

        scoped_lock<mutex> lock{ _vfsMutex };
        return PackManagerInternal::visitPacksWithFile( _listMountedPack, relativePath,
                                                        []( const MountedPack&, uint64, string_view )
        { return true; } );
    }

    void PackManager::collectFolderEntries( string_view relativeFolder, vector<string>& outListPath ) const
    {
        if ( relativeFolder.empty() )
            return;

        scoped_lock<mutex> lock{ _vfsMutex };
        // 패치 팩이 지운 경로는 그 패치보다 아래 팩에서 나온 항목이면 뺀다(`visitPacksWithFile` 과 같은 규칙).
        vector<string> listPackEntry;
        for ( size_t packIndex = 0; packIndex < _listMountedPack.size(); ++packIndex )
        {
            const MountedPack& mounted = _listMountedPack[packIndex];
            if ( mounted._pReader == nullptr )
                continue;
            listPackEntry.clear();
            mounted._pReader->collectFolderEntries( relativeFolder, listPackEntry );
            for ( string& entryPath : listPackEntry )
            {
                if ( PackManagerInternal::isPathVisibleInPack( _listMountedPack, PackReader::makePathHash( entryPath ), packIndex ) )
                    outListPath.push_back( std::move( entryPath ) );
            }
        }

        // 도메인 팩은 도메인을 뗀 경로로 담겨 있다(`visitPacksWithFile` 의 둘째 단계와 같은 규칙).
        vector<string> listPathInPack;
        for ( size_t packIndex = 0; packIndex < _listMountedPack.size(); ++packIndex )
        {
            const MountedPack& mounted   = _listMountedPack[packIndex];
            const string_view  subFolder = PackManagerInternal::findPathInDomainPack( mounted, relativeFolder );
            if ( mounted._pReader == nullptr || subFolder.empty() )
                continue;
            listPathInPack.clear();
            mounted._pReader->collectFolderEntries( subFolder, listPathInPack );
            for ( const string& pathInPack : listPathInPack )
            {
                string fullPath = PathUtil::joinPath( mounted._domainName, pathInPack );
                if ( PackManagerInternal::isPathVisibleInPack( _listMountedPack, PackReader::makePathHash( fullPath ), packIndex ) )
                    outListPath.push_back( std::move( fullPath ) );
            }
        }
    }

    shared_ptr<PackReader> PackManager::findReaderWithFile( string_view relativePath, uint64& outPathHash, string& outPathInPack ) const
    {
        shared_ptr<PackReader> pFound;
        scoped_lock<mutex>     lock{ _vfsMutex };
        PackManagerInternal::visitPacksWithFile( _listMountedPack, relativePath,
                                                 [&]( const MountedPack& mounted, uint64 pathHash, string_view pathInPack )
        {
            pFound        = mounted._pReader;
            outPathHash   = pathHash;
            outPathInPack = string{ pathInPack }; // 만든 전체 키를 가리킬 수 있다 - 사본을 든다
            return true;
        } );
        return pFound;
    }

    bool PackManager::readFile( string_view relativePath, ByteRange range, vector<uint8>& outBytes, AssetReadOrigin* pOutOrigin ) const
    {
        if ( relativePath.empty() )
            return false;

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr || PackManagerInternal::validateRangeSize( relativePath, range ) == false )
            return false;
        if ( pReader->readFile( pathHash, range, outBytes ) == false )
            return false;
        if ( pOutOrigin != nullptr )
            *pOutOrigin = AssetReadOrigin::makePackEntry( pReader->getPackPath(), relativePath );
        return true;
    }

    bool PackManager::readTextFile( string_view relativePath, string& outText ) const
    {
        if ( relativePath.empty() )
            return false;

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        return pReader != nullptr && pReader->readTextFile( pathInPack, outText );
    }

    optional<uint64> PackManager::findFileSize( string_view relativePath ) const
    {
        if ( relativePath.empty() )
            return nullopt;
        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        return pReader != nullptr ? pReader->findFileSize( pathHash ) : nullopt;
    }

    AsyncReadHandle PackManager::readAsync( AsyncFileIOSubsystem& io, string_view relativePath, ByteRange range, Priority priority, const AssetReadCompleteDelegate& onComplete ) const
    {
        if ( relativePath.empty() )
            return AsyncReadHandle{};

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr || PackManagerInternal::validateRangeSize( relativePath, range ) == false )
            return AsyncReadHandle{};
        return pReader->readAsync( io, pathHash, range, priority, onComplete ); // 걸친 블록만 읽어 푼다(Blocks) · 저장 구간 그대로(Stored)
    }

    void PackManager::setDLCEntitlementValidator( DLCEntitlementDelegate validator )
    {
        scoped_lock<mutex> lock{ _vfsMutex };
        _dlcValidator = std::move( validator );
    }

    DLCEntitlementDelegate PackManager::makeStartupDLCValidator( BuildTarget hostTarget, vector<uint32> listOwnedAppID )
    {
        if ( hostTarget == BuildTarget::Server )
        {
            return SW_DELEGATE_LAMBDA( DLCEntitlementDelegate, []( uint32 /*appID*/ )
            { return true; } );
        }
        // 목록은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
        const shared_ptr<const vector<uint32>> pListOwnedAppID = sw::make_shared<const vector<uint32>>( std::move( listOwnedAppID ) );
        return SW_DELEGATE_LAMBDA( DLCEntitlementDelegate, [pListOwnedAppID]( uint32 appID )
        { return VectorUtil::contains( *pListOwnedAppID, appID ); } );
    }

    void PackManager::setContentSource( ContentSource source )
    {
        _contentSource.store( source, std::memory_order_relaxed );
    }

    ContentSource PackManager::getContentSource() const
    {
        return _contentSource.load( std::memory_order_relaxed );
    }

    bool PackManager::collectPatchPackTexts( string_view fileName, vector<string>& outListText, vector<string>& outListSource ) const
    {
        vector<shared_ptr<PackReader>> listReader;
        {
            scoped_lock<mutex> lock{ _vfsMutex };
            for ( auto it = _listMountedPack.rbegin(); it != _listMountedPack.rend(); ++it ) // 우선순위 내림차순 목록을 거꾸로 — 낮은 것부터
            {
                if ( it->_domainName.empty() && it->_pReader != nullptr )
                    listReader.push_back( it->_pReader );
            }
        }
        for ( const shared_ptr<PackReader>& pReader : listReader ) // 읽기는 잠금 밖에서(`findReaderWithFile` 과 같은 규칙)
        {
            if ( pReader->hasFile( fileName ) == false )
                continue;
            string text;
            if ( pReader->readTextFile( fileName, text ) == false )
                return false;
            outListText.push_back( std::move( text ) );
            outListSource.push_back( pReader->getPackPath().str() );
        }
        return true;
    }

    vector<string> PackManager::getMountedDomainsByPriority() const
    {
        scoped_lock<mutex> lock{ _vfsMutex };
        vector<string>     listDomain;
        // 목록은 우선순위 내림차순이다(`mountReader`) — 뒤에서부터 훑어 낮은 우선순위가 먼저다.
        for ( auto it = _listMountedPack.rbegin(); it != _listMountedPack.rend(); ++it )
        {
            if ( it->_domainName.empty() )
                continue;
            VectorUtil::addUnique( listDomain, it->_domainName );
        }
        return listDomain;
    }

    bool PackManager::hasPatchFile( string_view relativePath ) const
    {
        if ( relativePath.empty() || _patchPackCount.load( std::memory_order_acquire ) == 0 )
            return false;
        scoped_lock<mutex> lock{ _vfsMutex };
        return PackManagerInternal::visitPatchPacksWithFullKey( _listMountedPack, relativePath,
                                                                []( const MountedPack&, uint64, string_view )
        { return true; } );
    }

    int32 PackManager::getTopPriority() const
    {
        scoped_lock<mutex> lock{ _vfsMutex };
        return _listMountedPack.empty() ? 0 : _listMountedPack.front()._priority; // 우선순위 내림차순이다(`mountReader`)
    }

    void PackManager::refreshPatchPackCount()
    {
        _patchPackCount.store( PackManagerInternal::countPatchPacks( _listMountedPack ), std::memory_order_release );
    }

    expected<void> PackManager::mountPackFolder( const FolderScan& scan )
    {
        // 도메인 폴더의 팩만 마운트한다. `chunks/` 의 팩은 씬을 열 때(`PackChunkLoader`), 팩 폴더 바로 아래의 패치 팩은 지움 목록과 함께 사슬 순서로 마운트한다.
        const vector<PackPatchManifest>& listManifest = scan._listPatchManifest;
        vector<DiskPath>                 listMountedPath;
        for ( const DiskPath& candidatePath : scan._listDomainFile )
        {
            if ( PathUtil::hasAnyExtension( candidatePath.str(), { ".pack", ".swpk" } ) == false )
                continue;

            if ( mountPack( candidatePath ) ) // 우선순위는 팩의 마운트 도메인으로 정한다(`mountReader`)
                listMountedPath.push_back( candidatePath );
        }
        if ( listMountedPath.empty() )
            return unexpected( Error{ Error::Type::NotFound, "no pack in the folder mounted", scan._packsFolder.str().c_str() } );

        // 필수 도메인이 빠지거나 패치를 적용하지 못하면 이 호출이 마운트한 팩을 모두 내리고 실패한다. 엔진 · 게임 팩이 빠진 채, 또는 절반만 패치된 채 돌지 않는다(언리얼도 필수 pak 이 없으면 기동하지 않는다).
        // DLC 처럼 필수가 아닌 팩은 소유권 거절로 빠져도 된다.
        const vector<string> listMountedDomain = getMountedDomainsByPriority();
        string               missingDomains;
        for ( const string& requiredDomain : scan._listRequiredDomain )
        {
            if ( VectorUtil::contains( listMountedDomain, requiredDomain ) == false )
                missingDomains.append( missingDomains.empty() ? "" : ", " ).append( requiredDomain );
        }
        if ( missingDomains.empty() == false )
            SW_LOG_ERROR_ID( "PackManager.RequiredPackDomainMissing", "Pack folder %# did not mount the required domain(s) %# - no pack is mounted", scan._packsFolder.str(), missingDomains );
        // 청크 목록은 패치를 얹기 전에 기본 팩에서 읽는다.
        PackChunkManifest chunkManifest;
        const bool        bManifestRead = missingDomains.empty() && readChunkManifests( listMountedPath, chunkManifest );
        const bool        bComplete     = bManifestRead && ( listManifest.empty() || mountPatchChain( scan, listMountedPath ) );
        if ( bComplete == false )
        {
            for ( const DiskPath& mountedPath : listMountedPath )
            {
                (void)unmountPack( mountedPath );
            }
            if ( missingDomains.empty() == false )
                return unexpected( Error{ Error::Type::NotFound, "a required pack domain did not mount", missingDomains.c_str() } );
            const utf8* pReason = bManifestRead ? "the pack patch chain could not be applied" : "the pack chunk manifest could not be read";
            return unexpected( Error{ Error::Type::InvalidArgument, pReason, scan._packsFolder.str().c_str() } );
        }
        // 폴더 · 청크 목록은 성공한 뒤에만 받는다. 실패한 폴더의 목록으로 청크를 받으러 가지 않게.
        _packsFolder   = scan._packsFolder;
        _chunkManifest = std::move( chunkManifest );
        return {};
    }

    bool PackManager::readChunkManifests( const vector<DiskPath>& listMountedPath, PackChunkManifest& outManifest ) const
    {
        outManifest                          = PackChunkManifest{};
        const PatchTrustWatch::State   state = _patchTrust.getState();
        vector<shared_ptr<PackReader>> listReader;
        {
            scoped_lock<mutex> lock{ _vfsMutex };
            for ( const MountedPack& mounted : _listMountedPack )
            {
                const bool bMountedHere = mounted._pReader != nullptr && ContainerUtil::containsIf( listMountedPath, [&mounted]( const DiskPath& path )
                { return mounted._pReader->isPackPath( path ); } );
                if ( bMountedHere )
                    listReader.push_back( mounted._pReader );
            }
        }

        for ( const shared_ptr<PackReader>& pReader : listReader )
        {
            if ( pReader->hasFile( PackChunkManifest::kEntryName ) == false )
                continue;
            const string  packPath = pReader->getPackPath().str();
            vector<uint8> bytes;
            if ( pReader->readFile( PackChunkManifest::kEntryName, ByteRange::whole(), bytes ) == false )
            {
                SW_LOG_ERROR_ID( "PackManager.ChunkManifestUnreadable", "Pack chunk manifest in '%#' could not be read - no pack is mounted", packPath );
                return false;
            }
            // 서명 확인은 읽기 전에 한다. 서명 없는 목록이 청크의 색인 요약을 정하면 바꾼 청크를 그대로 마운트한다.
            if ( state._bRetired == SW_TRUE )
            {
                SW_LOG_ERROR_ID( "PackManager.ChunkTrustProviderRetired", "Pack chunk manifest in '%#' cannot be checked - the crypto provider is gone", packPath );
                return false;
            }
            if ( state._trust.has_value() )
            {
                string signatureHex;
                if ( pReader->hasFile( PackChunkManifest::kSignatureEntryName ) == false || pReader->readTextFile( PackChunkManifest::kSignatureEntryName, signatureHex ) == false )
                {
                    SW_LOG_ERROR_ID( "PackManager.ChunkManifestUnsigned", "Pack chunk manifest in '%#' has no signature '%#' but this build accepts only signed pack lists", packPath, PackChunkManifest::kSignatureEntryName );
                    return false;
                }
                const string_view         payload = StringUtil::viewBytes( bytes );
                const PackSignatureResult check   = PackSignature::verify( state._trust->getProvider(), state._trust->getPublicKey(), payload, signatureHex );
                if ( check != PackSignatureResult::Verified )
                {
                    const utf8* pReason = check == PackSignatureResult::Malformed ? "is not 128 lowercase hex digits" : ( check == PackSignatureResult::WrongKey ? "cannot be checked - the trusted key is not ES256" : "does not verify with the trusted key" );
                    SW_LOG_ERROR_ID( "PackManager.ChunkManifestSignature", "Pack chunk manifest in '%#' signature %#", packPath, pReason );
                    return false;
                }
            }
            // 씬이 다른 도메인의 청크를 가리키므로 모두 합친다(같은 청크 · 씬이 두 목록에 있으면 오류).
            PackChunkManifest domainManifest;
            const bool        bMerged = domainManifest.readFromBytes( bytes.data(), bytes.size(), packPath ) && outManifest.merge( domainManifest, packPath );
            if ( bMerged == false )
            {
                SW_LOG_ERROR_ID( "PackManager.ChunkManifestUnreadable", "Pack chunk manifest in '%#' could not be read - no pack is mounted", packPath );
                return false;
            }
        }
        return true;
    }

    bool PackManager::setPatchTrust( const PackPatchTrust& trust )
    {
        return _patchTrust.setTrust( trust );
    }

    void PackManager::releaseDigestProviders()
    {
        scoped_lock<mutex> lock{ _vfsMutex };
        for ( const MountedPack& mounted : _listMountedPack )
        {
            if ( mounted._pReader != nullptr )
                mounted._pReader->releaseDigestProvider();
        }
    }

    PackManager::PatchTrustWatch::PatchTrustWatch( Delegate<void()> onRetired )
        : _onRetired{ std::move( onRetired ) }
        , _mutex{}
        , _state{}
        , _retiring{}
        , _pFollowedProvider{ nullptr }
    {
    }

    PackManager::PatchTrustWatch::State PackManager::PatchTrustWatch::getState() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _state;
    }

    bool PackManager::PatchTrustWatch::setTrust( const PackPatchTrust& trust )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( followLocked( trust.getProvider() ) )
            {
                _state = State{ trust, SW_FALSE };
                return true;
            }
        }
        SW_LOG_ERROR_ID( "PackManager.SecondTrustProvider", "Pack trust provider %# is not the one already followed - only one provider is followed, nothing is trusted through it", trust.getProvider().getName() );
        return false;
    }

    bool PackManager::PatchTrustWatch::follow( INetSecurityProvider& provider )
    {
        bool bRetired = false;
        {
            scoped_lock<mutex> lock{ _mutex };
            bRetired = _state._bRetired == SW_TRUE;
            if ( bRetired == false && followLocked( provider ) )
                return true;
        }
        // 내려간 신뢰의 사본을 들고 온 마운트다. 그 제공자는 이미 사라졌을 수 있어 구독하지도 이름을 묻지도 않는다.
        if ( bRetired )
            SW_LOG_ERROR_ID( "PackManager.TrustProviderRetired", "Pack patch signatures cannot be checked - the crypto provider is gone" );
        else
            SW_LOG_ERROR_ID( "PackManager.SecondTrustProvider", "Pack trust provider %# is not the one already followed - only one provider is followed, nothing is trusted through it", provider.getName() );
        return false;
    }

    bool PackManager::PatchTrustWatch::isFollowing( const INetSecurityProvider& provider ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _pFollowedProvider == &provider;
    }

    bool PackManager::PatchTrustWatch::followLocked( INetSecurityProvider& provider )
    {
        // 알림은 하나만 받는다. 다른 제공자를 받으면 그 제공자가 내려갈 때 쥔 포인터를 놓을 길이 없어 거절한다.
        if ( _pFollowedProvider == nullptr )
        {
            _retiring          = provider.subscribeRetiring( SW_DELEGATE_METHOD( Delegate<void()>, &PatchTrustWatch::onProviderRetiring, this ) );
            _pFollowedProvider = &provider;
        }
        return _pFollowedProvider == &provider;
    }

    void PackManager::PatchTrustWatch::onProviderRetiring()
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _retiring.reset(); // 방송 안의 해제라 표시만 한다(방송을 기다리지 않는다)
            _pFollowedProvider = nullptr;
            if ( _state._trust.has_value() )
                _state._bRetired = SW_TRUE;
            _state._trust.reset();
        }
        _onRetired();
    }

    bool PackManager::verifyPatchSignatures( const vector<PackPatchManifest>& listManifest, const vector<size_t>& listOrder, vector<PackIndexTrust>& outListTrust ) const
    {
        outListTrust.clear();
        const PatchTrustWatch::State state = _patchTrust.getState();
        if ( state._bRetired == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "PackManager.TrustProviderRetired", "Pack patch signatures cannot be checked - the crypto provider is gone" );
            return false;
        }
        if ( state._trust.has_value() == false )
            return true; // 신뢰 설정이 없는 채널은 서명을 보지 않는다
        // 목록의 서명만 본다 — 팩 바이트는 읽지 않는다. 색인 요약은 마운트가 여는 핸들로 견주고 페이로드는 읽을 때 블록마다 견준다(확인한 핸들이 곧 읽는 핸들).
        outListTrust.reserve( listOrder.size() );
        for ( const size_t manifestIndex : listOrder )
        {
            const PackPatchManifest&       manifest = listManifest[manifestIndex];
            const optional<PackIndexTrust> trust    = PackPatchManifest::verify( state._trust->getProvider(), state._trust->getPublicKey(), manifest, manifest._packFileName );
            if ( trust.has_value() == false )
            {
                outListTrust.clear();
                return false;
            }
            outListTrust.push_back( *trust );
        }
        return true;
    }

    bool PackManager::mountPatchChain( const FolderScan& scan, vector<DiskPath>& listMountedPath )
    {
        if ( scan._installedBuild.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PackManager.PackPatchesExistBut", "Pack patches exist in %# but the installed build is unknown - %# is missing", scan._packsFolder.str(), PackBuildRecord::kFileName );
            return false;
        }
        const vector<PackPatchManifest>& listManifest = scan._listPatchManifest;
        const PackBuildRecord&           record       = *scan._installedBuild;
        if ( record._patching == PackPatchMode::None )
        {
            SW_LOG_ERROR_ID( "PackManager.PackPatchesExistBut2", "Pack patches exist in %# but %# says patching none - a build that takes no patches must not ship patch lists", scan._packsFolder.str(),
                             PackBuildRecord::kFileName );
            return false;
        }
        vector<size_t> listOrder;
        string         latestBuild;
        if ( PackPatchManifest::orderChainToLatest( record._build, listManifest, listOrder, latestBuild ) == false )
            return false;
        // 서명은 패치 팩을 하나라도 올리기 전에 모두 확인한다 — 중간에 틀리면 절반만 얹힌 상태를 거치지 않는다.
        vector<PackIndexTrust> listTrust;
        if ( verifyPatchSignatures( listManifest, listOrder, listTrust ) == false )
            return false;

        int32 priority = 0;
        {
            scoped_lock<mutex> lock{ _vfsMutex };
            for ( const MountedPack& mounted : _listMountedPack )
            {
                priority = mounted._priority > priority ? mounted._priority : priority;
            }
        }
        priority = ( priority / AssetSearchOrder::kStep + 1 ) * AssetSearchOrder::kStep; // 기본 팩 어느 것보다 높다
        for ( size_t orderIndex = 0; orderIndex < listOrder.size(); ++orderIndex )
        {
            const PackPatchManifest& manifest = listManifest[listOrder[orderIndex]];
            const DiskPath           packPath = scan._packsFolder.join( manifest._packFileName );
            if ( _fileSource.isFile( packPath ) == false )
            {
                SW_LOG_ERROR_ID( "PackManager.PackPatchNamesBut", "Pack patch %# -> %# names %# but the file is missing from %#", manifest._fromBuild, manifest._toBuild, manifest._packFileName, scan._packsFolder.str() );
                return false;
            }
            priority += AssetSearchOrder::kStep; // 뒤 패치가 앞 패치를 덮는다
            const PackIndexTrust* pTrust = listTrust.empty() ? nullptr : &listTrust[orderIndex];
            if ( mountPatchPack( packPath, priority, manifest._listRemovedPath, pTrust ) == false )
                return false;
            listMountedPath.push_back( packPath );
        }
        if ( listOrder.empty() == false )
            SW_LOG_INFO_ID( "PackManager.AppliedPackPatchEs", "Applied %# pack patch(es): build %# -> %#", listOrder.size(), record._build, latestBuild );
        return true;
    }
} // namespace sw
