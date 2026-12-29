#include "pch.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUBreadcrumbs.h"

#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/FormatString.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"

namespace sw
{
    uint32 GPUBreadcrumbLogSubsystem::registerPass( string_view name )
    {
        const uint64            hash = Hash::compute( name, TextCase::Exact );
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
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

    bool GPUBreadcrumbLogSubsystem::tryResolve( uint32 id, utf8* pOutName, uint32 capacity )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( id == 0 || id > _count )
            return false;
        formatstring( pOutName, capacity, "%#", _arrName[id - 1].c_str() );
        return true;
    }

    GPUBreadcrumbs::Report GPUBreadcrumbs::parse( const uint32* pMarker, uint32 markerCount )
    {
        Report report;
        for ( uint32 index = 0; pMarker != nullptr && index < markerCount; ++index )
        {
            const uint32 marker = pMarker[index];
            if ( isEndMarker( marker ) && report._lastCompletedID == 0 )
                report._lastCompletedID = marker & ~kEndMarkerBit;
        }
        for ( uint32 index = 0; pMarker != nullptr && index < markerCount; ++index )
        {
            const uint32 marker = pMarker[index];
            // 0 은 표지가 아니다. 끝난 패스의 시작 표지는 원인 후보가 아니다. 같은 id 는 한 번만 싣는다(Vulkan 은 단계마다 같은 값이 온다).
            const bool bSkip = marker == 0 || isEndMarker( marker ) || marker == report._lastCompletedID;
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

    namespace
    {
        /// @brief 소실 보고 한 줄을 크래시 빵부스러기에 싣고, @p bSetContext 면 문맥 @p key 에 패스 이름을 적는다. 처리기가 없으면(엔진 없는 도구) 로그만 남는다.
        void addCrashPass( CrashHandler* pCrashHandler, string_view lineFormat, const utf8* pBackendName, const utf8* pName, CrashContextKey key, bool bSetContext )
        {
            if ( pCrashHandler == nullptr )
                return;
            utf8 arrLine[constant::buffer::kMax256];
            formatstring( arrLine, sizeof( arrLine ), lineFormat, pBackendName, pName );
            pCrashHandler->addBreadcrumb( arrLine );
            if ( bSetContext )
                pCrashHandler->setContextValue( key, pName );
        }

        /** @struct GPUBreadcrumbsInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct GPUBreadcrumbsInternal
        {
            /**
             * @brief 패스의 시작 표지를 남깁니다 — 이름을 표에 올리고 CPU 가 마지막으로 기록한 패스로 적은 뒤 GPU 표지(`IRHICommandList::writeBreadcrumb`)를 기록합니다.
             * @return 짝이 되는 `endPass` 에 넘길 id 입니다. 꺼져 있거나 표가 찼으면 0 이고 아무것도 기록하지 않습니다.
             */
            static uint32 beginPass( IRHIPassCommandList& commands, string_view passName )
            {
                GPUBreadcrumbLogSubsystem* const pLog = engine::EngineScopeUtil::findSubsystem<GPUBreadcrumbLogSubsystem>();
                // 서비스 범위가 없는 도구 · 테스트는 표지를 남기지 않는다
                if ( pLog == nullptr || pLog->isEnabled() == false )
                    return 0;
                const uint32 id = passName.empty() ? 0 : pLog->registerPass( passName );
                if ( id == 0 )
                    return 0;
                pLog->recordLastPass( id );
                commands.writeBreadcrumb( id );
                return id;
            }

            /** @brief 패스의 끝 표지(`id | kEndMarkerBit`)를 남깁니다. @p id 가 0 이면 아무것도 하지 않습니다. 소실 뒤 "마지막으로 끝난 패스" 와 "시작했지만 끝나지 않은 패스" 를 가른다. */
            static void endPass( IRHIPassCommandList& commands, uint32 id )
            {
                if ( id == 0 )
                    return;
                commands.writeBreadcrumb( id | GPUBreadcrumbs::kEndMarkerBit );
            }
        };
    } // namespace

    void GPUBreadcrumbs::reportDeviceLost( const utf8* pBackend, const uint32* pGPUID, uint32 gpuCount )
    {
        // 보고 여부는 이 실행(서비스 범위)의 것이다. 표가 없으면(엔진 없는 도구) 막을 상태가 없어 늘 보고한다 — 이름은 풀지 못한다.
        GPUBreadcrumbLogSubsystem* const pLog = engine::EngineScopeUtil::findSubsystem<GPUBreadcrumbLogSubsystem>();
        if ( pLog != nullptr && pLog->claimLostReport() == false )
            return;
        const utf8* pBackendName = pBackend != nullptr ? pBackend : "unknown";
        // 크래시 문맥 · 빵부스러기는 엔진 서비스의 처리기에 남긴다. 엔진 없는 도구면 처리기가 없다 — 로그만 남는다.
        CrashHandler* const pCrashHandler = engine::EngineScopeUtil::findSubsystem<CrashHandler>();
        utf8                arrName[constant::buffer::kMax64];
        const auto          resolveName = [pLog, &arrName]( uint32 id )
        { return pLog != nullptr && pLog->tryResolve( id, arrName, sizeof( arrName ) ); };

        // GPU 가 닿은 표지 - 끝난 패스와 돌던 패스로 갈라 이름으로 푼다. 쓰지 못한 백엔드는 없다.
        const Report report   = parse( pGPUID, gpuCount );
        uint32       reported = 0;
        if ( report._lastCompletedID != 0 )
        {
            if ( resolveName( report._lastCompletedID ) )
            {
                ++reported;
                SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostLastCompleted", "Device lost (%#): the last pass the GPU completed was '%#' (breadcrumb %#)", pBackendName, arrName, report._lastCompletedID );
                addCrashPass( pCrashHandler, "gpu device lost (%#) - GPU last completed pass '%#'", pBackendName, arrName, CrashContextKey::GPULastCompletedPass, true );
            }
            else
            {
                SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostGPUBreadcrumb", "Device lost (%#): the GPU breadcrumb %# is not in the pass name table", pBackendName, report._lastCompletedID );
            }
        }
        for ( uint32 index = 0; index < report._inFlightCount; ++index )
        {
            const uint32 id = report._arrInFlightID[index];
            if ( resolveName( id ) == false )
            {
                SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostGPUBreadcrumb", "Device lost (%#): the GPU breadcrumb %# is not in the pass name table", pBackendName, id );
                continue;
            }
            ++reported;
            SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostGPULast", "Device lost (%#): the GPU was running the pass '%#' (breadcrumb %#, started but not completed)", pBackendName, arrName, id );
            // 크래시 문맥은 키 하나에 값 하나다 - 첫 "돌던 패스" 를 마지막 패스(원인 후보)로 싣는다. 모두 빵부스러기에 남는다.
            addCrashPass( pCrashHandler, "gpu device lost (%#) - GPU was running pass '%#'", pBackendName, arrName, CrashContextKey::GPULastPass, index == 0 );
        }
        if ( reported == 0 )
            SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostBackendLeaves", "Device lost (%#): this backend leaves no GPU-side breadcrumb (or none was written)", pBackendName );

        // CPU 가 마지막으로 기록한 패스 - GPU 표지가 없는 백엔드의 유일한 단서이고, 있는 백엔드에는 "어디까지 기록했나" 의 비교 기준이다.
        if ( pLog != nullptr && resolveName( pLog->getLastRecordedID() ) )
        {
            SW_LOG_ERROR_ID( "GPUBreadcrumbs.DeviceLostLastPass", "Device lost (%#): the last pass recorded on the CPU was '%#'", pBackendName, arrName );
            addCrashPass( pCrashHandler, "gpu device lost (%#) - last pass recorded on the CPU '%#'", pBackendName, arrName, CrashContextKey::GPULastRecordedPass, true );
        }
        if ( pCrashHandler != nullptr )
            pCrashHandler->setContextValue( CrashContextKey::GPULostBackend, pBackendName );
    }

    ScopedGPUPass::ScopedGPUPass( IRHIPassCommandList& commands, string_view passName )
        : ScopedGPUPass( commands, passName, kNoTimestamp )
    {
    }

    ScopedGPUPass::ScopedGPUPass( IRHIPassCommandList& commands, string_view passName, uint32 timestampBeginSlot )
        : _commands{ commands }
        , _breadcrumbID{ 0 }
        , _timestampBeginSlot{ kNoTimestamp }
        , _bEventOpen{ SW_FALSE }
    {
        if ( passName.empty() )
            return;
        _breadcrumbID = GPUBreadcrumbsInternal::beginPass( _commands, passName );
        // 이벤트 표지는 끝이 0 인 글을 받는다 — 이름을 고정 칸에 옮긴다(넘으면 UTF-8 글자 경계에서 자른다).
        fixed_string<constant::buffer::kMax64> eventName;
        eventName.assignTruncated( passName );
        _commands.beginEventMarker( eventName.c_str() );
        _bEventOpen         = SW_TRUE;
        _timestampBeginSlot = timestampBeginSlot;
        if ( _timestampBeginSlot != kNoTimestamp )
            _commands.writeTimestamp( _timestampBeginSlot );
    }

    ScopedGPUPass::~ScopedGPUPass()
    {
        if ( _timestampBeginSlot != kNoTimestamp )
            _commands.writeTimestamp( _timestampBeginSlot + 1u );
        if ( _bEventOpen == SW_TRUE )
            _commands.endEventMarker();
        GPUBreadcrumbsInternal::endPass( _commands, _breadcrumbID );
    }

    // 디바이스 소실 보고의 패스 이름 표 — 백엔드를 바꿔도 같은 실행의 것이다.
    SW_ENGINE_SUBSYSTEM_SLOT( GPUBreadcrumbLogSubsystem );
    SW_ENGINE_SUBSYSTEM( GPUBreadcrumbLogSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
