#include "pch.h"

#include "Game/Framework/Client/Macro/GameMacroEditorComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"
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

            static PanelRow makeRow( string_view label, GameMacroEditorCommand verb, int32 argument = 0, bool bEnabled = true )
            {
                return PanelRow{ string( label ), hashed_string{}, static_cast<int32>( verb ), argument, bEnabled };
            }

            /** @brief 매크로 단계가 될 수 있는 퀵슬롯 칸(지금 쪽의 아이템 · 어빌리티)마다 줄을 붙입니다. @p pLabelKey 는 `{entry}` 를 받는 현지화 키입니다. */
            static void appendSlotRows( const QuickSlotComponent& quickSlot, GameMacroEditorCommand verb, const utf8* pLabelKey, vector<PanelRow>& outListRow )
            {
                for ( int32 local = 0; local < QuickSlotBar::kSlotsPerPage; ++local )
                {
                    const int32          slot  = quickSlot.getBar().toSlotIndex( local );
                    const QuickSlotEntry entry = quickSlot.getBar().getEntry( slot );
                    if ( entry.isEmpty() || entry._kind == QuickSlotKind::Macro )
                        continue;
                    outListRow.push_back( makeRow( LocalizedMessage( pLabelKey ).addText( "entry", entry._entryID.c_str() ).str(), verb, slot ) );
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

    void GameMacroEditorComponent::populateRows( vector<PanelRow>& outListRow )
    {
        using Internal = GameMacroEditorComponentInternal;
        outListRow.clear();
        const GameMacroComponent* const pMacros    = getOwner().getComponent<GameMacroComponent>();
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        const bool                      bReady     = pMacros != nullptr && pQuickSlot != nullptr;
        if ( bReady == false )
            return;
        const GameMacro* const pMacro = selectCurrent( *pMacros );
        if ( pMacro == nullptr )
        {
            outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "None" ), GameMacroEditorCommand::None ) );
            Internal::appendSlotRows( *pQuickSlot, GameMacroEditorCommand::NewMacro, SW_LOCKEYREF( "GameMacro", "NewFrom" ), outListRow );
            return;
        }
        const int32 stepCount = static_cast<int32>( pMacro->_listStep.size() );
        _selectedStep         = MathUtil::clamp( _selectedStep, 0, MathUtil::max( stepCount - 1, 0 ) );

        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 매크로 · 칸 · 능력치 이름은 데이터의 id 그대로다.
        outListRow.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Name" ).addText( "name", pMacro->_name.c_str() ).str(), GameMacroEditorCommand::None ) );
        outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "Next" ), GameMacroEditorCommand::NextMacro, 0, pMacros->getMacros().size() > 1 ) );
        outListRow.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Mode" ).addKey( "mode", LocalizedText::makeEnumKey( pMacro->_mode ) ).str(), GameMacroEditorCommand::ToggleMode ) );
        outListRow.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Repeat" ).addInteger( "count", pMacro->_repeat ).str(), GameMacroEditorCommand::CycleRepeat ) ); // 0 은 멈출 때까지
        for ( int32 index = 0; index < stepCount; ++index )
        {
            const GameMacroStep& step = pMacro->_listStep[static_cast<size_t>( index )];
            outListRow.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "Step" )
                                                         .addText( "marker", index == _selectedStep ? ">" : " " )
                                                         .addInteger( "index", index + 1 )
                                                         .addText( "entry", step._action._entryID.c_str() )
                                                         .addDecimal( "delay", step._delay.toSecondsFloat32(), Internal::kShownDigits )
                                                         .str(),
                                                     GameMacroEditorCommand::SelectStep, index ) );
        }
        outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "StepUp" ), GameMacroEditorCommand::MoveUp, 0, _selectedStep > 0 ) );
        outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "StepDown" ), GameMacroEditorCommand::MoveDown, 0, _selectedStep + 1 < stepCount ) );
        outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "DelayShorter" ), GameMacroEditorCommand::DelayShorter ) );
        outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "DelayLonger" ), GameMacroEditorCommand::DelayLonger ) );
        outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "RemoveStep" ), GameMacroEditorCommand::RemoveStep, 0, stepCount > 1 ) );
        Internal::appendSlotRows( *pQuickSlot, GameMacroEditorCommand::AddStep, SW_LOCKEYREF( "GameMacro", "AddStep" ), outListRow );
        outListRow.push_back( Internal::makeRow( SW_LOCKEYREF( "GameMacro", "AssignQuickSlot" ), GameMacroEditorCommand::AssignQuickSlot ) );
        Internal::appendSlotRows( *pQuickSlot, GameMacroEditorCommand::NewMacro, SW_LOCKEYREF( "GameMacro", "NewFrom" ), outListRow );
        // 조건 줄은 맨 끝에 둔다 — 앞 줄 번호가 그대로다. 비율 1 · 0 은 끔이다.
        if ( stepCount > 0 )
        {
            const string label = SW_LOCALIZED_MESSAGE( "GameMacro", "StepHealth" ).addDecimal( "ratio", pMacro->_listStep[static_cast<size_t>( _selectedStep )]._maxHealthRatio, Internal::kShownDigits ).str();
            outListRow.push_back( Internal::makeRow( label, GameMacroEditorCommand::CycleStepHealth ) );
        }
        outListRow.push_back( Internal::makeRow( SW_LOCALIZED_MESSAGE( "GameMacro", "StopHealth" ).addDecimal( "ratio", pMacro->_stopHealthRatio, Internal::kShownDigits ).str(), GameMacroEditorCommand::CycleStopHealth ) );
        const hashed_string& attribute = pMacros->getPolicy()._stepAttribute;
        if ( stepCount > 0 && attribute.empty() == false )
        {
            const GameMacroStep& step  = pMacro->_listStep[static_cast<size_t>( _selectedStep )];
            const string         label = SW_LOCALIZED_MESSAGE( "GameMacro", "StepAttribute" ).addText( "attribute", attribute.c_str() ).addDecimal( "value", step._attribute.empty() ? 0.0f : step._minAttribute, Internal::kShownDigits ).str();
            outListRow.push_back( Internal::makeRow( label, GameMacroEditorCommand::CycleStepAttribute ) );
        }
    }

    bool GameMacroEditorComponent::pickMacroRow( int32 row )
    {
        using Internal                             = GameMacroEditorComponentInternal;
        GameMacroComponent* const       pMacros    = getOwner().getComponent<GameMacroComponent>();
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        vector<PanelRow>                listRow;
        populateRows( listRow );
        const bool bReady   = pMacros != nullptr && pQuickSlot != nullptr;
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        const bool bUsable  = bReady && bInRange;
        if ( bUsable == false || listRow[static_cast<size_t>( row )]._bEnabled == false )
            return false;
        const int32         argument = listRow[static_cast<size_t>( row )]._argument;
        const hashed_string name     = _macroName;
        switch ( static_cast<GameMacroEditorCommand>( listRow[static_cast<size_t>( row )]._command ) )
        {
            case GameMacroEditorCommand::None:
            {
                return false;
            }
            case GameMacroEditorCommand::NextMacro:
            {
                const vector<GameMacro>& listMacro = pMacros->getMacros();
                for ( size_t index = 0; index < listMacro.size(); ++index )
                {
                    if ( listMacro[index]._name != name )
                        continue;
                    _macroName    = listMacro[( index + 1 ) % listMacro.size()]._name;
                    _selectedStep = 0;
                    return true;
                }
                return false;
            }
            case GameMacroEditorCommand::NewMacro:
            {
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
            case GameMacroEditorCommand::ToggleMode:
            {
                return pMacros->toggleMode( name );
            }
            case GameMacroEditorCommand::CycleRepeat:
            {
                return pMacros->cycleRepeat( name );
            }
            case GameMacroEditorCommand::SelectStep:
            {
                _selectedStep = argument;
                return true;
            }
            case GameMacroEditorCommand::MoveUp:
            {
                if ( pMacros->moveStep( name, _selectedStep, Internal::kUp ) == false )
                    return false;
                --_selectedStep;
                return true;
            }
            case GameMacroEditorCommand::MoveDown:
            {
                if ( pMacros->moveStep( name, _selectedStep, Internal::kDown ) == false )
                    return false;
                ++_selectedStep;
                return true;
            }
            case GameMacroEditorCommand::DelayShorter:
            {
                return pMacros->adjustDelay( name, _selectedStep, -Internal::kDelayStep );
            }
            case GameMacroEditorCommand::DelayLonger:
            {
                return pMacros->adjustDelay( name, _selectedStep, Internal::kDelayStep );
            }
            case GameMacroEditorCommand::RemoveStep:
            {
                return pMacros->removeStep( name, _selectedStep );
            }
            case GameMacroEditorCommand::AddStep:
            {
                return pMacros->addStepFromSlot( name, argument );
            }
            case GameMacroEditorCommand::AssignQuickSlot:
            {
                return assignToQuickSlot( name );
            }
            case GameMacroEditorCommand::CycleStepHealth:
            {
                return pMacros->cycleStepHealth( name, _selectedStep );
            }
            case GameMacroEditorCommand::CycleStopHealth:
            {
                return pMacros->cycleStopHealth( name );
            }
            case GameMacroEditorCommand::CycleStepAttribute:
            {
                return pMacros->cycleStepAttribute( name, _selectedStep );
            }
        }
        return false;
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
