#include "pch.h"

#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Container/unordered_set.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetLoadTable.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Object/Prefab/PrefabPathStack.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

/**
 * @file PrefabCache.cpp
 * @brief 프리팹 로드 캐시, 스폰 · 중첩 스폰, 펼치기, 핫 리로드를 구현합니다.
 * @details 형식 셋 읽기 · 쓰기는 `PrefabAsset.cpp` 다.
 */

namespace sw
{
    namespace
    {
        struct PrefabCacheInternal
        {
            /** @brief @p object 아래의 오브젝트를 모두 파생으로 표시합니다(`SpawnLifetime::Derived`). */
            static void markChildrenTransient( const GameObject& object )
            {
                vector<GameObject*> listChild;
                object.getChildren( listChild );
                for ( GameObject* pChild : listChild )
                {
                    pChild->setTransient( true );
                    markChildrenTransient( *pChild );
                }
            }

            /** @brief 로드 검증에서 순환이 없다는 값입니다(`PrefabThreadChain::_cycleFloor`). */
            static constexpr size_t kNoCycle = static_cast<size_t>( constant::InvalidIndex::kUint64 );

            static constexpr const utf8* kDefaultInstance = "PrefabInstance";

            /** @brief `spawn` 이 상태를 다 썼으면 true 입니다. 중첩 부품을 하나라도 건너뛰었으면 오류를 알리고 false 입니다(유니티 Missing Prefab 은 에디터 씬에서만 남긴다). */
            [[nodiscard]] static bool isSpawnComplete( const optional<PrefabCache::NestedSpawnResult>& result, string_view instanceName )
            {
                return result.has_value() && result->validateComplete( instanceName );
            }

            /**
             * @brief 부품 @p pChild 를 부모 오브젝트 @p pParent 의 `attachKey` 씬 컴포넌트(비면 primary)에 붙입니다. 씬 컴포넌트가 없는 부품은 붙이지 않습니다.
             * @details 상대 위치를 그대로 둔다(`KeepRelative`) — 노드의 오버라이드가 적은 위치가 부모 기준 위치다.
             */
            static void attachNestedInstance( GameObject* pChild, GameObject* pParent, const string& attachKey )
            {
                SceneComponent* pChildRoot = pChild->getPrimarySceneComponent();
                if ( pChildRoot == nullptr )
                    return;
                SceneComponent* pTarget = pParent->getPrimarySceneComponent();
                if ( attachKey.empty() == false )
                {
                    Component* pKeyed = ComponentStableKey::findComponent( pParent, attachKey );
                    if ( pKeyed != nullptr && pKeyed->isSceneComponent() )
                    {
                        pTarget = static_cast<SceneComponent*>( pKeyed );
                    }
                    else
                    {
                        SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabInstanceAttaches", "Nested prefab instance '%#' attaches to '%#', which '%#' does not have - it is attached to the primary scene component",
                                           pChild->getName().c_str(), attachKey, pParent->getName().c_str() );
                    }
                }
                if ( pTarget == nullptr )
                {
                    SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabInstanceNo", "Nested prefab instance '%#' has no scene component of '%#' to attach to - it is left at the root", pChild->getName().c_str(),
                                       pParent->getName().c_str() );
                    return;
                }
                if ( pChildRoot->attachToComponent( pTarget ) == false )
                    SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabInstanceCould", "Nested prefab instance '%#' could not be attached to '%#'", pChild->getName().c_str(), pParent->getName().c_str() );
            }

            /** @brief 부품 경로 @p partPath 의 토막이 모두 노드 지역 id 키(`#<16진>`)면 true 입니다 — 옛 목록 인덱스 토막(`1/0`)은 받지 않는다. */
            static bool isNodeKeyPath( string_view partPath )
            {
                bool bAllKeys = partPath.empty() == false;
                // 빈 토막(`a//b`)도 넘겨 받아 키가 아니라고 거절한다.
                StringUtil::forEachToken( partPath, "/", StringSplitParams{}, [&bAllKeys]( string_view token )
                {
                    bAllKeys = bAllKeys && ComponentStableKey::parseKey( token ).has_value();
                    return bAllKeys;
                } );
                return bAllKeys;
            }

            /** @brief 부품 @p partPath 에 덮어쓴 것이 하나라도 있으면 true 입니다. */
            static bool hasPartOverride( const vector<PrefabPartOverride>& listPartOverride, const string& partPath )
            {
                return ContainerUtil::containsIf( listPartOverride, [&]( const PrefabPartOverride& part )
                { return part._partPath == partPath; } );
            }

            /** @brief @p listPartOverride 가운데 경로가 @p partPath 인 것을 문서 순서대로 @p inoutStateXML 에 얹습니다. 얹지 못하면 false 입니다. */
            [[nodiscard]] static bool applyPartOverrides( const vector<PrefabPartOverride>& listPartOverride, const string& partPath, string& inoutStateXML )
            {
                for ( const PrefabPartOverride& part : listPartOverride )
                {
                    if ( part._partPath != partPath )
                        continue;
                    string merged;
                    if ( PrefabOverrides::tryMakeInstanceState( inoutStateXML, part._overrideXML, {}, merged ) == false )
                        return false;
                    inoutStateXML = std::move( merged );
                }
                return true;
            }

            /**
             * @brief 원본 노드 @p node(원본 @p source, 부품 @p partPath)의 아래 부품에 얹을 덮어쓴 것을 @p outListPart 에 모읍니다 — 스폰과 펼치기가 같은 규칙을 쓴다.
             * @details 차례는 원본이 변형이면 그 다른 점, 노드가 부품 아래에 덮어쓴 것(`<Part>`), 바깥 것 @p listEnclosingPart 다. 안쪽이 앞이라 같은 부품이면 바깥 것이
             *          나중에 얹혀 이긴다(유니티: 씬 인스턴스의 오버라이드가 바깥 프리팹의 오버라이드를 이긴다). 안쪽 경로는 바깥 루트에서 측정한 경로로 바꾼다.
             *          노드의 `<Part>` 를 읽지 못하면 오류를 알리고 그것 없이 모은 뒤 false 입니다.
             */
            [[nodiscard]] static bool composeInnerParts( const PrefabInstanceNode& node, const PrefabAsset& source, string_view partPath, const vector<PrefabPartOverride>& listEnclosingPart,
                                                         vector<PrefabPartOverride>& outListPart )
            {
                const bool bNodePartsRead = PrefabOverrides::collectPartOverrides( node._overrideXML, outListPart );
                if ( bNodePartsRead == false )
                    outListPart.clear();
                outListPart.insert( outListPart.begin(), source.getVariantPartOverrides().begin(), source.getVariantPartOverrides().end() );
                VectorUtil::removeIf( outListPart, [partPath]( const PrefabPartOverride& inner )
                {
                    if ( isNodeKeyPath( inner._partPath ) )
                        return false;
                    SW_LOG_ERROR_ID( "Prefab.NestedPartPathNotKeyed", "Override of nested prefab part '%#' under '%#' is not a path of node id keys (#<16 hex>) - old index paths are no longer read", inner._partPath, partPath );
                    return true;
                } );
                for ( PrefabPartOverride& inner : outListPart )
                {
                    inner._partPath = PrefabPartOverride::joinPath( partPath, inner._partPath );
                }
                outListPart.insert( outListPart.end(), listEnclosingPart.begin(), listEnclosingPart.end() );
                return bNodePartsRead;
            }

            /** @brief @p asset 이 읽을 때 다른 프리팹을 합쳤거나(변형) 원본을 경로로 둔 중첩 인스턴스가 있으면 true 입니다. 원본 칸을 뗄 때 함께 떼야 다음 로드가 다시 합친다. */
            static bool usesOtherPrefab( const PrefabAsset& asset )
            {
                return asset.getBasePath().empty() == false || asset.hasSourceNestedInstances();
            }
        };

        /**
         * @brief 한 스레드가 프리팹을 펼치는 호출 사슬의 상태입니다 — 소유자는 그 스레드입니다.
         * @details 재진입하는 호출 사슬(컴포넌트가 로드 뒤 같은 프리팹을 스폰한다 · 원본을 로드하다 중첩 원본을 로드한다)의 순환을 막는 기록이라, 공유 상태가 아니라
         *          사슬을 도는 스레드의 상태다. 씬을 읽는 워커와 게임 스레드가 동시에 펼치므로 스레드마다 하나이고, 한 이름공간 변수(함수 안 정적 지역 셋이 아니다)에 모았다.
         */
        struct PrefabThreadChain
        {
            /** @brief 이 스레드가 스폰 중인 프리팹 경로입니다. 스폰 · 중첩 스폰 · 펼치기가 같이 씁니다.
             *         컴포넌트가 로드 뒤 같은 프리팹을 스폰하는 순환과, 로드한 뒤 원본을 고쳐 생긴 중첩 순환을 막는다. */
            PrefabPathStack::List _spawnStack;
            /** @brief 이 스레드가 중첩 인스턴스를 검증하며 로드 중인 프리팹 경로입니다(`PrefabCache::validateNestedInstances`). 스폰 스택과 따로 둔다 — 런타임 스폰이 로드를 실패시키지 않게. */
            PrefabPathStack::List _loadStack;
            /** @brief 이 스레드가 변형을 읽으며 따라가는 부모 경로입니다(순환 · 깊이 검사, `PrefabCache::loadVariantBase`). 중첩 원본을 읽는 동안은 비운다 — 다른 사슬이다. */
            PrefabPathStack::List _variantStack;
            /** @brief 로드 스택에서 찾은 순환의 시작 깊이입니다. 순환에 든 프리팹(그 깊이 이상)은 로드에 실패하고, 시작 깊이의 프리팹이 끝날 때 지운다. */
            size_t _cycleFloor{ PrefabCacheInternal::kNoCycle };
        };

        thread_local PrefabThreadChain t_prefabChain;
    } // namespace

    /**
     * @struct PrefabLoadPolicy
     * @brief 프리팹 캐시의 표(`AssetLoadTable`) 정책입니다. 표가 프리팹을 쥔다(강한 참조) — 스폰마다 파일을 다시 읽지 않고, 다시 읽기 · 비우기만 칸을 뗀다.
     *        요청 인자는 로드 작업이 읽을 캐시입니다.
     */
    struct PrefabLoadPolicy
    {
        using ValueType                            = const PrefabAsset;
        using LoadOperation                        = PrefabLoadOperation;
        static constexpr AssetRetention kRetention = AssetRetention::Strong;

        static string                          makeKey( string_view path ) { return PrefabCache::makeCacheKey( path ); }
        static shared_ptr<PrefabLoadOperation> createOperation( string_view path, PrefabCache* pCache ) { return sw::make_shared<PrefabLoadOperation>( pCache, path ); }
        static void                            joinLoading( PrefabLoadOperation& /*operation*/, PrefabCache* /*pCache*/ ) {}
        static bool                            acceptLive( ValueType& /*live*/, PrefabCache* /*pCache*/ ) { return true; }
    };

    SW_BUILT_IN_ASSET_CACHE( PrefabCache, PrefabCache );

    string PrefabCache::makeCacheKey( string_view assetRelativePath )
    {
        // 다른 철자 · GUID 참조 글도 한 칸이다(`AssetIndex::toCacheKey` — 두 벌 올리지 않고, 순환 검사도 같은 키로 본다).
        string key = AssetIndex::toCacheKey( assetRelativePath );

        // 원본 · 쿠킹본(`.prefab.xml` · `.prefab.bin`)은 확장자 없는 이름(`.prefab`) 한 칸이다. 접미사는 종류의 표(`PrefabAssetType::kArrAssetSuffix`)가 정한다.
        const AssetSuffix* pSuffix = PrefabAsset::kAssetType.findSuffix( key );
        if ( pSuffix == nullptr || pSuffix->_role == AssetSuffixRole::CookedAlias )
            return key;
        for ( const AssetSuffix& alias : PrefabAssetType::kArrAssetSuffix )
        {
            if ( alias._role == AssetSuffixRole::CookedAlias )
            {
                key.resize( key.size() - pSuffix->_text.size() );
                key.append( alias._text.data(), alias._text.size() );
                break;
            }
        }
        return key;
    }

    bool PrefabCache::isCached( string_view assetRelativePath ) const
    {
        if ( assetRelativePath.empty() )
            return false;

        return _pTable->findLive( assetRelativePath ) != nullptr;
    }

    size_t PrefabCache::getCachedCount() const
    {
        return _pTable->countLive();
    }

    void PrefabCache::collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const
    {
        // 읽으며 남긴 바이트(노드 표 · 스폰 원형까지)다. 재지 않는 구성(배포본)은 객체 크기만 안다.
        const AssetLoadTable<PrefabLoadPolicy>& table = *_pTable;
        table.forEachLive( [&table, &outListEntry]( const string& key, const PrefabAsset& /*asset*/, uint32 referenceCount )
        { outListEntry.push_back( AssetMemoryEntry{ key, MathUtil::max<uint64>( sizeof( PrefabAsset ), table.findLoadedBytes( key ) ), 0, referenceCount } ); } );
    }

    void PrefabCache::clear()
    {
        _pTable->clear();
        getCacheStats().recordClear();
    }

    size_t PrefabCache::evictDomain( string_view domain )
    {
        // 표가 세대를 올려, 떼기 전에 그 도메인을 읽기 시작한 로드도 결과를 넣지 못한다.
        return _pTable->eraseIf( [domain]( const string& key, const PrefabAsset& asset )
        { return AssetPaths::isUnderDomain( key, domain ) || PrefabCacheInternal::usesOtherPrefab( asset ); } );
    }

    PrefabCache::PrefabCache()
        : AssetCacheBase{ AssetCacheBase::Tracking::counted( kAssetTypeName ) }
        , _pTable{ make_unique<AssetLoadTable<PrefabLoadPolicy>>( kMemoryTag ) }
    {
    }

    PrefabCache::~PrefabCache()
    {
        // 워커가 아직 이 캐시로 읽고 있을 수 있다(로드 작업이 원시 포인터를 쥔다). 모두 끝날 때까지 기다린다.
        _pTable->waitForLoads();
    }

    PrefabLoadOperation::PrefabLoadOperation( PrefabCache* pCache, string_view path )
        : AssetLoadOperation{ PrefabCache::kAssetTypeName, path, PrefabCache::kMemoryTag }
        , _pCache{ pCache }
        , _pAsset{}
    {
    }

    void PrefabLoadOperation::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        if ( _pAsset == nullptr )
            return;
        const vector<string>& listPath = _pAsset->getSpawnAssetPaths();
        inoutListPath.insert( inoutListPath.end(), listPath.begin(), listPath.end() );
    }

    expected<void> PrefabLoadOperation::runLoad()
    {
        // 결과가 표에 든 뒤에 진행 중 표에서 빠진다(`AssetLoadTable::finishLoad` — `loadOnCallingThread` 의 끝).
        _pAsset = _pCache->loadOnCallingThread( getPath() );
        if ( _pAsset == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "the prefab could not be loaded (the loader logged why)", getPath() } );
        return {};
    }

    PrefabHandle PrefabCache::request( string_view assetRelativePath )
    {
        return requestWith( assetRelativePath, TaskExecutionThread::Worker );
    }

    AssetPin PrefabCache::pinAsset( string_view relativePath )
    {
        if ( AssetTypeRegistry::isPathOfType( relativePath, PrefabAsset::kAssetType ) == false )
            return {};
        const shared_ptr<PrefabLoadOperation> pOperation = request( relativePath ).getOperation();
        return AssetPin{ pOperation, pOperation };
    }

    PrefabHandle PrefabCache::requestWith( string_view assetRelativePath, TaskExecutionThread placement )
    {
        return PrefabHandle{ _pTable->request( assetRelativePath, placement, getCacheStats(), this ) };
    }

    shared_ptr<const PrefabAsset> PrefabCache::loadPrefab( string_view assetRelativePath )
    {
        // 기다림이 계약이다 — 씬 · 중첩 프리팹 · 에디터 명령은 받은 자산으로 그 자리에서 객체를 짓는다. 기다리지 않을 곳은 `request` 핸들을 든다.
        shared_ptr<const PrefabAsset> live = _pTable->findRequested( assetRelativePath, getCacheStats(), this );
        if ( live != nullptr )
            return live;
        return requestWith( assetRelativePath, TaskExecutionThread::CallingThread ).wait();
    }

    shared_ptr<const PrefabAsset> PrefabCache::loadOnCallingThread( string_view assetRelativePath )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const string          resolvedPath = string( assetRelativePath );
        // 읽는 사이 캐시를 버리면(다시 읽기 · 비우기 — 세대가 바뀜) 표의 끝이 결과를 넣지 않고 요청한 쪽에만 준다(옛 파일 내용이 다시 살아나지 않게).
        const uint32 generation = _pTable->getGeneration();

        // 어느 길이든 표의 끝(`finishLoad`)을 지나 진행 중 표에서 빠진다 — 이 스레드가 로드 작업의 단계면 그 칸이다.
        shared_ptr<const PrefabAsset> live = _pTable->findLive( resolvedPath );
        if ( live != nullptr )
            return _pTable->finishLoad( resolvedPath, std::move( live ), 0, generation );

        const ScopedAllocationMeter meter; // 중첩 프리팹은 이 함수를 다시 지나 그 프리팹의 줄이 센다
        const auto                  readAsset = [this, &resolvedPath]() -> shared_ptr<PrefabAsset>
        {
            shared_ptr<PrefabAsset> asset = sw::make_shared<PrefabAsset>();

            // 쿠킹본 이름은 쿠커(`PrefabCooker::cookAll`)와 같은 규칙 하나다(`AssetCookPath`).
            string binPath = AssetCookPath::toCookedPath( resolvedPath );
            if ( binPath.empty() )
                binPath = resolvedPath;

            if ( AssetIO::usesSource() == false )
            {
                if ( asset->load( AssetID{ binPath }, SerializeFormat::Binary ) == false )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.CookedContentRequiresCooked", "Cooked content requires the cooked prefab: %#", binPath );
                    return nullptr;
                }
            }
            else
            {
                // 소스를 읽는 구성은 소스(XML)만 본다. 소스가 없을 때 옆에 남은 쿠킹본(.bin)을 대신 읽으면 옮기거나 지운 프리팹이
                // 낡은 내용으로 살아나 실패가 가려진다(언리얼 · 유니티의 에디터도 쿠킹 데이터를 보지 않는다).
                const bool bSourceLoaded = asset->loadFromSourceFile( AssetID{ resolvedPath }, this );
                if ( bSourceLoaded == false )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.PrefabSourceCouldNot", "Prefab source could not be loaded: %#", resolvedPath );
                    return nullptr;
                }
            }

            // 중첩 인스턴스가 순환하면 로드 오류다(캐시에 넣지 않는다). 원본은 여기서 재귀로 로드되어 캐시에 든다.
            if ( validateNestedInstances( *asset, PrefabCache::makeCacheKey( resolvedPath ) ) == false )
                return nullptr;
            // 스폰 원형은 const 로 내주기 전에 여기서 한 번 짓는다 — 스폰은 상태 글을 다시 파싱하지 않는다(감사 A-15).
            if ( asset->createSpawnTemplate() == false )
                return nullptr;
            return asset;
        };
        shared_ptr<PrefabAsset> asset       = readAsset();
        const uint64            loadedBytes = asset != nullptr ? meter.getRetainedBytes() : 0u;
        return _pTable->finishLoad( resolvedPath, std::move( asset ), loadedBytes, generation );
    }

    shared_ptr<const PrefabAsset> PrefabCache::loadVariantBase( PrefabCache* pCache, const string& basePath, const string_view sourceName )
    {
        PrefabPathStack::List& stack   = t_prefabChain._variantStack;
        const hashed_string    baseKey = PrefabPathStack::makeKey( PrefabCache::makeCacheKey( basePath ) );
        if ( VectorUtil::contains( stack, baseKey ) )
        {
            DataInheritance::reportCycle( basePath, sourceName );
            return nullptr;
        }
        // 깊이 상한은 엔진의 사본이다(로드 워커가 `EngineConfig` 를 직접 읽으면 설정 제자리 덮기와 겹친다). 없으면 대신 읽지 않고 진다.
        const optional<uint32> maxDepth = engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth();
        if ( maxDepth.has_value() == false )
        {
            DataInheritance::reportNoDepthLimit( sourceName );
            return nullptr;
        }
        if ( stack.size() >= *maxDepth )
        {
            DataInheritance::reportTooDeep( basePath, sourceName, *maxDepth );
            return nullptr;
        }
        const PrefabPathStack::ScopedPush scope{ stack, baseKey };

        shared_ptr<const PrefabAsset> pBase;
        // 중첩 검증이 읽는 중인 프리팹은 캐시 로드로 다시 들어가지 않는다(그 부모가 자기 변형을 놓은 경우) — 디스크에서 바로 읽는다.
        if ( pCache != nullptr && VectorUtil::contains( t_prefabChain._loadStack, baseKey ) == false )
        {
            pBase = pCache->loadOnCallingThread( basePath );
        }
        else
        {
            shared_ptr<PrefabAsset> pRead = sw::make_shared<PrefabAsset>();
            if ( pRead->loadFromSourceFile( AssetID{ basePath } ) )
                pBase = std::move( pRead );
        }
        if ( pBase == nullptr )
        {
            DataInheritance::reportBaseNotFound( basePath, sourceName );
            return nullptr;
        }
        // 캐시에 든 부모는 사슬을 다시 걷지 않는다. 읽는 차례와 무관하게 같은 상한이 서게 부모의 깊이를 본다.
        if ( pBase->_variantDepth >= *maxDepth )
        {
            DataInheritance::reportTooDeep( basePath, sourceName, *maxDepth );
            return nullptr;
        }
        return pBase;
    }

    bool PrefabCache::validateNestedInstances( const PrefabAsset& asset, const string& cacheKey )
    {
        if ( asset.hasSourceNestedInstances() == false )
            return true;

        // 중첩 원본의 변형 사슬은 바깥 프리팹의 변형 사슬과 이어지지 않는다(이 프리팹이 누군가의 부모로 읽히는 중일 수 있다).
        const ScopedRollback   variantScope{ t_prefabChain._variantStack, PrefabPathStack::List{} };
        PrefabPathStack::List& stack      = t_prefabChain._loadStack;
        size_t&                cycleFloor = t_prefabChain._cycleFloor;
        const size_t           depth      = stack.size();
        {
            const PrefabPathStack::ScopedPush scope{ stack, PrefabPathStack::makeKey( cacheKey ) };
            for ( const PrefabInstanceNode& node : asset.getNestedInstances() )
            {
                if ( node.isResolved() )
                    continue;
                const string&          childPath  = node._prefabPath;
                const optional<size_t> stackIndex = VectorUtil::findIndex( stack, PrefabPathStack::makeKey( PrefabCache::makeCacheKey( childPath ) ) );
                if ( stackIndex.has_value() )
                {
                    cycleFloor = MathUtil::min( cycleFloor, *stackIndex );
                    SW_LOG_ERROR_ID( "PrefabAsset.CircularNestedPrefabReference", "Circular nested prefab reference: '%#' places '%#', which is already being loaded", asset.getName(), childPath );
                    continue;
                }
                // 원본은 이 스레드에서 읽는다(`loadOnCallingThread`) — 다른 스레드의 로드 작업을 기다리면 순환한 두 프리팹을 두 워커가 읽을 때 서로를 기다린다.
                const bool bLoadFailed = loadOnCallingThread( childPath ) == nullptr;
                if ( bLoadFailed && cycleFloor > depth )
                    SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabCouldNot2", "Nested prefab '%#' in '%#' could not be loaded - that instance is skipped when spawning", childPath, asset.getName() );
            }
        }

        const bool bInCycle = cycleFloor <= depth;
        if ( cycleFloor == depth )
            cycleFloor = PrefabCacheInternal::kNoCycle; // 순환이 여기서 시작했다 — 바깥 프리팹은 그 노드만 건너뛰고 로드된다
        if ( bInCycle )
            SW_LOG_ERROR_ID( "PrefabAsset.PrefabPartCircularNested", "Prefab '%#' is part of a circular nested prefab reference - it is not loaded", asset.getName() );
        return bInCycle == false;
    }

    GameObject* PrefabCache::spawn( GameObjectManager* pGameObjectManager, string_view assetRelativePath, SpawnLifetime lifetime, const utf8* pInstanceName )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        SW_PROFILE_SCOPE( "GT.Prefab.spawn" );
        // 이 함수는 나머지 포인터를 모두 검사한다(`pAsset` · `pGameObject` · `pInstanceName`).
        // 활성 씬이 없을 때 `getObjectManager()` 는 nullptr 를 반환한다.
        if ( pGameObjectManager == nullptr )
        {
            SW_LOG_WARNING_ID( "PrefabAsset.CannotSpawnPrefabWithout", "Cannot spawn prefab '%#' without a GameObjectManager.", assetRelativePath );
            return nullptr;
        }

        const hashed_string pathKey = PrefabPathStack::makeKey( PrefabCache::makeCacheKey( assetRelativePath ) );

        PrefabPathStack::List& spawnStack = t_prefabChain._spawnStack;
        if ( VectorUtil::contains( spawnStack, pathKey ) )
        {
            SW_LOG_ERROR_ID( "PrefabAsset.CircularPrefabReferenceDetected", "Circular prefab reference detected for '%#' — spawn aborted to prevent recursion overflow",
                             assetRelativePath );
            return nullptr;
        }
        const PrefabPathStack::ScopedPush scope{ spawnStack, pathKey };

        const shared_ptr<const PrefabAsset> pAsset = loadPrefab( assetRelativePath );
        if ( pAsset == nullptr || pAsset->isValid() == false )
            return nullptr;

        const utf8* pInstanceNameUTF8 = pInstanceName != nullptr ? pInstanceName : pAsset->getName().c_str();
        if ( StringUtil::isNullOrEmpty( pInstanceNameUTF8 ) )
            pInstanceNameUTF8 = PrefabCacheInternal::kDefaultInstance;

        GameObject* pGameObject = pGameObjectManager->createGameObject( hashed_string( pInstanceNameUTF8 ) );
        if ( pGameObject == nullptr )
            return nullptr;
        pGameObject->setTransient( lifetime == SpawnLifetime::Derived );

        // 컴포넌트 틱 중이면 오브젝트는 지금 만들어 돌려주고(부르는 쪽이 핸들을 든다), 상태는 틱 직후 구조 변경 큐에서 채운다. 그 자리에서
        // 상태를 읽으면 컴포넌트 추가가 모두 미뤄져(nullptr) 프리팹의 값이 버려지고 빈 오브젝트만 남는다.
        if ( pGameObjectManager->isStructuralMutationFrozen() )
        {
            // 캐시의 프리팹은 그 사이 다시 읽힐 수 있다(에디터 핫 리로드) — 포인터가 아니라 경로를 들고 그때 다시 찾는다.
            // 글 둘을 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 한 묶음을 공유한다. 오브젝트는 큐가 id 로 다시 찾는다.
            struct PendingSpawn
            {
                string        _resolvedPath;
                string        _instanceName;
                hashed_string _pathKey;
            };
            const shared_ptr<const PendingSpawn> pPending = make_shared<const PendingSpawn>( PendingSpawn{ string( assetRelativePath ), string( pInstanceNameUTF8 ), pathKey } );
            pGameObjectManager->deferStructuralChange( pGameObject->getObjectID(), [this, pGameObjectManager, pPending]( GameObject& spawned )
            {
                // 미룬 자리에서도 이 프리팹을 펼치는 중이라고 적는다 — 중첩 스폰의 순환 검사가 이 경로를 본다.
                const PrefabPathStack::ScopedPush   laterScope{ t_prefabChain._spawnStack, pPending->_pathKey };
                const shared_ptr<const PrefabAsset> pLaterAsset   = loadPrefab( pPending->_resolvedPath );
                const bool                          bStateWritten = pLaterAsset != nullptr && PrefabCacheInternal::isSpawnComplete( applySpawnState( spawned, *pLaterAsset, pPending->_instanceName ), pPending->_instanceName );
                if ( bStateWritten == false )
                    pGameObjectManager->destroyGameObject( &spawned );
            } );
            return pGameObject;
        }

        if ( PrefabCacheInternal::isSpawnComplete( applySpawnState( *pGameObject, *pAsset, pInstanceNameUTF8 ), pInstanceNameUTF8 ) == false )
        {
            pGameObjectManager->destroyGameObject( pGameObject );
            return nullptr;
        }
        return pGameObject;
    }

    GameObject* PrefabCache::spawnInScene( GameObjectManager& manager, string_view assetRelativePath, SpawnLifetime lifetime, const utf8* pInstanceName )
    {
        PrefabCache* const pCache = AssetManager::findAssetCache<PrefabCache>( manager.getSceneEngineSubsystems()._pAssetManager );
        return pCache != nullptr ? pCache->spawn( &manager, assetRelativePath, lifetime, pInstanceName ) : nullptr;
    }

    optional<PrefabCache::NestedSpawnResult> PrefabCache::applySpawnState( GameObject& gameObject, const PrefabAsset& asset, string_view instanceName )
    {
        if ( StringUtil::trim( asset.getStateData() ).empty() == false )
        {
            if ( asset.applySpawnTemplateTo( &gameObject ) == false )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.ObjectStateApplyFailedSpawn", "ObjectState apply failed for '%#' — spawn aborted", instanceName );
                return nullopt;
            }
            gameObject.setName( hashed_string( instanceName ) );
        }
        const NestedSpawnResult nested = spawnNestedInstances( &gameObject, asset, {}, nullptr, 0 );
        if ( gameObject.isTransient() )
            PrefabCacheInternal::markChildrenTransient( gameObject ); // 스냅샷 · 상태 해시는 오브젝트마다 본다 — 자식만 남아 실리지 않게
        return nested;
    }

    bool PrefabCache::tryMakeNestedInstanceState( const PrefabInstanceNode& node, string& outStateXML, shared_ptr<const PrefabAsset>& outSource )
    {
        outSource.reset();
        outStateXML.clear();
        if ( node.isResolved() )
        {
            outStateXML = node._resolvedStateXML;
            return true;
        }

        const shared_ptr<const PrefabAsset> pSource = loadPrefab( node._prefabPath );
        if ( pSource == nullptr || pSource->isValid() == false )
        {
            SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabCouldNot3", "Nested prefab '%#' could not be loaded - instance '%#' is skipped", node._prefabPath, node._name );
            return false;
        }
        if ( PrefabOverrides::tryMakeInstanceState( pSource->getStateData(), node._overrideXML, node._name, outStateXML ) == false )
        {
            SW_LOG_WARNING_ID( "PrefabAsset.OverridesNestedPrefabInstance2", "Overrides of nested prefab instance '%#' (%#) could not be applied - it is skipped", node._name, node._prefabPath );
            return false;
        }
        outSource = pSource;
        return true;
    }

    bool PrefabCache::NestedSpawnResult::validateComplete( string_view instanceName ) const
    {
        if ( isComplete() )
            return true;
        SW_LOG_ERROR_ID( "PrefabAsset.SpawnNestedPartsSkipped", "Prefab instance '%#' skipped %# nested part(s) - spawn aborted", instanceName, _skippedCount );
        return false;
    }

    PrefabCache::NestedSpawnResult PrefabCache::spawnNestedInstances( GameObject* pRoot, const PrefabAsset& asset, const vector<PrefabPartOverride>& listPartOverride, const ObjectStateBatch* pOwnerBatch,
                                                                      const uint64 savedIDScope )
    {
        // 변형이 물려받은 부품에 덮어쓴 것이 앞이다 — 인스턴스가 덮어쓴 것이 나중에 얹혀 이긴다.
        // 한쪽만 있으면(거의 늘 그렇다) 그 목록을 그대로 쓴다 — 스폰마다 덮어쓴 글을 베끼지 않는다.
        const vector<PrefabPartOverride>& listVariantPart = asset.getVariantPartOverrides();
        const vector<PrefabPartOverride>* pListAllPart    = listPartOverride.empty() ? &listVariantPart : &listPartOverride;
        vector<PrefabPartOverride>        listMergedPart;
        if ( listVariantPart.empty() == false && listPartOverride.empty() == false )
        {
            listMergedPart.reserve( listVariantPart.size() + listPartOverride.size() );
            listMergedPart.insert( listMergedPart.end(), listVariantPart.begin(), listVariantPart.end() );
            listMergedPart.insert( listMergedPart.end(), listPartOverride.begin(), listPartOverride.end() );
            pListAllPart = &listMergedPart;
        }
        const vector<PrefabPartOverride>& listAllPart = *pListAllPart;
        vector<string>                    listSpawnedPath;
        const NestedSpawnResult           result = spawnNestedInstancesUnder( pRoot, asset, {}, listAllPart, pOwnerBatch, savedIDScope, listSpawnedPath );
        for ( const PrefabPartOverride& part : listAllPart )
        {
            if ( PrefabCacheInternal::isNodeKeyPath( part._partPath ) == false )
            {
                SW_LOG_ERROR_ID( "Prefab.NestedPartPathNotKeyed", "Override of nested prefab part '%#' in '%#' is not a path of node id keys (#<16 hex>) - old index paths are no longer read", part._partPath,
                                 pRoot != nullptr ? pRoot->getName().c_str() : "?" );
                continue;
            }
            if ( VectorUtil::contains( listSpawnedPath, part._partPath ) == false )
            {
                SW_LOG_WARNING_ID( "Prefab.NestedPartOverrideUnused", "'%#' 의 부품 '%#' 덮어쓰기를 얹지 않는다 - '%#' 이 그 부품을 스폰하지 않는다(씬 저장은 남긴다)",
                                   pRoot != nullptr ? pRoot->getName().c_str() : "?", part._partPath, asset.getName() );
            }
        }
        return result;
    }

    PrefabCache::NestedSpawnResult PrefabCache::spawnNestedInstancesUnder( GameObject* pRoot, const PrefabAsset& asset, string_view rootPath, const vector<PrefabPartOverride>& listPartOverride,
                                                                           const ObjectStateBatch* pOwnerBatch, const uint64 savedIDScope, vector<string>& inoutListSpawnedPath )
    {
        const vector<PrefabInstanceNode>& listNode = asset.getNestedInstances();
        if ( listNode.empty() )
            return {};
        GameObjectManager* pManager = pRoot != nullptr ? pRoot->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return NestedSpawnResult{ 0, static_cast<uint32>( listNode.size() ) }; // 붙일 루트가 없으면 노드가 모두 빠진다
        const ScopedMemoryTag memoryScope{ kMemoryTag };

        PrefabInstanceRegistrySubsystem& registry   = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        PrefabPathStack::List&           spawnStack = t_prefabChain._spawnStack;
        vector<GameObject*>              listCreated( listNode.size(), nullptr );
        NestedSpawnResult                result;
        for ( size_t index = 0; index < listNode.size(); ++index )
        {
            // 아래에서 `continue` 로 빠지는 노드는 모두 건너뛴 노드다. 만든 노드만 끝에서 이 값을 되돌린다.
            ++result._skippedCount;
            const PrefabInstanceNode& node    = listNode[index];
            GameObject*               pParent = node.hasParentNode() == false ? pRoot : listCreated[static_cast<size_t>( node._parentIndex )];
            if ( pParent == nullptr )
                continue; // 부모 노드를 건너뛰었다 — 붙을 곳이 없다

            hashed_string sourceKey{};
            if ( node.isResolved() == false )
            {
                sourceKey = PrefabPathStack::makeKey( PrefabCache::makeCacheKey( node._prefabPath ) );
                if ( VectorUtil::contains( spawnStack, sourceKey ) )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.CircularNestedPrefabInstance", "Circular nested prefab '%#' in '%#' - instance '%#' is not spawned", node._prefabPath, asset.getName(), node._name );
                    continue;
                }
            }

            const string partKey  = node.makePartKey();
            const string partPath = PrefabPartOverride::joinPath( rootPath, partKey );
            // 덮어쓴 것이 없는 펼친 노드는 로드 때 지은 원형으로 읽는다(스폰마다 글을 파싱하지 않는다). 덮어쓴 것이 있거나 저작본 노드면 글을 합쳐 읽는다.
            const bool                    bOverridden  = PrefabCacheInternal::hasPartOverride( listPartOverride, partPath );
            const bool                    bUseTemplate = node.isResolved() && bOverridden == false;
            string                        state;
            shared_ptr<const PrefabAsset> pSource;
            if ( bUseTemplate == false )
            {
                if ( tryMakeNestedInstanceState( node, state, pSource ) == false )
                    continue;
                if ( PrefabCacheInternal::applyPartOverrides( listPartOverride, partPath, state ) == false )
                {
                    SW_LOG_WARNING_ID( "PrefabAsset.OverridesNestedPrefabPart", "Overrides of nested prefab part '%#' (%#) could not be applied - it is skipped", partPath, node._prefabPath );
                    continue;
                }
            }

            const string& sourceName = pSource != nullptr ? pSource->getName() : node._name;
            const utf8*   pName      = node._name.empty() == false ? node._name.c_str() : sourceName.c_str();
            GameObject*   pPart      = pManager->createGameObject( hashed_string( StringUtil::isNullOrEmpty( pName ) ? PrefabCacheInternal::kDefaultInstance : pName ) );
            if ( pPart == nullptr )
                continue;
            ObjectLoadContext context = ObjectLoadContext::makePrefabSpawn(); // 부모는 노드의 자리가 정한다(아래에서 붙인다)
            context._sourceName       = asset.getName();
            // 덮어쓴 것이 씬의 다른 오브젝트를 가리키면(부품의 핸들) 저장된 id 로 적혀 있다 — 바깥 인스턴스를 읽은 배치에 묻는다. 원형은 바깥 참조가 없다.
            ObjectStateBatch partBatch( ObjectIDSpace::Saved );
            const bool       bLinkOutside = bUseTemplate == false && pOwnerBatch != nullptr;
            if ( bLinkOutside )
            {
                partBatch.setExternalResolver( SW_DELEGATE_LAMBDA( SavedObjectResolver, [pOwnerBatch]( uint64 savedID, const hashed_string& /*savedName*/ ) -> GameObject*
                {
                    return savedID != 0 ? pOwnerBatch->findBySavedID( savedID ) : nullptr;
                } ) );
                context._pBatch       = &partBatch;
                context._savedIDScope = savedIDScope;
            }
            bool bStateRead = bUseTemplate ? asset.applyNestedSpawnTemplateTo( pPart, index ) : ObjectStateSerializer::load( pPart, state, SerializeFormat::XML, context );
            if ( bLinkOutside && bStateRead )
                bStateRead = partBatch.finish();
            else
                partBatch.abandon();
            if ( bStateRead == false )
            {
                SW_LOG_WARNING_ID( "PrefabAsset.NestedPrefabInstanceState", "Nested prefab instance '%#' (%#) state could not be applied - it is skipped", node._name, node._prefabPath );
                pManager->destroyGameObject( pPart );
                continue;
            }
            PrefabCacheInternal::attachNestedInstance( pPart, pParent, node._attachKey );
            registry.registerNestedPart( pPart->getObjectID(), pRoot->getObjectID(), node._prefabPath, partKey, pSource != nullptr ? pSource->getSourceHash() : 0 );
            if ( bOverridden )
                inoutListSpawnedPath.push_back( partPath );
            listCreated[index] = pPart;
            --result._skippedCount;
            ++result._createdCount;

            // 원본 노드면 원본의 중첩 인스턴스를 이 부품 아래에 스폰한다(펼친 노드는 그것이 뒤 노드로 이미 있다). 노드가 부품 아래에 덮어쓴 것(`<Part>`)을
            // 바깥 것보다 앞에 둔다 — 같은 부품이면 바깥 것이 나중에 얹혀 이긴다.
            if ( pSource != nullptr && pSource->getNestedInstances().empty() == false )
            {
                vector<PrefabPartOverride> listInnerPart;
                (void)PrefabCacheInternal::composeInnerParts( node, *pSource, partPath, listPartOverride, listInnerPart ); // 오류는 알렸다 — 노드의 `<Part>` 없이 스폰한다
                const PrefabPathStack::ScopedPush scope{ spawnStack, sourceKey };
                result += spawnNestedInstancesUnder( pPart, *pSource, partPath, listInnerPart, pOwnerBatch, savedIDScope, inoutListSpawnedPath );
            }
        }
        return result;
    }

    bool PrefabCache::collectPartOverrides( const GameObject& root, const PrefabAsset& asset, const unordered_map<uint64, uint64>* pMapSavedID, vector<PrefabPartOverride>& outListPartOverride,
                                            const vector<PrefabPartOverride>& listLoadedPart )
    {
        outListPartOverride.clear();
        const GameObjectManager* pManager = root.getManager();
        if ( pManager == nullptr )
            return true;
        vector<uint64> listPartID;
        pManager->getSubsystem<PrefabInstanceRegistrySubsystem>().collectPartTreeOf( root.getObjectID(), listPartID );
        if ( listPartID.empty() && listLoadedPart.empty() )
            return true;

        // 기준: 같은 프리팹을 덮어쓴 것 없이 씬 밖에서 스폰한 부품(스폰과 같은 식이라 고치지 않은 부품은 차이가 없다).
        GameObjectManager scratch;
        GameObject*       pScratchRoot = scratch.createGameObject( hashed_string( asset.getName().empty() ? PrefabCacheInternal::kDefaultInstance : asset.getName().c_str() ) );
        // 기준에서 건너뛴 부품은 씬 인스턴스에서도 빠져 있다(같은 원본을 읽는다) — 비교할 짝이 없을 뿐 실패가 아니다.
        if ( pScratchRoot == nullptr || applySpawnState( *pScratchRoot, asset, asset.getName() ).has_value() == false )
            return false;
        ObjectSaveParams partParams{ SerializePurpose::Authoring };
        partParams._pMapSavedID         = pMapSavedID;
        partParams._bOmitExternalParent = pMapSavedID == nullptr ? SW_TRUE : SW_FALSE;
        return collectPartDifferences( root, *pScratchRoot, partParams, ObjectSaveParams::makePrefabAuthoring(), outListPartOverride, listLoadedPart ); // 부모는 노드의 자리가 정한다
    }

    bool PrefabCache::collectPartDifferences( const GameObject& root, const GameObject& baseRoot, const ObjectSaveParams& partParams, const ObjectSaveParams& baseParams,
                                              vector<PrefabPartOverride>& outListPartOverride, const vector<PrefabPartOverride>& listLoadedPart )
    {
        outListPartOverride.clear();
        const GameObjectManager* pManager     = root.getManager();
        const GameObjectManager* pBaseManager = baseRoot.getManager();
        if ( pManager == nullptr || pBaseManager == nullptr )
            return false;
        const PrefabInstanceRegistrySubsystem& registry     = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        const PrefabInstanceRegistrySubsystem& baseRegistry = pBaseManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        vector<uint64>                         listPartID;
        registry.collectPartTreeOf( root.getObjectID(), listPartID );
        vector<uint64> listBasePartID;
        baseRegistry.collectPartTreeOf( baseRoot.getObjectID(), listBasePartID );
        unordered_map<string, string> mapBaseState;
        for ( const uint64 basePartID : listBasePartID )
        {
            string            partPath;
            const GameObject* pBasePart = pBaseManager->findGameObjectByID( basePartID );
            if ( pBasePart == nullptr || baseRegistry.tryMakePartPath( basePartID, baseRoot.getObjectID(), partPath ) == false )
                continue;
            ObjectSaveParams params = baseParams;
            if ( params._pMapSavedID != nullptr && pBasePart->getParent() != nullptr )
                params._omitAttachToObjectID = pBasePart->getParent()->getObjectID();
            expected<string> baseState = ObjectStateSerializer::save( pBasePart, SerializeFormat::XML, params );
            if ( baseState.has_value() == false )
            {
                SW_LOG_WARNING_ID( "PrefabAsset.NestedPartBaseNotSaved", "Nested part '%#' base state could not be saved: %#", partPath.c_str(), baseState.error() );
                return false;
            }
            mapBaseState[partPath] = std::move( *baseState );
        }

        for ( const uint64 partID : listPartID )
        {
            const GameObject* pPart       = pManager->findGameObjectByID( partID );
            const bool        bLivingPart = pPart != nullptr && pPart->isPendingDestroy() == false && registry.isAttachedNestedPart( pPart );
            string            partPath;
            if ( bLivingPart == false || registry.tryMakePartPath( partID, root.getObjectID(), partPath ) == false )
                continue; // 지운 · 옮긴 부품, 키 없이 들인 부품은 이 인스턴스의 덮어쓴 것이 아니다
            const auto baseIt = mapBaseState.find( partPath );
            if ( baseIt == mapBaseState.end() )
                continue; // 기준이 더는 스폰하지 않는 부품 — 다음 로드에 다시 생기지 않는다
            PrefabPartOverride part{ partPath, {} };
            ObjectSaveParams   params = partParams;
            if ( pPart->getParent() != nullptr )
                params._omitAttachToObjectID = pPart->getParent()->getObjectID(); // 부모는 노드의 자리가 정한다
            const expected<string> partState = ObjectStateSerializer::save( pPart, SerializeFormat::XML, params );
            const expected<void>   overrides = partState.has_value() ? PrefabOverrides::computeOverrides( *partState, baseIt->second, part._overrideXML ) : expected<void>{ unexpected( partState.error() ) };
            if ( overrides.has_value() == false )
            {
                SW_LOG_WARNING_ID( "PrefabAsset.NestedPartOverridesCould", "Nested part '%#' overrides could not be computed: %#", partPath.c_str(), overrides.error() );
                return false;
            }
            if ( part._overrideXML.empty() == false )
                outListPartOverride.push_back( std::move( part ) );
        }

        for ( const PrefabPartOverride& loaded : listLoadedPart )
        {
            const auto         baseIt = mapBaseState.find( loaded._partPath );
            PrefabPartOverride unused{ loaded._partPath, {} };
            if ( baseIt == mapBaseState.end() )
                unused._overrideXML = loaded._overrideXML; // 프리팹이 더는 스폰하지 않는 부품 — 통째로 남긴다
            else if ( PrefabOverrides::appendUnusedEntries( unused._overrideXML, baseIt->second, loaded._overrideXML ) == false )
                return false;
            if ( unused._overrideXML.empty() == false )
                outListPartOverride.push_back( std::move( unused ) );
        }
        return true;
    }

    bool PrefabCache::flattenNestedInstances( PrefabAsset& inoutAsset )
    {
        if ( inoutAsset.getNestedInstances().empty() )
            return true;
        vector<PrefabInstanceNode> listFlat;
        if ( appendFlattenedNodes( inoutAsset, PrefabInstanceNode::kRootParent, {}, inoutAsset.getVariantPartOverrides(), listFlat ) == false )
            return false;
        // 쿠킹 변환은 펼친 자산을 스폰과 같은 길(`spawnNestedInstances`)로 짓고, 그 길은 펼친 노드를 원형으로만 읽는다. 그래서 펼칠 때 원형도 짓는다.
        return inoutAsset.setNestedInstances( std::move( listFlat ) ) && inoutAsset.createSpawnTemplate();
    }

    bool PrefabCache::appendFlattenedNodes( const PrefabAsset& asset, int32 parentIndex, string_view parentPath, const vector<PrefabPartOverride>& listPartOverride,
                                            vector<PrefabInstanceNode>& inoutListNode )
    {
        const vector<PrefabInstanceNode>& listNode = asset.getNestedInstances();
        vector<int32>                     listFlatIndex( listNode.size(), PrefabInstanceNode::kRootParent );
        PrefabPathStack::List&            spawnStack = t_prefabChain._spawnStack;
        for ( size_t index = 0; index < listNode.size(); ++index )
        {
            const PrefabInstanceNode& node       = listNode[index];
            const int32               flatParent = node.hasParentNode() == false ? parentIndex : listFlatIndex[static_cast<size_t>( node._parentIndex )];
            const string              partPath   = PrefabPartOverride::joinPath( parentPath, node.makePartKey() );
            if ( node.isResolved() )
            {
                PrefabInstanceNode copied = node;
                copied._parentIndex       = flatParent;
                copied._partPath          = partPath;
                if ( PrefabCacheInternal::applyPartOverrides( listPartOverride, partPath, copied._resolvedStateXML ) == false )
                {
                    SW_LOG_ERROR_ID( "PrefabAsset.OverridesNestedPrefabPart2", "Overrides of nested prefab part '%#' in '%#' could not be applied - the prefab is not flattened", partPath, asset.getName() );
                    return false;
                }
                listFlatIndex[index] = static_cast<int32>( inoutListNode.size() );
                inoutListNode.push_back( std::move( copied ) );
                continue;
            }

            const string&                       sourcePath = node._prefabPath;
            const hashed_string                 sourceKey  = PrefabPathStack::makeKey( PrefabCache::makeCacheKey( sourcePath ) );
            const shared_ptr<const PrefabAsset> pSource    = loadPrefab( sourcePath );
            if ( pSource == nullptr || VectorUtil::contains( spawnStack, sourceKey ) )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.NestedPrefabCouldNot5", "Nested prefab '%#' in '%#' could not be loaded (missing or circular) - the prefab is not flattened", sourcePath, asset.getName() );
                return false;
            }
            string baseState;
            if ( pSource->tryMakeBaseState( baseState ) == false )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.NestedPrefabCouldNot6", "Nested prefab '%#' could not be built as a base state - '%#' is not flattened", sourcePath, asset.getName() );
                return false;
            }
            PrefabInstanceNode flat{};
            flat._name        = node._name.empty() ? pSource->getName() : node._name;
            flat._prefabPath  = node._prefabPath;
            flat._attachKey   = node._attachKey;
            flat._partPath    = partPath;
            flat._parentIndex = flatParent;
            // 노드가 부품 아래에 덮어쓴 것(`<Part>`)은 스폰과 같은 규칙(`composeInnerParts`)으로 아래 노드의 펼친 상태에 베이크한다.
            vector<PrefabPartOverride> listInnerPart;
            const bool                 bStateMade = PrefabOverrides::tryMakeInstanceState( baseState, node._overrideXML, flat._name, flat._resolvedStateXML ) &&
                                                    PrefabCacheInternal::applyPartOverrides( listPartOverride, partPath, flat._resolvedStateXML ) &&
                                                    PrefabCacheInternal::composeInnerParts( node, *pSource, partPath, listPartOverride, listInnerPart );
            if ( bStateMade == false || flat.isResolved() == false )
            {
                SW_LOG_ERROR_ID( "PrefabAsset.OverridesNestedPrefabInstance3", "Overrides of nested prefab instance '%#' in '%#' could not be applied - the prefab is not flattened", flat._name, asset.getName() );
                return false;
            }
            const int32 flatIndex = static_cast<int32>( inoutListNode.size() );
            listFlatIndex[index]  = flatIndex;
            inoutListNode.push_back( std::move( flat ) );
            const PrefabPathStack::ScopedPush scope{ spawnStack, sourceKey };
            if ( appendFlattenedNodes( *pSource, flatIndex, partPath, listInnerPart, inoutListNode ) == false )
                return false;
        }
        return true;
    }

    string PrefabCache::loadFieldOrigin( string_view assetRelativePath, string_view componentKey, string_view fieldName )
    {
        const optional<uint32> maxDepth = engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth();
        if ( maxDepth.has_value() == false )
        {
            DataInheritance::reportNoDepthLimit( assetRelativePath );
            return {};
        }
        string path{ assetRelativePath };
        for ( uint32 depth = 0; depth <= *maxDepth; ++depth ) // 읽힌 사슬은 상한 안이다 — 읽는 사이 파일이 바뀌어도 끝난다
        {
            const shared_ptr<const PrefabAsset> pAsset = loadPrefab( path );
            if ( pAsset == nullptr )
                break;
            if ( pAsset->getBasePath().empty() || PrefabOverrides::writesField( pAsset->getVariantOverrides(), componentKey, fieldName ) )
                return path;
            path = pAsset->getBasePath();
        }
        path.clear();
        return path;
    }

    ReloadResult PrefabCache::reload( const AssetID& assetID )
    {
        const string_view assetRelativePath = assetID.view();
        if ( assetRelativePath.empty() )
            return ReloadResult::NotTracked;

        const string cacheKey = makeCacheKey( assetRelativePath );
        const bool   bCached  = _pTable->findLive( cacheKey ) != nullptr;
        // 든 원본이 읽히는지 먼저 본다(소스를 읽는 구성만 — 쿠킹본은 실행 중에 바뀌지 않는다). 못 읽으면 캐시를 그대로 두어 다음 스폰도 이전 판으로 한다.
        if ( bCached && AssetIO::usesSource() )
        {
            const shared_ptr<PrefabAsset> probe   = sw::make_shared<PrefabAsset>();
            const bool                    bLoaded = probe->loadFromSourceFile( assetID );
            if ( bLoaded == false )
            {
                SW_LOG_ERROR_ID( "PrefabCache.HotReloadFailed", "Hot-Reload failed for Prefab %# - keeping the previous version", cacheKey.c_str() );
                return ReloadResult::Failed;
            }
        }

        // 읽는 중인 로드는 옛 파일을 읽었을 수 있다 — 표가 세대를 올려 그 결과를 넣지 않고, 다음 요청은 새로 읽게 진행 중 표를 비운다(한 잠금 안).
        // 중첩 인스턴스(원본 경로)를 가진 프리팹 · 변형도 다음 로드가 순환과 부모를 다시 보게 버린다. 고친 원본이 상위를 놓으면 순환이 된다.
        (void)_pTable->eraseIf( [&cacheKey]( const string& key, const PrefabAsset& asset )
        { return key == cacheKey || PrefabCacheInternal::usesOtherPrefab( asset ); } );
        return bCached ? ReloadResult::Reloaded : ReloadResult::NotTracked; // 버린 칸은 다음 로드가 새 파일로 채운다
    }
} // namespace sw
