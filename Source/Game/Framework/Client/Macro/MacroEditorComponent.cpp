#include "pch.h"

#include "Game/Framework/Client/Macro/MacroEditorComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Macro/SkillMacroComponent.h"
#include "Game/Framework/Runtime/Gameplay/QuickSlot/QuickSlotComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct MacroEditorComponentInternal
        {
            static constexpr float32 kDelayStep = 0.1f;
            static constexpr int32   kUp        = -1; ///< `moveStep` 의 방향
            static constexpr int32   kDown      = 1;

            static PanelRow makeRow( string_view label, MacroEditorVerb verb, int32 argument = 0, bool bEnabled = true )
            {
                return PanelRow{ string( label ), hashed_string{}, static_cast<int32>( verb ), argument, bEnabled };
            }

            /** @brief 매크로 단계가 될 수 있는 퀵슬롯 칸(지금 쪽의 아이템 · 어빌리티)마다 줄을 붙입니다. */
            static void appendSlotRows( const QuickSlotComponent& quickSlot, MacroEditorVerb verb, const utf8* pVerbText, vector<PanelRow>& outListRow )
            {
                for ( int32 local = 0; local < QuickSlotBar::kSlotsPerPage; ++local )
                {
                    const int32          slot  = quickSlot.getBar().toSlotIndex( local );
                    const QuickSlotEntry entry = quickSlot.getBar().getEntry( slot );
                    if ( entry.isEmpty() || entry._kind == QuickSlotKind::Macro )
                        continue;
                    StringBuilder<constant::buffer::kMax128> builder;
                    builder.appendFormat( "%# %#", pVerbText, entry._id.c_str() );
                    outListRow.push_back( makeRow( builder.view(), verb, slot ) );
                }
            }
        };
    } // namespace

    MacroEditorComponent::MacroEditorComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _macroName{}
        , _selectedStep{ 0 }
    {
        setCanEverTick( false );
    }

    MacroEditorComponent::~MacroEditorComponent() = default;

    void MacroEditorComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool MacroEditorComponent::openMacroEditor()
    {
        UISubsystem* const pUI      = game::findSubsystem<UISubsystem>();
        const bool         bCanOpen = pUI != nullptr && getOwner().getComponent<SkillMacroComponent>() != nullptr;
        if ( bCanOpen == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::RowSource source = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &MacroEditorComponent::buildRows, this );
        const RowPanelScreen::RowAction action = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &MacroEditorComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    const SkillMacro* MacroEditorComponent::selectCurrent( const SkillMacroComponent& macros )
    {
        const SkillMacro* pMacro = macros.findMacro( _macroName );
        if ( pMacro == nullptr && macros.getMacros().empty() == false )
        {
            pMacro        = &macros.getMacros().front();
            _macroName    = pMacro->_name;
            _selectedStep = 0;
        }
        return pMacro;
    }

    void MacroEditorComponent::buildRows( vector<PanelRow>& outListRow )
    {
        using Internal = MacroEditorComponentInternal;
        outListRow.clear();
        const SkillMacroComponent* const pMacros    = getOwner().getComponent<SkillMacroComponent>();
        const QuickSlotComponent* const  pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        const bool                       bReady     = pMacros != nullptr && pQuickSlot != nullptr;
        if ( bReady == false )
            return;
        const SkillMacro* const pMacro = selectCurrent( *pMacros );
        if ( pMacro == nullptr )
        {
            outListRow.push_back( Internal::makeRow( "No macro", MacroEditorVerb::None ) );
            Internal::appendSlotRows( *pQuickSlot, MacroEditorVerb::NewMacro, "New macro from", outListRow );
            return;
        }
        const int32 stepCount = static_cast<int32>( pMacro->_listStep.size() );
        _selectedStep         = MathUtil::clamp( _selectedStep, 0, MathUtil::max( stepCount - 1, 0 ) );

        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "Macro %#", pMacro->_name.c_str() );
        outListRow.push_back( Internal::makeRow( builder.view(), MacroEditorVerb::None ) );
        outListRow.push_back( Internal::makeRow( "Next macro", MacroEditorVerb::NextMacro, 0, pMacros->getMacros().size() > 1 ) );
        builder.clear();
        builder.appendFormat( "Mode: %#", getEnumName( pMacro->_mode ) );
        outListRow.push_back( Internal::makeRow( builder.view(), MacroEditorVerb::ToggleMode ) );
        builder.clear();
        builder.appendFormat( "Repeat: %#", pMacro->_repeat ); // 0 은 멈출 때까지
        outListRow.push_back( Internal::makeRow( builder.view(), MacroEditorVerb::CycleRepeat ) );
        for ( int32 index = 0; index < stepCount; ++index )
        {
            const MacroStep& step = pMacro->_listStep[static_cast<size_t>( index )];
            builder.clear();
            builder.appendFormat( "%# %#. %#   delay %# s", index == _selectedStep ? ">" : " ", index + 1, step._action._id.c_str(), step._delay.toSecondsFloat32() );
            outListRow.push_back( Internal::makeRow( builder.view(), MacroEditorVerb::SelectStep, index ) );
        }
        outListRow.push_back( Internal::makeRow( "Step up", MacroEditorVerb::MoveUp, 0, _selectedStep > 0 ) );
        outListRow.push_back( Internal::makeRow( "Step down", MacroEditorVerb::MoveDown, 0, _selectedStep + 1 < stepCount ) );
        outListRow.push_back( Internal::makeRow( "Delay -", MacroEditorVerb::DelayShorter ) );
        outListRow.push_back( Internal::makeRow( "Delay +", MacroEditorVerb::DelayLonger ) );
        outListRow.push_back( Internal::makeRow( "Remove step", MacroEditorVerb::RemoveStep, 0, stepCount > 1 ) );
        Internal::appendSlotRows( *pQuickSlot, MacroEditorVerb::AddStep, "Add", outListRow );
        outListRow.push_back( Internal::makeRow( "Put on quick slot", MacroEditorVerb::AssignQuickSlot ) );
        Internal::appendSlotRows( *pQuickSlot, MacroEditorVerb::NewMacro, "New macro from", outListRow );
    }

    bool MacroEditorComponent::pickMacroRow( int32 row )
    {
        using Internal                             = MacroEditorComponentInternal;
        SkillMacroComponent* const      pMacros    = getOwner().getComponent<SkillMacroComponent>();
        const QuickSlotComponent* const pQuickSlot = getOwner().getComponent<QuickSlotComponent>();
        vector<PanelRow>                listRow;
        buildRows( listRow );
        const bool bReady   = pMacros != nullptr && pQuickSlot != nullptr;
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        const bool bUsable  = bReady && bInRange;
        if ( bUsable == false || listRow[static_cast<size_t>( row )]._bEnabled == false )
            return false;
        const int32         argument = listRow[static_cast<size_t>( row )]._argument;
        const hashed_string name     = _macroName;
        switch ( static_cast<MacroEditorVerb>( listRow[static_cast<size_t>( row )]._verb ) )
        {
            case MacroEditorVerb::None:
            {
                return false;
            }
            case MacroEditorVerb::NextMacro:
            {
                const vector<SkillMacro>& listMacro = pMacros->getMacros();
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
            case MacroEditorVerb::NewMacro:
            {
                StringBuilder<constant::buffer::kMax32> nameBuilder;
                nameBuilder.appendFormat( "macro%#", static_cast<int32>( pMacros->getMacros().size() ) + 1 );
                SkillMacro macro;
                macro._name          = hashed_string( nameBuilder.view() );
                const bool bHasStep  = macro.addStep( pQuickSlot->getBar().getEntry( argument ), pMacros->getPolicy() );
                const bool bAccepted = bHasStep && pMacros->store( macro );
                if ( bAccepted )
                    _macroName = macro._name;
                return bAccepted;
            }
            case MacroEditorVerb::ToggleMode:
            {
                return pMacros->toggleMode( name );
            }
            case MacroEditorVerb::CycleRepeat:
            {
                return pMacros->cycleRepeat( name );
            }
            case MacroEditorVerb::SelectStep:
            {
                _selectedStep = argument;
                return true;
            }
            case MacroEditorVerb::MoveUp:
            {
                if ( pMacros->moveStep( name, _selectedStep, Internal::kUp ) == false )
                    return false;
                --_selectedStep;
                return true;
            }
            case MacroEditorVerb::MoveDown:
            {
                if ( pMacros->moveStep( name, _selectedStep, Internal::kDown ) == false )
                    return false;
                ++_selectedStep;
                return true;
            }
            case MacroEditorVerb::DelayShorter:
            {
                return pMacros->adjustDelay( name, _selectedStep, -Internal::kDelayStep );
            }
            case MacroEditorVerb::DelayLonger:
            {
                return pMacros->adjustDelay( name, _selectedStep, Internal::kDelayStep );
            }
            case MacroEditorVerb::RemoveStep:
            {
                return pMacros->removeStep( name, _selectedStep );
            }
            case MacroEditorVerb::AddStep:
            {
                return pMacros->addStepFromSlot( name, argument );
            }
            case MacroEditorVerb::AssignQuickSlot:
            {
                return assignToQuickSlot( name );
            }
        }
        return false;
    }

    bool MacroEditorComponent::assignToQuickSlot( const hashed_string& name )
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

    void MacroEditorComponent::handleRow( int32 row )
    {
        (void)pickMacroRow( row ); // 거절된 것은 다시 만든 줄이 그대로 보여 준다
    }
} // namespace sw
