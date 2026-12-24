#include "pch.h"

#include "Game/Framework/Client/View/RunHUDViewModel.h"

namespace sw
{
    void RunHUDViewModel::setLines( const string& status, const string& choice, const string& dialogue )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _status, status );
        (void)SW_SET_VIEW_MODEL_FIELD( _choice, choice );
        (void)SW_SET_VIEW_MODEL_FIELD( _dialogue, dialogue );
    }
} // namespace sw
