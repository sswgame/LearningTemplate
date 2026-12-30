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
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/ButtonWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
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
    /** @brief 동작 메뉴가 고른 것입니다. 메뉴를 닫으면 지워지므로 닫기 전에 읽습니다(`takeMenuTarget`). */
    struct InventoryScreen::MenuTarget
    {
        hashed_string _formID{};           ///< 고른 진화 분기(없으면 빈 이름)
        int32         _slot{ kNoSlot };    ///< 메뉴를 연 칸
        int32         _gemSlot{ kNoSlot }; ///< 메뉴를 열 때 집고 있던 칸
        int32         _lock{ 0 };          ///< 재설정에서 남길 앞줄 수
    };

    namespace
    {
        struct InventoryScreenInternal
        {
            static constexpr const utf8* kCellClass      = "inventorycell"; ///< 칸 단추의 스타일 클래스 — 크기 · 겉모습은 문서의 시트가 정한다
            static constexpr const utf8* kHeldCellClass  = "inventorycell selected";
            static constexpr const utf8* kSlotNamePrefix = "Slot";
            static constexpr const utf8* kUseButton      = "ActUse";   ///< 동작 메뉴를 열면 포커스가 가는 단추의 위젯 이름
            static constexpr const utf8* kSplitButton    = "ActSplit"; ///< 둘 이상일 때만 켜는 단추의 위젯 이름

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
                string name = item._name.empty() ? string( item._id.c_str() ) : item._name;
                if ( count > 1 )
                    name = SW_LOCALIZED_MESSAGE( "Inventory", "ItemCount" ).addKey( "item", name ).addInteger( "count", count ).str();
                return name;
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
                for ( const RolledOption& option : slot._listRoll )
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
        , _shownReportCount{ 0 }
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
            screen._character        = WeakRef<CharacterEquipmentComponent>{ character };
            screen._shownReportCount = character.getLastReport()._count; // 열기 전의 답은 보이지 않는다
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
            TextWidget*          pText = TypeCastUtil::castTo<TextWidget>( pWidget->getChild( 0 ) );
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
                TextWidget*               pText  = button.getChildCount() > 0 ? TypeCastUtil::castTo<TextWidget>( button.getChild( 0 ) ) : nullptr;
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

    InventoryCommandResult InventoryScreen::showResult( const utf8* pCommand, const optional<InventoryCommandResult>& result )
    {
        const CharacterEquipmentComponent* const pCharacter = _character.get();
        // 재생 중 거절은 명령 입구(`ControlSystem::acceptCommand`)가 한다. 화면은 지난 결과를 그대로 둔다.
        if ( result.has_value() == false )
        {
            if ( pCharacter != nullptr && pCharacter->isRemote() )
                return _lastResult; // 서버로 보냈다 — 답은 `onTick` 이 보인다
            SW_LOG_INFO_ID( "InventoryScreen.ReadOnlyDuringReplay", "Inventory %# was not applied - the screen is read-only while a replay plays", pCommand );
            return _lastResult;
        }
        _lastResult = *result;
        _commandCount.add();
        SW_LOG_INFO_ID( "InventoryScreen.CommandApplied", "Inventory %#: %#", pCommand, EnumNameCache::getEnumName( _lastResult ) );
        setStatus( LocalizedText::makeEnumKey( _lastResult ) );
        if ( pCharacter != nullptr )
        {
            const InventoryCommandReport& report = pCharacter->getLastReport();
            _shownReportCount                    = report._count;
            // 강화는 명령이 통과해도 실패(유지 · 하락 · 파괴)일 수 있어 굴림의 결과를 보인다.
            if ( report._enhance != EnhanceResult::None )
                setStatus( LocalizedText::makeEnumKey( report._enhance ) );
        }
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
        const int32 heldSlot = _heldSlot;
        _heldSlot            = kNoSlot;
        (void)showResult( "Move", pCharacter->moveItem( heldSlot, bagSlot ) );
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
        _heldSlot                                     = kNoSlot;
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter != nullptr )
            (void)showResult( "Move", pCharacter->moveItem( bagSlot, under ) );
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
        Widget* pSplit = getTree().findWidgetByName( hashed_string( InventoryScreenInternal::kSplitButton ) );
        if ( pSplit != nullptr )
            pSplit->setEnabled( pCharacter->requireBag().getSlot( bagSlot )._count > 1 );
        Widget*      pFirst = getTree().findWidgetByName( hashed_string( InventoryScreenInternal::kUseButton ) );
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
        // 동작 메뉴 단추의 위젯 이름이다(문서가 단추 이름을 명령 글과 같게 둔다).
        const auto enable = [this]( const utf8* pName, bool bEnabled )
        {
            Widget* pButton = getTree().findWidgetByName( hashed_string( pName ) );
            if ( pButton != nullptr )
                pButton->setEnabled( bEnabled );
        };
        enable( "ActSocket", bSocket );
        enable( "ActUnsocket", bUnsocket );
        enable( "ActEnhance", bEnhance );
        const optional<float32> chance = ItemWorkshop::findEnhanceChancePercent( bag, equipment, onBag, _menuSlot );
        if ( chance.has_value() )
            setStatus( SW_LOCALIZED_MESSAGE( "Inventory", "EnhanceChance" ).addInteger( "percent", static_cast<int64>( MathUtil::round( *chance ) ) ).str() );
        enable( "ActDisassemble", bDisassemble );
        enable( "ActNextForm", listForm.size() > 1 );
        enable( "ActEvolve", listForm.empty() == false );
        enable( "ActDevolve", bDevolve );
        const bool bReroll = ItemWorkshop::evaluateReroll( bag, equipment, onBag, _menuSlot, 0 ) == InventoryCommandResult::Ok;
        enable( "ActReroll", bReroll );
        enable( "ActNextLock", ItemWorkshop::evaluateReroll( bag, equipment, onBag, _menuSlot, 1 ) == InventoryCommandResult::Ok );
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
        return _lockChoice % ( MathUtil::min( static_cast<int32>( item._listRoll.size() ), pDef->_optionCount - 1 ) + 1 );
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

    void InventoryScreen::onConfirmed( UISubsystem& ui, UIScreenHandle screen, int32 slot, ConfirmDialogResult result )
    {
        InventoryScreen* const             pScreen    = ui.getScreenStack().findOpenScreen<InventoryScreen>( screen );
        CharacterEquipmentComponent* const pCharacter = pScreen != nullptr ? pScreen->_character.get() : nullptr;
        if ( result == ConfirmDialogResult::Accepted && pCharacter != nullptr )
            (void)pScreen->showResult( "Disassemble", pCharacter->disassembleItem( slot ) );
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

    void InventoryScreen::filter()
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

    void InventoryScreen::onSlotClicked( int32 bagSlot )
    {
        if ( _bLongPressFired == SW_FALSE )
            onSlotActivated( bagSlot );
        _bLongPressFired = SW_FALSE;
    }

    void InventoryScreen::onEquipSlotClicked( const InventoryEquipSlotWidget& equipSlot )
    {
        // 집은 칸을 이 칸에 끼고, 집은 것이 없으면 이 칸을 벗긴다.
        const int32 heldSlot                          = _heldSlot;
        _heldSlot                                     = kNoSlot;
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr )
            return;
        const string_view slot = equipSlot.getEquipSlot().view();
        if ( heldSlot != kNoSlot )
            (void)showResult( "Equip", pCharacter->equipItem( heldSlot, slot ) );
        else
            (void)showResult( "Unequip", pCharacter->unequipItem( slot ) );
    }

    void InventoryScreen::sort()
    {
        _heldSlot                                     = kNoSlot;
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter != nullptr )
            (void)showResult( "Sort", pCharacter->sortItems() );
    }

    optional<InventoryScreen::MenuTarget> InventoryScreen::takeMenuTarget()
    {
        MenuTarget target{};
        target._formID  = findChosenForm();
        target._slot    = _menuSlot;
        target._gemSlot = _gemSlot;
        target._lock    = findChosenLock();
        closeActions();
        if ( _character.get() == nullptr || target._slot == kNoSlot )
            return nullopt;
        return target;
    }

    void InventoryScreen::actUse()
    {
        const optional<MenuTarget> target = takeMenuTarget();
        if ( target.has_value() == false )
            return; // 대상이 있으면 캐릭터도 있다
        (void)showResult( "Use", _character.get()->useItem( target->_slot ) );
    }

    void InventoryScreen::actEquip()
    {
        const optional<MenuTarget> target = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        (void)showResult( "Equip", _character.get()->equipItem( target->_slot, string_view{} ) );
    }

    void InventoryScreen::actSplit()
    {
        runCounted( true );
    }

    void InventoryScreen::actDrop()
    {
        runCounted( false );
    }

    void InventoryScreen::runCounted( bool bSplit )
    {
        const CharacterEquipmentComponent* const pCharacter = _character.get();
        const optional<MenuTarget>               target     = takeMenuTarget();
        if ( target.has_value() == false )
            return; // 대상이 있으면 캐릭터도 있다
        const int32  slot     = target->_slot;
        const int32  count    = pCharacter->requireBag().getSlot( slot )._count;
        const int32  maxCount = bSplit ? count - 1 : count; // 나누기는 하나를 남긴다
        UISubsystem* pUI      = getUISubsystem();
        if ( maxCount > 1 && pUI != nullptr )
        {
            // 수량은 대화 상자로 고른다 — 답은 화면 핸들로 찾아, 그 사이 화면이 닫혔으면 버린다.
            const UIScreenHandle handle = getHandle();
            const string         title  = bSplit ? SW_LOCKEYREF( "Inventory", "SplitTitle" ) : SW_LOCKEYREF( "Inventory", "DropTitle" );
            (void)QuantityDialogScreen::open( *pUI, title, maxCount, ( maxCount + 1 ) / 2, SW_DELEGATE_LAMBDA( QuantityDialogScreen::ResultDelegate, [pUI, handle, slot, bSplit]( ConfirmDialogResult result, int32 chosen )
            { onQuantityChosen( *pUI, handle, slot, bSplit, result, chosen ); } ) );
            return;
        }
        applyCounted( slot, bSplit, 1 );
    }

    void InventoryScreen::applyCounted( int32 slot, bool bSplit, int32 count )
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        if ( pCharacter == nullptr )
            return;
        if ( bSplit )
            (void)showResult( "Split", pCharacter->splitItem( slot, count ) );
        else
            (void)showResult( "Drop", pCharacter->dropItem( slot, count ) );
    }

    void InventoryScreen::actSocket()
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        const optional<MenuTarget>         target     = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        const optional<int32> socket = ItemWorkshop::findFreeSocket( pCharacter->requireBag(), pCharacter->requireEquipment(), hashed_string{}, target->_slot, target->_gemSlot );
        if ( socket.has_value() == false )
            return;
        (void)showResult( "Socket", pCharacter->socketItem( string_view{}, target->_slot, target->_gemSlot, *socket ) );
    }

    void InventoryScreen::actUnsocket()
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        const optional<MenuTarget>         target     = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        const optional<int32> socket = ItemWorkshop::findLastFilledSocket( pCharacter->requireBag(), pCharacter->requireEquipment(), hashed_string{}, target->_slot );
        if ( socket.has_value() == false )
            return;
        (void)showResult( "Unsocket", pCharacter->unsocketItem( string_view{}, target->_slot, *socket ) );
    }

    void InventoryScreen::actEnhance()
    {
        CharacterEquipmentComponent* const pCharacter = _character.get();
        const optional<MenuTarget>         target     = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        (void)showResult( "Enhance", pCharacter->enhanceItem( string_view{}, target->_slot ) );
    }

    void InventoryScreen::actDisassemble()
    {
        const optional<MenuTarget> target = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        const int32  slot = target->_slot;
        UISubsystem* pUI  = getUISubsystem();
        if ( pUI == nullptr )
        {
            (void)showResult( "Disassemble", _character.get()->disassembleItem( slot ) );
            return;
        }
        // 되돌릴 수 없는 동작은 확인을 받는다(디아블로 · 와우의 분해 확인 창).
        const UIScreenHandle    handle = getHandle();
        const ConfirmDialogDesc desc{ SW_LOCKEYREF( "Inventory", "DisassembleTitle" ), SW_LOCKEYREF( "Inventory", "DisassembleMessage" ), SW_LOCKEYREF( "Inventory", "DisassembleAccept" ),
                                      SW_LOCKEYREF( "Inventory", "DisassembleCancel" ) };
        (void)ConfirmDialogScreen::open( *pUI, desc, SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pUI, handle, slot]( ConfirmDialogResult result )
        { onConfirmed( *pUI, handle, slot, result ); } ) );
    }

    void InventoryScreen::actNextForm()
    {
        const CharacterEquipmentComponent* const pCharacter = _character.get();
        ++_formChoice;
        const ItemDef* const pForm = pCharacter != nullptr ? pCharacter->requireBag().getCatalog().find( findChosenForm() ) : nullptr;
        if ( pForm != nullptr )
            setStatus( InventoryScreenInternal::makeItemLabel( *pForm, 1 ) );
    }

    void InventoryScreen::actEvolve()
    {
        const optional<MenuTarget> target = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        (void)showResult( "Evolve", _character.get()->evolveItem( string_view{}, target->_slot, target->_formID.view() ) );
    }

    void InventoryScreen::actDevolve()
    {
        const optional<MenuTarget> target = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        (void)showResult( "Devolve", _character.get()->devolveItem( string_view{}, target->_slot ) );
    }

    void InventoryScreen::actNextLock()
    {
        ++_lockChoice;
        setStatus( SW_LOCALIZED_MESSAGE( "Inventory", "RerollLock" ).addInteger( "count", findChosenLock() ).str() );
    }

    void InventoryScreen::actReroll()
    {
        const optional<MenuTarget> target = takeMenuTarget();
        if ( target.has_value() == false )
            return;
        (void)showResult( "Reroll", _character.get()->rerollItem( string_view{}, target->_slot, target->_lock ) );
    }

    void InventoryScreen::onQuantityChosen( UISubsystem& ui, UIScreenHandle screen, int32 slot, bool bSplit, ConfirmDialogResult result, int32 count )
    {
        InventoryScreen* const pScreen = ui.getScreenStack().findOpenScreen<InventoryScreen>( screen );
        if ( result != ConfirmDialogResult::Accepted || pScreen == nullptr )
            return;
        pScreen->applyCounted( slot, bSplit, count );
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
        const InventorySlotWidget* pSlot = TypeCastUtil::castTo<InventorySlotWidget>( findFocusedWidget() );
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
        const InventoryCommandReport& report = pCharacter->getLastReport();
        if ( pCharacter->isRemote() && report._count != _shownReportCount )
            (void)showResult( "Remote", report._result );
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
