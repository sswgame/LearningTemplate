#include "pch.h"

#include "Foundation/Network/Message/INetMessageHandler.h"

namespace sw
{
    bool INetMessageHandler::isMessageTypeHandled( uint8 type ) const
    {
        const uint8 rangeBase = getMessageRangeBase();
        if ( NetMessageRange::isInRange( type, rangeBase ) == false )
            return false;
        return ( ( getMessageTypeMask() >> ( type - rangeBase ) ) & 1u ) != 0;
    }

    NetHandleResult INetMessageHandler::handleMessage( int32 connectionID, vector_reference<const uint8> bytes, NetChannelType channel )
    {
        const bool bMessageNotHandled = bytes.empty() || isMessageTypeHandled( bytes[0] ) == false;
        if ( bMessageNotHandled )
            return NetHandleResult::NotMine;
        const uint8* const pData    = bytes.data();
        const int32        size     = static_cast<int32>( bytes.size() );
        const int32        headSize = getHeaderSize(); // 직접 전달은 세대를 보지 않는다
        if ( size < headSize || connectionID < 0 )
            return NetHandleResult::Malformed;
        BitReader body( pData + headSize, size - headSize );
        return handleNetMessage( NetMessageContext{ pData, size, connectionID, channel, pData[0] }, body );
    }
} // namespace sw
