#include "pch.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Menu/QuantityDialogScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Client/Inventory/InventorySlotWidget.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct InventoryScreenInternal
        {
            static constexpr const utf8* kCellClass      = "inventorycell"; ///< 칸 단추의 스타일 클래스 — 크기 · 겉모습은 문서의 시트가 정한다
            static constexpr const utf8* kHeldCellClass  = "inventorycell selected";
            static constexpr const utf8* kSlotNamePrefix = "Slot";

            static unique_ptr<TextWidget> makeLabel()
            {
                unique_ptr<TextWidget> label = make_unique<TextWidget>();
                WidgetLayoutSlot       slot  = label->getLayoutSlot();
                slot._verticalAlignment      = UIAlignment::Center;
                label->setLayoutSlot( slot );
                return label;
            }

            /** @brief 아이템 이름(현지화 키이거나 원문)과 둘 이상이면 개수입니다. */
            static string makeItemLabel( const ItemDef& item, int32 count )
            {
                const string name = item._name.empty() ? string( item._id.c_str() ) : item._name;
                return count > 1 ? SW_LOCALIZED_MESSAGE( "Inventory", "ItemCount" ).addKey( "item", name ).addInteger( "count", count ).str() : name;
            }

            /** @brief 수치 하나의 글(`Inventory.StatLine`)입니다. */
            static string makeStatLine( const StatValue& stat )
            {
                return SW_LOCALIZED_MESSAGE( "Inventory", "StatLine" ).addKey( "stat", stat._name.c_str() ).addDecimal( "value", static_cast<float64>( stat._value ) ).str();
            }

            /** @brief 툴팁 · 자세히 글입니다: 이름, 설명, 수치(한 줄에 하나). 이름 · 설명은 현지화 키이거나 원문이다. */
            static string makeDetails( const ItemDef& item, const InventorySlot& slot )
            {
                vector<string> listLine{ makeItemLabel( item, slot._count ), item._description };
                for ( const StatValue& stat : item._stats.getValues() )
                {
                    listLine.push_back( makeStatLine( stat ) );
                }
                for ( const RolledOption& option : slot._listOption )
                {
                    listLine.push_back( makeStatLine( StatValue{ option._id, static_cast<float32>( option._value ) } ) );
                }
                return LocalizedMessage::join( "\n", listLine );
            }
        };
    } // namespace

    InventoryScreen::InventoryScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _listSlotWidget{}
        , _character{}
        , _filter{}
        , _pressSeconds{ 0.0f }
        , _pressedSlot{ kNoSlot }
        , _heldSlot{ kNoSlot }
        , _menuSlot{ kNoSlot }
        , _gemSlot{ kNoSlot }
        , _formChoice{ 0 }
        , _lockChoice{ 0 }
        , _shownBagRevision{ 0 }
        , _shownEquipmentRevision{ 0 }
        , _commandCount{}
        , _lastResult{ InventoryCommandResult::Ok }
        , _bLongPressFired{ SW_FALSE }
        , _bBuilt{ SW_FALSE }
        , _viewModel{}
    {
        setViewModel( &_viewModel );
    }

    InventoryScreen::~InventoryScreen()
    {
        setViewModel( nullptr );
    }

    UIScreenHandle InventoryScreen::open( UISubsystem& ui, string_view documentPath, CharacterEquipmentComponent& character )
    {
        if ( character.isStarted() == false )
        {
            SW_LOG_ERROR_ID( "InventoryScreen.CharacterNotStarted", "Inventory screen needs a started character equipment - '%#' was not opened", string( documentPath ).c_str() );
            return kInvalidUIScreenHandle;
        }
        // 칸은 올리기 전에 짓는다 — 탐색 방식으로 열면 올리는 순간 기본 포커스(`Slot0`)가 서야 한다.
        return ui.openScreen<InventoryScreen>( documentPath, [&character]( InventoryScreen& screen )
        {
            screen._character = WeakRef<CharacterEquipmentComponent>{ character };
            screen.populateWidgets();
            return true;
        } );
    }

    void InventoryScreen::populateWidgets()
    {
        using Internal                                  = InventoryScreenInternal;
        CharacterEquipmentComponent* const pCharacter   = _character.get();
        WidgetTree&                        tree         = getTree();
        PanelWidget*                       pGrid        = tree.findWidget<PanelWidget>( hashed_string( kGridName ) );
        PanelWidget*                       pEquipment   = tree.findWidget<PanelWidget>( hashed_string( kEquipmentName ) );
        const bool                         bPanelsFound = pGrid != nullptr && pEquipment != nullptr && tree.findWidgetByName( hashed_string( kActionsName ) ) != nullptr;
        if ( bPanelsFound == false || pCharacter == nullptr )
        {
            SW_LOG_ERROR_ID( "InventoryScreen.InventoryDocumentNeeds", "Inventory document %# needs '%#' and '%#' panels and an '%#' panel", getDocumentPath().c_str(), kGridName, kEquipmentName, kActionsName );
            _bBuilt = SW_TRUE; // 문서가 틀렸다 — 프레임마다 같은 오류를 되풀이하지 않는다
            return;
        }
        pGrid->clearChildren();
        _listSlotWidget.clear();
        for ( int32 index = 0; index < pCharacter->requireBag().getSlotCount(); ++index )
        {
            unique_ptr<InventorySlotWidget>         slot = make_unique<InventorySlotWidget>( *this, index );
            StringBuilder<constant::buffer::kMax32> nameBuilder;
            nameBuilder.appendFormat( "%#%#", Internal::kSlotNamePrefix, index );
            slot->setName( hashed_string( nameBuilder.view() ) );
            slot->setCommand( hashed_string( getEnumName( InventoryScreenCommand::Slot ) ) );
            slot->setStyleClass( Internal::kCellClass );
            (void)slot->addChild( Internal::makeLabel() );
            _listSlotWidget.push_back( slot.get() );
            (void)pGrid->addChild( std::move( slot ) );
        }
        pEquipment->clearChildren();
        for ( const EquipmentSlot& equipSlot : pCharacter->requireEquipment().getSlots() )
        {
            unique_ptr<InventoryEquipSlotWidget> button = make_unique<InventoryEquipSlotWidget>( equipSlot._name );
            button->setName( equipSlot._name ); // 시나리오 · 스타일이 찾는 이름일 뿐, 칸은 `getEquipSlot` 이 정한다
            button->setCommand( hashed_string( getEnumName( InventoryScreenCommand::EquipSlot ) ) );
            (void)button->addChild( Internal::makeLabel() );
            (void)pEquipment->addChild( std::move( button ) );
        }
        _bBuilt = SW_TRUE;
        refresh();
    }

    void InventoryScreen::refresh()
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr || _listSlotWidget.empty() )
            return;
        const Inventory& bag = pCharacter->requireBag();
        if ( static_cast<int32>( _listSlotWidget.size() ) != bag.getSlotCount() )
        {
            // 가방 칸 수가 화면을 지은 뒤 바뀌었다(가방 바꿈 · 칸 늘림). 옛 칸 수로 돌면 줄어든 가방의 칸 밖을 읽는다. 여기서 바로 다시 지으면 칸 처리기(이 호출을 부른
            // 칸 위젯)를 지우므로, 짓기는 다음 틱(`onTick`)으로 미룬다.
            _bBuilt = SW_FALSE;
            return;
        }
        const ItemCatalog& catalog = bag.getCatalog();
        for ( InventorySlotWidget* pWidget : _listSlotWidget )
        {
            const int32          index = pWidget->getBagSlot();
            const InventorySlot& item  = bag.getSlot( index );
            const ItemDef*       pDef  = item.isEmpty() == false ? catalog.find( item._itemID ) : nullptr;
            TextWidget*          pText = castTo<TextWidget>( pWidget->getChild( 0 ) );
            if ( pText != nullptr )
                pText->setText( pDef != nullptr ? InventoryScreenInternal::makeItemLabel( *pDef, item._count ) : string{} );
            pWidget->setTooltip( pDef != nullptr ? InventoryScreenInternal::makeDetails( *pDef, item ) : string{} );
            // 거르기에 맞지 않는 칸은 끈다(빈 칸은 놓을 자리라 켜 둔다). 집은 칸은 선택 표시(중립 단계).
            const bool bFiltered = _filter.empty() == false && pDef != nullptr && pDef->_category != _filter;
            pWidget->setEnabled( bFiltered == false );
            pWidget->setStyleClass( index == _heldSlot ? InventoryScreenInternal::kHeldCellClass : InventoryScreenInternal::kCellClass );
        }
        PanelWidget* pEquipment = getTree().findWidget<PanelWidget>( hashed_string( kEquipmentName ) );
        if ( pEquipment != nullptr )
        {
            for ( const InventoryEquipSlotWidget::SlotMatch& match : InventoryEquipSlotWidget::matchPanelChildren( *pEquipment, pCharacter->requireEquipment().getSlots() ) )
            {
                const EquipmentSlot&      slot   = *match._pSlot;
                InventoryEquipSlotWidget& button = *match._pButton;
                const ItemDef*            pDef   = slot._item.isEmpty() == false ? catalog.find( slot._item._itemID ) : nullptr;
                TextWidget*               pText  = button.getChildCount() > 0 ? castTo<TextWidget>( button.getChild( 0 ) ) : nullptr;
                if ( pText != nullptr )
                    pText->setText( SW_LOCALIZED_MESSAGE( "Inventory", "EquipLine" ).addKey( "slot", slot._name.c_str() ).addKey( "item", pDef != nullptr ? InventoryScreenInternal::makeItemLabel( *pDef, 1 ) : string( "-" ) ).str() );
                button.setTooltip( pDef != nullptr ? InventoryScreenInternal::makeDetails( *pDef, slot._item ) : string{} );
            }
        }
        StatBlock stats;
        pCharacter->requireEquipment().computeStats( stats );
        vector<string> listStat;
        for ( const StatValue& stat : stats.getValues() )
        {
            listStat.push_back( InventoryScreenInternal::makeStatLine( stat ) );
        }
        _viewModel.setStats( LocalizedMessage::join( "  ", listStat ) );
        StringBuilder<constant::buffer::kMax128> weightBuilder;
        if ( bag.getMaxWeight() > 0.0f )
            weightBuilder.appendFormat( "%# / %#", bag.computeWeight(), bag.getMaxWeight() );
        else
            weightBuilder.appendFormat( "%#", bag.computeWeight() );
        _viewModel.setWeight( weightBuilder.toString() );
        _shownBagRevision       = bag.getRevision();
        _shownEquipmentRevision = pCharacter->requireEquipment().getRevision();
    }

    void InventoryScreen::refreshDetails()
    {
        if ( getUISubsystem() == nullptr )
            return;
        const Widget* pFocused = findFocusedWidget();
        _viewModel.setDetails( pFocused != nullptr ? pFocused->getTooltip() : string{} );
    }

    void InventoryScreen::setStatus( const string& text )
    {
        _viewModel.setStatus( text );
    }

    InventoryCommandResult InventoryScreen::run( const InventoryCommand& command )
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr )
            return InventoryCommandResult::InvalidSlot;
        // 재생 중 거절은 명령 입구(`ControlSystem::acceptCommand`)가 한다. 화면은 지난 결과를 그대로 둔다.
        const optional<InventoryCommandResult> result = pCharacter->applyCommand( command );
        if ( result.has_value() == false )
        {
            SW_LOG_INFO_ID( "InventoryScreen.ReadOnlyDuringReplay", "Inventory %# was not applied - the screen is read-only while a replay plays", getEnumName( command._kind ) );
            return _lastResult;
        }
        _lastResult = *result;
        _commandCount.add();
        SW_LOG_INFO_ID( "InventoryScreen.CommandApplied", "Inventory %# from %# to %# (count %#, slot '%#'): %#", getEnumName( command._kind ), command._fromSlot, command._toSlot, command._count,
                        command._equipSlot.c_str(), getEnumName( _lastResult ) );
        // 강화는 명령이 통과해도 실패(유지 · 하락 · 파괴)일 수 있어 굴림의 결과를 보인다.
        const bool bRolled = command._kind == InventoryCommandKind::Enhance && _lastResult == InventoryCommandResult::Ok;
        setStatus( bRolled ? LocalizedText::makeEnumKey( pCharacter->getLastEnhance() ) : LocalizedText::makeEnumKey( _lastResult ) );
        refresh();
        return _lastResult;
    }

    void InventoryScreen::onSlotActivated( int32 bagSlot )
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        const bool                         bValidSlot = pCharacter != nullptr && 0 <= bagSlot && bagSlot < pCharacter->requireBag().getSlotCount();
        if ( bValidSlot == false )
            return;
        if ( _heldSlot == kNoSlot )
        {
            if ( pCharacter->requireBag().getSlot( bagSlot ).isEmpty() == false )
            {
                _heldSlot = bagSlot;
                setStatus( SW_LOCKEYREF( "Inventory", "Picked" ) );
                refresh();
            }
            return;
        }
        if ( _heldSlot == bagSlot )
        {
            _heldSlot = kNoSlot; // 같은 칸을 다시 누르면 내려놓는다
            refresh();
            return;
        }
        InventoryCommand command{};
        command._kind     = InventoryCommandKind::Move;
        command._fromSlot = _heldSlot;
        command._toSlot   = bagSlot;
        _heldSlot         = kNoSlot;
        (void)run( command );
    }

    void InventoryScreen::onSlotPressed( int32 bagSlot )
    {
        _pressedSlot     = bagSlot;
        _pressSeconds    = 0.0f;
        _bLongPressFired = SW_FALSE;
    }

    void InventoryScreen::onSlotReleased( int32 bagSlot, const float2& position )
    {
        _pressedSlot         = kNoSlot;
        const int32 under    = findSlotAt( position );
        const bool  bInPlace = under == kNoSlot || under == bagSlot;
        if ( bInPlace || _bLongPressFired == SW_TRUE )
            return; // 제자리 뗌은 클릭(단추 명령)이 처리한다
        // 끌어 놓기 — 누른 칸에서 뗀 칸으로 옮긴다(집은 것이 있었으면 그것은 내려놓는다).
        _heldSlot = kNoSlot;
        InventoryCommand command{};
        command._kind     = InventoryCommandKind::Move;
        command._fromSlot = bagSlot;
        command._toSlot   = under;
        (void)run( command );
    }

    void InventoryScreen::onSlotSecondary( int32 bagSlot )
    {
        openActions( bagSlot );
    }

    int32 InventoryScreen::findSlotAt( const float2& position ) const
    {
        for ( const InventorySlotWidget* pWidget : _listSlotWidget )
        {
            float2 local{};
            if ( pWidget->getGeometry().inverseTransformPoint( position, local ) && pWidget->getGeometry().containsLocal( local ) )
                return pWidget->getBagSlot();
        }
        return kNoSlot;
    }

    void InventoryScreen::openActions( int32 bagSlot )
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        const bool                         bValidSlot = pCharacter != nullptr && 0 <= bagSlot && bagSlot < pCharacter->requireBag().getSlotCount();
        if ( bValidSlot == false || pCharacter->requireBag().getSlot( bagSlot ).isEmpty() )
            return;
        Widget* pActions = getTree().findWidgetByName( hashed_string( kActionsName ) );
        if ( pActions == nullptr )
            return;
        _menuSlot   = bagSlot;
        _formChoice = 0;
        _lockChoice = 0;
        _gemSlot    = _heldSlot != bagSlot ? _heldSlot : kNoSlot;
        _heldSlot   = kNoSlot;
        pActions->setVisibility( WidgetVisibility::Visible );
        enableWorkshopActions();
        // 나누기는 둘 이상일 때만 켠다.
        Widget* pSplit = getTree().findWidgetByName( hashed_string( getEnumName( InventoryScreenCommand::ActSplit ) ) );
        if ( pSplit != nullptr )
            pSplit->setEnabled( pCharacter->requireBag().getSlot( bagSlot )._count > 1 );
        Widget*      pFirst = getTree().findWidgetByName( hashed_string( getEnumName( InventoryScreenCommand::ActUse ) ) );
        UISubsystem* pUI    = getUISubsystem();
        if ( pFirst != nullptr && pUI != nullptr )
            (void)pUI->getInputRouter().getFocusManager().setFocus( getTree(), pFirst->getID() );
        refresh();
    }

    void InventoryScreen::enableWorkshopActions()
    {
        const CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr || _menuSlot == kNoSlot )
            return;
        const Inventory&      bag       = pCharacter->requireBag();
        const Equipment&      equipment = pCharacter->requireEquipment();
        const hashed_string   onBag{};
        const bool            bSocket      = _gemSlot != kNoSlot && ItemWorkshop::findFreeSocket( bag, equipment, onBag, _menuSlot, _gemSlot ).has_value();
        const bool            bUnsocket    = ItemWorkshop::findLastFilledSocket( bag, equipment, onBag, _menuSlot ).has_value();
        const bool            bEnhance     = ItemWorkshop::evaluateEnhance( bag, equipment, onBag, _menuSlot ) == InventoryCommandResult::Ok;
        const bool            bDisassemble = ItemWorkshop::evaluateDisassemble( bag, _menuSlot ) == InventoryCommandResult::Ok;
        const bool            bDevolve     = ItemWorkshop::evaluateDevolve( bag, equipment, onBag, _menuSlot ) == InventoryCommandResult::Ok;
        vector<hashed_string> listForm;
        ItemWorkshop::collectEvolveTargets( bag, equipment, onBag, _menuSlot, listForm );
        const auto enable = [this]( const InventoryScreenCommand name, bool bEnabled )
        {
            Widget* pButton = getTree().findWidgetByName( hashed_string( getEnumName( name ) ) );
            if ( pButton != nullptr )
                pButton->setEnabled( bEnabled );
        };
        enable( InventoryScreenCommand::ActSocket, bSocket );
        enable( InventoryScreenCommand::ActUnsocket, bUnsocket );
        enable( InventoryScreenCommand::ActEnhance, bEnhance );
        const optional<float32> chance = ItemWorkshop::findEnhanceChancePercent( bag, equipment, onBag, _menuSlot );
        if ( chance.has_value() )
            setStatus( SW_LOCALIZED_MESSAGE( "Inventory", "EnhanceChance" ).addInteger( "percent", static_cast<int64>( MathUtil::round( *chance ) ) ).str() );
        enable( InventoryScreenCommand::ActDisassemble, bDisassemble );
        enable( InventoryScreenCommand::ActNextForm, listForm.size() > 1 );
        enable( InventoryScreenCommand::ActEvolve, listForm.empty() == false );
        enable( InventoryScreenCommand::ActDevolve, bDevolve );
        const bool bReroll = ItemWorkshop::evaluateReroll( bag, equipment, onBag, _menuSlot, 0 ) == InventoryCommandResult::Ok;
        enable( InventoryScreenCommand::ActReroll, bReroll );
        enable( InventoryScreenCommand::ActNextLock, ItemWorkshop::evaluateReroll( bag, equipment, onBag, _menuSlot, 1 ) == InventoryCommandResult::Ok );
    }

    int32 InventoryScreen::findChosenLock() const
    {
        const CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr || _menuSlot == kNoSlot )
            return 0;
        const InventorySlot& item = pCharacter->requireBag().getSlot( _menuSlot );
        const ItemDef* const pDef = pCharacter->requireBag().getCatalog().find( item._itemID );
        if ( pDef == nullptr || pDef->_optionCount <= 0 )
            return 0;
        return _lockChoice % ( MathUtil::min( static_cast<int32>( item._listOption.size() ), pDef->_optionCount - 1 ) + 1 );
    }

    hashed_string InventoryScreen::findChosenForm() const
    {
        const CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr || _menuSlot == kNoSlot )
            return hashed_string{};
        vector<hashed_string> listForm;
        ItemWorkshop::collectEvolveTargets( pCharacter->requireBag(), pCharacter->requireEquipment(), hashed_string{}, _menuSlot, listForm );
        return listForm.empty() ? hashed_string{} : listForm[static_cast<size_t>( _formChoice ) % listForm.size()];
    }

    void InventoryScreen::onConfirmed( UISubsystem& ui, UIScreenHandle screen, InventoryCommand command, ConfirmDialogResult result )
    {
        InventoryScreen* const pScreen = ui.findOpenScreen<InventoryScreen>( screen );
        if ( result == ConfirmDialogResult::Accepted && pScreen != nullptr )
            (void)pScreen->run( command );
    }

    void InventoryScreen::closeActions()
    {
        Widget* pActions = getTree().findWidgetByName( hashed_string( kActionsName ) );
        if ( pActions != nullptr )
            pActions->setVisibility( WidgetVisibility::Collapsed );
        UISubsystem* pUI            = getUISubsystem();
        const bool   bMenuSlotShown = _menuSlot != kNoSlot && _menuSlot < static_cast<int32>( _listSlotWidget.size() );
        if ( bMenuSlotShown && pUI != nullptr )
            (void)pUI->getInputRouter().getFocusManager().setFocus( getTree(), _listSlotWidget[static_cast<size_t>( _menuSlot )]->getID() ); // 메뉴를 연 칸으로 돌아간다
        _menuSlot = kNoSlot;
    }

    void InventoryScreen::cycleFilter()
    {
        // 가방에 있는 분류를 칸 순서로 돌고, 끝이면 모두(빈 분류)로 돌아온다.
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr )
            return;
        const Inventory&      bag     = pCharacter->requireBag();
        const ItemCatalog&    catalog = bag.getCatalog();
        vector<hashed_string> listCategory;
        for ( int32 index = 0; index < bag.getSlotCount(); ++index )
        {
            const ItemDef* pDef         = bag.getSlot( index ).isEmpty() ? nullptr : catalog.find( bag.getSlot( index )._itemID );
            const bool     bHasCategory = pDef != nullptr && pDef->_category.empty() == false;
            if ( bHasCategory )
                VectorUtil::addUnique( listCategory, pDef->_category );
        }
        auto iter = std::find( listCategory.begin(), listCategory.end(), _filter );
        if ( _filter.empty() )
            _filter = listCategory.empty() ? hashed_string{} : listCategory.front();
        else
            _filter = ( iter == listCategory.end() || iter + 1 == listCategory.end() ) ? hashed_string{} : *( iter + 1 );
        refresh();
    }

    bool InventoryScreen::onCommand( const hashed_string& command, Widget& source )
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        // 문서 글은 여기서 한 번 열거로 바꾼다. 모르는 글은 등록 명령 · 전역 명령 쪽으로 넘긴다.
        const optional<InventoryScreenCommand> parsed = tryParseEnum<InventoryScreenCommand>( command.view() );
        if ( parsed.has_value() == false )
            return UIScreen::onCommand( command, source );
        switch ( *parsed )
        {
            case InventoryScreenCommand::Slot:
            {
                const InventorySlotWidget* pSlot = castTo<InventorySlotWidget>( &source );
                if ( pSlot != nullptr && _bLongPressFired == SW_FALSE )
                    onSlotActivated( pSlot->getBagSlot() );
                _bLongPressFired = SW_FALSE;
                return true;
            }
            case InventoryScreenCommand::EquipSlot:
            {
                const InventoryEquipSlotWidget* pEquipSlot = castTo<InventoryEquipSlotWidget>( &source );
                if ( pEquipSlot == nullptr )
                {
                    SW_LOG_ERROR_ID( "InventoryScreen.EquipSlotSourceType", "Inventory command EquipSlot came from widget '%#' that is not an equipment slot button", source.getName().c_str() );
                    return true;
                }
                const InventoryCommand equip = pEquipSlot->makeCommand( _heldSlot );
                _heldSlot                    = kNoSlot;
                (void)run( equip );
                return true;
            }
            case InventoryScreenCommand::Sort:
            {
                _heldSlot = kNoSlot;
                InventoryCommand sort{};
                sort._kind = InventoryCommandKind::Sort;
                (void)run( sort );
                return true;
            }
            case InventoryScreenCommand::Filter:
            {
                cycleFilter();
                return true;
            }
            case InventoryScreenCommand::Close:
            {
                close();
                return true;
            }
            case InventoryScreenCommand::ActClose:
            {
                closeActions();
                return true;
            }
            case InventoryScreenCommand::ActNextForm:
            {
                ++_formChoice;
                const ItemDef* const pForm = pCharacter != nullptr ? pCharacter->requireBag().getCatalog().find( findChosenForm() ) : nullptr;
                if ( pForm != nullptr )
                    setStatus( InventoryScreenInternal::makeItemLabel( *pForm, 1 ) );
                return true;
            }
            case InventoryScreenCommand::ActNextLock:
            {
                ++_lockChoice;
                setStatus( SW_LOCALIZED_MESSAGE( "Inventory", "RerollLock" ).addInteger( "count", findChosenLock() ).str() );
                return true;
            }
            case InventoryScreenCommand::ActReroll:
            case InventoryScreenCommand::ActUse:
            case InventoryScreenCommand::ActEquip:
            case InventoryScreenCommand::ActSplit:
            case InventoryScreenCommand::ActDrop:
            case InventoryScreenCommand::ActSocket:
            case InventoryScreenCommand::ActUnsocket:
            case InventoryScreenCommand::ActEnhance:
            case InventoryScreenCommand::ActDisassemble:
            case InventoryScreenCommand::ActEvolve:
            case InventoryScreenCommand::ActDevolve:
            {
                break; // 동작 메뉴는 아래에서 함께 다룬다
            }
        }
        const int32         slot    = _menuSlot;
        const int32         gemSlot = _gemSlot;
        const hashed_string formID  = findChosenForm();
        const int32         lock    = findChosenLock();
        closeActions();
        if ( pCharacter == nullptr || slot == kNoSlot )
            return true;
        InventoryCommand action{};
        action._fromSlot  = slot;
        const int32 count = pCharacter->requireBag().getSlot( slot )._count;
        if ( *parsed == InventoryScreenCommand::ActSocket || *parsed == InventoryScreenCommand::ActUnsocket )
        {
            const Inventory&      bag       = pCharacter->requireBag();
            const Equipment&      equipment = pCharacter->requireEquipment();
            const bool            bSocket   = *parsed == InventoryScreenCommand::ActSocket;
            const optional<int32> socket    = bSocket ? ItemWorkshop::findFreeSocket( bag, equipment, hashed_string{}, slot, gemSlot )
                                                      : ItemWorkshop::findLastFilledSocket( bag, equipment, hashed_string{}, slot );
            if ( socket.has_value() == false )
                return true;
            action._kind     = bSocket ? InventoryCommandKind::Socket : InventoryCommandKind::Unsocket;
            action._toSlot   = slot;
            action._fromSlot = bSocket ? gemSlot : kNoSlot;
            action._count    = *socket;
        }
        else if ( *parsed == InventoryScreenCommand::ActEnhance )
        {
            action._kind     = InventoryCommandKind::Enhance;
            action._toSlot   = slot;
            action._fromSlot = kNoSlot;
        }
        else if ( *parsed == InventoryScreenCommand::ActReroll )
        {
            action._kind     = InventoryCommandKind::Reroll;
            action._toSlot   = slot;
            action._fromSlot = kNoSlot;
            action._count    = lock;
        }
        else if ( *parsed == InventoryScreenCommand::ActEvolve || *parsed == InventoryScreenCommand::ActDevolve )
        {
            action._kind     = *parsed == InventoryScreenCommand::ActEvolve ? InventoryCommandKind::Evolve : InventoryCommandKind::Devolve;
            action._itemID   = action._kind == InventoryCommandKind::Evolve ? formID : hashed_string{};
            action._toSlot   = slot;
            action._fromSlot = kNoSlot;
        }
        else if ( *parsed == InventoryScreenCommand::ActDisassemble )
        {
            action._kind     = InventoryCommandKind::Disassemble;
            UISubsystem* pUI = getUISubsystem();
            if ( pUI != nullptr )
            {
                // 되돌릴 수 없는 동작은 확인을 받는다(디아블로 · 와우의 분해 확인 창).
                const UIScreenHandle    handle = getHandle();
                const ConfirmDialogDesc desc{ SW_LOCKEYREF( "Inventory", "DisassembleTitle" ), SW_LOCKEYREF( "Inventory", "DisassembleMessage" ), SW_LOCKEYREF( "Inventory", "DisassembleAccept" ),
                                              SW_LOCKEYREF( "Inventory", "DisassembleCancel" ) };
                (void)ConfirmDialogScreen::open( *pUI, desc, SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pUI, handle, pAction = make_shared<const InventoryCommand>( action )]( ConfirmDialogResult result )
                { onConfirmed( *pUI, handle, *pAction, result ); } ) );
                return true;
            }
        }
        else if ( *parsed == InventoryScreenCommand::ActUse )
        {
            action._kind = InventoryCommandKind::Use;
        }
        else if ( *parsed == InventoryScreenCommand::ActEquip )
        {
            action._kind = InventoryCommandKind::Equip;
        }
        else
        {
            action._kind          = *parsed == InventoryScreenCommand::ActSplit ? InventoryCommandKind::Split : InventoryCommandKind::Drop;
            action._count         = 1;
            const int32  maxCount = action._kind == InventoryCommandKind::Split ? count - 1 : count;
            UISubsystem* pUI      = getUISubsystem();
            if ( maxCount > 1 && pUI != nullptr )
            {
                // 수량은 대화 상자로 고른다 — 답은 화면 핸들로 찾아, 그 사이 화면이 닫혔으면 버린다.
                const UIScreenHandle handle = getHandle();
                const string         title  = action._kind == InventoryCommandKind::Split ? SW_LOCKEYREF( "Inventory", "SplitTitle" ) : SW_LOCKEYREF( "Inventory", "DropTitle" );
                (void)QuantityDialogScreen::open( *pUI, title, maxCount, ( maxCount + 1 ) / 2, SW_DELEGATE_LAMBDA( QuantityDialogScreen::ResultDelegate, [pUI, handle, pAction = make_shared<const InventoryCommand>( action )]( ConfirmDialogResult result, int32 chosen )
                { onQuantityChosen( *pUI, handle, *pAction, result, chosen ); } ) ); // 명령은 인라인 버퍼(40 B)를 넘어 공유 사본으로 넘긴다
                return true;
            }
        }
        (void)run( action );
        return true;
    }

    void InventoryScreen::onQuantityChosen( UISubsystem& ui, UIScreenHandle screen, InventoryCommand command, ConfirmDialogResult result, int32 count )
    {
        InventoryScreen* const pScreen = ui.findOpenScreen<InventoryScreen>( screen );
        if ( result != ConfirmDialogResult::Accepted || pScreen == nullptr )
            return;
        command._count = count;
        (void)pScreen->run( command );
    }

    bool InventoryScreen::onBack()
    {
        Widget* pActions = getTree().findWidgetByName( hashed_string( kActionsName ) );
        if ( pActions != nullptr && pActions->isVisible() )
        {
            closeActions();
            return true;
        }
        if ( _heldSlot != kNoSlot )
        {
            _heldSlot = kNoSlot;
            refresh();
            return true;
        }
        close();
        return true;
    }

    bool InventoryScreen::onUnhandledAction( const hashed_string& action )
    {
        if ( action != hashed_string( UIActionName::kContextMenu ) )
            return UIScreen::onUnhandledAction( action );
        if ( getUISubsystem() == nullptr )
            return false;
        const InventorySlotWidget* pSlot = castTo<InventorySlotWidget>( findFocusedWidget() );
        if ( pSlot == nullptr )
            return false;
        openActions( pSlot->getBagSlot() );
        return true;
    }

    void InventoryScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr || pCharacter->isStarted() == false )
        {
            close(); // 캐릭터(씬 · 게임 인스턴스 소유)가 먼저 사라지거나 끝났다 — 화면도 함께 닫는다(언리얼: 위젯이 약한 포인터로 대상을 잃으면 스스로 내린다)
            return;
        }
        if ( _bBuilt == SW_FALSE )
        {
            populateWidgets(); // 칸 수가 바뀌어 `refresh` 가 미룬 짓기다(짓기가 끝에서 `refresh` 한다)
            return;
        }
        if ( pCharacter->requireBag().getRevision() != _shownBagRevision || pCharacter->requireEquipment().getRevision() != _shownEquipmentRevision )
            refresh();
        refreshDetails();
        // 길게 누르기(터치 · 마우스): 엔진 입력 설정의 hold 문턱을 넘도록 누르고 있으면 동작 메뉴를 연다.
        UISubsystem*          pUI             = getUISubsystem();
        const InputMap*       pMap            = pUI != nullptr ? pUI->getInputRouter().getUIInputMap() : nullptr;
        const InputSubsystem* pInput          = pMap != nullptr ? pMap->getInputSubsystem() : nullptr;
        const bool            bNoPendingPress = _pressedSlot == kNoSlot || _bLongPressFired == SW_TRUE;
        if ( bNoPendingPress || pInput == nullptr )
            return;
        _pressSeconds += deltaSeconds;
        if ( _pressSeconds >= pInput->getTriggerRules().getSettings()._holdThreshold.toSecondsFloat32() )
        {
            _bLongPressFired = SW_TRUE;
            openActions( _pressedSlot );
        }
    }
} // namespace sw
