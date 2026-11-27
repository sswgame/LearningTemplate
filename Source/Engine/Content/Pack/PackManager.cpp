#include "pch.h"

#include "Engine/Content/Pack/PackManager.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/AsyncFileIO.h"
#include "Core/File/ContentFileSource.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/Expected.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Hash/HashUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Network/Security/INetSecurityProvider.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/EngineConfig.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/Pack/PackPatch.h"
#include "Engine/Foundation/EngineSubsystems.h"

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
             * @param stem 마운트 도메인(예: "engine", "game/playground", "dlc/winter") 또는 패치 팩 파일 이름(확장자 제외. 예: "patch_game")
             * @param token 검색 우선순위 토큰(예: "game", "dlc", "engine")
             */
            static bool matchesTokenCaseInsensitive( string_view stem, string_view token )
            {
                if ( stem.empty() || token.empty() )
                    return false;

                if ( StringUtil::equals( stem, token, true ) )
                    return true;

                // token + '_' 또는 token + '.' 접두사와 맞춰 본다
                if ( stem.size() > token.size() && StringUtil::startsWith( stem, token, true ) )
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
                    string_view fileName;
                    PathText::getFileNamePart( packFileName, fileName );
                    PathText::removeExtension( fileName, stem );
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
                if ( stem.size() >= 6 && StringUtil::startsWith( stem, "patch_", true ) )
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
             * @brief "engine/textures/splash.dds" 나 "game/playground/maps/title.xml" 을 도메인과 나머지 경로로 나눕니다.
             */
            [[nodiscard]] static bool trySplitDomainPrefix( string_view relativePath, string_view& outDomain, string_view& outSubPath )
            {
                outDomain  = {};
                outSubPath = {};

                const size_t firstSlash = relativePath.find( '/' );
                if ( firstSlash == string_view::npos )
                    return false;

                const string_view firstPart = relativePath.substr( 0, firstSlash );
                // game/<pack>/... · dlc/<이름>/... 는 두 칸이 도메인이다. 예전에는 game 만 보아 dlc 팩에서 찾지 못했다.
                if ( StringUtil::equals( firstPart, "game", true ) || StringUtil::equals( firstPart, "dlc", true ) )
                {
                    const size_t secondSlash = relativePath.find( '/', firstSlash + 1 );
                    if ( secondSlash != string_view::npos )
                    {
                        outDomain  = relativePath.substr( 0, secondSlash ); // 예: "game/playground"
                        outSubPath = relativePath.substr( secondSlash + 1 );
                        return outSubPath.empty() == false;
                    }
                }

                outDomain  = firstPart; // 예: "engine", "common", "editor", "dlc"
                outSubPath = relativePath.substr( firstSlash + 1 );
                return outSubPath.empty() == false;
            }

            /** @brief 후보 파일 가운데 패치 목록(`*.packpatch.xml`)을 모두 읽습니다. 하나라도 읽지 못하면 이유를 남기고 false 입니다. */
            [[nodiscard]] static bool collectPatchManifests( const vector<DiskPath>& listCandidateFile, vector<PackPatchManifest>& outListManifest )
            {
                outListManifest.clear();
                for ( const DiskPath& candidatePath : listCandidateFile )
                {
                    const string& candidate = candidatePath.str();
                    if ( StringUtil::endsWith( candidate, PackPatchManifest::kManifestExtension, true ) == false )
                        continue;
                    string text;
                    if ( IContentFileSource::getCurrent().readTextFile( candidatePath, text ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackManager.PackPatchManifestCould", "Pack patch manifest could not be read: %#", candidate );
                        return false;
                    }
                    PackPatchManifest manifest;
                    if ( PackPatchManifest::parse( text, candidate, manifest ) == false )
                        return false;
                    outListManifest.push_back( std::move( manifest ) );
                }
                return true;
            }

            /** @brief @p packPath 가 패치 목록이 가리키는 패치 팩이면 true 입니다(파일 이름 비교, 대소문자 무시). */
            static bool isPatchPackFile( const string& packPath, const unordered_set<string>& uniquePatchFileNameLower )
            {
                string_view fileName;
                PathText::getFileNamePart( packPath, fileName );
                return uniquePatchFileNameLower.contains( StringUtil::toLower( fileName ) );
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
             * @details 두 단계입니다. 전체 경로의 해시로 모든 팩을 보고, 그다음 경로가 도메인으로 시작하면(`engine/…`) 그 도메인 팩에서
             *          나머지 경로로 봅니다. `hasFile` · `readFile` · `readTextFile` 이 함께 씁니다. 잠금은 부르는 쪽이 쥡니다.
             * @return 방문자가 true 를 반환한 적이 있으면 true 입니다.
             */
            template <typename VisitFn>
            static bool visitPacksWithFullKey( const vector<MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                const uint64 pathHash  = HashUtil::computeStringHash64( relativePath );
                const size_t packLimit = findProvidingPackLimit( listMountedPack, pathHash );
                for ( size_t packIndex = 0; packIndex < packLimit; ++packIndex )
                {
                    const MountedPack& mounted      = listMountedPack[packIndex];
                    const bool         bPackHasFile = mounted._pReader != nullptr && mounted._pReader->hasFile( pathHash ) && visit( mounted, pathHash, relativePath );
                    if ( bPackHasFile )
                        return true;
                }

                string_view queryDomain;
                string_view subPath;
                if ( trySplitDomainPrefix( relativePath, queryDomain, subPath ) == false )
                    return false;

                const uint64 subHash = HashUtil::computeStringHash64( subPath );
                for ( size_t packIndex = 0; packIndex < packLimit; ++packIndex )
                {
                    const MountedPack& mounted = listMountedPack[packIndex];
                    if ( mounted._pReader == nullptr || StringUtil::equals( mounted._domainName, queryDomain, true ) == false )
                        continue;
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
                const uint64 pathHash  = HashUtil::computeStringHash64( relativePath );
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
             * @details 도메인이 붙은 키(`engine/…` · `game/playground/…`)는 그대로 찾는다(`visitPacksWithFullKey`). 도메인 없는 키(`textures/x.dds`)는 도메인 팩의 우선순위 순서로
             *          `<도메인>/<키>` 전체 키를 만들어 같은 규칙으로 찾는다 - 그래야 패치 팩(전체 경로로 담는다)의 교체와 지움 목록이 도메인 없는 읽기에도 보인다.
             *          예전에는 도메인 없는 키가 도메인 팩의 도메인을 뗀 항목에 바로 맞아, 패치가 바꾸거나 지운 파일을 옛 것으로 읽었다.
             *          방문자가 받는 `pathInPack` 은 이 호출 안에서만 유효하다(만든 키를 가리킬 수 있다).
             */
            template <typename VisitFn>
            static bool visitPacksWithFile( const vector<MountedPack>& listMountedPack, string_view relativePath, VisitFn&& visit )
            {
                string_view queryDomain;
                string_view subPath;
                if ( trySplitDomainPrefix( relativePath, queryDomain, subPath ) )
                {
                    for ( const MountedPack& mounted : listMountedPack )
                    {
                        if ( StringUtil::equals( mounted._domainName, queryDomain, true ) )
                            return visitPacksWithFullKey( listMountedPack, relativePath, visit );
                    }
                }
                // 붙은 도메인 팩이 없는 도메인의 키(`mods/<id>/…`, 소스 구성의 `game/playground/…`)는 패치 팩(전체 경로로 담는다)에서 그대로 찾는다.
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
        , _bTrustRetired{ SW_FALSE }
        , _chunkManifest{}
        , _packsDirectory{}
    {
    }

    PackManager::~PackManager()
    {
        unmountAll();
    }

    PackManager::PackManager( PackManager&& other ) noexcept
        : _bTrustRetired{ SW_FALSE }
    {
        ScopedLock<mutex> lock{ other._vfsMutex };
        _listMountedPack = std::move( other._listMountedPack );
        _dlcValidator    = std::move( other._dlcValidator );
        _chunkManifest   = std::move( other._chunkManifest );
        _packsDirectory  = std::move( other._packsDirectory );
        _contentSource.store( other._contentSource.load( std::memory_order_relaxed ), std::memory_order_relaxed );
        _patchPackCount.store( PackManagerInternal::countPatchPacks( _listMountedPack ), std::memory_order_release );
        other._patchPackCount.store( 0, std::memory_order_release );
    }

    PackManager& PackManager::operator=( PackManager&& other ) noexcept
    {
        if ( this != &other )
        {
            ScopedLockPair<mutex> lock{ _vfsMutex, other._vfsMutex };
            _listMountedPack = std::move( other._listMountedPack );
            _dlcValidator    = std::move( other._dlcValidator );
            _chunkManifest   = std::move( other._chunkManifest );
            _packsDirectory  = std::move( other._packsDirectory );
            _contentSource.store( other._contentSource.load( std::memory_order_relaxed ), std::memory_order_relaxed );
            refreshPatchPackCount();
            other._patchPackCount.store( 0, std::memory_order_release );
        }
        return *this;
    }

    bool PackManager::findSiblingOverlapLocked( const string& packPath, const string& mountDomain, const vector<uint64>& listPathHash, string& outSiblingPath, uint64& outPathHash ) const
    {
        if ( mountDomain.empty() )
            return false; // 패치 팩은 형제가 아니다 — 뒤가 이긴다
        for ( const MountedPack& mounted : _listMountedPack )
        {
            // 같은 파일을 다시 붙이는 것은 형제가 아니다(앞 마운트를 바꿔 끼운다).
            const bool bSibling = mounted._pReader != nullptr && mounted._domainName == mountDomain && PathText::isSameDiskPath( mounted._pReader->getPackPath(), packPath ) == false;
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

    bool PackManager::mountPack( string_view packFilePath, int32 priority )
    {
        return mountReader( packFilePath, priority, vector<uint64>{}, false, nullptr );
    }

    bool PackManager::mountPatchPack( string_view packFilePath, int32 priority, const vector<string>& listRemovedPath, const PackIndexTrust* pTrust )
    {
        vector<uint64> listRemovedPathHash;
        listRemovedPathHash.reserve( listRemovedPath.size() );
        for ( const string& removedPath : listRemovedPath )
        {
            listRemovedPathHash.push_back( HashUtil::computeStringHash64( removedPath ) );
        }
        VectorUtil::sort( listRemovedPathHash );
        return mountReader( packFilePath, priority, std::move( listRemovedPathHash ), true, pTrust );
    }

    bool PackManager::mountReader( string_view packFilePath, int32 priority, vector<uint64> listRemovedPathHash, const bool bPatch, const PackIndexTrust* pTrust )
    {
        if ( packFilePath.empty() )
            return false;

        const string normalizedPath = PathText::normalizeSeparators( packFilePath );

        shared_ptr<PackReader> pReader = sw::make_shared<PackReader>();
        if ( pReader->open( normalizedPath, pTrust ) == false )
        {
            SW_LOG_ERROR_ID( "PackManager.FailedOpenMountPack", "Failed to open and mount pack: %#", packFilePath );
            return false;
        }
        if ( pTrust != nullptr )
            followTrustProvider( *pTrust->_pProvider );
        // 도메인은 팩이 적은 것이다(파일 이름 추측 아님). 도메인 팩은 도메인이, 패치 팩은 없어야 한다 - 항목 경로의 뜻이 다르다.
        string mountDomain = pReader->getMountDomain();
        if ( mountDomain.empty() != bPatch )
        {
            SW_LOG_ERROR_ID( "Pack.MountDomainMismatch", "Pack %# has mount domain '%#' but is mounted as a %# pack - domain packs name their domain, patch packs have none", packFilePath, mountDomain,
                             bPatch ? "patch" : "domain" );
            return false;
        }

        int32 effectivePriority = priority;
        if ( effectivePriority <= 0 )
            effectivePriority = PackManagerInternal::computePackDefaultPriority( packFilePath, mountDomain, engine::getSubsystem<AssetPaths>().getSearchPriority() );
        if ( effectivePriority <= 0 )
        {
            SW_LOG_ERROR_ID( "Pack.NoPriority", "Pack %# (domain '%#') matches no token of the resource search priority - add it to EngineConfig._listResourcePriority or mount it with a priority",
                             packFilePath, mountDomain );
            return false;
        }

        // DLC 소유권을 확인한다. 확인할 수단(소유권 검사기)이 없으면 붙이지 않는다 — 예전에는 검사기가 없으면 통과해, 유료 DLC 팩이 누구에게나 붙었다.
        const uint32 dlcAppID = pReader->getDLCAppID();
        if ( dlcAppID > 0 )
        {
            if ( _dlcValidator.isBound() == false )
            {
                SW_LOG_ERROR_ID( "PackManager.NoDLCValidator", "DLC pack %# (DLC AppID %#) needs an entitlement validator (setDLCEntitlementValidator) - not mounted", packFilePath, dlcAppID );
                return false;
            }
            if ( _dlcValidator( dlcAppID ) == false )
            {
                SW_LOG_WARNING_ID( "PackManager.AccessDeniedDLCPack", "Access denied for DLC pack %# (DLC AppID %# not owned)", packFilePath, dlcAppID );
                return false;
            }
        }

        // 같은 도메인의 형제 팩(나눈 팩 · 청크)은 항목이 겹치지 않는다 — 겹치면 어느 쪽이 이길지 조용히 정하지 않고 거절한다(뒤가 이기는 것은 패치뿐이다).
        // 검사와 붙이기는 같은 잠금 안이다 — 두 형제를 동시에 붙여도 서로를 놓치지 않는다. 경로 해시는 잠금 밖에서 모으고, 로그는 잠금을 놓은 뒤 쓴다.
        vector<uint64> listPathHash;
        if ( mountDomain.empty() == false )
            pReader->collectPathHashes( listPathHash );
        string overlapSiblingPath;
        uint64 overlapPathHash = 0;
        {
            UniqueLock<mutex> lock{ _vfsMutex };
            if ( findSiblingOverlapLocked( normalizedPath, mountDomain, listPathHash, overlapSiblingPath, overlapPathHash ) )
            {
                lock.unlock();
                PackFileEntry entry;
                (void)pReader->getFileEntry( overlapPathHash, entry );
                SW_LOG_ERROR_ID( "PackManager.SiblingPacksOverlap", "Pack %# and %# both hold '%#' in domain '%#' - sibling packs of a domain must not overlap (cook the packs again)",
                                 normalizedPath, overlapSiblingPath, entry._relativePath, mountDomain );
                return false;
            }

            // 이미 마운트되어 있으면 이전 팩을 뺀다
            for ( auto it = _listMountedPack.begin(); it != _listMountedPack.end(); ++it )
            {
                if ( it->_pReader != nullptr && PathText::isSameDiskPath( it->_pReader->getPackPath(), normalizedPath ) )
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
            VectorUtil::stableSort( _listMountedPack, Descending<&MountedPack::_priority>{} );
            refreshPatchPackCount();
        }

        SW_LOG_INFO_ID( "PackManager.MountedResourcePackPriority", "Mounted resource pack: %# (Priority: %#)", normalizedPath, effectivePriority );
        return true;
    }

    bool PackManager::unmountPack( string_view packFilePath )
    {
        if ( packFilePath.empty() )
            return false;

        shared_ptr<PackReader> pUnmounted;
        {
            ScopedLock<mutex> lock{ _vfsMutex };
            for ( auto it = _listMountedPack.begin(); it != _listMountedPack.end(); ++it )
            {
                if ( it->_pReader != nullptr && PathText::isSameDiskPath( it->_pReader->getPackPath(), packFilePath ) )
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
        SW_LOG_INFO_ID( "PackManager.UnmountedResourcePack", "Unmounted resource pack: %#", packFilePath );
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
                if ( PackManagerInternal::isPathVisibleInPack( _listMountedPack, HashUtil::computeStringHash64( entryPath ), packIndex ) )
                    outListPath.push_back( std::move( entryPath ) );
            }
        }

        // 도메인 팩은 도메인을 뗀 경로로 담겨 있다(`visitPacksWithFile` 의 둘째 단계와 같은 규칙).
        string_view queryDomain;
        string_view subFolder;
        if ( PackManagerInternal::trySplitDomainPrefix( relativeFolder, queryDomain, subFolder ) == false )
            return;
        vector<string> listPathInPack;
        for ( size_t packIndex = 0; packIndex < _listMountedPack.size(); ++packIndex )
        {
            const MountedPack& mounted = _listMountedPack[packIndex];
            if ( mounted._pReader == nullptr || StringUtil::equals( mounted._domainName, queryDomain, true ) == false )
                continue;
            listPathInPack.clear();
            mounted._pReader->collectFolderEntries( subFolder, listPathInPack );
            for ( const string& pathInPack : listPathInPack )
            {
                string fullPath = PathText::joinPath( queryDomain, pathInPack );
                if ( PackManagerInternal::isPathVisibleInPack( _listMountedPack, HashUtil::computeStringHash64( fullPath ), packIndex ) )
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

    bool PackManager::readFile( string_view relativePath, vector<uint8>& outBytes ) const
    {
        if ( relativePath.empty() )
            return false;

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        return pReader != nullptr && pReader->readFile( pathHash, outBytes );
    }

    bool PackManager::readTextFile( string_view relativePath, string& outText, string* pOutMountedPackPath ) const
    {
        if ( relativePath.empty() )
            return false;

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr || pReader->readTextFile( pathInPack, outText ) == false )
            return false;
        if ( pOutMountedPackPath != nullptr )
            *pOutMountedPackPath = pReader->getPackPath();
        return true;
    }

    AsyncReadHandle PackManager::readFileAsync( AsyncFileIO& io, string_view relativePath, AsyncIOPriority priority, const AssetReadCompleteDelegate& onComplete ) const
    {
        if ( relativePath.empty() )
            return AsyncReadHandle{};

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr )
            return AsyncReadHandle{};
        return pReader->readFileAsync( io, pathHash, priority, onComplete );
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

    AsyncReadHandle PackManager::readRangeAsync( AsyncFileIO& io, string_view relativePath, uint64 offset, uint64 size, AsyncIOPriority priority,
                                                 const AssetReadCompleteDelegate& onComplete ) const
    {
        if ( relativePath.empty() )
            return AsyncReadHandle{};

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr )
            return AsyncReadHandle{};
        if ( size > UINT32_MAX )
        {
            SW_LOG_ERROR_ID( "PackManager.RangeReadTooLarge", "Pack range read of '%#' asks %# bytes - a range is at most 4 GB", relativePath, size );
            return AsyncReadHandle{};
        }
        return pReader->readRangeAsync( io, pathHash, offset, size, priority, onComplete ); // 걸친 블록만 읽어 푼다(Blocks) · 저장 구간 그대로(Stored)
    }

    bool PackManager::readRange( string_view relativePath, uint64 offset, uint64 size, vector<uint8>& outBytes ) const
    {
        if ( relativePath.empty() )
            return false;

        uint64                       pathHash{ 0 };
        string                       pathInPack;
        const shared_ptr<PackReader> pReader = findReaderWithFile( relativePath, pathHash, pathInPack );
        if ( pReader == nullptr )
            return false;
        if ( size > UINT32_MAX )
        {
            SW_LOG_ERROR_ID( "PackManager.RangeReadTooLarge", "Pack range read of '%#' asks %# bytes - a range is at most 4 GB", relativePath, size );
            return false;
        }
        return pReader->readRange( pathHash, offset, size, outBytes );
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
            outListSource.push_back( pReader->getPackPath() );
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

    bool PackManager::scanAndMountPacks( string_view packsDirectory )
    {
        const IContentFileSource& source      = IContentFileSource::getCurrent();
        const DiskPath            packsFolder = FileUtil::toDiskPath( packsDirectory ); // 팩 폴더는 이 입구에서 한 번 형식 경로가 된다
        if ( packsFolder.empty() || source.isFolder( packsFolder ) == false )
            return false;

        vector<DiskPath> listCandidateFile;
        if ( source.collectFiles( packsFolder, listCandidateFile ) == false )
        {
            // 일부 팩만 마운트하면 빠진 팩의 파일이 아래 팩 판으로 조용히 바뀐다 — 아무것도 마운트하지 않는다.
            SW_LOG_ERROR_ID( "PackManager.PackFolderCouldNot", "Pack folder '%#' could not be listed completely - no pack is mounted", packsDirectory );
            return false;
        }

        if ( listCandidateFile.empty() )
            return false;

        // 청크 목록이 적은 팩(씬 청크 · 공유 청크)은 기동 필수가 아니다 — 씬을 열 때 마운트한다(`PackChunkLoader`). 목록을 못 읽으면 어느 팩이 필수인지 모르므로 아무것도 마운트하지 않는다.
        _packsDirectory = PathText::trimTrailingSlashes( packsDirectory );
        _chunkManifest  = PackChunkManifest{};
        for ( const DiskPath& candidatePath : listCandidateFile )
        {
            const string& candidate = candidatePath.str();
            string_view   fileName;
            PathText::getFileNamePart( candidate, fileName );
            if ( PackChunkManifest::isFileName( fileName ) == false )
                continue;
            // 도메인마다 한 파일이다 — 씬이 다른 도메인의 청크를 가리키므로 모두 합친다(같은 청크 · 씬이 두 파일에 있으면 오류).
            string            text;
            PackChunkManifest domainManifest;
            if ( source.readTextFile( candidatePath, text ) == false || PackChunkManifest::parse( text, candidate, domainManifest ) == false ||
                 _chunkManifest.merge( domainManifest, candidate ) == false )
            {
                SW_LOG_ERROR_ID( "PackManager.ChunkManifestUnreadable", "Pack chunk manifest '%#' could not be read - no pack is mounted", candidate );
                return false;
            }
        }

        // 패치 목록이 가리키는 팩은 기본 팩이 아니다 — 지움 목록과 함께 사슬 순서로 따로 마운트한다. 목록을 못 읽으면 어느 팩이 패치인지 모르므로 아무것도 마운트하지 않는다.
        vector<PackPatchManifest> listManifest;
        if ( PackManagerInternal::collectPatchManifests( listCandidateFile, listManifest ) == false )
            return false;

        // 패치 팩 이름(대소문자 무시)을 한 번 색인한다 — 팩 파일마다 패치 목록을 훑지 않는다(팩 수 × 쌓인 패치 수).
        unordered_set<string> uniquePatchFileNameLower;
        for ( const PackPatchManifest& manifest : listManifest )
        {
            uniquePatchFileNameLower.insert( StringUtil::toLower( manifest._packFileName.c_str() ) );
        }
        bool           bAnyMounted = false;
        vector<string> listMountedPath;
        for ( const DiskPath& candidatePath : listCandidateFile )
        {
            const string& packPath = candidatePath.str();
            if ( PathText::hasAnyExtension( packPath, { ".pack", ".swpk" } ) == false || PackManagerInternal::isPatchPackFile( packPath, uniquePatchFileNameLower ) )
                continue;
            string_view packFileName;
            PathText::getFileNamePart( packPath, packFileName );
            if ( _chunkManifest.isDeferredPack( packFileName ) )
                continue;

            if ( mountPack( packPath ) ) // 우선순위는 팩의 마운트 도메인으로 정한다(`mountReader`)
            {
                bAnyMounted = true;
                listMountedPath.push_back( packPath );
            }
        }
        if ( bAnyMounted == false || listManifest.empty() )
            return bAnyMounted;

        // 패치를 적용하지 못하면 기본 팩만 마운트된 절반만 패치된 게임이 되므로, 이 호출이 마운트한 팩을 모두 해제하고 실패한다.
        if ( mountPatchChain( packsDirectory, listManifest, listMountedPath ) == false )
        {
            for ( const string& mountedPath : listMountedPath )
            {
                (void)unmountPack( mountedPath );
            }
            return false;
        }
        return true;
    }

    bool PackManager::setPatchTrust( const PackPatchTrust& trust )
    {
        if ( trust._pProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "PackManager.PackPatchTrustNo", "Pack patch trust has no crypto provider - a signature requirement that cannot be checked is not accepted" );
            return false;
        }
        _patchTrust    = trust;
        _bTrustRetired = SW_FALSE;
        followTrustProvider( *trust._pProvider );
        return true;
    }

    void PackManager::followTrustProvider( INetSecurityProvider& provider )
    {
        if ( _trustRetiring.isActive() == false )
            _trustRetiring = provider.subscribeRetiring( SW_DELEGATE_METHOD( Delegate<void()>, &PackManager::onTrustProviderRetiring, this ) );
    }

    void PackManager::onTrustProviderRetiring()
    {
        if ( _patchTrust._pProvider != nullptr )
            _bTrustRetired = SW_TRUE;
        _patchTrust._pProvider = nullptr;
        _trustRetiring.reset();
        ScopedLock<mutex> lock{ _vfsMutex };
        for ( const MountedPack& mounted : _listMountedPack )
        {
            if ( mounted._pReader != nullptr )
                mounted._pReader->releaseDigestProvider();
        }
    }

    bool PackManager::verifyPatchSignatures( const vector<PackPatchManifest>& listManifest, const vector<size_t>& listOrder, vector<PackIndexTrust>& outListTrust ) const
    {
        outListTrust.clear();
        if ( _bTrustRetired == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "PackManager.TrustProviderRetired", "Pack patch signatures cannot be checked - the crypto provider is gone" );
            return false;
        }
        if ( _patchTrust._pProvider == nullptr )
            return true; // 신뢰 설정이 없는 채널은 서명을 보지 않는다
        // 목록의 서명만 본다 — 팩 바이트는 읽지 않는다. 색인 요약은 마운트가 여는 핸들로 견주고 페이로드는 읽을 때 블록마다 견준다(확인한 핸들이 곧 읽는 핸들).
        outListTrust.resize( listOrder.size() );
        for ( size_t orderIndex = 0; orderIndex < listOrder.size(); ++orderIndex )
        {
            const PackPatchManifest& manifest = listManifest[listOrder[orderIndex]];
            if ( PackPatchManifest::verify( *_patchTrust._pProvider, _patchTrust._publicKey, manifest, manifest._packFileName, outListTrust[orderIndex] ) == false )
                return false;
        }
        return true;
    }

    string PackManager::makePackKey( string_view fileName ) const
    {
        StringBuilder<constant::buffer::kMax512> key;
        key.appendFormat( "%#/%#", _packsDirectory, fileName );
        return string( key.view() );
    }

    bool PackManager::mountPatchChain( string_view packsDirectory, const vector<PackPatchManifest>& listManifest, vector<string>& listMountedPath )
    {
        const string recordPath = makePackKey( PackBuildRecord::kFileName );
        string       recordText;
        if ( IContentFileSource::getCurrent().readTextFile( FileUtil::toDiskPath( recordPath ), recordText ) == false )
        {
            SW_LOG_ERROR_ID( "PackManager.PackPatchesExistBut", "Pack patches exist in %# but the installed build is unknown - %# is missing", packsDirectory, PackBuildRecord::kFileName );
            return false;
        }
        PackBuildRecord record;
        if ( PackBuildRecord::parse( recordText, recordPath, record ) == false )
            return false;
        if ( record._patching == PackPatching::None )
        {
            SW_LOG_ERROR_ID( "PackManager.PackPatchesExistBut2", "Pack patches exist in %# but %# says patching=\"none\" - a build that takes no patches must not ship patch lists", packsDirectory,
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
            const string             packPath = makePackKey( manifest._packFileName );
            if ( IContentFileSource::getCurrent().isFile( FileUtil::toDiskPath( packPath ) ) == false )
            {
                SW_LOG_ERROR_ID( "PackManager.PackPatchNamesBut", "Pack patch %# -> %# names %# but the file is missing from %#", manifest._fromBuild, manifest._toBuild, manifest._packFileName, packsDirectory );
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
