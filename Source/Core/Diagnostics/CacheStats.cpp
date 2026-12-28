#include "pch.h"

#include "Core/Diagnostics/CacheStats.h"

#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        struct CacheStatsInternal
        {
            /** @brief 칸 하나의 측정 창 시작 때 값입니다(`CacheStats::markWindowStart`). */
            struct WindowBase
            {
                uint64 _hitCount{ 0 };
                uint64 _missCount{ 0 };
                uint64 _clearCount{ 0 };
            };

            /** @brief 프로세스에 하나인 칸 배열입니다. 힙이 아니라 정적 저장소라 핸들이 쥔 포인터가 엔진을 다시 세워도 살아 있다(파일 머리말). */
            struct Registry
            {
                mutex              _mutex{};
                uint32 _entryCount SW_GUARDED_BY( _mutex ){ 0 };
                WindowBase         _windowBaseArray[CacheStats::kMaxCacheCount] SW_GUARDED_BY( _mutex ){};
                CacheStatsCounters _entryArray[CacheStats::kMaxCacheCount]{}; ///< 핸들이 잠금 없이 센다(원자 값). 이름은 핸들을 내주기 전에 한 번 적는다
            };

            /** @brief 레지스트리입니다. 함수 정적 변수라 첫 사용 때 서고, 소멸자가 하는 일이 없어 정적 소멸 뒤의 기록도 안전하다. */
            static Registry& getRegistry()
            {
                static Registry s_registry;
                return s_registry;
            }

            /** @brief 이름의 칸 번호입니다. */
            [[nodiscard]] static optional<uint32> findIndex( const Registry& registry, string_view name ) SW_REQUIRES_LOCK( registry._mutex )
            {
                for ( uint32 index = 0; index < registry._entryCount; ++index )
                {
                    if ( registry._entryArray[index].getName() == name )
                        return index;
                }
                return nullopt;
            }

            /** @brief 새 칸을 올리지 못한 까닭입니다. 잠금은 잎이라 로그는 잠금을 놓은 뒤에 쓴다(`reportAddFailure`). */
            enum class AddFailure : uint8
            {
                None,
                Full,
                BadName,
            };

            /** @brief 새 칸을 올립니다. 이름이 비었거나 길거나 칸이 없으면 nullptr 이고 까닭을 @p outFailure 에 적습니다. */
            static CacheStatsCounters* addEntry( Registry& registry, string_view name, AddFailure& outFailure ) SW_REQUIRES_LOCK( registry._mutex )
            {
                outFailure = AddFailure::None;
                if ( registry._entryCount >= CacheStats::kMaxCacheCount )
                {
                    outFailure = AddFailure::Full;
                    return nullptr;
                }
                CacheStatsCounters& entry = registry._entryArray[registry._entryCount];
                if ( entry.trySetName( name ) == false )
                {
                    outFailure = AddFailure::BadName;
                    return nullptr;
                }
                ++registry._entryCount;
                return &entry;
            }

            /** @brief `addEntry` 가 올리지 못한 까닭을 오류 로그로 남깁니다(잠금 밖). */
            static void reportAddFailure( AddFailure failure, string_view name )
            {
                if ( failure == AddFailure::Full )
                    SW_LOG_ERROR_ID( "CacheStats.RegistryFull", "Cache stats registry is full (%# entries) - '%#' is not counted. Raise CacheStats::kMaxCacheCount", CacheStats::kMaxCacheCount, name );
                else if ( failure == AddFailure::BadName )
                    SW_LOG_ERROR_ID( "CacheStats.BadName", "Cache stats name '%#' is empty or longer than %# characters - the cache is not counted", name, CacheStatsCounters::kMaxNameLength );
            }
        };
    } // namespace

    CacheStatsHandle CacheStats::getOrCreate( string_view name )
    {
        CacheStatsInternal::Registry&  registry = CacheStatsInternal::getRegistry();
        CacheStatsInternal::AddFailure failure{ CacheStatsInternal::AddFailure::None };
        CacheStatsHandle               handle{};
        {
            ScopedLock<mutex>      lock{ registry._mutex };
            const optional<uint32> index = CacheStatsInternal::findIndex( registry, name );
            handle                       = index.has_value() ? CacheStatsHandle{ &registry._entryArray[*index] } : CacheStatsHandle{ CacheStatsInternal::addEntry( registry, name, failure ) };
        }
        CacheStatsInternal::reportAddFailure( failure, name );
        return handle;
    }

    void CacheStats::markWindowStart()
    {
        CacheStatsInternal::Registry& registry = CacheStatsInternal::getRegistry();
        ScopedLock<mutex>             lock{ registry._mutex };
        for ( uint32 index = 0; index < registry._entryCount; ++index )
        {
            const CacheStatsCounters& entry  = registry._entryArray[index];
            registry._windowBaseArray[index] = { entry.getHitCount(), entry.getMissCount(), entry.getClearCount() };
        }
    }

    void CacheStats::collect( vector<CacheStatsSnapshot>& outSnapshots )
    {
        outSnapshots.clear();
        CacheStatsInternal::Registry& registry = CacheStatsInternal::getRegistry();
        ScopedLock<mutex>             lock{ registry._mutex };
        outSnapshots.reserve( registry._entryCount );
        for ( uint32 index = 0; index < registry._entryCount; ++index )
        {
            const CacheStatsCounters&             entry      = registry._entryArray[index];
            const CacheStatsInternal::WindowBase& windowBase = registry._windowBaseArray[index];
            CacheStatsSnapshot                    snapshot{};
            snapshot._name            = string( entry.getName() );
            snapshot._hitCount        = entry.getHitCount() - windowBase._hitCount;
            snapshot._missCount       = entry.getMissCount() - windowBase._missCount;
            snapshot._clearCount      = entry.getClearCount() - windowBase._clearCount;
            snapshot._itemCount       = entry._itemCount.load( std::memory_order_relaxed );
            snapshot._bItemCountKnown = entry._bItemCountReported.load( std::memory_order_relaxed ) == SW_TRUE;
            outSnapshots.push_back( std::move( snapshot ) );
        }
    }

    uint32 CacheStats::getCount()
    {
        CacheStatsInternal::Registry& registry = CacheStatsInternal::getRegistry();
        ScopedLock<mutex>             lock{ registry._mutex };
        return registry._entryCount;
    }
} // namespace sw
