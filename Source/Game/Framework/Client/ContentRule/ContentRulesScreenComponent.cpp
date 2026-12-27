#include "pch.h"

#include "Game/Framework/Client/ContentRule/ContentRulesScreenComponent.h"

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
            // `_command` 0 은 누를 수 없는 머리 줄이라 1 을 준다
            outListRow.push_back( PanelRow{ string( builder.view() ), rule._id, 1, 0, bCanEdit } );
        }

        // 기기 주인의 연령 확인 · 보호자 줄. 줄 자리는 고정이다(자동화가 번호로 누른다)
        const ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( pRating == nullptr )
            return;
        const ContentAgeProfile& profile   = pRating->getProfile();
        const bool               bAnswered = profile._band != ContentAgeProfile::kUnknown;
        const bool               bHasPin   = profile.hasPin();
        const auto               addRow    = [&outListRow]( const utf8* pLabel, Command verb, bool bEnabled )
        { outListRow.push_back( PanelRow{ string( pLabel ), hashed_string{}, static_cast<int32>( verb ), 0, bEnabled } ); };
        addRow( bAnswered ? "Reset age check (PIN)" : "Age check: enter your birth date", bAnswered ? Command::ResetAge : Command::AgeCheck, bAnswered == false || bHasPin );
        addRow( bHasPin ? "Change parental PIN" : "Set parental PIN", Command::SetPin, true );
        builder.clear();
        builder.append( "Parental limit: " );
        if ( profile._lockAge == ContentAgeProfile::kUnknown )
            builder.append( "none (PIN)" );
        else
            builder.appendFormat( "%# (PIN)", profile._lockAge );
        addRow( builder.c_str(), Command::ParentalLimit, bHasPin );
        addRow( "Extend play time (PIN)", Command::ExtendPlayTime, bHasPin && pRating->isPlayTimeExceeded() );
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
            outListRow.push_back( PanelRow{ string( builder.view() ), hashed_string{}, static_cast<int32>( Command::Digit ), digit } );
        }
        outListRow.push_back( PanelRow{ string( "Erase" ), hashed_string{}, static_cast<int32>( Command::Clear ) } );
        outListRow.push_back( PanelRow{ string( "OK" ), hashed_string{}, static_cast<int32>( Command::Confirm ) } );
        outListRow.push_back( PanelRow{ string( "Cancel" ), hashed_string{}, static_cast<int32>( Command::Cancel ) } );
    }

    bool ContentRulesScreenComponent::pickRatingRow( const PanelRow& row )
    {
        const Command verb = static_cast<Command>( row._command );
        switch ( verb )
        {
            case Command::Digit:
            {
                constexpr size_t kMaxDigits = 8; // 연도 네 자리 · PIN 자리수보다 넉넉한 입력 상한
                if ( _digits.size() < kMaxDigits )
                    _digits.push_back( static_cast<utf8>( '0' + row._argument ) );
                return true;
            }
            case Command::Clear:
            {
                _digits.clear();
                return true;
            }
            case Command::Confirm:
            {
                confirmEntry();
                return true;
            }
            case Command::Cancel:
            {
                _entry = Entry::None;
                _digits.clear();
                _oldPin.clear();
                return true;
            }
            case Command::AgeCheck:
            {
                _entry = Entry::BirthYear;
                break;
            }
            case Command::SetPin:
            {
                const ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
                _entry                                      = pRating != nullptr && pRating->getProfile().hasPin() ? Entry::OldPin : Entry::Pin;
                break;
            }
            case Command::ParentalLimit:
            case Command::ResetAge:
            case Command::ExtendPlayTime:
            {
                _entry = Entry::Pin;
                break;
            }
        }
        _pendingVerb = verb;
        _digits.clear();
        _oldPin.clear();
        _status.clear();
        return true;
    }

    void ContentRulesScreenComponent::confirmEntry()
    {
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        const string                  digits  = _digits;
        const Entry                   entry   = _entry;
        _digits.clear();
        _entry = Entry::None;
        if ( pRating == nullptr )
            return;
        if ( entry == Entry::BirthYear )
        {
            if ( StringUtil::parseInt( digits, _birthYear ) )
                _entry = Entry::BirthMonth;
            return;
        }
        if ( entry == Entry::BirthMonth )
        {
            int32      month = 0;
            const bool bSet  = StringUtil::parseInt( digits, month ) && pRating->submitBirthDate( _birthYear, month );
            _birthYear       = 0; // 생년월일은 남기지 않는다
            _status          = bSet ? "Age confirmed." : "That date is not valid.";
            return;
        }
        if ( entry == Entry::OldPin )
        {
            _oldPin = digits;
            _entry  = Entry::Pin;
            return;
        }
        bool bDone = false;
        if ( _pendingVerb == Command::SetPin )
        {
            bDone = pRating->setParentalPin( _oldPin, digits );
        }
        else if ( _pendingVerb == Command::ResetAge )
        {
            bDone = pRating->resetAgeAnswer( digits );
        }
        else if ( _pendingVerb == Command::ExtendPlayTime )
        {
            bDone = pRating->extendPlayTime( digits );
        }
        else if ( _pendingVerb == Command::ParentalLimit )
        {
            // 누를 때마다 없음 → 높은 값 → 낮은 값 → 없음. 낮추기는 PIN, 풀기는 신뢰한 PIN 이 한다
            const ContentRatingPolicy policy = pRating->getPolicy();
            const int32               lock   = pRating->getProfile()._lockAge;
            const int32               lower  = lock > policy._parentalLimitLow ? policy._parentalLimitLow : ContentAgeProfile::kUnknown;
            const int32               next   = lock == ContentAgeProfile::kUnknown ? policy._parentalLimitHigh : lower;
            bDone                            = pRating->setParentalLimit( digits, next );
        }
        _oldPin.clear();
        _status = bDone ? "Done." : "PIN rejected.";
    }

    bool ContentRulesScreenComponent::pickRuleRow( int32 row )
    {
        ContentRulesComponent* const pRules = getOwner().getComponent<ContentRulesComponent>();
        if ( pRules == nullptr || row < 0 )
            return false;
        if ( _entry == Entry::None && row < static_cast<int32>( pRules->getRules().size() ) )
            return pRules->cycleRule( pRules->getRules()[static_cast<size_t>( row )]._id );
        vector<PanelRow> listRow;
        populateRows( listRow );
        const bool bCanPress = row < static_cast<int32>( listRow.size() ) && listRow[static_cast<size_t>( row )]._command != 0 && listRow[static_cast<size_t>( row )]._bEnabled;
        return bCanPress && pickRatingRow( listRow[static_cast<size_t>( row )] );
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
