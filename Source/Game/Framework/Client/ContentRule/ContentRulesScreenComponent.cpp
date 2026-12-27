#include "pch.h"

#include "Game/Framework/Client/ContentRule/ContentRulesScreenComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    ContentRulesScreenComponent::ContentRulesScreenComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _openIndex{}
        , _pauseMenuCommand{}
        , _bPlayTimeShown{ SW_FALSE }
    {
        setCanEverTick( true );
    }

    ContentRulesScreenComponent::~ContentRulesScreenComponent() = default;

    void ContentRulesScreenComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _openButton.empty() == false )
            _openIndex = PawnComponent::findOwnerButton( *this, _openButton );
        UIGlobalCommandRegistrySubsystem* const pCommands = game::findSubsystem<UIGlobalCommandRegistrySubsystem>();
        if ( pCommands != nullptr )
        {
            _pauseMenuCommand = pCommands->registerCommand( hashed_string( UIGlobalCommandRegistrySubsystem::kOpenGameRules ),
                                                            SW_DELEGATE_METHOD( UICommandDelegate, &ContentRulesScreenComponent::handleOpenCommand, this ) );
        }
    }

    void ContentRulesScreenComponent::onEndPlay()
    {
        _pauseMenuCommand = Subscription{};
        _screen           = UIOwnedScreen{};
        _entry            = Entry::None;
        _digits.clear();
        _oldPin.clear();
        Component::onEndPlay();
    }

    void ContentRulesScreenComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // shortcut: 이용 시간 초과는 이 화면이 있는 씬에서만 안내를 연다. 게임 전체를 세우려면 게임 흐름이 읽게 한다.
        const ContentRatingSubsystem* const pRating   = game::findSubsystem<ContentRatingSubsystem>();
        const bool                          bExceeded = pRating != nullptr && pRating->isPlayTimeExceeded();
        const bool                          bNotify   = bExceeded && _bPlayTimeShown == SW_FALSE;
        _bPlayTimeShown                               = bExceeded ? SW_TRUE : SW_FALSE;
        const PawnComponent* const pPawn              = getOwner().getComponent<PawnComponent>();
        const bool                 bPressed           = pPawn != nullptr && pPawn->wasButtonTriggered( _openIndex );
        if ( bNotify == false && bPressed == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( ContentRulesScreenComponent& component, GameObjectManager& )
        { (void)component.openRules(); } );
    }

    bool ContentRulesScreenComponent::openRules()
    {
        UISubsystem* const pUI    = game::findSubsystem<UISubsystem>();
        const bool         bReady = pUI != nullptr && getOwner().getComponent<ContentRulesComponent>() != nullptr;
        if ( bReady == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &ContentRulesScreenComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &ContentRulesScreenComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void ContentRulesScreenComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        const ContentRulesComponent* const pRules = getOwner().getComponent<ContentRulesComponent>();
        if ( pRules == nullptr )
            return;
        if ( _entry != Entry::None )
        {
            populateKeypadRows( outListRow );
            return;
        }
        const bool                               bCanEdit = pRules->hasWorldAuthority(); // 온라인 클라이언트의 줄은 눌리지 않는다
        StringBuilder<constant::buffer::kMax512> builder;
        for ( const ContentRuleDef& rule : pRules->getRules() )
        {
            const int32  value  = pRules->getEffectiveValue( rule );
            const size_t choice = static_cast<size_t>( value - rule._minValue );
            builder.clear();
            builder.appendFormat( "%#   %#: ", rule._category.c_str(), rule._name.empty() ? rule._id.c_str() : rule._name.c_str() );
            if ( choice < rule._listChoice.size() )
                builder.append( string_view( rule._listChoice[choice] ) );
            else
                builder.append( value );
            if ( value != pRules->getChosenValue( rule ) )
                builder.appendFormat( "   (age limit %#)", pRules->getAllowedAge() );
            outListRow.push_back( PanelRow{ string( builder.view() ), rule._id, hashed_string( "cycleRule" ), 0, bCanEdit } );
        }

        // 기기 주인의 연령 확인 · 보호자 줄. 줄 자리는 고정이다(자동화가 번호로 누른다)
        const ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( pRating == nullptr )
            return;
        const ContentAgeProfile& profile   = pRating->getProfile();
        const bool               bAnswered = profile._band != ContentAgeProfile::kUnknown;
        const bool               bHasPin   = profile.hasPin();
        // `pCommand` 는 누르면 부를 줄 명령 함수 이름이다.
        const auto addRow = [&outListRow]( const utf8* pLabel, const utf8* pCommand, bool bEnabled )
        { outListRow.push_back( PanelRow{ string( pLabel ), hashed_string{}, hashed_string( pCommand ), 0, bEnabled } ); };
        addRow( bAnswered ? "Reset age check (PIN)" : "Age check: enter your birth date", bAnswered ? "resetAge" : "beginAgeCheck", bAnswered == false || bHasPin );
        addRow( bHasPin ? "Change parental PIN" : "Set parental PIN", "setPin", true );
        builder.clear();
        builder.append( "Parental limit: " );
        if ( profile._lockAge == ContentAgeProfile::kUnknown )
            builder.append( "none (PIN)" );
        else
            builder.appendFormat( "%# (PIN)", profile._lockAge );
        addRow( builder.c_str(), "cycleParentalLimit", bHasPin );
        addRow( "Extend play time (PIN)", "extendPlayTime", bHasPin && pRating->isPlayTimeExceeded() );
        if ( pRating->isPlayTimeExceeded() )
            outListRow.push_back( PanelRow{ string( "Play time is over for today." ) } );
        if ( _status.empty() == false )
            outListRow.push_back( PanelRow{ _status } );
    }

    void ContentRulesScreenComponent::populateKeypadRows( vector<PanelRow>& outListRow ) const
    {
        const utf8* pTitle = "PIN";
        if ( _entry == Entry::BirthYear )
            pTitle = "Birth year";
        else if ( _entry == Entry::BirthMonth )
            pTitle = "Birth month";
        else if ( _entry == Entry::OldPin )
            pTitle = "Current PIN";
        const bool                              bSecret = _entry == Entry::Pin || _entry == Entry::OldPin;
        StringBuilder<constant::buffer::kMax64> builder;
        builder.appendFormat( "%#: ", pTitle );
        for ( const utf8 digit : _digits )
        {
            builder.append( bSecret ? '*' : digit );
        }
        outListRow.push_back( PanelRow{ string( builder.view() ) } );
        for ( int32 digit = 0; digit <= 9; ++digit )
        {
            builder.clear();
            builder.append( digit );
            outListRow.push_back( PanelRow{ string( builder.view() ), hashed_string{}, hashed_string( "pressDigit" ), digit } );
        }
        outListRow.push_back( PanelRow{ string( "Erase" ), hashed_string{}, hashed_string( "clearDigits" ) } );
        outListRow.push_back( PanelRow{ string( "OK" ), hashed_string{}, hashed_string( "confirmEntry" ) } );
        outListRow.push_back( PanelRow{ string( "Cancel" ), hashed_string{}, hashed_string( "cancelEntry" ) } );
    }

    bool ContentRulesScreenComponent::beginEntry( const utf8* pCommand, Entry entry )
    {
        _entry          = entry;
        _pendingCommand = hashed_string( pCommand );
        _digits.clear();
        _oldPin.clear();
        _status.clear();
        return true;
    }

    bool ContentRulesScreenComponent::cycleRule( const hashed_string& id, int32 /*argument*/ )
    {
        ContentRulesComponent* const pRules = getOwner().getComponent<ContentRulesComponent>();
        return pRules != nullptr && pRules->cycleRule( id );
    }

    bool ContentRulesScreenComponent::beginAgeCheck( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return beginEntry( "beginAgeCheck", Entry::BirthYear );
    }

    bool ContentRulesScreenComponent::resetAge( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        if ( _entry != Entry::PinEntered )
            return beginEntry( "resetAge", Entry::Pin );
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        return pRating != nullptr && pRating->resetAgeAnswer( _digits );
    }

    bool ContentRulesScreenComponent::setPin( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( _entry != Entry::PinEntered )
            return beginEntry( "setPin", pRating != nullptr && pRating->getProfile().hasPin() ? Entry::OldPin : Entry::Pin );
        return pRating != nullptr && pRating->setParentalPin( _oldPin, _digits );
    }

    bool ContentRulesScreenComponent::cycleParentalLimit( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        if ( _entry != Entry::PinEntered )
            return beginEntry( "cycleParentalLimit", Entry::Pin );
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( pRating == nullptr )
            return false;
        // 누를 때마다 없음 → 높은 값 → 낮은 값 → 없음. 낮추기는 PIN, 풀기는 신뢰한 PIN 이 한다
        const ContentRatingPolicy policy = pRating->getPolicy();
        const int32               lock   = pRating->getProfile()._lockAge;
        const int32               lower  = lock > policy._parentalLimitLow ? policy._parentalLimitLow : ContentAgeProfile::kUnknown;
        const int32               next   = lock == ContentAgeProfile::kUnknown ? policy._parentalLimitHigh : lower;
        return pRating->setParentalLimit( _digits, next );
    }

    bool ContentRulesScreenComponent::extendPlayTime( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        if ( _entry != Entry::PinEntered )
            return beginEntry( "extendPlayTime", Entry::Pin );
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        return pRating != nullptr && pRating->extendPlayTime( _digits );
    }

    bool ContentRulesScreenComponent::pressDigit( const hashed_string& /*id*/, int32 argument )
    {
        constexpr size_t kMaxDigits = 8; // 연도 네 자리 · PIN 자리수보다 넉넉한 입력 상한
        const bool       bDigit     = 0 <= argument && argument <= 9;
        if ( bDigit && _digits.size() < kMaxDigits )
            _digits.push_back( static_cast<utf8>( '0' + argument ) );
        return bDigit;
    }

    bool ContentRulesScreenComponent::clearDigits( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        _digits.clear();
        return true;
    }

    bool ContentRulesScreenComponent::cancelEntry( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        _entry = Entry::None;
        _digits.clear();
        _oldPin.clear();
        return true;
    }

    bool ContentRulesScreenComponent::confirmEntry( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        const string                  digits  = _digits;
        const Entry                   entry   = _entry;
        _digits.clear();
        _entry = Entry::None;
        if ( pRating == nullptr )
            return true;
        if ( entry == Entry::BirthYear )
        {
            if ( StringUtil::parseInt( digits, _birthYear ) )
                _entry = Entry::BirthMonth;
            return true;
        }
        if ( entry == Entry::BirthMonth )
        {
            int32      month = 0;
            const bool bSet  = StringUtil::parseInt( digits, month ) && pRating->submitBirthDate( _birthYear, month );
            _birthYear       = 0; // 생년월일은 남기지 않는다
            _status          = bSet ? "Age confirmed." : "That date is not valid.";
            return true;
        }
        if ( entry == Entry::OldPin )
        {
            _oldPin = digits;
            _entry  = Entry::Pin;
            return true;
        }
        // PIN 을 받았다 — 기다리던 줄 명령을 다시 불러 그 PIN 으로 일을 마치게 한다.
        _digits          = digits;
        _entry           = Entry::PinEntered;
        const bool bDone = _pendingCommand.empty() == false && RowPanelScreen::runCommand( *this, _pendingCommand, hashed_string{}, 0 );
        _digits.clear();
        _oldPin.clear();
        _entry  = Entry::None;
        _status = bDone ? "Done." : "PIN rejected.";
        return true;
    }

    bool ContentRulesScreenComponent::pickRuleRow( int32 row )
    {
        vector<PanelRow> listRow;
        populateRows( listRow ); // 규칙 선언이 없으면 줄도 없다
        if ( VectorUtil::isValidIndex( listRow, row ) == false )
            return false;
        const PanelRow& picked    = listRow[static_cast<size_t>( row )];
        const bool      bCanPress = picked._command.empty() == false && picked._bEnabled;
        return bCanPress && RowPanelScreen::runCommand( *this, picked._command, picked._id, picked._argument );
    }

    void ContentRulesScreenComponent::handleRow( int32 row )
    {
        (void)pickRuleRow( row ); // 거절되면(권한 없는 월드) 다시 만든 줄에 값이 그대로다
    }

    void ContentRulesScreenComponent::handleOpenCommand( const hashed_string&, Widget& )
    {
        (void)openRules(); // 이미 열렸으면 그대로다
    }
} // namespace sw
