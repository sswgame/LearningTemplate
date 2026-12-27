#include "pch.h"

#include "Game/Framework/Client/View/RunHUDViewModel.h"

namespace sw
{
    void RunHUDViewModel::setLines( const string& status, const string& choice, const string& dialogue )
    {
        (void)set( _status, status );
        (void)set( _choice, choice );
        (void)set( _dialogue, dialogue );
    }
} // namespace sw
