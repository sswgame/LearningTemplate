#include "pch.h"

#include "Engine/UI/Menu/SettingsConfirmScreen.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/UserSettings/UserSettingsSubsystem.h"

namespace sw
{
    SettingsConfirmViewModel::SettingsConfirmViewModel()
        : UIViewModel{}
    {
    }

    SettingsConfirmViewModel::~SettingsConfirmViewModel() = default;

    const TypeInfo* SettingsConfirmViewModel::getTypeInfo() const
    {
        return StaticType();
    }

    void SettingsConfirmViewModel::setSecondsLeft( float32 secondsLeft )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _secondsLeft, secondsLeft );
    }

    SettingsConfirmScreen::SettingsConfirmScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _viewModel{}
        , _pSettings{ nullptr }
    {
        setViewModel( &_viewModel );
    }

    SettingsConfirmScreen::~SettingsConfirmScreen()
    {
        setViewModel( nullptr );
    }

    UIScreenHandle SettingsConfirmScreen::open( UISubsystem& ui, UserSettingsSubsystem& settings, string_view documentPath )
    {
        SettingsConfirmScreen* const pScreen = ui.openScreenAs<SettingsConfirmScreen>( documentPath );
        if ( pScreen == nullptr )
            return kInvalidUIScreenHandle;
        pScreen->_pSettings = &settings;
        pScreen->_viewModel.setSecondsLeft( settings.getConfirmSecondsLeft() );
        return pScreen->getHandle();
    }

    bool SettingsConfirmScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( "Keep" ) )
        {
            if ( _pSettings != nullptr )
                _pSettings->confirmChanges();
            close();
            return true;
        }
        if ( command == hashed_string( "Revert" ) )
        {
            revertNow();
            return true;
        }
        return UIScreen::onCommand( command, source );
    }

    bool SettingsConfirmScreen::onBack()
    {
        revertNow();
        return true;
    }

    void SettingsConfirmScreen::onTick( float32 deltaSeconds )
    {
        (void)deltaSeconds;
        // 시간은 매니저가 센다(호스트의 update). 확인 대기가 끝나면(유지, 시간 만료, 다른 곳의 되돌림) 창도 끝난다.
        if ( _pSettings == nullptr || _pSettings->isAwaitingConfirm() == false )
        {
            close();
            return;
        }
        _viewModel.setSecondsLeft( _pSettings->getConfirmSecondsLeft() );
    }

    void SettingsConfirmScreen::revertNow()
    {
        if ( _pSettings != nullptr && _pSettings->isAwaitingConfirm() )
            _pSettings->update( RealSeconds{ _pSettings->getConfirmSecondsLeft() } );
        close();
    }
} // namespace sw
