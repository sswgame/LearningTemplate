#include "pch.h"

#include "Dev/Tools/Diagnostics/FrameBarrierClient.h"

#include "Core/Log/FatalFormat.h"
#include "Core/String/FormatString.h"
#include "Core/Time/Duration.h"

#include "Foundation/Network/Transport/PlatformSocketUtil.h"

namespace sw
{
    namespace
    {
        struct FrameBarrierClientInternal
        {
            static constexpr int32  kConnectTimeoutMilli = 5000;
            static constexpr int32  kSendTimeoutMilli    = 5000;
            static constexpr size_t kMaxNameLength       = 64;
            static constexpr uint32 kLineCapacity        = 128; ///< `done ` + 이름 + 부호 있는 64 비트 수 + 줄바꿈
            static constexpr int32  kReleaseLength       = 3;   ///< `go\n`
        };
    } // namespace

    FrameBarrierClient::FrameBarrierClient()
        : _name{}
        , _socket{ PlatformSocketUtil::kInvalidSocket }
        , _receivedCount{ 0 }
    {
    }

    FrameBarrierClient::~FrameBarrierClient()
    {
        PlatformSocketUtil::closeSocket( _socket );
    }

    bool FrameBarrierClient::initialize( string_view address, string_view name )
    {
        // 이름은 공백으로 나눈 한 칸이다 — 명령줄 값이라 여기서 거른다
        const bool bBadName = name.empty() || name.size() > FrameBarrierClientInternal::kMaxNameLength || name.find_first_of( " \n" ) != string_view::npos;
        NetAddress to;
        if ( bBadName || PlatformSocketUtil::tryResolveAddress( address, 0, to ) == false )
            return false;
        _name   = name;
        _socket = PlatformSocketUtil::connectTCPSocket( to, FrameBarrierClientInternal::kConnectTimeoutMilli );
        return _socket != PlatformSocketUtil::kInvalidSocket;
    }

    void FrameBarrierClient::reportFrame( Duration elapsed )
    {
        utf8         arrLine[FrameBarrierClientInternal::kLineCapacity];
        const uint32 length = formatstring( arrLine, FrameBarrierClientInternal::kLineCapacity, "done %# %#\n", _name.c_str(), elapsed.toNanoseconds() ).getLength();
        uint32       sent   = 0;
        while ( sent < length )
        {
            const int32 count = PlatformSocketUtil::sendStream( _socket, reinterpret_cast<const uint8*>( arrLine ) + sent, static_cast<int32>( length - sent ) );
            const bool  bGone = count < 0 || ( count == 0 && PlatformSocketUtil::waitWritable( _socket, FrameBarrierClientInternal::kSendTimeoutMilli ) == false );
            if ( bGone )
                FatalFormat::reportFatalError( "frame barrier: cannot report a frame of '%#' to the coordinator", _name.c_str() );
            sent += static_cast<uint32>( count );
        }
    }

    bool FrameBarrierClient::tryWaitForRelease( Duration maxWait )
    {
        if ( PlatformSocketUtil::waitReadable( _socket, maxWait.toWaitMilliseconds() ) == false )
            return false;
        uint8                     arrRelease[FrameBarrierClientInternal::kReleaseLength];
        int32                     size   = 0;
        const SocketReceiveResult result = PlatformSocketUtil::receiveStream( _socket, arrRelease, FrameBarrierClientInternal::kReleaseLength - _receivedCount, size );
        if ( result == SocketReceiveResult::WouldBlock )
            return false;
        if ( result != SocketReceiveResult::Received || size == 0 )
            FatalFormat::reportFatalError( "frame barrier: the coordinator closed the connection of '%#' (it names the reason in the session output)", _name.c_str() );
        // 보고 하나에 `go` 하나라 바이트 수만 센다
        _receivedCount += size;
        if ( _receivedCount < FrameBarrierClientInternal::kReleaseLength )
            return false;
        _receivedCount = 0;
        return true;
    }
} // namespace sw
