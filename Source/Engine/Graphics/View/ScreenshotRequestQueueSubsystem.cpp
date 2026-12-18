#include "pch.h"

#include "Engine/Graphics/View/ScreenshotRequestQueueSubsystem.h"

#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

namespace sw
{
    uint32 ScreenshotRequestQueueSubsystem::requestScreenshot( const AbsolutePath& filePath, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::findSubsystem<ScreenshotRequestQueueSubsystem>(); // 렌더러를 짓지 않는 호스트(전용 서버)에는 없다
        if ( pMailbox == nullptr )
        {
            SW_LOG_ERROR_ID( "ScreenshotRequestQueueSubsystem.ScreenshotNotRequestedHost", "Screenshot '%#' was not requested - this host has no screenshot mailbox (no renderer)", filePath.str() );
            return 0;
        }
        return pMailbox->requestFile( filePath, sourceTexture, sourceFormat );
    }

    ScreenshotTicketState ScreenshotRequestQueueSubsystem::findScreenshotResult( uint32 ticket )
    {
        const ScreenshotRequestQueueSubsystem* const pMailbox = engine::findSubsystem<ScreenshotRequestQueueSubsystem>();
        return pMailbox != nullptr ? pMailbox->findResult( ticket ) : ScreenshotTicketState::Unknown;
    }

    uint32 ScreenshotRequestQueueSubsystem::requestScreenshotPNGBytes( string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::findSubsystem<ScreenshotRequestQueueSubsystem>();
        if ( pMailbox == nullptr )
        {
            SW_LOG_ERROR_ID( "ScreenshotRequestQueueSubsystem.ScreenshotBytesNotRequestedHost", "Screenshot byte request '%#' was not requested - this host has no screenshot mailbox (no renderer)", requestName );
            return 0;
        }
        return pMailbox->requestPNGBytes( requestName, sourceTexture, sourceFormat );
    }

    bool ScreenshotRequestQueueSubsystem::takeScreenshotPNGBytes( uint32 ticket, vector<uint8>& outPNGBytes )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::findSubsystem<ScreenshotRequestQueueSubsystem>();
        return pMailbox != nullptr && pMailbox->takePNGBytes( ticket, outPNGBytes ); // 우편함이 없으면 받은 사진이 없다
    }

    uint32 ScreenshotRequestQueueSubsystem::requestFile( const AbsolutePath& filePath, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        const ScopedDeferredLog deferredLog;
        const ScopedLock<mutex> lock{ _mutex };
        return enqueue( ScreenshotRequest{ filePath, filePath.str(), sourceTexture, sourceFormat, 0, ScreenshotOutput::File } );
    }

    uint32 ScreenshotRequestQueueSubsystem::requestPNGBytes( string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        if ( requestName.empty() )
        {
            SW_LOG_ERROR_ID( "ScreenshotRequestQueueSubsystem.EmptyByteRequestName", "A screenshot byte request needs a name - nothing was requested" );
            return 0;
        }
        const ScopedDeferredLog deferredLog;
        const ScopedLock<mutex> lock{ _mutex };
        return enqueue( ScreenshotRequest{ {}, string{ requestName }, sourceTexture, sourceFormat, 0, ScreenshotOutput::PNGBytes } );
    }

    uint32 ScreenshotRequestQueueSubsystem::enqueue( ScreenshotRequest request )
    {
        _lastTicket          = _lastTicket == MathUtil::kMaxUInt32 ? 1u : _lastTicket + 1; // 0 은 "표 없음" 이다
        const uint32  ticket = _lastTicket;
        TicketResult& slot   = _arrResult[ticket % kResultHistoryCount];
        if ( _listPending.size() >= kMaxPendingCount )
        {
            SW_LOG_ERROR_ID( "Screenshot.QueueFull", "Screenshot '%#' was not requested - %# requests are already waiting", request._name, kMaxPendingCount );
            slot = TicketResult{ ticket, false, {} };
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
        const ScopedLock<mutex> lock{ _mutex };
        if ( _listPending.empty() )
            return false;
        outRequest = std::move( _listPending.front() );
        _listPending.pop_front();
        return true;
    }

    void ScreenshotRequestQueueSubsystem::reportCompleted( uint32 ticket, bool bWritten )
    {
        {
            const ScopedLock<mutex> lock{ _mutex };
            _arrResult[ticket % kResultHistoryCount] = TicketResult{ ticket, bWritten, {} };
        }
        _completedSerial.fetch_add( 1, std::memory_order_acq_rel );
    }

    void ScreenshotRequestQueueSubsystem::reportCompletedPNGBytes( uint32 ticket, bool bEncoded, vector<uint8> pngBytes )
    {
        {
            const ScopedLock<mutex> lock{ _mutex };
            _arrResult[ticket % kResultHistoryCount] = TicketResult{ ticket, bEncoded, bEncoded ? std::move( pngBytes ) : vector<uint8>{} };
        }
        _completedSerial.fetch_add( 1, std::memory_order_acq_rel );
    }

    ScreenshotTicketState ScreenshotRequestQueueSubsystem::findResult( uint32 ticket ) const
    {
        const ScopedLock<mutex> lock{ _mutex };
        // 기록 창 밖(받은 적이 없거나 너무 오래됐다)이면 모른다. 창 안이면 칸에 그 표가 있으면 결과, 비었으면 줄에 있거나 쓰는 중이다.
        const bool bInWindow = ticket != 0 && ticket <= _lastTicket && _lastTicket - ticket < kResultHistoryCount;
        if ( bInWindow == false )
            return ScreenshotTicketState::Unknown;
        const TicketResult& result = _arrResult[ticket % kResultHistoryCount];
        if ( result._ticket == ticket )
            return result._bWritten ? ScreenshotTicketState::Written : ScreenshotTicketState::Failed;
        return result._ticket == 0 ? ScreenshotTicketState::Pending : ScreenshotTicketState::Unknown;
    }

    bool ScreenshotRequestQueueSubsystem::takePNGBytes( uint32 ticket, vector<uint8>& outPNGBytes )
    {
        const ScopedLock<mutex> lock{ _mutex };
        TicketResult&           result = _arrResult[ticket % kResultHistoryCount];
        const bool              bMine  = ticket != 0 && result._ticket == ticket && result._bWritten && result._pngBytes.empty() == false;
        if ( bMine == false )
            return false;
        outPNGBytes = std::move( result._pngBytes );
        result._pngBytes.clear();
        return true;
    }

    bool ScreenshotRequestQueueSubsystem::requestForNextPacket( PacketScreenshotRequest request )
    {
        const ScopedLock<mutex> lock{ _mutex };
        if ( _pendingPacket._path.empty() == false )
            return false;
        _pendingPacket = std::move( request );
        return true;
    }

    bool ScreenshotRequestQueueSubsystem::isPacketSlotFree() const
    {
        const ScopedLock<mutex> lock{ _mutex };
        return _pendingPacket._path.empty();
    }

    PacketScreenshotClaim ScreenshotRequestQueueSubsystem::takeForPacket()
    {
        const ScopedLock<mutex> lock{ _mutex };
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
} // namespace sw

namespace sw
{
    // 렌더 스레드의 스크린샷 요청이 쓰는 우편함 — 클라이언트 전용.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( ScreenshotRequestQueueSubsystem, HostOnly, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( ScreenshotRequestQueueSubsystem ) );
} // namespace sw
