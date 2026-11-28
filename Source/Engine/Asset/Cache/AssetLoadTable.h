/**
 * @file AssetLoadTable.h
 * @brief 비동기로 읽는 에셋 캐시의 표 하나입니다(경로 → 약한 참조 값 + 진행 중 로드). 공유 에셋 캐시(`SharedAssetCache`)와 메시 캐시(`MeshCache`)가 정책만 바꿔 씁니다.
 * @details 같은 경로는 같은 객체를 받고, 마지막 사용자가 놓으면 사라집니다(값 표는 `WeakInternTable`). 읽기(파일 IO)는 잠금 밖에서 하고, 같은 경로의
 *          동시 요청은 진행 중 표가 같은 로드 작업으로 묶습니다. 로드는 결과를 값 표에 넣은 뒤 진행 중 표에서 빠지므로(`finishLoad`), 그 사이에 온 요청은
 *          둘 중 하나를 반드시 본다. 언리얼 `FStreamableManager` 의 진행 중 핸들 묶기와 같은 자리다.
 *
 *          정책 계약입니다(쓰지 않는 칸은 템플릿 인스턴스화가 부르지 않는다).
 *          - `using ValueType`(공유 에셋은 `const T` 라 나눠 준 객체를 제자리에서 바꿀 길이 없다(A-7), 메시는 제자리 리로드라 `Mesh`) · `using LoadOperation`
 *          - `static string makeKey( string_view path )`: 표의 키(핫 리로드가 넘긴 철자도 같은 칸에 닿게 맞춘 경로)
 *          - `static shared_ptr<LoadOperation> makeOperation( string_view path, 요청 인자... )`
 *          - `static void joinLoading( LoadOperation&, 요청 인자... )`: 읽는 중인 로드에 붙는 요청이 로드에 남길 것(메시의 CPU 정점 요청)
 *          - `static bool acceptLive( ValueType&, 요청 인자... )`: 표에 산 값을 그대로 줄지(거짓이면 파일을 다시 읽는 로드로 간다)
 *          로드 작업은 `_pAsset`(`shared_ptr<ValueType>`) 칸을 두고 이 표를 friend 로 둔다(적중은 읽지 않고 그 칸을 채워 `Ready` 로 만든다).
 *
 *          공유 에셋의 다시 읽기(`reloadShared`)는 새 객체를 새 판으로 넣고 옛 판이 그것을 가리키게 하며 다시 읽은 횟수(`getReloadCount`)를 올립니다.
 *          멤버로 쥔 쪽은 `SharedAssetRef` 로 쥐어 새 판을 읽고, 지어 둔 것(래그돌 · 알림 표 풀이)은 횟수가 바뀌면 다시 짓습니다(언리얼도 다시 읽기는 새 객체를 짓고 참조를 바꾼다).
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryTag.h"

#include "Engine/Asset/Cache/WeakInternTable.h"
#include "Engine/Content/AssetID.h"

namespace sw
{
    enum class AssetLoadStart : uint8;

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
        using LoadFunction = bool ( * )( const AssetID& assetID, std::remove_const_t<ValueType>& outAsset );

        AssetLoadTable()
            : _table{}
            , _loadingMutex{}
            , _mapKeyToLoading{}
            , _mapKeyToLoadedBytes{}
            , _reloadCount{ 0 }
        {
        }

        AssetLoadTable( const AssetLoadTable& )            = delete;
        AssetLoadTable& operator=( const AssetLoadTable& ) = delete;

        /**
         * @brief 경로의 로드 작업을 받습니다. 표의 값을 줄 수 있으면 준비된 로드 작업, 누가 읽는 중이면 그 로드 작업(적중), 아니면 새 로드 작업을 @p start 대로 시작합니다(실패).
         * @details 빈 경로는 조회가 아니다(세지 않고 실패한 로드 작업). 셈은 잠금 밖에서 @p stats 에 적는다.
         * @param args 정책의 요청 인자(`makeOperation` · `joinLoading` · `acceptLive` 에 그대로 넘긴다)
         */
        template <typename... TArgs>
        shared_ptr<LoadOperation> request( string_view path, AssetLoadStart start, const CacheStatsHandle& stats, const TArgs&... args )
        {
            if ( path.empty() )
            {
                shared_ptr<LoadOperation> pFailed = TPolicy::makeOperation( path, args... );
                pFailed->markFailedWithoutLoad( "the asset path is empty" );
                return pFailed;
            }
            const string              key        = TPolicy::makeKey( path );
            bool                      bStartLoad = false;
            shared_ptr<LoadOperation> pOperation;
            {
                ScopedLock<mutex> lock{ _loadingMutex };
                const auto        it = _mapKeyToLoading.find( key );
                if ( it != _mapKeyToLoading.end() )
                    pOperation = it->second.lock();
                if ( pOperation != nullptr )
                    TPolicy::joinLoading( *pOperation, args... ); // 로드가 진행 중 표에서 빠질 때 본다(같은 잠금 안)
                else
                {
                    // 진행 중 표를 잡은 채 값 표를 본다. 로드는 값 표에 넣은 뒤 진행 중 표에서 빠지므로, 여기서 둘 다 없으면 정말 아무도 읽지 않았다.
                    pOperation                 = TPolicy::makeOperation( path, args... );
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
            LoadOperation::startLoad( pOperation, start );
            return pOperation;
        }

        /**
         * @brief 로드 단계의 끝입니다. @p loaded 를 값 표에 넣고(비었으면 읽기 실패) 진행 중 표에서 뺍니다. 값 표의 객체를 돌려줍니다(둘이 같은 경로를 동시에 읽었으면 먼저 넣은 쪽).
         * @param loadedBytes 읽으며 남긴 바이트(`findLoadedBytes`, 재지 않으면 0)
         */
        shared_ptr<ValueType> finishLoad( string_view path, shared_ptr<ValueType> loaded, uint64 loadedBytes )
        {
            const string                key      = TPolicy::makeKey( path );
            const shared_ptr<ValueType> interned = loaded != nullptr ? _table.insertOrGetLive( key, std::move( loaded ) ) : nullptr;
            ScopedLock<mutex>           lock{ _loadingMutex };
            _mapKeyToLoading.erase( key );
            if constexpr ( kMemoryTagScopesEnabled )
            {
                if ( interned != nullptr && loadedBytes > 0 )
                    _mapKeyToLoadedBytes[key] = loadedBytes;
            }
            return interned;
        }

        /**
         * @brief 기본 생성한 값에 @p load 로 읽어 표에 넣고 진행 중 표에서 뺍니다(공유 에셋의 로드 단계 본문). 읽기는 잠금 밖입니다.
         * @return 읽었으면 true 이고 @p outAsset 에 표의 객체가 듭니다(둘이 같은 경로를 동시에 읽었으면 먼저 넣은 쪽).
         */
        [[nodiscard]] bool loadAndIntern( string_view path, LoadFunction load, shared_ptr<ValueType>& outAsset )
        {
            const ScopedAllocationMeter                meter; // 객체와 읽으며 남긴 컨테이너까지가 이 에셋의 크기다(안쪽에서 읽은 다른 에셋은 그 에셋의 줄이 센다)
            shared_ptr<std::remove_const_t<ValueType>> loaded  = sw::make_shared<std::remove_const_t<ValueType>>();
            const bool                                 bLoaded = load != nullptr && load( AssetID{ path }, *loaded );
            const uint64                               bytes   = meter.getRetainedBytes();
            if ( bLoaded == false )
                loaded.reset();
            shared_ptr<ValueType> interned = finishLoad( path, std::move( loaded ), bytes );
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
        /** @brief 살아 있는 판 수입니다(옛 판 포함). */
        size_t countVersions() const { return _table.countVersions(); }

        /** @brief 그 경로를 지금 쥔 값입니다. 없으면 nullptr 입니다. */
        shared_ptr<ValueType> findLive( string_view path ) const { return _table.findLive( TPolicy::makeKey( path ) ); }

        /**
         * @brief 사용 중이면 새로 읽어 새 판으로 넣고 다시 읽은 횟수를 올립니다(게임 스레드, 틱 밖). 읽지 못하거나 아무도 쥐지 않았으면 그대로이고 false 입니다.
         * @details 쥔 객체는 바뀌지 않는다. `shared_ptr<const T>` 로 쥔 쪽(다른 스레드 포함)은 옛 객체를 끝까지 읽고, `SharedAssetRef` 로 쥔 쪽은 다음 읽기부터 새 객체를 본다.
         *          다음 `acquire` 도 새 객체를 받는다.
         */
        [[nodiscard]] bool reloadShared( string_view path, LoadFunction load )
        {
            if ( findLive( path ) == nullptr || load == nullptr )
                return false;
            const string                               key = TPolicy::makeKey( path );
            const ScopedAllocationMeter                meter;
            shared_ptr<std::remove_const_t<ValueType>> fresh = sw::make_shared<std::remove_const_t<ValueType>>();
            if ( load( AssetID{ path }, *fresh ) == false )
                return false;
            const uint64 bytes = meter.getRetainedBytes();
            if ( _table.replaceLive( key, std::move( fresh ) ) == false )
                return false; // 읽는 사이 마지막 사용자가 놓았다 — 다음 `acquire` 가 새로 읽는다
            if constexpr ( kMemoryTagScopesEnabled )
            {
                ScopedLock<mutex> lock{ _loadingMutex };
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
            ScopedLock<mutex> lock{ _loadingMutex };
            const auto        it = _mapKeyToLoadedBytes.find( key );
            return it != _mapKeyToLoadedBytes.end() ? it->second : 0u;
        }

        /** @brief 살아 있는 항목 수입니다. */
        size_t countLive() const { return _table.countLive(); }
        /** @brief 살아 있는 값마다 @p func( key, value, referenceCount ) 를 부릅니다(`WeakInternTable::forEachLive` — 함수는 잠금 밖). */
        template <typename Func>
        void forEachLive( Func&& func ) const
        {
            _table.forEachLive( std::forward<Func>( func ) );
        }

        /** @brief 값 표를 비웁니다(쥔 쪽의 객체는 그대로 삽니다). */
        void clear() { _table.clear(); }

    private:
        WeakInternTable<string, ValueType>                              _table;
        mutable mutex                                                   _loadingMutex;
        unordered_map<string, weak_ptr<LoadOperation>> _mapKeyToLoading SW_GUARDED_BY( _loadingMutex ); ///< 읽는 중인 로드(같은 경로의 동시 요청은 같은 로드 작업, 이중 읽기 없음)
        unordered_map<string, uint64> _mapKeyToLoadedBytes              SW_GUARDED_BY( _loadingMutex ); ///< 키마다 마지막으로 읽으며 남긴 바이트(`findLoadedBytes` — 배포본은 비어 있다)
        atomic<uint32>                                                  _reloadCount;
    };
} // namespace sw
