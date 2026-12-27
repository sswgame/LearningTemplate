#include "pch.h"

#include "Engine/Diagnostics/Telemetry/ConsentSettingListener.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

namespace sw
{
    AppliedSettingListener::AppliedSettingListener( const utf8* pSettingID )
        : _subscription{}
        , _pSettings{ nullptr }
        , _pSettingID{ pSettingID }
    {
    }

    void AppliedSettingListener::link( UserSettingsSubsystem& settings )
    {
        _pSettings    = &settings;
        _subscription = settings.registerEventListener( SW_DELEGATE_METHOD( UserSettingEventListener, &AppliedSettingListener::onSettingEvent, this ) );
        refresh();
    }

    void AppliedSettingListener::unlink()
    {
        _subscription.reset();
        _pSettings = nullptr;
    }

    void AppliedSettingListener::onSettingEvent( const UserSettingEvent& event )
    {
        if ( event.hasAppliedValueChange( hashed_string( _pSettingID ) ) )
            refresh();
    }

    void AppliedSettingListener::refresh()
    {
        if ( _pSettings != nullptr )
            onAppliedValue( _pSettings->getAppliedValue( hashed_string( _pSettingID ) ) );
    }
} // namespace sw
