#include "pch.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    NetSecurityProviderRef::NetSecurityProviderRef( INetSecurityProvider& provider )
        : _pSlot{ sw::make_shared<Slot>() }
    {
        scoped_lock<spin_lock> lock{ _pSlot->_mutex };
        _pSlot->_pProvider = &provider;
    }

    void NetSecurityProviderRef::clear()
    {
        scoped_lock<spin_lock> lock{ _pSlot->_mutex };
        _pSlot->_pProvider = nullptr;
    }

    INetSecurityProvider::INetSecurityProvider()
        : _ref{ *this }
        , _onRetiring{}
    {
    }

    void INetSecurityProvider::retire()
    {
        _ref.clear();
        _onRetiring.broadcast();
    }
} // namespace sw
