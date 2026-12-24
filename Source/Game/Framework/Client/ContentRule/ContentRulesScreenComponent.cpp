#include "pch.h"

#include "Game/Framework/Client/ContentRule/ContentRulesScreenComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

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
    {
        setCanEverTick( true );
    }

    ContentRulesScreenComponent::~ContentRulesScreenComponent() = default;

    void ContentRulesScreenComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _openButton.empty() == false )
            _openIndex = PawnComponent::findOwnerButton( *this, _openButton );
        setCanEverTick( _openIndex.has_value() );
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
        Component::onEndPlay();
    }

    void ContentRulesScreenComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _openIndex ) == false )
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
        const RowPanelScreen::RowSource source = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &ContentRulesScreenComponent::buildRows, this );
        const RowPanelScreen::RowAction action = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &ContentRulesScreenComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void ContentRulesScreenComponent::buildRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        const ContentRulesComponent* const pRules = getOwner().getComponent<ContentRulesComponent>();
        if ( pRules == nullptr )
            return;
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
            // `_verb` 0 은 누를 수 없는 머리 줄이라 1 을 준다
            outListRow.push_back( PanelRow{ string( builder.view() ), rule._id, 1, 0, bCanEdit } );
        }
    }

    bool ContentRulesScreenComponent::pickRuleRow( int32 row )
    {
        ContentRulesComponent* const pRules = getOwner().getComponent<ContentRulesComponent>();
        if ( pRules == nullptr )
            return false;
        const bool bInRange = 0 <= row && row < static_cast<int32>( pRules->getRules().size() );
        return bInRange && pRules->cycleRule( pRules->getRules()[static_cast<size_t>( row )]._id );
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
