#include "pch.h"

#include "Foundation/Network/Transport/IStreamTransport.h"

namespace sw
{
    StreamReceiveHold::StreamReceiveHold()
        : _heldBytes{}
        , _bPaused{ SW_FALSE }
    {
    }

    StreamReceiveHoldResult StreamReceiveHold::accept( const uint8* pData, int32 size, int32 maxHeldBytes )
    {
        if ( _bPaused == SW_FALSE && _heldBytes.empty() )
            return StreamReceiveHoldResult::Deliver;
        if ( static_cast<int64>( _heldBytes.size() ) + size > maxHeldBytes )
            return StreamReceiveHoldResult::Overflow;
        _heldBytes.append( pData, static_cast<size_t>( size ) );
        return StreamReceiveHoldResult::Held;
    }

    SecretBuffer StreamReceiveHold::takeReleasable()
    {
        SecretBuffer released;
        if ( _bPaused == SW_FALSE )
            released.swap( _heldBytes );
        return released;
    }

    void StreamReceiveHold::clear()
    {
        _heldBytes.secureClear();
        _bPaused = SW_FALSE;
    }
} // namespace sw
