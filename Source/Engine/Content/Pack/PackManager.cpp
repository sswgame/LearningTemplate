#include "pch.h"

#include "Engine/Content/Pack/PackManager.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/expected.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetReadOrigin.h"
#include "Engine/Content/Pack/PackPatchManifest.h"

#include "Foundation/File/AsyncFileIOSubsystem.h"
#include "Foundation/File/IContentFileSource.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct PackManagerInternal
        {
            static constexpr int32 kPriorityStep       = 1000; ///< 우선순위 토큰 한 칸
            static constexpr int32 kPatchPriorityBonus = 500;  ///< patch_ 팩은 대상 모듈보다 반 칸 위

            /**
             * @brief 팩 파일 이름이 우선순위 토큰과 맞는지 대소문자를 무시하고 판별합니다(할당 없음).
             * @param stem 마운트 도메인(예: "engine", "game/hub", "dlc/winter") 또는 패치 팩 파일 이름(확장자 제외. 예: "patch_game")
             * @param token 검색 우선순위 토큰(예: "game", "dlc", "engine")
             */
            static bool matchesTokenCaseInsensitive( string_view stem, string_view token )
            {
                if ( stem.empty() || token.empty() )
                    return false;

                if ( StringUtil::equals( stem, token, TextCase::IgnoreCase ) )
                    return true;

                // token + '_' 또는 token + '.' 접두사와 맞춰 본다
                if ( stem.size() > token.size() && StringUtil::startsWith( stem, token, TextCase::IgnoreCase ) )
                {
                    const utf8 delimiter = stem[token.size()];
                    if ( delimiter == '_' || delimiter == '.' || delimiter == '/' )
                        return true;
                }

                return false;
            }

            /**
             * @brief EngineConfig 의 에셋 우선순위 목록(listPriority)으로 팩의 기본 마운트 우선순위를 계산합니다(할당 없음).
             * @return 우선순위입니다. 목록이 비었거나 도메인이 목록의 어느 토큰과도 맞지 않으면 0 - 부르는 쪽이 오류로 붙이지 않는다.
             *         예전에는 맞지 않는 팩(목록에 없는 `dlc/<이름>`)이 말없이 가장 낮은 우선순위로 붙어 무엇도 덮지 못했다(언리얼 DLC pak 도 우선순위를 밝혀 붙인다).
             */
            static int32 computePackDefaultPriority( string_view packFileName, string_view mountDomain, const vector<string>& listPriority )
            {
                // 도메인 팩은 마운트 도메인으로, 패치 팩(도메인 없음)은 파일 이름(`patch_<대상>`)으로 정한다.
                string_view stem = mountDomain;
                if ( stem.empty() )
                {
                    const string_view fileName = PathText::getFileNamePart( packFileName );
                    stem                       = PathText::removeExtension( fileName );
                }
                if ( stem.empty() )
                    return 0;

                const vector<string>& listPriorityEffective = listPriority;
                const size_t          priorityCount         = listPriorityEffective.size();

                // 1. listPriorityEffective 순서대로 맞는 토큰을 찾는다(앞쪽 인덱스일수록 우선순위가 높다)
                for ( size_t index = 0; index < priorityCount; ++index )
                {
                    const string_view token{ listPriorityEffective[index] };
                    if ( matchesTokenCaseInsensitive( stem, token ) )
                        return static_cast<int32>( priorityCount - index ) * kPriorityStep;
                }

                // 2. 패치 접두사(patch_)가 붙으면 대상 모듈 우선순위에 500 을 더한다
                if ( stem.size() >= 6 && StringUtil::startsWith( stem, "patch_", TextCase::IgnoreCase ) )
                {
                    const string_view subStem = stem.substr( 6 );
                    for ( size_t index = 0; index < priorityCount; ++index )
                    {
                        const string_view token{ listPriorityEffective[index] };
                        if ( matchesTokenCaseInsensitive( subStem, token ) )
                            return static_cast<int32>( priorityCount - index ) * kPriorityStep + kPatchPriorityBonus;
                    }
                    // 대상 모듈이 없는 단독 핫픽스 팩(가장 높은 우선순위)
                    return static_cast<int32>( priorityCount + 1 ) * kPriorityStep;
                }

                // 3. 맞는 우선순위 토큰이 없다 - 우선순위를 정할 수 없다
                return 0;
            }

            /**
             * @brief 팩 @p mounted 가 도메인 팩이고 @p relativePath 가 그 마운트 도메인 아래(`<도메인>/…`)면 도메인을 뗀 나머지, 아니면 빈 글입니다.
             * @details 도메인은 팩이 적은 마운트 도메인 그대로 맞춘다(`game/<팩>` · `dlc/<이름>` 처럼 두 마디여도 이름 목록이 필요 없다).
             */
            [[nodiscard]] static string_view findPathInDomainPack( const MountedPack& mounted, string_view relativePath )
            {
                return mounted._domainName.empty() ? string_view{} : AssetPaths::findUnderDomain( relativePath, mounted._domainName );
            }

            /**
             * @brief @p relativePath 를 전체 키 그대로 찾아야 하면 true 입니다 — 마운트된 도메인 팩 아래의 키이거나, 파생 뿌리 산출물(`imported/<도메인>/…`)이다.
             * @details 산출물은 원본이 속한 도메인 팩에 전체 id 로 담긴다(`AssetPaths::makePathInPack`). 그래서 전체 키 해시가 그 팩의 항목에 바로 맞는다.
             */
            [[nodiscard]] static bool isFullKey( const vector<MountedPack>& listMountedPack, string_view relativePath )
            {
                if ( AssetPaths::findRootKind( relativePath ) == ContentRootKind::Derived )
                    return true;
                return std::any_of( listMountedPack.begin(), listMountedPack.end(), [relativePath]( const MountedPack& mounted )
                { return findPathInDomainPack( mounted, relativePath ).empty() == false; } );
            }

            /** @brief @p packPath 가 패치 목록이 가리키는 패치 팩이면 true 입니다(파일 이름 비교, 대소문자 무시). */
            static bool isPatchPackFile( const string& packPath, const unordered_set<string>& uniquePatchFileNameLower )
            {
                const string_view fileName = PathText::getFileNamePart( packPath );
                return ContainerUtil::contains( uniquePatchFileNameLower, StringUtil::toLower( fileName ) );
            }

            /**
             * @brief 전체 경로 해시 @p pathHash 를 지운 패치 팩 중 가장 우선순위가 높은 것의 인덱스입니다. 지운 팩이 없으면 비어 있습니다.
             * @details 그 인덱스보다 앞(우선순위가 높은) 팩만 그 경로를 줄 수 있다 — 패치보다 아래 팩의 같은 경로는 없는 것이다.
             */
            [[nodiscard]] static optional<size_t> findRemovingPackIndex( const vector<MountedPack>& listMountedPack, uint64 pathHash )
            {
                for ( size_t packIndex = 0; packIndex < listMountedPack.size(); ++packIndex )
                {
                    const vector<uint64>& listRemoved = listMountedPack[packIndex]._listRemovedPathHash;
                    if ( std::binary_search( listRemoved.begin(), listRemoved.end(), pathHash ) )
                        return packIndex;
                }
                return nullopt;
            }

            /** @brief @p pathHash 를 줄 수 있는 팩의 끝(그 앞 팩만 줄 수 있다)입니다. 지운 패치가 없으면 모든 팩이 줄 수 있다. */
            static size_t findProvidingPackLimit( const vector<MountedPack>& listMountedPack, uint64 pathHash )
            {
                const optional<size_t> removingIndex = findRemovingPackIndex( listMountedPack, pathHash );
                return removingIndex.has_value() ? *removingIndex : listMountedPack.size();
            }

            /** @brief @p packIndex 번째 팩의 @p pathHash 를 더 높은 패치가 지우지 않았으면 true 입니다. */
            static bool isPathVisibleInPack( const vector<MountedPack>& listMountedPack, uint64 pathHash, size_t packIndex )
            {
                return packIndex < findProvidingPackLimit( listMountedPack, pathHash );
            }

            /**
             * @brief 경로를 가진 팩을 찾아 `visit( mounted, pathHash, pathInPack )` 을 부릅니다. 방문자가 true 를 반환하면 멈춥니다.
             * @details 두 단계입니다. 전체 경로의 해시로 모든 팩을 보고(산출물은 이 단계에서 맞는다), 그다음 경로가 마운트 도메인으로 시작하면(`engine/…`) 그 도메인 팩에서
             *          나머지 경로로 봅니다. `hasFile` · `readFile` · `readTextFile` 이 함께 씁니다. 잠금은 부르는 쪽이 쥡니다.
             * @return 방문자가 true 를 반환한 적이 있으면 true 입니다.
             */
            template <typename VisitFn>
            static bool visitPacksWithFullKey( const vector<MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                const uint64 pathHash  = Hash::compute( relativePath, TextCase::IgnoreCase );
                const size_t packLimit = findProvidingPackLimit( listMountedPack, pathHash );
                for ( size_t packIndex = 0; packIndex < packLimit; ++packIndex )
                {
                    const MountedPack& mounted      = listMountedPack[packIndex];
                    const bool         bPackHasFile = mounted._pReader != nullptr && mounted._pReader->hasFile( pathHash ) && visit( mounted, pathHash, relativePath );
                    if ( bPackHasFile )
                        return true;
                }

                for ( size_t packIndex = 0; packIndex < packLimit; ++packIndex )
                {
                    const MountedPack& mounted = listMountedPack[packIndex];
                    const string_view  subPath = findPathInDomainPack( mounted, relativePath );
                    if ( mounted._pReader == nullptr || subPath.empty() )
                        continue;
                    const uint64 subHash = Hash::compute( subPath, TextCase::IgnoreCase );
                    if ( mounted._pReader->hasFile( subHash ) && visit( mounted, subHash, subPath ) )
                        return true;
                }
                return false;
            }

            /** @brief 도메인 없는 팩(패치 팩)의 수입니다. 잠금은 부르는 쪽이 쥡니다. */
            static uint32 countPatchPacks( const vector<MountedPack>& listMountedPack )
            {
                uint32 count = 0;
                for ( const MountedPack& mounted : listMountedPack )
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
            static bool visitPatchPacksWithFullKey( const vector<MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                const uint64 pathHash  = Hash::compute( relativePath, TextCase::IgnoreCase );
                const size_t packLimit = findProvidingPackLimit( listMountedPack, pathHash );
                for ( size_t packIndex = 0; packIndex < packLimit; ++packIndex )
                {
                    const MountedPack& mounted = listMountedPack[packIndex];
                    if ( mounted._domainName.empty() && mounted._pReader != nullptr && mounted._pReader->hasFile( pathHash ) && visit( mounted, pathHash, relativePath ) )
                        return true;
                }
                return false;
            }

            /**
             * @brief 경로를 가진 팩을 찾아 `visit( mounted, pathHash, pathInPack )` 을 부릅니다. 방문자가 true 를 반환하면 멈춥니다. 잠금은 부르는 쪽이 쥡니다.
             * @details 도메인이 붙은 키(`engine/…` · `game/hub/…`)와 파생 뿌리 산출물 키(`imported/…`)는 그대로 찾는다(`visitPacksWithFullKey`). 도메인 없는 키(`textures/x.dds`)는 도메인 팩의 우선순위 순서로
             *          `<도메인>/<키>` 전체 키를 만들어 같은 규칙으로 찾는다 - 그래야 패치 팩(전체 경로로 담는다)의 교체와 지움 목록이 도메인 없는 읽기에도 보인다.
             *          예전에는 도메인 없는 키가 도메인 팩의 도메인을 뗀 항목에 바로 맞아, 패치가 바꾸거나 지운 파일을 옛 것으로 읽었다.
             *          방문자가 받는 `pathInPack` 은 이 호출 안에서만 유효하다(만든 키를 가리킬 수 있다).
             */
            template <typename VisitFn>
            static bool visitPacksWithFile( const vector<MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                if ( isFullKey( listMountedPack, relativePath ) )
                    return visitPacksWithFullKey( listMountedPack, relativePath, visit );
                // 붙은 도메인 팩이 없는 도메인의 키(`mods/<id>/…`, 소스 구성의 `game/hub/…`)는 패치 팩(전체 경로로 담는다)에서 그대로 찾는다.
                // 예전에는 이 키가 도메인 없는 키로만 다뤄져 도메인 팩이 하나도 없으면 패치 팩의 항목을 찾지 못했다. 도메인 팩은 보지 않는다 — 그 항목은 도메인을 뗀 경로라
                // 도메인 없는 키가 다른 도메인의 항목에 맞는다.
                if ( visitPatchPacksWithFullKey( listMountedPack, relativePath, visit ) )
                    return true;
                // 도메인 없는 키 - 도메인 팩마다(우선순위 순, 한 도메인 한 번) 전체 키로 찾는다.
                vector<string> listTriedDomain;
                for ( const MountedPack& mounted : listMountedPack )
                {
                    const string& domain = mounted._domainName;
                    if ( domain.empty() || mounted._pReader == nullptr || VectorUtil::contains( listTriedDomain, domain ) )
                        continue; // 패치 팩(도메인 없음)은 전체 키 찾기에서 본다
                    string fullKey = PathText::joinPath( domain, relativePath );
                    listTriedDomain.push_back( domain );
                    if ( visitPacksWithFullKey( listMountedPack, fullKey, visit ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    PackManager::PackManager()
        : _vfsMutex{}
        , _listMountedPack{}
        , _dlcValidator{}
        , _contentSource{ kBuildContentSource }
        , _patchPackCount{ 0 }
        , _patchTrust{}
        , _trustRetiring{}
        , _pFollowedProvider{ nullptr }
        , _chunkManifest{}
        , _packsFolder{}
    {
    }

    PackManager::~PackManager()
    {
        unmountAll();
    }

    bool PackManager::findSiblingOverlapLocked( const DiskPath& packPath, const string& mountDomain, const vector<uint64>& listPathHash, DiskPath& outSiblingPath, uint64& outPathHash ) const
    {
        if ( mountDomain.empty() )
            return false; // 패치 팩은 형제가 아니다 — 뒤가 이긴다
        for ( const MountedPack& mounted : _listMountedPack )
        {
            // 같은 파일을 다시 붙이는 것은 형제가 아니다(앞 마운트를 바꿔 끼운다).
            const bool bSibling = mounted._pReader != nullptr && mounted._domainName == mountDomain && PathText::isSameDiskPath( mounted._pReader->getPackPath().str(), packPath.str() ) == false;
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

    bool PackManager::mountChunkPack( string_view packFileName )
    {
        const PackChunkPackFile* pPack = _chunkManifest.findPackFile( packFileName );
        if ( pPack == nullptr )
        {
            SW_LOG_ERROR_ID( "PackManager.ChunkPackNotListed", "Chunk pack '%#' is not in the chunk manifest - not mounted", packFileName );
            return false;
        }
        const AbsolutePath packPath = makePackPath( pPack->_fileName );
        // 신뢰 상태는 사본으로 본다(`verifyPatchSignatures` 와 같은 규칙). 제공자가 내려간 뒤에는 서명 채널의 청크를 신뢰 없이 붙이지 않는다.
        PatchTrustState state;
        {
            ScopedLock<mutex> lock{ _vfsMutex };
            state = _patchTrust;
        }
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
            listRemovedPathHash.push_back( Hash::compute( removedPath, TextCase::IgnoreCase ) );
        }
        VectorUtil::sort( listRemovedPathHash );
        return mountReader( packFilePath, priority, std::move( listRemovedPathHash ), true, pTrust );
    }

    bool PackManager::mountReader( const DiskPath& packFilePath, int32 priority, vector<uint64> listRemovedPathHash, const bool bPatch, const PackIndexTrust* pTrust )
    {
        if ( packFilePath.empty() )
            return false;

        // 리더가 제공자를 쥐기 전에 구독한다. 연 뒤에 구독하면 그 사이 내려간 제공자를 리더가 계속 쥔다.
        if ( pTrust != nullptr && followTrustProvider( pTrust->getProvider() ) == false )
            return false;
        shared_ptr<PackReader> pReader = sw::make_shared<PackReader>();
        if ( pReader->open( packFilePath, pTrust ) == false )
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

        int32 effectivePriority = priority;
        if ( effectivePriority <= 0 )
            effectivePriority = PackManagerInternal::computePackDefaultPriority( packFilePath.str(), mountDomain, engine::getSubsystem<AssetPaths>().getSearchPriority() );
        if ( effectivePriority <= 0 )
        {
            SW_LOG_ERROR_ID( "Pack.NoPriority", "Pack %# (domain '%#') matches no token of the asset search priority - add it to EngineConfig._listAssetSearchPriority or mount it with a priority",
                             packFilePath.str(), mountDomain );
            return false;
        }

        // DLC 소유권을 확인한다. 확인할 수단(소유권 검사기)이 없으면 붙이지 않는다 — 예전에는 검사기가 없으면 통과해, 유료 DLC 팩이 누구에게나 붙었다.
        const uint32 dlcAppID = pReader->getDLCAppID();
        if ( dlcAppID > 0 )
        {
            DLCEntitlementDelegate dlcValidator;
            {
                ScopedLock<mutex> lock{ _vfsMutex };
                dlcValidator = _dlcValidator;
            }
            if ( dlcValidator.isBound() == false )
            {
                SW_LOG_ERROR_ID( "PackManager.NoDLCValidator", "DLC pack %# (DLC AppID %#) needs an entitlement validator (setDLCEntitlementValidator) - not mounted", packFilePath.str(), dlcAppID );
                return false;
            }
            if ( dlcValidator( dlcAppID ) == false )
            {
                SW_LOG_WARNING_ID( "PackManager.AccessDeniedDLCPack", "Access denied for DLC pack %# (DLC AppID %# not owned)", packFilePath.str(), dlcAppID );
                return false;
            }
        }

        // 같은 도메인의 형제 팩(나눈 팩 · 청크)은 항목이 겹치지 않는다 — 겹치면 어느 쪽이 이길지 조용히 정하지 않고 거절한다(뒤가 이기는 것은 패치뿐이다).
        // 검사와 붙이기는 같은 잠금 안이다 — 두 형제를 동시에 붙여도 서로를 놓치지 않는다. 경로 해시는 잠금 밖에서 모으고, 로그는 잠금을 놓은 뒤 쓴다.
        vector<uint64> listPathHash;
        if ( mountDomain.empty() == false )
            pReader->collectPathHashes( listPathHash );
        DiskPath overlapSiblingPath;
        uint64   overlapPathHash = 0;
        {
            UniqueLock<mutex> lock{ _vfsMutex };
            if ( findSiblingOverlapLocked( packFilePath, mountDomain, listPathHash, overlapSiblingPath, overlapPathHash ) )
            {
                lock.unlock();
                PackFileEntry entry;
                (void)pReader->getFileEntry( overlapPathHash, entry );
                SW_LOG_ERROR_ID( "PackManager.SiblingPacksOverlap", "Pack %# and %# both hold '%#' in domain '%#' - sibling packs of a domain must not overlap (cook the packs again)",
                                 packFilePath.str(), overlapSiblingPath.str(), entry._relativePath, mountDomain );
                return false;
            }

            // 이미 마운트되어 있으면 이전 팩을 뺀다
            for ( auto it = _listMountedPack.begin(); it != _listMountedPack.end(); ++it )
            {
                if ( it->_pReader != nullptr && PathText::isSameDiskPath( it->_pReader->getPackPath().str(), packFilePath.str() ) )
                {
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

        SW_LOG_INFO_ID( "PackManager.MountedPackPriority", "Mounted pack: %# (Priority: %#)", packFilePath.str(), effectivePriority );
        return true;
    }

    bool PackManager::unmountPack( const DiskPath& packFilePath )
    {
        if ( packFilePath.empty() )
            return false;

        shared_ptr<PackReader> pUnmounted;
        {
            ScopedLock<mutex> lock{ _vfsMutex };
            for ( auto it = _listMountedPack.begin(); it != _listMountedPack.end(); ++it )
            {
                if ( it->_pReader != nullptr && PathText::isSameDiskPath( it->_pReader->getPackPath().str(), packFilePath.str() ) )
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
            ScopedLock<mutex> lock{ _vfsMutex };
            listUnmounted.swap( _listMountedPack );
            refreshPatchPackCount();
        }
        for ( auto& mounted : listUnmounted )
        {
            if ( mounted._pReader != nullptr )
                mounted._pReader->close();
        }
    }

    bool PackManager::hasFile( string_view relativePath ) const
    {
        if ( relativePath.empty() )
            return false;

        ScopedLock<mutex> lock{ _vfsMutex };
        return PackManagerInternal::visitPacksWithFile( _listMountedPack, relativePath,
                                                        []( const MountedPack&, uint64, string_view )
        { return true; } );
    }

    void PackManager::collectFolderEntries( string_view relativeFolder, vector<string>& outListPath ) const
    {
        if ( relativeFolder.empty() )
            return;

        ScopedLock<mutex> lock{ _vfsMutex };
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
                if ( PackManagerInternal::isPathVisibleInPack( _listMountedPack, Hash::compute( entryPath, TextCase::IgnoreCase ), packIndex ) )
                    outListPath.push_back( std::move( entryPath ) );
            }
        }

        // 도메인 팩은 도메인을 뗀 경로로 담겨 있다(`visitPacksWithFile` 의 둘째 단계와 같은 규칙). 파생 뿌리 산출물은 전체 id 로 담겨 위에서 이미 나왔다.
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
                string fullPath = PathText::joinPath( mounted._domainName, pathInPack );
                if ( PackManagerInternal::isPathVisibleInPack( _listMountedPack, Hash::compute( fullPath, TextCase::IgnoreCase ), packIndex ) )
                    outListPath.push_back( std::move( fullPath ) );
            }
        }
    }

    shared_ptr<PackReader> PackManager::findReaderWithFile( string_view relativePath, uint64& outPathHash, string& outPathInPack ) const
    {
        shared_ptr<PackReader> pFound;
        ScopedLock<mutex>      lock{ _vfsMutex };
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

    bool PackManager::readFile( string_view relativePath, ByteRange range, vector<uint8>& outBytes ) const
    {
        if ( relativePath.empty() )
            return false;

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr )
            return false;
        // 항목 끝까지(`kToEnd`)는 항목 크기가 정한다 — 항목 원본 크기는 32 비트라 넘을 수 없다.
        if ( range._size != ByteRange::kToEnd && range._size > UINT32_MAX )
        {
            SW_LOG_ERROR_ID( "PackManager.RangeReadTooLarge", "Pack range read of '%#' asks %# bytes - a range is at most 4 GB", relativePath, range._size );
            return false;
        }
        return pReader->readFile( pathHash, range, outBytes );
    }

    bool PackManager::readTextFile( string_view relativePath, string& outText, AssetReadOrigin* pOutOrigin ) const
    {
        if ( relativePath.empty() )
            return false;

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr || pReader->readTextFile( pathInPack, outText ) == false )
            return false;
        if ( pOutOrigin != nullptr )
            *pOutOrigin = AssetReadOrigin::makePackEntry( pReader->getPackPath(), relativePath );
        return true;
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
        if ( pReader == nullptr )
            return AsyncReadHandle{};
        // 항목 끝까지(`kToEnd`)는 항목 크기가 정한다 — 항목 원본 크기는 32 비트라 넘을 수 없다.
        if ( range._size != ByteRange::kToEnd && range._size > UINT32_MAX )
        {
            SW_LOG_ERROR_ID( "PackManager.RangeReadTooLarge", "Pack range read of '%#' asks %# bytes - a range is at most 4 GB", relativePath, range._size );
            return AsyncReadHandle{};
        }
        return pReader->readAsync( io, pathHash, range, priority, onComplete ); // 걸친 블록만 읽어 푼다(Blocks) · 저장 구간 그대로(Stored)
    }

    void PackManager::setDLCEntitlementValidator( DLCEntitlementDelegate validator )
    {
        ScopedLock<mutex> lock{ _vfsMutex };
        _dlcValidator = std::move( validator );
    }

    void PackManager::setContentSource( ContentSource source )
    {
        _contentSource.store( source, std::memory_order_relaxed );
    }

    ContentSource PackManager::getContentSource() const
    {
        return _contentSource.load( std::memory_order_relaxed );
    }

    size_t PackManager::getMountedPackCount() const
    {
        ScopedLock<mutex> lock{ _vfsMutex };
        return _listMountedPack.size();
    }

    bool PackManager::collectPatchPackTexts( string_view fileName, vector<string>& outListText, vector<string>& outListSource ) const
    {
        vector<shared_ptr<PackReader>> listReader;
        {
            ScopedLock<mutex> lock{ _vfsMutex };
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
        ScopedLock<mutex> lock{ _vfsMutex };
        vector<string>    listDomain;
        // 목록은 우선순위 내림차순이다(`mountReader`) — 뒤에서부터 훑어 낮은 우선순위가 먼저다.
        for ( auto it = _listMountedPack.rbegin(); it != _listMountedPack.rend(); ++it )
        {
            if ( it->_domainName.empty() || VectorUtil::contains( listDomain, it->_domainName ) )
                continue;
            listDomain.push_back( it->_domainName );
        }
        return listDomain;
    }

    bool PackManager::hasPatchFile( string_view relativePath ) const
    {
        if ( relativePath.empty() || _patchPackCount.load( std::memory_order_acquire ) == 0 )
            return false;
        ScopedLock<mutex> lock{ _vfsMutex };
        return PackManagerInternal::visitPatchPacksWithFullKey( _listMountedPack, relativePath,
                                                                []( const MountedPack&, uint64, string_view )
        { return true; } );
    }

    int32 PackManager::getTopPriority() const
    {
        ScopedLock<mutex> lock{ _vfsMutex };
        return _listMountedPack.empty() ? 0 : _listMountedPack.front()._priority; // 우선순위 내림차순이다(`mountReader`)
    }

    void PackManager::refreshPatchPackCount()
    {
        _patchPackCount.store( PackManagerInternal::countPatchPacks( _listMountedPack ), std::memory_order_release );
    }

    expected<void> PackManager::mountPackFolder( const PackFolderScan& scan )
    {
        // 청크 목록에 든 팩은 씬을 열 때 마운트한다(`PackChunkLoader`). 패치 목록이 가리키는 팩은 지움 목록과 함께 사슬 순서로 따로 마운트한다.
        const vector<PackPatchManifest>& listManifest = scan._listPatchManifest;
        // 패치 팩 이름(대소문자 무시)을 한 번 색인한다 — 팩 파일마다 패치 목록을 훑지 않는다(팩 수 × 쌓인 패치 수).
        unordered_set<string> uniquePatchFileNameLower;
        for ( const PackPatchManifest& manifest : listManifest )
        {
            uniquePatchFileNameLower.insert( StringUtil::toLower( manifest._packFileName.c_str() ) );
        }
        vector<DiskPath> listMountedPath;
        for ( const DiskPath& candidatePath : scan._listFile )
        {
            const string& packPath = candidatePath.str();
            if ( PathText::hasAnyExtension( packPath, { ".pack", ".swpk" } ) == false || PackManagerInternal::isPatchPackFile( packPath, uniquePatchFileNameLower ) )
                continue;
            const string_view packFileName = PathText::getFileNamePart( packPath );
            if ( scan._chunkManifest.isDeferredPack( packFileName ) )
                continue;

            if ( mountPack( candidatePath ) ) // 우선순위는 팩의 마운트 도메인으로 정한다(`mountReader`)
                listMountedPath.push_back( candidatePath );
        }
        if ( listMountedPath.empty() )
            return unexpected( Error{ ErrorKind::NotFound, "no pack in the folder mounted", scan._packsFolder.str().c_str() } );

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
        const bool bComplete = missingDomains.empty() && ( listManifest.empty() || mountPatchChain( scan, listMountedPath ) );
        if ( bComplete == false )
        {
            for ( const DiskPath& mountedPath : listMountedPath )
            {
                (void)unmountPack( mountedPath );
            }
            if ( missingDomains.empty() == false )
                return unexpected( Error{ ErrorKind::NotFound, "a required pack domain did not mount", missingDomains.c_str() } );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the pack patch chain could not be applied", scan._packsFolder.str().c_str() } );
        }
        // 폴더 · 청크 목록은 성공한 뒤에만 받는다. 실패한 폴더의 목록으로 청크를 받으러 가지 않게.
        _packsFolder   = scan._packsFolder;
        _chunkManifest = scan._chunkManifest;
        return {};
    }

    bool PackManager::setPatchTrust( const PackPatchTrust& trust )
    {
        if ( followTrustProvider( trust.getProvider() ) == false )
            return false;
        ScopedLock<mutex> lock{ _vfsMutex };
        _patchTrust = PatchTrustState{ trust, SW_FALSE };
        return true;
    }

    bool PackManager::followTrustProvider( INetSecurityProvider& provider )
    {
        // 잠금 순서: 제공자의 방송(`retire`, 잠금 없음) → `_vfsMutex` → 구독 제어 블록의 스핀 잠금(끝 잠금). 구독 · 대입 · 해제를 `_vfsMutex` 안에서 해도 방송을 기다리는 길이 없다.
        // 알림은 하나만 받는다. 다른 제공자를 받으면 그 제공자가 내려갈 때 쥔 포인터를 놓을 길이 없어 거절한다.
        INetSecurityProvider* pFollowed = nullptr;
        {
            ScopedLock<mutex> lock{ _vfsMutex };
            if ( _pFollowedProvider == nullptr )
            {
                _trustRetiring     = provider.subscribeRetiring( SW_DELEGATE_METHOD( Delegate<void()>, &PackManager::onTrustProviderRetiring, this ) );
                _pFollowedProvider = &provider;
            }
            pFollowed = _pFollowedProvider;
        }
        if ( pFollowed == &provider )
            return true;
        SW_LOG_ERROR_ID( "PackManager.SecondTrustProvider", "Pack trust provider %# is not the one already followed - only one provider is followed, nothing is trusted through it", provider.getName() );
        return false;
    }

    void PackManager::onTrustProviderRetiring()
    {
        ScopedLock<mutex> lock{ _vfsMutex };
        _trustRetiring.reset(); // 방송 안의 해제라 표시만 한다(방송을 기다리지 않는다)
        _pFollowedProvider = nullptr;
        if ( _patchTrust._trust.has_value() )
            _patchTrust._bRetired = SW_TRUE;
        _patchTrust._trust.reset();
        for ( const MountedPack& mounted : _listMountedPack )
        {
            if ( mounted._pReader != nullptr )
                mounted._pReader->releaseDigestProvider();
        }
    }

    bool PackManager::verifyPatchSignatures( const vector<PackPatchManifest>& listManifest, const vector<size_t>& listOrder, vector<PackIndexTrust>& outListTrust ) const
    {
        outListTrust.clear();
        PatchTrustState state;
        {
            ScopedLock<mutex> lock{ _vfsMutex };
            state = _patchTrust;
        }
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

    bool PackManager::mountPatchChain( const PackFolderScan& scan, vector<DiskPath>& listMountedPath )
    {
        if ( scan._installedBuild.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PackManager.PackPatchesExistBut", "Pack patches exist in %# but the installed build is unknown - %# is missing", scan._packsFolder.str(), PackBuildRecord::kFileName );
            return false;
        }
        const vector<PackPatchManifest>& listManifest = scan._listPatchManifest;
        const PackBuildRecord&           record       = *scan._installedBuild;
        if ( record._patching == PackPatching::None )
        {
            SW_LOG_ERROR_ID( "PackManager.PackPatchesExistBut2", "Pack patches exist in %# but %# says patching=\"none\" - a build that takes no patches must not ship patch lists", scan._packsFolder.str(),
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
            ScopedLock<mutex> lock{ _vfsMutex };
            for ( const MountedPack& mounted : _listMountedPack )
            {
                priority = mounted._priority > priority ? mounted._priority : priority;
            }
        }
        priority = ( priority / PackManagerInternal::kPriorityStep + 1 ) * PackManagerInternal::kPriorityStep; // 기본 팩 어느 것보다 높다
        for ( size_t orderIndex = 0; orderIndex < listOrder.size(); ++orderIndex )
        {
            const PackPatchManifest& manifest = listManifest[listOrder[orderIndex]];
            const DiskPath           packPath = scan._packsFolder.join( manifest._packFileName );
            if ( IContentFileSource::getCurrent().isFile( packPath ) == false )
            {
                SW_LOG_ERROR_ID( "PackManager.PackPatchNamesBut", "Pack patch %# -> %# names %# but the file is missing from %#", manifest._fromBuild, manifest._toBuild, manifest._packFileName, scan._packsFolder.str() );
                return false;
            }
            priority += PackManagerInternal::kPriorityStep; // 뒤 패치가 앞 패치를 덮는다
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
