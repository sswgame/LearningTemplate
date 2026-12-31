/**
 * @file AssetLoadTable.h
 * @brief 비동기로 읽는 에셋 캐시의 표 하나입니다(경로 → 값 + 진행 중 로드). 공유 에셋 캐시(`SharedAssetCache`) · 메시 캐시(`MeshCache`) · 프리팹 캐시(`PrefabCache`)가 정책만 바꿔 씁니다.
 * @details 같은 경로는 같은 객체를 받는다. 수명은 정책의 `kRetention` 이 정한다(`AssetRetention` — 약한 참조는 마지막 사용자가 놓으면 사라지고, `Lingering` 은
 *          그 뒤 유예 프레임이 지나면(`collectIdle`) 놓고, 강한 참조는 비우거나 떼어 낼 때까지 표가 쥔다. 약한 표도 부른 쪽이 고른 값은 쥘 수 있다(`hold`). 언리얼 `FStreamableManager` 의 강한 핸들 · 유니티 Addressables 의 참조 수와 같은 갈래). 읽기(파일 IO)는 잠금 밖에서 하고, 같은 경로의
 *          동시 요청은 진행 중 표가 같은 로드 작업으로 묶습니다. 로드는 결과를 값 표에 넣은 뒤 진행 중 표에서 빠지므로(`finishLoad`), 그 사이에 온 요청은
 *          둘 중 하나를 반드시 본다. 언리얼 `FStreamableManager` 의 진행 중 핸들 묶기와 같은 자리다.
 *
 *          정책 계약입니다(쓰지 않는 칸은 템플릿 인스턴스화가 부르지 않는다).
 *          - `using ValueType`(공유 에셋은 `const T` 라 나눠 준 객체를 제자리에서 바꿀 길이 없다, 메시는 제자리 리로드라 `Mesh`) · `using LoadOperation`
 *          - `static constexpr AssetRetention kRetention`: 값의 수명(공유 에셋은 `Weak`, 메시는 `Lingering`, 프리팹은 `Strong`)
 *          - `static string makeKey( string_view path )`: 표의 키(핫 리로드가 넘긴 철자도 같은 칸에 닿게 맞춘 경로)
 *          - `static shared_ptr<LoadOperation> createOperation( string_view path, 요청 인자... )`
 *          - `static void joinLoading( LoadOperation&, 요청 인자... )`: 읽는 중인 로드에 붙는 요청이 로드에 남길 것(메시의 CPU 정점 요청)
 *          - `static bool acceptLive( ValueType&, 요청 인자... )`: 표에 산 값을 그대로 줄지(거짓이면 파일을 다시 읽는 로드로 간다)
 *          로드 작업은 `_pAsset`(`shared_ptr<ValueType>`) 칸을 두고 이 표를 friend 로 둔다(적중은 읽지 않고 그 칸을 채워 `Ready` 로 만든다).
 *
 *          공유 에셋의 다시 읽기(`reloadShared`)는 새 객체를 새 판으로 넣고 옛 판이 그것을 가리키게 하며 다시 읽은 횟수(`getReloadCount`)를 올립니다.
 *          멤버로 쥔 쪽은 `SharedAssetRef` 로 쥐어 새 판을 읽고, 지어 둔 것(래그돌 · 알림 표 풀이)은 횟수가 바뀌면 다시 짓습니다(언리얼도 다시 읽기는 새 객체를 짓고 참조를 바꾼다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryTag.h"

#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Asset/Cache/WeakInternTable.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetReadTrace.h"

namespace sw
{
    enum class TaskExecutionThread : uint8;

    /**
     * @class AssetLoadTable
     * @brief 정책 @p TPolicy 의 값을 경로로 나눠 주고 같은 경로의 동시 로드를 하나로 묶는 표입니다. 캐시(에셋 매니저 소유)가 하나 듭니다. 워커에서 불러도 됩니다(잠급니다).
     * @tparam TPolicy 종류 한 벌의 정책입니다(파일 머리말의 계약).
     */
    template <typename TPolicy>
    class AssetLoadTable
    {
    public:
        using ValueType     = typename TPolicy::ValueType;
        using LoadOperation = typename TPolicy::LoadOperation;
        /** @brief 에셋 id 의 파일을 @p outAsset 에 읽습니다. 읽지 못하면 false 입니다(`loadAndIntern` · `reloadShared`). */
        using LoadFunction                         = bool ( * )( const AssetID& assetID, std::remove_const_t<ValueType>& outAsset );
        static constexpr AssetRetention kRetention = TPolicy::kRetention;
        static constexpr bool           kStrong    = kRetention == AssetRetention::Strong;
        static constexpr bool           kHeld      = kRetention != AssetRetention::Weak; ///< 표가 읽은 값을 스스로 쥐는가(`Strong` · `Lingering`)

        /** @brief 표가 쥔 값 하나입니다. */
        struct HeldValue
        {
            shared_ptr<ValueType> _pValue{};
            AssetReadDigest       _digest{};       ///< 이 값을 읽으며 기댄 파일(`hold` 로 쥔 값만 — 표가 스스로 쥔 값은 비어 있다)
            uint32                _idleCount{ 0 }; ///< 표만 쥔 채 지난 `collectIdle` 수(`Lingering` 만)
        };

        /**
         * @param memoryTag 값 표 · 진행 중 표 · 쥔 값 표와 `loadAndIntern` · `reloadShared` 가 읽는 값을 세는 용도입니다(캐시의 `kMemoryTag`). 표를 고치는 함수가 이 태그 구간을 연다 —
         *                  요청한 쪽의 스레드 태그로 세면 처음 부른 쪽 용도에 잡힌다. 기본값이 없어 용도 없는 표는 지을 수 없다.
         */
        explicit AssetLoadTable( MemoryTag memoryTag )
            : _table{ memoryTag }
            , _loadingMutex{}
            , _memoryTag{ memoryTag }
            , _mapKeyToLoading{}
            , _mapKeyToLoadedBytes{}
            , _mapKeyToHeld{}
            , _uniqueKeyNotToHold{}
            , _generation{ 0 }
            , _reloadCount{ 0 }
        {
        }

        AssetLoadTable( const AssetLoadTable& )            = delete;
        AssetLoadTable& operator=( const AssetLoadTable& ) = delete;

        /**
         * @brief 경로의 로드 작업을 받습니다. 표의 값을 줄 수 있으면 준비된 로드 작업, 누가 읽는 중이면 그 로드 작업(적중), 아니면 새 로드 작업을 @p placement 에서 시작합니다(실패).
         * @details 빈 경로는 조회가 아니다(세지 않고 실패한 로드 작업). 셈은 잠금 밖에서 @p stats 에 적는다.
         * @param args 정책의 요청 인자(`createOperation` · `joinLoading` · `acceptLive` 에 그대로 넘긴다)
         */
        template <typename... TArgs>
        shared_ptr<LoadOperation> request( string_view path, TaskExecutionThread placement, const CacheStatsHandle& stats, const TArgs&... args )
        {
            const ScopedMemoryTag memoryScope{ _memoryTag };
            if ( path.empty() )
            {
                shared_ptr<LoadOperation> pFailed = TPolicy::createOperation( path, args... );
                pFailed->markFailedWithoutLoad( "the asset path is empty" );
                return pFailed;
            }
            const string              key        = TPolicy::makeKey( path );
            bool                      bStartLoad = false;
            shared_ptr<LoadOperation> pOperation;
            {
                // 적중은 값 표의 잠금 하나로 끝낸다. 진행 중 표는 놓친 뒤에만 잠근다(아래에서 값 표를 한 번 더 본다).
                shared_ptr<ValueType> live = _table.findLive( key );
                if ( live != nullptr && TPolicy::acceptLive( *live, args... ) )
                {
                    pOperation          = TPolicy::createOperation( path, args... );
                    pOperation->_pAsset = std::move( live );
                    pOperation->markReadyWithoutLoad();
                    stats.recordHit();
                    return pOperation;
                }
            }
            {
                scoped_lock<mutex> lock{ _loadingMutex };
                const auto         it = _mapKeyToLoading.find( key );
                if ( it != _mapKeyToLoading.end() )
                    pOperation = it->second.lock();
                if ( pOperation != nullptr )
                {
                    TPolicy::joinLoading( *pOperation, args... ); // 로드가 진행 중 표에서 빠질 때 본다(같은 잠금 안)
                }
                else
                {
                    // 진행 중 표를 잡은 채 값 표를 본다. 로드는 값 표에 넣은 뒤 진행 중 표에서 빠지므로, 여기서 둘 다 없으면 정말 아무도 읽지 않았다.
                    pOperation                 = TPolicy::createOperation( path, args... );
                    shared_ptr<ValueType> live = _table.findLive( key );
                    if ( live != nullptr && TPolicy::acceptLive( *live, args... ) )
                    {
                        pOperation->_pAsset = std::move( live );
                        pOperation->markReadyWithoutLoad();
                    }
                    else
                    {
                        _mapKeyToLoading[key] = pOperation;
                        bStartLoad            = true;
                    }
                }
            }
            if ( bStartLoad == false )
            {
                stats.recordHit();
                return pOperation;
            }
            stats.recordMiss();
            LoadOperation::startLoad( pOperation, placement );
            return pOperation;
        }

        /**
         * @brief 로드 단계의 끝입니다. @p loaded 를 값 표에 넣고(비었으면 읽기 실패) 진행 중 표에서 뺍니다. 값 표의 객체를 돌려줍니다(둘이 같은 경로를 동시에 읽었으면 먼저 넣은 쪽).
         * @details 읽는 사이 표를 비우거나 그 칸을 떼어 냈으면(@p generation 이 지금 세대와 다르다) 옛 파일을 읽었을 수 있어 넣지 않고 @p loaded 를 그대로 돌려준다(요청한 쪽만 쓴다).
         *          진행 중 표는 비울 때 이미 비웠으므로 그때는 건드리지 않는다(새 세대의 로드가 든 칸일 수 있다).
         * @param loadedBytes 읽으며 남긴 바이트(`findLoadedBytes`, 재지 않으면 0)
         * @param generation  읽기 전에 받은 세대(`getGeneration`)
         */
        shared_ptr<ValueType> finishLoad( string_view path, shared_ptr<ValueType> loaded, uint64 loadedBytes, uint32 generation )
        {
            const ScopedMemoryTag memoryScope{ _memoryTag };
            const string          key = TPolicy::makeKey( path );
            scoped_lock<mutex>    lock{ _loadingMutex }; // 세대 비교와 넣기를 한 잠금 안에서 한다 — 그 사이 `clear` 가 끼면 비운 표에 옛 값이 든다
            if ( generation != _generation.load( std::memory_order_relaxed ) )
                return loaded;
            _mapKeyToLoading.erase( key );
            bool bHold = kHeld;
            if constexpr ( kRetention == AssetRetention::Lingering )
            {
                // 쥐지 않기로 한 로드(`dropRetention`)와, 살아 있는데 표가 쥐지 않던 값(떼어 낸 낡은 것)은 유예에 넣지 않는다.
                const bool bDropped = _uniqueKeyNotToHold.erase( key ) > 0;
                const bool bWeak    = ContainerUtil::contains( _mapKeyToHeld, key ) == false && _table.findLive( key ) != nullptr;
                bHold               = bDropped == false && bWeak == false;
            }
            if ( loaded == nullptr )
                return nullptr;
            shared_ptr<ValueType> interned = _table.insertOrGetLive( key, std::move( loaded ) );
            if constexpr ( kHeld )
            {
                if ( bHold )
                    _mapKeyToHeld[key] = HeldValue{ interned, AssetReadDigest{}, 0 };
            }
            if constexpr ( kMemoryTagScopesEnabled )
            {
                if ( loadedBytes > 0 )
                    _mapKeyToLoadedBytes[key] = loadedBytes;
            }
            return interned;
        }

        /** @brief 지금 세대입니다. 읽기 전에 받아 `finishLoad` 에 넘긴다(`clear` · `erase` · `eraseIf` 가 올린다). */
        uint32 getGeneration() const { return _generation.load( std::memory_order_acquire ); }

        /**
         * @brief 기본 생성한 값에 @p load 로 읽어 표에 넣고 진행 중 표에서 뺍니다(공유 에셋의 로드 단계 본문). 읽기는 잠금 밖입니다.
         * @return 읽었으면 true 이고 @p outAsset 에 표의 객체가 듭니다(둘이 같은 경로를 동시에 읽었으면 먼저 넣은 쪽).
         */
        [[nodiscard]] bool loadAndIntern( string_view path, LoadFunction load, shared_ptr<ValueType>& outAsset )
        {
            const ScopedMemoryTag                      memoryScope{ _memoryTag }; // 재는 구간보다 먼저 연다 — 구간은 들어올 때의 태그를 잰다
            const uint32                               generation = getGeneration();
            const ScopedAllocationMeter                meter; // 객체와 읽으며 남긴 컨테이너까지가 이 에셋의 크기다(안쪽에서 읽은 다른 에셋은 그 에셋의 줄이 센다)
            shared_ptr<std::remove_const_t<ValueType>> loaded  = sw::make_shared<std::remove_const_t<ValueType>>();
            const bool                                 bLoaded = load != nullptr && load( AssetID{ path }, *loaded );
            const uint64                               bytes   = meter.getRetainedBytes();
            if ( bLoaded == false )
                loaded.reset();
            shared_ptr<ValueType> interned = finishLoad( path, std::move( loaded ), bytes, generation );
            if ( bLoaded )
                outAsset = std::move( interned );
            return bLoaded;
        }

        /** @brief 이 표가 나눠 준 @p pAsset 의 판입니다(`SharedAssetRef` 가 따라갈 사슬의 머리). 이 표에서 오지 않았으면 nullptr 입니다. */
        const WeakInternVersion<ValueType>* findVersion( const ValueType* pAsset ) const { return _table.findVersion( pAsset ); }

        /** @brief 따라가는 참조를 모두 최신 판으로 옮깁니다(사슬 정리 — 다시 읽은 직후 · 게임 스레드, 틱 밖). 옮긴 수를 돌려줍니다. */
        uint32 followRefs() { return _table.followRefs(); }
        /** @brief 프레임 경계(게임 스레드, 틱 밖)에서 정리가 남긴 옛 판을 놓습니다. 다시 읽은 뒤 두 번째 경계에서 놓인다. */
        size_t collectRetired() { return _table.collectRetired(); }

        /**
         * @brief 표에 든 값을 로드 작업 객체 없이 바로 받습니다. `request` 의 적중과 같이 @p stats 에 적습니다. 줄 수 없으면 nullptr 이고 세지 않습니다(부른 쪽이 `request` 로 간다).
         * @details 기다리는 로드(`loadPrefab` · `SharedAssetCache::load`)가 먼저 본다 — 스폰마다 지나는 길이라 적중이 로드 작업을 힙에 만들지 않는다.
         */
        template <typename... TArgs>
        [[nodiscard]] shared_ptr<ValueType> findRequested( string_view path, const CacheStatsHandle& stats, const TArgs&... args ) const
        {
            if ( path.empty() )
                return nullptr;
            const ScopedMemoryTag memoryScope{ _memoryTag };
            shared_ptr<ValueType> live = findLive( path );
            if ( live == nullptr || TPolicy::acceptLive( *live, args... ) == false )
                return nullptr;
            stats.recordHit();
            return live;
        }

        /** @brief 그 경로를 지금 쥔 값입니다. 없으면 nullptr 입니다. */
        shared_ptr<ValueType> findLive( string_view path ) const { return _table.findLive( TPolicy::makeKey( path ) ); }

        /** @brief 그 경로에 쥔 값을 떼어 돌려줍니다. 쥐지 않았으면 빈 값입니다. 값 표의 칸은 그대로다 — 돌려준 것까지 놓이면 사라진다. */
        [[nodiscard]] HeldValue takeHeld( string_view path )
        {
            const string       key = TPolicy::makeKey( path );
            HeldValue          taken;
            scoped_lock<mutex> lock{ _loadingMutex };
            const auto         it = _mapKeyToHeld.find( key );
            if ( it != _mapKeyToHeld.end() )
            {
                taken = std::move( it->second );
                _mapKeyToHeld.erase( it );
            }
            return taken;
        }

        /** @brief 그 경로에 @p held 를 쥡니다(약한 표에서 부른 쪽이 고른 값 — `SharedAssetCache::loadRetained`). `clear` · `dropRetention` 이 놓는다. */
        void hold( string_view path, HeldValue held )
        {
            static_assert( kHeld == false, "a table that holds every loaded value picks them by itself" );
            const ScopedMemoryTag memoryScope{ _memoryTag };
            const string          key = TPolicy::makeKey( path );
            scoped_lock<mutex>    lock{ _loadingMutex };
            std::swap( _mapKeyToHeld[key], held ); // 밀려난 값은 인자가 잠금 밖에서 놓는다(`clear` 와 같은 까닭)
        }

        /** @brief 그 경로에 쥔 값이 @p pValue 이면 그 값이 기댄 파일입니다. 쥐지 않았거나 다른 값이면 없음입니다. */
        [[nodiscard]] optional<AssetReadDigest> findHeldDigest( string_view path, const ValueType* pValue ) const
        {
            const string       key = TPolicy::makeKey( path );
            scoped_lock<mutex> lock{ _loadingMutex };
            const auto         it = _mapKeyToHeld.find( key );
            if ( it == _mapKeyToHeld.end() || it->second._pValue.get() != pValue )
                return nullopt;
            return it->second._digest;
        }

        /**
         * @brief 사용 중이면 새로 읽어 새 판으로 넣고 다시 읽은 횟수를 올립니다(게임 스레드, 틱 밖). 읽지 못하거나 아무도 쥐지 않았으면 그대로이고 false 입니다.
         * @details 쥔 객체는 바뀌지 않는다. `shared_ptr<const T>` 로 쥔 쪽(다른 스레드 포함)은 옛 객체를 끝까지 읽고, `SharedAssetRef` 로 쥔 쪽은 다음 읽기부터 새 객체를 본다.
         *          다음 `load` 도 새 객체를 받는다.
         */
        [[nodiscard]] bool reloadShared( string_view path, LoadFunction load )
        {
            static_assert( kHeld == false, "a table that holds its values reloads by erasing the entry (erase) or in place" );
            if ( findLive( path ) == nullptr || load == nullptr )
                return false;
            const ScopedMemoryTag                      memoryScope{ _memoryTag }; // 처음 읽을 때와 같은 태그 — 같은 줄에서 센다
            const string                               key = TPolicy::makeKey( path );
            const ScopedAllocationMeter                meter;
            shared_ptr<std::remove_const_t<ValueType>> fresh = sw::make_shared<std::remove_const_t<ValueType>>();
            if ( load( AssetID{ path }, *fresh ) == false )
                return false;
            const uint64 bytes = meter.getRetainedBytes();
            if ( _table.replaceLive( key, std::move( fresh ) ) == false )
                return false; // 읽는 사이 마지막 사용자가 놓았다 — 다음 `load` 가 새로 읽는다
            if constexpr ( kMemoryTagScopesEnabled )
            {
                scoped_lock<mutex> lock{ _loadingMutex };
                _mapKeyToLoadedBytes[key] = bytes;
            }
            _reloadCount.fetch_add( 1, std::memory_order_release );
            return true;
        }

        /** @brief 이 표에서 다시 읽은 횟수입니다. 쓰는 쪽은 값이 바뀌면 지은 것을 다시 짓습니다. */
        uint32 getReloadCount() const { return _reloadCount.load( std::memory_order_acquire ); }

        /**
         * @brief 키(표가 든 그대로 — `forEachLive` 가 넘긴 것)의 값을 읽으며 남긴 바이트입니다(객체 · 안쪽 컨테이너). 재지 않는 구성(배포본)이나 재지 않은 값이면 0 입니다.
         * @details 공유 에셋은 나눠 준 객체가 바뀌지 않으므로(`const`) 읽을 때 잰 값이 사는 동안 그대로다.
         */
        uint64 findLoadedBytes( const string& key ) const
        {
            scoped_lock<mutex> lock{ _loadingMutex };
            const auto         it = _mapKeyToLoadedBytes.find( key );
            return it != _mapKeyToLoadedBytes.end() ? it->second : 0u;
        }

        /** @brief 살아 있는 항목 수입니다. */
        size_t countLive() const { return _table.countLive(); }
        /** @brief 살아 있는 값마다 @p func( key, value, referenceCount ) 를 부릅니다(`WeakInternTable::forEachLive` — 함수는 잠금 밖). 쥔 쪽 수에서 표 자신의 몫은 뺀다. */
        template <typename Func>
        void forEachLive( Func&& func ) const
        {
            pruneLoadedBytes();
            _table.forEachLive( [this, &func]( const string& key, const ValueType& value, uint32 referenceCount )
            {
                bool bHeld = false;
                {
                    scoped_lock<mutex> lock{ _loadingMutex };
                    const auto         it = _mapKeyToHeld.find( key );
                    bHeld                 = it != _mapKeyToHeld.end() && it->second._pValue.get() == &value; // 다시 읽은 뒤 `hold` 의 값은 옛 판이라 뺄 몫이 아니다
                }
                func( key, value, bHeld && referenceCount > 0 ? referenceCount - 1 : referenceCount );
            } );
        }

        /**
         * @brief 값 표와 진행 중 표를 비우고 세대를 올립니다(쥔 쪽의 객체는 그대로 삽니다). 읽는 중인 로드의 결과는 표에 들지 않고, 다음 요청은 새로 읽습니다.
         */
        void clear()
        {
            unordered_map<string, HeldValue> mapReleased; // 잠금 밖에서 놓는다 — 마지막 참조면 칸 주인의 소멸자가 값 표를 잠근다
            {
                // 값 표도 이 잠금 안에서 비운다(`eraseIf` 와 같은 까닭).
                scoped_lock<mutex> lock{ _loadingMutex };
                _generation.fetch_add( 1, std::memory_order_acq_rel );
                _mapKeyToLoading.clear();
                _uniqueKeyNotToHold.clear();
                _mapKeyToLoadedBytes.clear();
                mapReleased   = std::move( _mapKeyToHeld );
                _mapKeyToHeld = unordered_map<string, HeldValue>{};
                _table.clear();
            }
        }

        /** @brief 그 경로의 칸을 뗍니다(강한 참조 표 — `eraseIf`). 표의 몫을 놓고 세대를 올려 읽는 중인 로드의 결과가 들지 않게 하고, 다음 요청은 새로 읽습니다. */
        void erase( string_view path )
        {
            eraseIf( [key = TPolicy::makeKey( path )]( const string& entryKey, const ValueType& /*value*/ )
            { return entryKey == key; } );
        }

        /**
         * @brief 표가 쥔 값 가운데 @p shouldErase( key, value ) 가 참인 것을 모두 뗍니다(강한 참조 표만 — 약한 표는 쥔 값을 훑을 몫이 없다). 뗀 수를 돌려줍니다.
         * @details 한 잠금 안에서 세대를 올리고 진행 중 표를 비운다. 그 사이 읽은 로드는 옛 파일일 수 있어 표에 넣지 않는다(프리팹 다시 읽기가 변형 · 중첩 원본을 함께 버린다).
         */
        template <typename Predicate>
        size_t eraseIf( Predicate&& shouldErase )
        {
            static_assert( kStrong, "only a strong table holds the values it could test" );
            vector<shared_ptr<ValueType>> listReleased; // 잠금 밖에서 놓는다(`clear` 와 같은 까닭)
            {
                // 값 표의 칸도 이 잠금 안에서 뗀다 — 밖에서 떼면 그 사이 새 세대의 로드가 아직 산 옛 값을 칸에서 받아 쥔다.
                scoped_lock<mutex> lock{ _loadingMutex };
                _generation.fetch_add( 1, std::memory_order_acq_rel );
                _mapKeyToLoading.clear();
                for ( auto it = _mapKeyToHeld.begin(); it != _mapKeyToHeld.end(); )
                {
                    if ( shouldErase( it->first, *it->second._pValue ) )
                    {
                        _mapKeyToLoadedBytes.erase( it->first );
                        _table.erase( it->first );
                        listReleased.push_back( std::move( it->second._pValue ) );
                        it = _mapKeyToHeld.erase( it );
                    }
                    else
                    {
                        ++it;
                    }
                }
            }
            return listReleased.size();
        }

        /**
         * @brief 표만 쥔 값을 @p graceFrames 번째 부름에서 놓습니다(0 이면 바로). 프레임마다 한 번 부른다(`Lingering` 표만). 놓은 수를 돌려줍니다.
         */
        size_t collectIdle( uint32 graceFrames )
        {
            static_assert( kRetention == AssetRetention::Lingering, "only a lingering table lets idle values go" );
            vector<shared_ptr<ValueType>> listReleased; // 잠금 밖에서 놓는다(`clear` 와 같은 까닭)
            {
                scoped_lock<mutex> lock{ _loadingMutex };
                for ( auto it = _mapKeyToHeld.begin(); it != _mapKeyToHeld.end(); )
                {
                    HeldValue& held = it->second;
                    if ( held._pValue.use_count() > 1 )
                    {
                        held._idleCount = 0;
                        ++it;
                        continue;
                    }
                    // shortcut: 두 부름 사이에 잡았다 놓은 것은 못 봐 처음 놓인 때부터 센다. 그런 사용이 재초기화를 부르면 적중 길에서 셈을 지운다.
                    if ( graceFrames != 0 && ++held._idleCount < graceFrames )
                    {
                        ++it;
                        continue;
                    }
                    listReleased.push_back( std::move( held._pValue ) );
                    it = _mapKeyToHeld.erase( it );
                }
            }
            return listReleased.size();
        }

        /**
         * @brief 표의 몫을 모두 놓고, 읽는 중인 로드의 결과도 쥐지 않게 합니다(강한 표는 부르지 않는다). 값 표는 그대로라 쥔 쪽의 값은 계속 찾힙니다.
         * @details 쥔 값이 낡았을 수 있을 때(`AssetCacheBase::dropRetention`) 부른다. 놓이면 바로 사라지고 다음 요청은 새로 읽는다.
         */
        void dropRetention()
        {
            static_assert( kStrong == false, "a strong table lets its values go by erasing them (clear, erase)" );
            const ScopedMemoryTag            memoryScope{ _memoryTag };
            unordered_map<string, HeldValue> mapReleased; // 잠금 밖에서 놓는다(`clear` 와 같은 까닭)
            {
                scoped_lock<mutex> lock{ _loadingMutex };
                if constexpr ( kHeld )
                {
                    for ( const auto& [key, weakOperation] : _mapKeyToLoading )
                    {
                        _uniqueKeyNotToHold.insert( key );
                    }
                }
                mapReleased   = std::move( _mapKeyToHeld );
                _mapKeyToHeld = unordered_map<string, HeldValue>{};
            }
        }

        /** @brief 진행 중인 로드가 모두 끝날 때까지 기다립니다(아무도 집지 않은 로드는 이 자리에서 실행한다). 로드 작업이 캐시를 날 포인터로 쥐는 쪽(프리팹)이 소멸 전에 부른다. */
        void waitForLoads()
        {
            vector<shared_ptr<LoadOperation>> listLoading;
            {
                scoped_lock<mutex> lock{ _loadingMutex };
                for ( const auto& [key, weakOperation] : _mapKeyToLoading )
                {
                    shared_ptr<LoadOperation> pOperation = weakOperation.lock();
                    if ( pOperation != nullptr )
                        listLoading.push_back( std::move( pOperation ) );
                }
            }
            for ( const shared_ptr<LoadOperation>& pOperation : listLoading )
            {
                (void)pOperation->wait();
            }
        }

    private:
        /** @brief 놓인 에셋의 바이트 칸을 지웁니다. 약한 표는 놓일 때 알림이 없어 훑을 때(메모리 보고) 치운다. */
        void pruneLoadedBytes() const
        {
            if constexpr ( kMemoryTagScopesEnabled && kStrong == false )
            {
                vector<shared_ptr<ValueType>> listAlive; // 잠금 밖에서 놓는다 — 마지막 참조일 수 있다
                scoped_lock<mutex>            lock{ _loadingMutex };
                for ( auto it = _mapKeyToLoadedBytes.begin(); it != _mapKeyToLoadedBytes.end(); )
                {
                    shared_ptr<ValueType> live = _table.findLive( it->first );
                    if ( live == nullptr )
                    {
                        it = _mapKeyToLoadedBytes.erase( it );
                        continue;
                    }
                    listAlive.push_back( std::move( live ) );
                    ++it;
                }
            }
        }

    private:
        WeakInternTable<string, ValueType>                              _table;
        mutable mutex                                                   _loadingMutex;
        MemoryTag                                                       _memoryTag;                     ///< 표를 고치는 함수가 여는 용도(생성자 인자)
        unordered_map<string, weak_ptr<LoadOperation>> _mapKeyToLoading SW_GUARDED_BY( _loadingMutex ); ///< 읽는 중인 로드(같은 경로의 동시 요청은 같은 로드 작업, 이중 읽기 없음)
        mutable unordered_map<string, uint64> _mapKeyToLoadedBytes      SW_GUARDED_BY( _loadingMutex ); ///< 키마다 마지막으로 읽으며 남긴 바이트(`findLoadedBytes` — 배포본은 비어 있다)
        unordered_map<string, HeldValue> _mapKeyToHeld                  SW_GUARDED_BY( _loadingMutex ); ///< 표가 쥔 값(약한 표는 `hold` 로 받은 것만)
        unordered_set<string> _uniqueKeyNotToHold                       SW_GUARDED_BY( _loadingMutex ); ///< 읽는 중에 `dropRetention` 을 받은 키(`Lingering` 만)
        atomic<uint32>                                                  _generation;                    ///< `clear` · `erase` 가 올린다. 읽는 사이 바뀌면 결과를 넣지 않는다(`finishLoad`)
        atomic<uint32>                                                  _reloadCount;
    };
} // namespace sw
