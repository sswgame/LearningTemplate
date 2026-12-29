#include "pch.h"

#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"

#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    uint32 ScreenshotRequestQueueSubsystem::requestScreenshot( const AbsolutePath& filePath, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>(); // 렌더러를 짓지 않는 호스트(전용 서버)에는 없다
        if ( pMailbox == nullptr )
        {
            SW_LOG_ERROR_ID( "ScreenshotRequestQueueSubsystem.ScreenshotNotRequestedHost", "Screenshot '%#' was not requested - this host has no screenshot mailbox (no renderer)", filePath.str() );
            return 0;
        }
        return pMailbox->requestFile( filePath, sourceTexture, sourceFormat );
    }

    ScreenshotTicketState ScreenshotRequestQueueSubsystem::findScreenshotResult( uint32 ticket )
    {
        const ScreenshotRequestQueueSubsystem* const pMailbox = engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>();
        return pMailbox != nullptr ? pMailbox->findResult( ticket ) : ScreenshotTicketState::Unknown;
    }

    uint32 ScreenshotRequestQueueSubsystem::requestScreenshotPNGBytes( string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>();
        if ( pMailbox == nullptr )
        {
            SW_LOG_ERROR_ID( "ScreenshotRequestQueueSubsystem.ScreenshotBytesNotRequestedHost", "Screenshot byte request '%#' was not requested - this host has no screenshot mailbox (no renderer)", requestName );
            return 0;
        }
        return pMailbox->requestPNGBytes( requestName, sourceTexture, sourceFormat );
    }

    bool ScreenshotRequestQueueSubsystem::takeScreenshotPNGBytes( uint32 ticket, vector<uint8>& outPNGBytes )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>();
        return pMailbox != nullptr && pMailbox->takePNGBytes( ticket, outPNGBytes ); // 우편함이 없으면 받은 사진이 없다
    }

    uint32 ScreenshotRequestQueueSubsystem::requestFile( const AbsolutePath& filePath, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        const ScopedDeferredLog  deferredLog;
        const scoped_lock<mutex> lock{ _mutex };
        return enqueue( ScreenshotRequest{ filePath, filePath.str(), sourceTexture, sourceFormat, 0, ScreenshotOutput::File } );
    }

    uint32 ScreenshotRequestQueueSubsystem::requestPNGBytes( string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        if ( requestName.empty() )
        {
            SW_LOG_ERROR_ID( "ScreenshotRequestQueueSubsystem.EmptyByteRequestName", "A screenshot byte request needs a name - nothing was requested" );
            return 0;
        }
        const ScopedDeferredLog  deferredLog;
        const scoped_lock<mutex> lock{ _mutex };
        return enqueue( ScreenshotRequest{ {}, string{ requestName }, sourceTexture, sourceFormat, 0, ScreenshotOutput::PNGBytes } );
    }

    uint32 ScreenshotRequestQueueSubsystem::enqueue( ScreenshotRequest request )
    {
        _lastTicket          = _lastTicket >= MathUtil::kMaxUInt32 - 1 ? 1u : _lastTicket + 1; // 0 은 "표 없음", 끝 값은 링의 빈 키(`KeyedRingBuffer::kEmpty`)다
        const uint32  ticket = _lastTicket;
        TicketResult& slot   = _ringResult.claim( ticket );
        if ( _listPending.size() >= kMaxPendingCount )
        {
            SW_LOG_ERROR_ID( "Screenshot.QueueFull", "Screenshot '%#' was not requested - %# requests are already waiting", request._name, kMaxPendingCount );
            slot = TicketResult{ true, false, {} };
            return ticket;
        }
        slot = TicketResult{}; // 받았지만 아직 처리하지 않았다 — 칸을 비워 옛 표의 결과로 읽히지 않게
        (void)_requestedSerial.fetch_add( 1, std::memory_order_acq_rel );
        request._ticket = ticket;
        _listPending.push_back( std::move( request ) );
        return ticket;
    }

    bool ScreenshotRequestQueueSubsystem::take( ScreenshotRequest& outRequest )
    {
        const scoped_lock<mutex> lock{ _mutex };
        if ( _listPending.empty() )
            return false;
        outRequest = std::move( _listPending.front() );
        _listPending.pop_front();
        return true;
    }

    void ScreenshotRequestQueueSubsystem::reportCompleted( uint32 ticket, bool bWritten, vector<uint8> pngBytes )
    {
        {
            const scoped_lock<mutex> lock{ _mutex };
            TicketResult* const      pResult = _ringResult.find( ticket ); // 한 바퀴 뒤의 표가 덮은 칸은 비어 있어, 늦은 알림이 남의 결과를 덮지 않는다
            if ( pResult != nullptr )
                *pResult = TicketResult{ true, bWritten, bWritten ? std::move( pngBytes ) : vector<uint8>{} };
        }
        _completedSerial.fetch_add( 1, std::memory_order_acq_rel );
    }

    ScreenshotTicketState ScreenshotRequestQueueSubsystem::findResult( uint32 ticket ) const
    {
        const scoped_lock<mutex> lock{ _mutex };
        // 링에 없으면(받은 적이 없거나 너무 오래됐다) 모른다. 있으면 처리했는지에 따라 결과이거나 줄에 있거나 쓰는 중이다.
        const TicketResult* const pResult = _ringResult.find( ticket );
        if ( pResult == nullptr )
            return ScreenshotTicketState::Unknown;
        if ( pResult->_bDone == false )
            return ScreenshotTicketState::Pending;
        return pResult->_bWritten ? ScreenshotTicketState::Written : ScreenshotTicketState::Failed;
    }

    bool ScreenshotRequestQueueSubsystem::takePNGBytes( uint32 ticket, vector<uint8>& outPNGBytes )
    {
        const scoped_lock<mutex> lock{ _mutex };
        TicketResult* const      pResult = _ringResult.find( ticket );
        const bool               bMine   = pResult != nullptr && pResult->_bDone && pResult->_bWritten && pResult->_pngBytes.empty() == false;
        if ( bMine == false )
            return false;
        outPNGBytes = std::move( pResult->_pngBytes );
        pResult->_pngBytes.clear();
        return true;
    }

    bool ScreenshotRequestQueueSubsystem::requestForNextPacket( PacketScreenshotRequest request )
    {
        const scoped_lock<mutex> lock{ _mutex };
        if ( _pendingPacket._path.empty() == false )
            return false;
        _pendingPacket = std::move( request );
        return true;
    }

    bool ScreenshotRequestQueueSubsystem::isPacketSlotFree() const
    {
        const scoped_lock<mutex> lock{ _mutex };
        return _pendingPacket._path.empty();
    }

    PacketScreenshotClaim ScreenshotRequestQueueSubsystem::takeForPacket()
    {
        const scoped_lock<mutex> lock{ _mutex };
        if ( _pendingPacket._path.empty() )
            return PacketScreenshotClaim{};
        PacketScreenshotRequest request = std::move( _pendingPacket );
        _pendingPacket                  = PacketScreenshotRequest{};
        return PacketScreenshotClaim{ std::move( request ), *this };
    }

    PacketScreenshotClaim::PacketScreenshotClaim( PacketScreenshotRequest request, ScreenshotRequestQueueSubsystem& mailbox )
        : _path{ std::move( request._path ) }
        , _pMailbox{ &mailbox }
        , _exposure{ request._exposure }
    {
    }

    PacketScreenshotClaim::PacketScreenshotClaim( PacketScreenshotClaim&& other ) noexcept
        : _path{ std::move( other._path ) }
        , _pMailbox{ other._pMailbox }
        , _exposure{ other._exposure }
    {
        other._path     = {};
        other._pMailbox = nullptr;
        other._exposure = PacketScreenshotExposure::AsDrawn;
    }

    PacketScreenshotClaim& PacketScreenshotClaim::operator=( PacketScreenshotClaim&& other ) noexcept
    {
        if ( this == &other )
            return *this;
        complete( false ); // 덮이는 사진은 이 프레임에 쓰지 못했다
        _path           = std::move( other._path );
        _pMailbox       = other._pMailbox;
        _exposure       = other._exposure;
        other._path     = {};
        other._pMailbox = nullptr;
        other._exposure = PacketScreenshotExposure::AsDrawn;
        return *this;
    }

    void PacketScreenshotClaim::complete( bool bWritten )
    {
        if ( _pMailbox == nullptr )
            return;
        if ( bWritten == false )
            SW_LOG_WARNING_ID( "PacketScreenshotClaim.NotWritten", "Packet screenshot was not written: %#", _path.c_str() );
        _pMailbox->reportPacketCaptureCompleted();
        _pMailbox = nullptr;
        _path     = {};
        _exposure = PacketScreenshotExposure::AsDrawn;
    }

    // 렌더 스레드의 스크린샷 요청이 쓰는 우편함 — 클라이언트 전용.
    SW_ENGINE_SUBSYSTEM_SLOT( ScreenshotRequestQueueSubsystem );
    SW_ENGINE_SUBSYSTEM( ScreenshotRequestQueueSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
