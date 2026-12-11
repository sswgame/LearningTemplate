#include "pch.h"

#include "Engine/Graphics/Debug/GPUBreadcrumbs.h"

#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/String/formatString.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"

namespace sw
{
    uint32 GPUBreadcrumbLogSubsystem::registerPass( string_view name )
    {
        const uint64            hash = Hash::compute( name, TextCase::Exact );
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        for ( uint32 index = 0; index < _count; ++index )
        {
            if ( _arrHash[index] == hash )
                return index + 1;
        }
        if ( _count >= GPUBreadcrumbs::kMaxName )
        {
            SW_LOG_ERROR_ONCE_ID( "GPUBreadcrumbs.GPUBreadcrumbTableFull", "GPU breadcrumb table is full (%# pass names) - new passes leave no breadcrumb", GPUBreadcrumbs::kMaxName );
            return 0;
        }
        _arrHash[_count] = hash;
        _arrName[_count].assignTruncated( name ); // 찾기는 해시가 하고 이름은 보고 글에만 쓴다
        ++_count;
        return _count;
    }

    bool GPUBreadcrumbLogSubsystem::resolve( uint32 id, utf8* pOutName, uint32 capacity )
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( id == 0 || id > _count )
            return false;
        formatTruncated( pOutName, capacity, "%#", _arrName[id - 1].c_str() );
        return true;
    }

    bool GPUBreadcrumbs::isEnabled()
    {
        const GPUBreadcrumbLogSubsystem* const pLog = engine::findSubsystem<GPUBreadcrumbLogSubsystem>();
        return pLog != nullptr && pLog->isEnabled(); // 서비스 범위가 없는 도구 · 테스트는 표지를 남기지 않는다
    }

    uint32 GPUBreadcrumbs::registerPass( string_view name )
    {
        if ( isEnabled() == false || name.empty() )
            return 0;
        GPUBreadcrumbLogSubsystem* const pLog = engine::findSubsystem<GPUBreadcrumbLogSubsystem>();
        return pLog != nullptr ? pLog->registerPass( name ) : 0; // 서비스 범위가 없는 도구 · 테스트는 표지를 남기지 않는다
    }

    bool GPUBreadcrumbs::resolve( uint32 id, utf8* pOutName, uint32 capacity )
    {
        if ( pOutName == nullptr || capacity == 0 )
            return false;
        pOutName[0]                           = '\0';
        GPUBreadcrumbLogSubsystem* const pLog = engine::findSubsystem<GPUBreadcrumbLogSubsystem>();
        return pLog != nullptr && pLog->resolve( id, pOutName, capacity );
    }

    uint32 GPUBreadcrumbs::beginPass( IRHIPassCommandList& commands, string_view passName )
    {
        const uint32 id = registerPass( passName );
        if ( id == 0 )
            return 0;
        engine::findSubsystem<GPUBreadcrumbLogSubsystem>()->recordRecorded( id ); // id 가 0 이 아니면 표가 있다(`registerPass`)
        commands.writeBreadcrumb( id );
        return id;
    }

    void GPUBreadcrumbs::endPass( IRHIPassCommandList& commands, uint32 id )
    {
        if ( id == 0 )
            return;
        commands.writeBreadcrumb( id | kEndMarkerBit );
    }

    GPUBreadcrumbs::Report GPUBreadcrumbs::parse( const uint32* pMarker, uint32 markerCount )
    {
        Report report;
        for ( uint32 index = 0; pMarker != nullptr && index < markerCount; ++index )
        {
            const uint32 marker = pMarker[index];
            if ( ( marker & kEndMarkerBit ) != 0 && report._lastCompletedID == 0 )
                report._lastCompletedID = marker & ~kEndMarkerBit;
        }
        for ( uint32 index = 0; pMarker != nullptr && index < markerCount; ++index )
        {
            const uint32 marker = pMarker[index];
            // 0 은 표지가 아니다. 끝난 패스의 시작 표지는 원인 후보가 아니다. 같은 id 는 한 번만 싣는다(Vulkan 은 단계마다 같은 값이 온다).
            const bool bSkip = marker == 0 || ( marker & kEndMarkerBit ) != 0 || marker == report._lastCompletedID;
            if ( bSkip )
                continue;
            bool bKnown = false;
            for ( uint32 knownIndex = 0; knownIndex < report._inFlightCount; ++knownIndex )
            {
                bKnown = bKnown || report._arrInFlightID[knownIndex] == marker;
            }
            if ( bKnown == false && report._inFlightCount < kMaxReported )
                report._arrInFlightID[report._inFlightCount++] = marker;
        }
        return report;
    }

    uint32 GPUBreadcrumbs::getLastRecordedID()
    {
        const GPUBreadcrumbLogSubsystem* const pLog = engine::findSubsystem<GPUBreadcrumbLogSubsystem>();
        return pLog != nullptr ? pLog->getLastRecordedID() : 0;
    }

    void GPUBreadcrumbs::reportDeviceLost( const utf8* pBackend, const uint32* pGPUID, uint32 gpuCount )
    {
        // 보고 여부는 이 실행(서비스 범위)의 것이다. 표가 없으면(엔진 없는 도구) 막을 상태가 없어 늘 보고한다 — 이름은 풀지 못한다.
        GPUBreadcrumbLogSubsystem* const pLog = engine::findSubsystem<GPUBreadcrumbLogSubsystem>();
        if ( pLog != nullptr && pLog->claimLostReport() == false )
            return;
        const utf8* pBackendName = pBackend != nullptr ? pBackend : "unknown";
        // 크래시 문맥 · 빵부스러기는 엔진 서비스의 처리기에 남긴다. 엔진 없는 도구면 처리기가 없다 — 로그만 남는다.
        CrashHandler* const pCrashHandler = engine::findSubsystem<CrashHandler>();
        utf8                arrLine[constant::buffer::kMax256];
        utf8                arrName[constant::buffer::kMax64];

        // GPU 가 닿은 표지 - 끝난 패스와 돌던 패스로 갈라 이름으로 푼다. 쓰지 못한 백엔드는 없다.
        const Report report   = parse( pGPUID, gpuCount );
        uint32       reported = 0;
        if ( report._lastCompletedID != 0 )
        {
            if ( resolve( report._lastCompletedID, arrName, sizeof( arrName ) ) )
            {
                ++reported;
                SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostLastCompleted", "Device lost (%#): the last pass the GPU completed was '%#' (breadcrumb %#)", pBackendName, arrName, report._lastCompletedID );
                formatTruncated( arrLine, sizeof( arrLine ), "gpu device lost (%#) - GPU last completed pass '%#'", pBackendName, arrName );
                if ( pCrashHandler != nullptr )
                {
                    pCrashHandler->addBreadcrumb( arrLine );
                    pCrashHandler->setContextValue( CrashContextTable::kGPULastCompletedPassKey, arrName );
                }
            }
            else
            {
                SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostGPUBreadcrumb", "Device lost (%#): the GPU breadcrumb %# is not in the pass name table", pBackendName, report._lastCompletedID );
            }
        }
        for ( uint32 index = 0; index < report._inFlightCount; ++index )
        {
            const uint32 id = report._arrInFlightID[index];
            if ( resolve( id, arrName, sizeof( arrName ) ) == false )
            {
                SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostGPUBreadcrumb", "Device lost (%#): the GPU breadcrumb %# is not in the pass name table", pBackendName, id );
                continue;
            }
            ++reported;
            SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostGPULast", "Device lost (%#): the GPU was running the pass '%#' (breadcrumb %#, started but not completed)", pBackendName, arrName, id );
            formatTruncated( arrLine, sizeof( arrLine ), "gpu device lost (%#) - GPU was running pass '%#'", pBackendName, arrName );
            // 크래시 문맥은 키 하나에 값 하나다 - 첫 "돌던 패스" 를 마지막 패스(원인 후보)로 싣는다. 모두 빵부스러기에 남는다.
            if ( pCrashHandler != nullptr )
            {
                pCrashHandler->addBreadcrumb( arrLine );
                if ( index == 0 )
                    pCrashHandler->setContextValue( CrashContextTable::kGPULastPassKey, arrName );
            }
        }
        if ( reported == 0 )
            SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostBackendLeaves", "Device lost (%#): this backend leaves no GPU-side breadcrumb (or none was written)", pBackendName );

        // CPU 가 마지막으로 기록한 패스 - GPU 표지가 없는 백엔드의 유일한 단서이고, 있는 백엔드에는 "어디까지 기록했나" 의 비교 기준이다.
        if ( resolve( getLastRecordedID(), arrName, sizeof( arrName ) ) )
        {
            SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostLastPass", "Device lost (%#): the last pass recorded on the CPU was '%#'", pBackendName, arrName );
            formatTruncated( arrLine, sizeof( arrLine ), "gpu device lost (%#) - last pass recorded on the CPU '%#'", pBackendName, arrName );
            if ( pCrashHandler != nullptr )
            {
                pCrashHandler->addBreadcrumb( arrLine );
                pCrashHandler->setContextValue( CrashContextTable::kGPULastRecordedPassKey, arrName );
            }
        }
        if ( pCrashHandler != nullptr )
            pCrashHandler->setContextValue( CrashContextTable::kGPULostBackendKey, pBackendName );
    }

    GPUPassScope::GPUPassScope( IRHIPassCommandList& commands, string_view passName )
        : GPUPassScope( commands, passName, kNoTimestamp )
    {
    }

    GPUPassScope::GPUPassScope( IRHIPassCommandList& commands, string_view passName, uint32 timestampBeginSlot )
        : _commands{ commands }
        , _breadcrumbID{ 0 }
        , _timestampBeginSlot{ kNoTimestamp }
        , _bEventOpen{ SW_FALSE }
    {
        if ( passName.empty() )
            return;
        _breadcrumbID = GPUBreadcrumbs::beginPass( _commands, passName );
        // 이벤트 표지는 끝이 0 인 글을 받는다 — 이름을 고정 칸에 옮긴다(넘으면 자른다).
        utf8         arrName[constant::buffer::kMax64];
        const size_t copyLength = passName.size() < sizeof( arrName ) - 1 ? passName.size() : sizeof( arrName ) - 1;
        Memory::copy( arrName, passName.data(), copyLength );
        arrName[copyLength] = '\0';
        _commands.beginEventMarker( arrName );
        _bEventOpen         = SW_TRUE;
        _timestampBeginSlot = timestampBeginSlot;
        if ( _timestampBeginSlot != kNoTimestamp )
            _commands.writeTimestamp( _timestampBeginSlot );
    }

    GPUPassScope::~GPUPassScope()
    {
        if ( _timestampBeginSlot != kNoTimestamp )
            _commands.writeTimestamp( _timestampBeginSlot + 1u );
        if ( _bEventOpen == SW_TRUE )
            _commands.endEventMarker();
        GPUBreadcrumbs::endPass( _commands, _breadcrumbID );
    }
} // namespace sw

namespace sw
{
    // 디바이스 소실 보고의 패스 이름 표 — 백엔드를 바꿔도 같은 실행의 것이다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( GPUBreadcrumbLogSubsystem, HostOnly, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( GPUBreadcrumbLogSubsystem ) );
} // namespace sw
