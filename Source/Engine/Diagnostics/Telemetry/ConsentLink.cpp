#include "pch.h"

#include "Engine/Diagnostics/Telemetry/ConsentLink.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

namespace sw
{
    AppliedSettingLink::AppliedSettingLink( const utf8* settingID )
        : _subscription{}
        , _pSettings{ nullptr }
        , _settingID{ settingID }
    {
    }

    void AppliedSettingLink::link( UserSettingsSubsystem& settings )
    {
        _pSettings    = &settings;
        _subscription = settings.registerEventListener( SW_DELEGATE_METHOD( UserSettingEventListener, &AppliedSettingLink::onSettingEvent, this ) );
        refresh();
    }

    void AppliedSettingLink::unlink()
    {
        _subscription.reset();
        _pSettings = nullptr;
    }

    void AppliedSettingLink::onSettingEvent( const UserSettingEvent& event )
    {
        if ( event.hasAppliedValueChange( hashed_string( _settingID ) ) )
            refresh();
    }

    void AppliedSettingLink::refresh()
    {
        if ( _pSettings != nullptr )
            onAppliedValue( _pSettings->getAppliedValue( hashed_string( _settingID ) ) );
    }
} // namespace sw
