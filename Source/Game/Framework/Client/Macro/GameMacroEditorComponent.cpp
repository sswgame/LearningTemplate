#include "pch.h"

#include "Game/Framework/Client/Macro/GameMacroEditorComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct GameMacroEditorComponentInternal
        {
            static constexpr float32 kDelayStep   = 0.1f;
            static constexpr int32   kUp          = -1; ///< `moveStep` 의 방향
            static constexpr int32   kDown        = 1;
            static constexpr uint32  kShownDigits = 2; ///< 지연 · 비율 · 능력치 조건을 보이는 소수 자리

            /** @brief 줄 하나입니다. @p pCommand 는 누르면 부를 `GameMacroEditorComponent` 의 줄 명령 함수 이름이고, 없으면 글자 줄입니다. */
            static PanelRow makeRow( string_view label, const utf8* pCommand = nullptr, int32 argument = 0, bool bEnabled = true )
            {
                return PanelRow{ string( label ), hashed_string{}, PanelRow::makeCommand( pCommand ), argument, bEnabled };
            }

            /** @brief 매크로 단계가 될 수 있는 퀵슬롯 칸(지금 쪽의 아이템 · 어빌리티)마다 줄을 붙입니다. @p pCommand 는 줄 명령 함수 이름, @p pLabelKey 는 `{entry}` 를 받는 현지화 키입니다. */
            static void appendSlotRows( const QuickSlotComponent& quickSlot, const utf8* pCommand, const utf8* pLabelKey, vector<PanelRow>& outRows )
            {
                for ( int32 local = 0; local < QuickSlotBar::kSlotsPerPage; ++local )
                {
                    const int32          slot  = quickSlot.getBar().toSlotIndex( local );
                    const QuickSlotEntry entry = quickSlot.getBar().getEntry( slot );
                    if ( entry.isEmpty() || entry._type == QuickSlotType::Macro )
                        continue;
                    outRows.push_back( makeRow( LocalizedMessage( pLabelKey ).addText( "entry", entry._entryID.c_str() ).str(), pCommand, slot ) );
                }
            }
        };
    } // namespace

    GameMacroEditorComponent::GameMacroEditorComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _macroName{}
        , _selectedStep{ 0 }
    {
        setCanEverTick( false );
    }

    GameMacroEditorComponent::~GameMacroEditorComponent() = default;

    void GameMacroEditorComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool GameMacroEditorComponent::openGameMacroEditor()
    {
        UISubsystem* const pUI      = game::findSubsystem<UISubsystem>();
        const bool         bCanOpen = pUI != nullptr && getOwner().getComponent<GameMacroComponent>() != nullptr;
        if ( bCanOpen == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &GameMacroEditorComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &GameMacroEditorComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    const GameMacro* GameMacroEditorComponent::selectCurrent( const GameMacroComponent& macros )
    {
        const GameMacro* pMacro = macros.findMacro( _macroName );
        if ( pMacro == nullptr && macros.getMacros().empty() == false )
        {
            pMacro        = &macros.getMacros().front();
            _macroName    = pMacro->_name;
            _selectedStep = 0;
        }
        return pMacro;
    }

    void GameMacroEditorComponent::populateRows( vector<PanelRow>& outRows )
    {
        using Internal = GameMacroEditorComponentInternal;
        outRows.clear();
        const GameMacroComponent* const pMacros    = getOwner().getComponent<GameMacroComponent>();
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        const bool                      bReady     = pMacros != nullptr && pQuickSlot != nullptr;
        if ( bReady == false )
            return;
        const GameMacro* const pMacro = selectCurrent( *pMacros );
        if ( pMacro == nullptr )
        {
            outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "None" ) ) );
            Internal::appendSlotRows( *pQuickSlot, SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, newMacro ), SW_LOCKEYREF( "GameMacro", "NewFrom" ), outRows );
            return;
        }
        const int32 stepCount = static_cast<int32>( pMacro->_steps.size() );
        _selectedStep         = MathUtil::clamp( _selectedStep, 0, MathUtil::max( stepCount - 1, 0 ) );

        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 매크로 · 칸 · 능력치 이름은 데이터의 id 그대로다.
        outRows.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Name" ).addText( "name", pMacro->_name.c_str() ).str() ) );
        outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "Next" ), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, nextMacro ), 0, pMacros->getMacros().size() > 1 ) );
        outRows.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Mode" ).addKey( "mode", LocalizedText::makeEnumKey( pMacro->_mode ) ).str(), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, toggleMode ) ) );
        outRows.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Repeat" ).addInteger( "count", pMacro->_repeat ).str(), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, cycleRepeat ) ) ); // 0 은 멈출 때까지
        for ( int32 index = 0; index < stepCount; ++index )
        {
            const GameMacroStep& step = pMacro->_steps[static_cast<size_t>( index )];
            outRows.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Step" )
                                                      .addText( "marker", index == _selectedStep ? ">" : " " )
                                                      .addInteger( "index", index + 1 )
                                                      .addText( "entry", step._action._entryID.c_str() )
                                                      .addDecimal( "delay", step._delay.toSecondsFloat32(), Internal::kShownDigits )
                                                      .str(),
                                                  SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, selectStep ), index ) );
        }
        outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "StepUp" ), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, moveStepUp ), 0, _selectedStep > 0 ) );
        outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "StepDown" ), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, moveStepDown ), 0, _selectedStep + 1 < stepCount ) );
        outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "DelayShorter" ), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, decreaseDelay ) ) );
        outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "DelayLonger" ), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, increaseDelay ) ) );
        outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "RemoveStep" ), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, removeStep ), 0, stepCount > 1 ) );
        Internal::appendSlotRows( *pQuickSlot, SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, addStep ), SW_LOCKEYREF( "GameMacro", "AddStep" ), outRows );
        outRows.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "AssignQuickSlot" ), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, assignQuickSlot ) ) );
        Internal::appendSlotRows( *pQuickSlot, SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, newMacro ), SW_LOCKEYREF( "GameMacro", "NewFrom" ), outRows );
        // 조건 줄은 맨 끝에 둔다 — 앞 줄 번호가 그대로다. 비율 1 · 0 은 끔이다.
        if ( stepCount > 0 )
        {
            const string label = SW_LOCALIZED_MESSAGE( "GameMacro", "StepHealth" ).addDecimal( "ratio", pMacro->_steps[static_cast<size_t>( _selectedStep )]._maxHealthRatio, Internal::kShownDigits ).str();
            outRows.push_back( Internal::makeRow( label, SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, cycleStepHealth ) ) );
        }
        outRows.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "StopHealth" ).addDecimal( "ratio", pMacro->_stopHealthRatio, Internal::kShownDigits ).str(), SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, cycleStopHealth ) ) );
        const hashed_string& attribute = pMacros->getPolicy()._stepAttribute;
        if ( stepCount > 0 && attribute.empty() == false )
        {
            const GameMacroStep& step  = pMacro->_steps[static_cast<size_t>( _selectedStep )];
            const string         label = SW_LOCALIZED_MESSAGE( "GameMacro", "StepAttribute" ).addText( "attribute", attribute.c_str() ).addDecimal( "value", step._attribute.empty() ? 0.0f : step._minAttribute, Internal::kShownDigits ).str();
            outRows.push_back( Internal::makeRow( label, SW_FUNCTION_NAME_TEXT( GameMacroEditorComponent, cycleStepAttribute ) ) );
        }
    }

    bool GameMacroEditorComponent::pickMacroRow( int32 row )
    {
        vector<PanelRow> rows;
        populateRows( rows ); // 매크로 · 퀵슬롯 컴포넌트가 없으면 줄도 없다
        return RowPanelScreen::pressRow( *this, rows, row );
    }

    bool GameMacroEditorComponent::nextMacro( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        if ( pMacros == nullptr )
            return false;
        const vector<GameMacro>& macroList = pMacros->getMacros();
        for ( size_t index = 0; index < macroList.size(); ++index )
        {
            if ( macroList[index]._name != _macroName )
                continue;
            _macroName    = macroList[( index + 1 ) % macroList.size()]._name;
            _selectedStep = 0;
            return true;
        }
        return false;
    }

    bool GameMacroEditorComponent::newMacro( const hashed_string& /*id*/, int32 argument )
    {
        GameMacroComponent* const       pMacros    = getOwner().getComponent<GameMacroComponent>();
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        if ( pMacros == nullptr || pQuickSlot == nullptr )
            return false;
        StringBuilder<constant::buffer::kMax32> nameBuilder;
        nameBuilder.appendFormat( "macro%#", static_cast<int32>( pMacros->getMacros().size() ) + 1 );
        GameMacro macro;
        macro._name          = hashed_string( nameBuilder.view() );
        const bool bHasStep  = macro.addStep( pQuickSlot->getBar().getEntry( argument ), pMacros->getPolicy() );
        const bool bAccepted = bHasStep && pMacros->store( macro );
        if ( bAccepted )
            _macroName = macro._name;
        return bAccepted;
    }

    bool GameMacroEditorComponent::selectStep( const hashed_string& /*id*/, int32 argument )
    {
        _selectedStep = argument; // 범위는 줄을 다시 만들 때 맞춘다(`populateRows`)
        return true;
    }

    bool GameMacroEditorComponent::moveStepUp( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        if ( pMacros == nullptr || pMacros->moveStep( _macroName, _selectedStep, GameMacroEditorComponentInternal::kUp ) == false )
            return false;
        --_selectedStep;
        return true;
    }

    bool GameMacroEditorComponent::moveStepDown( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        if ( pMacros == nullptr || pMacros->moveStep( _macroName, _selectedStep, GameMacroEditorComponentInternal::kDown ) == false )
            return false;
        ++_selectedStep;
        return true;
    }

    bool GameMacroEditorComponent::assignQuickSlot( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return assignToQuickSlot( _macroName );
    }

    bool GameMacroEditorComponent::toggleMode( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->toggleMode( _macroName );
    }

    bool GameMacroEditorComponent::cycleRepeat( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->cycleRepeat( _macroName );
    }

    bool GameMacroEditorComponent::decreaseDelay( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->adjustDelay( _macroName, _selectedStep, -GameMacroEditorComponentInternal::kDelayStep );
    }

    bool GameMacroEditorComponent::increaseDelay( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->adjustDelay( _macroName, _selectedStep, GameMacroEditorComponentInternal::kDelayStep );
    }

    bool GameMacroEditorComponent::removeStep( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->removeStep( _macroName, _selectedStep );
    }

    bool GameMacroEditorComponent::addStep( const hashed_string& /*id*/, int32 argument )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->addStepFromSlot( _macroName, argument );
    }

    bool GameMacroEditorComponent::cycleStepHealth( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->cycleStepHealth( _macroName, _selectedStep );
    }

    bool GameMacroEditorComponent::cycleStopHealth( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->cycleStopHealth( _macroName );
    }

    bool GameMacroEditorComponent::cycleStepAttribute( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        GameMacroComponent* const pMacros = getOwner().getComponent<GameMacroComponent>();
        return pMacros != nullptr && pMacros->cycleStepAttribute( _macroName, _selectedStep );
    }

    bool GameMacroEditorComponent::assignToQuickSlot( const hashed_string& name )
    {
        QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        if ( pQuickSlot == nullptr )
            return false;
        for ( int32 local = 0; local < QuickSlotBar::kSlotsPerPage; ++local )
        {
            const int32 slot = pQuickSlot->getBar().toSlotIndex( local );
            if ( pQuickSlot->getBar().getEntry( slot ).isEmpty() )
                return pQuickSlot->assignMacro( slot, name );
        }
        return false;
    }

    void GameMacroEditorComponent::handleRow( int32 row )
    {
        (void)pickMacroRow( row ); // 거절된 것은 다시 만든 줄이 그대로 보여 준다
    }
} // namespace sw
