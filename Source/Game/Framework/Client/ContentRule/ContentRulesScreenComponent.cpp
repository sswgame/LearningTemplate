#include "pch.h"

#include "Game/Framework/Client/ContentRule/ContentRulesScreenComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    ContentRulesScreenComponent::ContentRulesScreenComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _pauseMenuCommand{}
        , _bPlayTimeShown{ SW_FALSE }
    {
        setCanEverTick( true );
    }

    ContentRulesScreenComponent::~ContentRulesScreenComponent() = default;

    void ContentRulesScreenComponent::onBeginPlay()
    {
        Component::onBeginPlay();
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
        const bool                 bPressed           = pPawn != nullptr && pPawn->wasNamedButtonTriggered( _openButton );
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

    void ContentRulesScreenComponent::populateRows( vector<PanelRow>& outRows )
    {
        outRows.clear();
        const ContentRulesComponent* const pRules = getOwner().getComponent<ContentRulesComponent>();
        if ( pRules == nullptr )
            return;
        if ( _entry != Entry::None )
        {
            populateKeypadRows( outRows );
            return;
        }
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 분류 · 이름 · 선택지는 데이터의 글이 원문이고 프로젝트의 수집 규칙(`assetRules`)이 모은다.
        const bool bCanEdit = pRules->hasWorldAuthority(); // 온라인 클라이언트의 줄은 눌리지 않는다
        for ( const ContentRuleDef& rule : pRules->getRules() )
        {
            const int32      value    = pRules->getEffectiveValue( rule );
            const size_t     choice   = static_cast<size_t>( value - rule._minValue );
            const bool       bLimited = value != pRules->getChosenValue( rule );
            LocalizedMessage label    = bLimited ? SW_LOCALIZED_MESSAGE( "ContentRules", "RuleLimited" ) : SW_LOCALIZED_MESSAGE( "ContentRules", "Rule" );
            label.addKey( "category", rule._category.c_str() ).addKey( "name", rule._name.empty() ? rule._id.c_str() : rule._name.c_str() );
            if ( choice < rule._choiceList.size() )
                label.addKey( "value", rule._choiceList[choice] );
            else
                label.addInteger( "value", value );
            if ( bLimited )
                label.addInteger( "age", pRules->getAllowedAge() );
            outRows.push_back( PanelRow{ label.str(), rule._id, hashed_string( SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, cycleRule ) ), 0, bCanEdit } );
        }

        // 기기 주인의 연령 확인 · 보호자 줄. 줄 자리는 고정이다(자동화가 번호로 누른다)
        const ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( pRating == nullptr )
            return;
        const ContentAgeProfile& profile   = pRating->getProfile();
        const bool               bAnswered = profile._band != ContentAgeProfile::kUnknown;
        const bool               bHasPin   = profile.hasPin();
        // `pCommand` 는 누르면 부를 줄 명령 함수 이름이다.
        const auto addRow = [&outRows]( string label, const utf8* pCommand, bool bEnabled )
        { outRows.push_back( PanelRow{ std::move( label ), hashed_string{}, hashed_string( pCommand ), 0, bEnabled } ); };
        addRow( bAnswered ? SW_LOCKEYREF( "ContentRules", "ResetAge" ) : SW_LOCKEYREF( "ContentRules", "AgeCheck" ), bAnswered ? SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, resetAge ) : SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, beginAgeCheck ), bAnswered == false || bHasPin );
        addRow( bHasPin ? SW_LOCKEYREF( "ContentRules", "ChangePin" ) : SW_LOCKEYREF( "ContentRules", "SetPin" ), SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, setPin ), true );
        if ( profile._lockAge == ContentAgeProfile::kUnknown )
            addRow( SW_LOCKEYREF( "ContentRules", "ParentalLimitNone" ), SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, cycleParentalLimit ), bHasPin );
        else
            addRow( SW_LOCALIZED_MESSAGE( "ContentRules", "ParentalLimit" ).addInteger( "age", profile._lockAge ).str(), SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, cycleParentalLimit ), bHasPin );
        addRow( SW_LOCKEYREF( "ContentRules", "ExtendPlayTime" ), SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, extendPlayTime ), bHasPin && pRating->isPlayTimeExceeded() );
        if ( pRating->isPlayTimeExceeded() )
            outRows.push_back( PanelRow{ string( SW_LOCKEYREF( "ContentRules", "PlayTimeOver" ) ) } );
        if ( _status.empty() == false )
            outRows.push_back( PanelRow{ _status } );
    }

    void ContentRulesScreenComponent::populateKeypadRows( vector<PanelRow>& outRows ) const
    {
        const utf8* pTitleKey = SW_LOCKEYREF( "ContentRules", "EntryPin" );
        if ( _entry == Entry::BirthYear )
            pTitleKey = SW_LOCKEYREF( "ContentRules", "EntryBirthYear" );
        else if ( _entry == Entry::BirthMonth )
            pTitleKey = SW_LOCKEYREF( "ContentRules", "EntryBirthMonth" );
        else if ( _entry == Entry::OldPin )
            pTitleKey = SW_LOCKEYREF( "ContentRules", "EntryOldPin" );
        const bool   bSecret = _entry == Entry::Pin || _entry == Entry::OldPin;
        const string shown   = bSecret ? string( _digits.size(), '*' ) : _digits;
        outRows.push_back( PanelRow{ LocalizedMessage( pTitleKey ).addText( "digits", shown ).str() } );
        StringBuilder<constant::buffer::kMax64> builder;
        for ( int32 digit = 0; digit <= 9; ++digit )
        {
            builder.clear();
            builder.append( digit );
            outRows.push_back( PanelRow{ builder.toString(), hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, pressDigit ) ), digit } );
        }
        outRows.push_back( PanelRow{ string( SW_LOCKEYREF( "ContentRules", "Erase" ) ), hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, clearDigits ) ) } );
        outRows.push_back( PanelRow{ string( SW_LOCKEYREF( "ContentRules", "Confirm" ) ), hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, confirmEntry ) ) } );
        outRows.push_back( PanelRow{ string( SW_LOCKEYREF( "ContentRules", "Cancel" ) ), hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( ContentRulesScreenComponent, cancelEntry ) ) } );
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
        return beginEntry( SW_CURRENT_FUNCTION_NAME, Entry::BirthYear );
    }

    bool ContentRulesScreenComponent::resetAge( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        if ( _entry != Entry::PinEntered )
            return beginEntry( SW_CURRENT_FUNCTION_NAME, Entry::Pin );
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        return pRating != nullptr && pRating->resetAgeAnswer( _digits );
    }

    bool ContentRulesScreenComponent::setPin( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        if ( _entry != Entry::PinEntered )
            return beginEntry( SW_CURRENT_FUNCTION_NAME, pRating != nullptr && pRating->getProfile().hasPin() ? Entry::OldPin : Entry::Pin );
        return pRating != nullptr && pRating->setParentalPin( _oldPin, _digits );
    }

    bool ContentRulesScreenComponent::cycleParentalLimit( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        if ( _entry != Entry::PinEntered )
            return beginEntry( SW_CURRENT_FUNCTION_NAME, Entry::Pin );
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
            return beginEntry( SW_CURRENT_FUNCTION_NAME, Entry::Pin );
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
            _status          = bSet ? SW_LOCKEYREF( "ContentRules", "AgeConfirmed" ) : SW_LOCKEYREF( "ContentRules", "DateInvalid" );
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
        _status = bDone ? SW_LOCKEYREF( "ContentRules", "Done" ) : SW_LOCKEYREF( "ContentRules", "PinRejected" );
        return true;
    }

    bool ContentRulesScreenComponent::pickRuleRow( int32 row )
    {
        vector<PanelRow> rows;
        populateRows( rows ); // 규칙 선언이 없으면 줄도 없다
        return RowPanelScreen::pressRow( *this, rows, row );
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
