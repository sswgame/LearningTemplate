/**
 * @file ProfilerBackend.cpp
 * @brief 활성 외부 프로파일러 출력 · 계측 지점 저장소 · 메모리 관찰 연결입니다.
 */
#include "pch.h"

#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskProfileHook.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileNameArena.h"

namespace sw
{
    namespace
    {
        struct ProfilerBackendInternal
        {
            /** @brief 활성 출력 칸입니다(`startBackend` 가 걸고 `shutdown` 이 토큰을 놓는다). 계측 지점마다 acquire 읽기 하나입니다. */
            static Subscription::Target<build::PresentInDev<IProfilerBackend>, Subscription::Capacity::Single> s_activeTarget;
            /** @brief 지점 등록 · 이름 복사를 지킵니다. 지점마다 한 번뿐이라 잠금이 비용이 되지 않습니다. */
            static mutex           s_siteMutex;
            static ProfileZoneSite s_arrSite[ProfilerBackend::kMaxZoneSite];
            static uint32          s_siteCount;
            /** @brief 지점 · 그래프 이름 저장소입니다(`s_siteMutex` 를 잡고 쓴다). */
            static ProfileNameArena<ProfilerBackend::kNameArenaBytes> s_nameArena;

#if SW_PROFILER_BACKEND_COMPILED
            /** @brief Core 할당 관찰 → 활성 출력. 받는 쪽은 할당하지 않는다(Tracy 는 자기 할당기를 쓴다). */
            static void onAllocateObserved( const void* pPointer, size_t size, MemoryTag tag )
            {
                IProfilerBackend* pBackend = s_activeTarget.get();
                if ( pBackend != nullptr )
                    pBackend->onAllocate( pPointer, size, Memory::getMemoryTagName( tag ) );
            }

            static void onFreeObserved( const void* pPointer, MemoryTag tag )
            {
                IProfilerBackend* pBackend = s_activeTarget.get();
                if ( pBackend != nullptr )
                    pBackend->onFree( pPointer, Memory::getMemoryTagName( tag ) );
            }

            static constexpr Memory::AllocationHook kObserver{ &onAllocateObserved, &onFreeObserved };

            /** @brief 태스크 구간 지점 캐시의 칸 수입니다(스레드마다). 태스크 이름은 수십 가지다 — 겹치면 그 칸을 덮어쓴다. */
            static constexpr uint32 kTaskSiteCacheSize = 64;

            /**
             * @brief 태스크 · 스테이지 이름으로 계측 지점을 찾습니다.
             * @details 지점 등록(`registerZoneSite`)은 잠금 + 선형 검색이라 태스크마다 부르면 워커끼리 다툰다 — 스레드마다 작은 표를 앞에 둔다.
             *          대기 구간은 "Wait <이름>" 으로 등록한다(뷰어에서 실행과 갈린다).
             */
            static const ProfileZoneSite* findTaskZoneSite( const utf8* pName, TaskProfileHook::ZoneType type )
            {
                struct SiteCacheEntry
                {
                    uint64                 _key{ 0 };
                    const ProfileZoneSite* _pSite{ nullptr };
                };
                thread_local SiteCacheEntry t_arrSiteCache[kTaskSiteCacheSize]{};

                const uint64    key   = Hasher{}.add( static_cast<uint64>( type ) ).add( string_view( pName, StringUtil::strlen( pName ) ), TextCase::Exact ).finish() | 1;
                SiteCacheEntry& entry = t_arrSiteCache[key % kTaskSiteCacheSize];
                if ( entry._key == key )
                    return entry._pSite;

                fixed_string<constant::buffer::kMax64> zoneName;
                if ( type != TaskProfileHook::ZoneType::Execute )
                    zoneName.append( "Wait " );
                zoneName.appendTruncated( pName ); // 지점은 위 키(전체 이름의 해시)로 찾고 이름은 표시에만 쓴다
                static constexpr EnumArray<TaskProfileHook::ZoneType, const utf8*> kArrFunction = EnumArray<TaskProfileHook::ZoneType, const utf8*>::makeKeyed( {
                    {      TaskProfileHook::ZoneType::Execute,      "TaskSubsystem::executeTask"},
                    {TaskProfileHook::ZoneType::WaitTaskGroup,    "TaskSubsystem::waitTaskGroup"},
                    {     TaskProfileHook::ZoneType::WaitJoin, "TaskSubsystem::runParallelRange"},
                } );
                entry._key                                                                      = key;
                entry._pSite                                                                    = ProfilerBackend::registerZoneSite( zoneName.c_str(), kArrFunction[type], "Source/Core/Task/TaskSubsystem.cpp", static_cast<uint32>( type ) );
                return entry._pSite;
            }

            /** @brief 활성 출력에 태스크 · 스테이지 구간을 엽니다. 출력이 없거나 지점 저장소가 찼으면 열지 않습니다. */
            static TaskProfileHook::Zone beginTaskZone( const utf8* pName, TaskProfileHook::ZoneType type )
            {
                IProfilerBackend* pBackend = s_activeTarget.get();
                if ( pBackend == nullptr )
                    return {};
                const ProfileZoneSite* pSite = findTaskZoneSite( pName, type );
                if ( pSite == nullptr )
                    return {};
                TaskProfileHook::Zone zone{};
                zone._pContext = pBackend;
                zone._token    = pBackend->beginZone( *pSite );
                return zone;
            }

            /** @brief 구간은 연 출력으로 닫는다 — 열린 동안 활성 출력이 바뀌어도 짝이 어긋나지 않는다(`ScopedFrameProfile` 과 같은 규칙). */
            static void endTaskZone( const TaskProfileHook::Zone& zone ) { static_cast<IProfilerBackend*>( zone._pContext )->endZone( zone._token ); }

            static constexpr TaskProfileHook kTaskProfileHook{ &beginTaskZone, &endTaskZone };
            /** @brief 외부 출력이 켜진 동안 태스크 훅을 쥡니다(`shutdown` 이 풉니다). */
            static inline Subscription s_taskProfileHookBinding{};
            /** @brief 외부 출력이 할당을 관찰하는 동안 쥔 관찰자 등록입니다(`shutdown` 이 풉니다). */
            static inline Subscription s_allocationObserverRegistration{};
            /** @brief 외부 출력이 켜진 동안 쥔 활성 출력 등록입니다(`shutdown` 이 풉니다). */
            static inline Subscription s_activeBackendRegistration{};
#endif
        };

        Subscription::Target<build::PresentInDev<IProfilerBackend>, Subscription::Capacity::Single> ProfilerBackendInternal::s_activeTarget{};
        mutex                                                                                       ProfilerBackendInternal::s_siteMutex{};
        ProfileZoneSite                                                                             ProfilerBackendInternal::s_arrSite[ProfilerBackend::kMaxZoneSite]{};
        uint32                                                                                      ProfilerBackendInternal::s_siteCount{ 0 };
        ProfileNameArena<ProfilerBackend::kNameArenaBytes>                                          ProfilerBackendInternal::s_nameArena{};
    } // namespace

    void ProfilerBackend::shutdown()
    {
        // 무엇이 나갔는지의 요약 줄은 출력을 켠 개발 도구가 남긴다(`TracyProfilerBackend::logSummary`).
#if SW_PROFILER_BACKEND_COMPILED
        ProfilerBackendInternal::s_allocationObserverRegistration.reset();
        ProfilerBackendInternal::s_taskProfileHookBinding.reset();
        ProfilerBackendInternal::s_activeBackendRegistration.reset();
#endif
    }

    bool ProfilerBackend::startBackend( [[maybe_unused]] IProfilerBackend& backend, [[maybe_unused]] bool bObserveAllocations )
    {
#if SW_PROFILER_BACKEND_COMPILED
        if ( getActiveBackend() == &backend )
            return true;
        // 출력은 하나다 — 다른 출력이 걸려 있으면 이중 등록 단언이고 덮지 않는다(말없이 바꾸면 그 출력으로 열린 구간이 다른 출력으로 닫힌다).
        ProfilerBackendInternal::s_activeBackendRegistration = ProfilerBackendInternal::s_activeTarget.bind( &backend );
        if ( ProfilerBackendInternal::s_activeBackendRegistration.isActive() == false )
            return false;
        // 태스크 · 스테이지 이름이 구간이 된다(Core 는 프로파일러를 모르므로 여기서 꽂는다).
        ProfilerBackendInternal::s_taskProfileHookBinding = TaskProfileHook::bind( getTaskProfileHook() );
        if ( bObserveAllocations )
            ProfilerBackendInternal::s_allocationObserverRegistration = Memory::registerAllocationObserver( &ProfilerBackendInternal::kObserver );
        // 카운터 그래프 · GPU 타임스탬프는 엔진 프로파일러 경로를 탄다. 켜 두지 않으면 외부 출력에 GPU 줄이 없다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>().enableForProcess();
        return true;
#else
        return false;
#endif
    }

    const TaskProfileHook* ProfilerBackend::getTaskProfileHook()
    {
#if SW_PROFILER_BACKEND_COMPILED
        return &ProfilerBackendInternal::kTaskProfileHook;
#else
        return nullptr;
#endif
    }

    IProfilerBackend* ProfilerBackend::getActiveBackend()
    {
        return ProfilerBackendInternal::s_activeTarget.get();
    }

    const ProfileZoneSite* ProfilerBackend::registerZoneSite( const utf8* pName, const utf8* pFunction, const utf8* pFile, uint32 line )
    {
        if ( pName == nullptr )
            return nullptr;

        const utf8*        pFileText = pFile != nullptr ? pFile : ""; // 저장소는 nullptr 대신 빈 글을 담는다
        scoped_lock<mutex> lock{ ProfilerBackendInternal::s_siteMutex };
        for ( uint32 index = 0; index < ProfilerBackendInternal::s_siteCount; ++index )
        {
            const ProfileZoneSite& site       = ProfilerBackendInternal::s_arrSite[index];
            const bool             bSameEntry = site._line == line && std::strcmp( site._pFile, pFileText ) == 0 && std::strcmp( site._pName, pName ) == 0;
            if ( bSameEntry )
                return &site;
        }
        if ( ProfilerBackendInternal::s_siteCount >= kMaxZoneSite )
            return nullptr;

        const utf8* const arrText[] = { pName, pFunction, pFileText };
        const utf8*       arrStable[3]{};
        if ( ProfilerBackendInternal::s_nameArena.internAll( arrText, arrStable ) == false )
            return nullptr;

        ProfileZoneSite& site = ProfilerBackendInternal::s_arrSite[ProfilerBackendInternal::s_siteCount];
        site._pName           = arrStable[0];
        site._pFunction       = arrStable[1];
        site._pFile           = arrStable[2];
        site._line            = line;
        site._color           = 0;
        ++ProfilerBackendInternal::s_siteCount;
        return &site;
    }

    const utf8* ProfilerBackend::internName( const utf8* pName )
    {
        scoped_lock<mutex> lock{ ProfilerBackendInternal::s_siteMutex };
        return ProfilerBackendInternal::s_nameArena.intern( pName );
    }
} // namespace sw
