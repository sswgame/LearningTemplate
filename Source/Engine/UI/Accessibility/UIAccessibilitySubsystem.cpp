#include "pch.h"

#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/UI/Accessibility/UIAccessibilitySnapshot.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    UIAccessibilitySubsystem::UIAccessibilitySubsystem()
        : _pUI{ nullptr }
        , _bridge{}
        , _beforeLayoutSubscription{}
        , _focusScreen{ kInvalidUIScreenHandle }
        , _focusWidget{ kInvalidWidgetID }
        , _snapshot{ make_unique<UIAccessibilitySnapshot>() }
        , _bSnapshotValid{ SW_FALSE }
    {
    }

    UIAccessibilitySubsystem::~UIAccessibilitySubsystem() = default;

    SubsystemInitResult UIAccessibilitySubsystem::initializeSubsystem()
    {
        _pUI                      = &engine::EngineScopeUtil::getSubsystem<UISubsystem>();
        _beforeLayoutSubscription = _pUI->onUpdateBeforeLayout().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UIAccessibilitySubsystem::updateFocus, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void UIAccessibilitySubsystem::shutdownSubsystem()
    {
        _beforeLayoutSubscription.reset();
        _bridge.reset();
        _snapshot->clear();
        _bSnapshotValid = SW_FALSE;
        _focusScreen    = kInvalidUIScreenHandle;
        _focusWidget    = kInvalidWidgetID;
        _pUI            = nullptr;
    }

    span<const utf8* const> UIAccessibilitySubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { UISubsystem::kSubsystemName };
        return kArrDependency;
    }

    void UIAccessibilitySubsystem::setBridge( unique_ptr<IUIAccessibilityBridge> bridge )
    {
        _bridge      = std::move( bridge );
        _focusScreen = kInvalidUIScreenHandle;
        _focusWidget = kInvalidWidgetID;
    }

    void UIAccessibilitySubsystem::announce( string_view text, UIAnnouncePriority priority )
    {
        const bool bListening = _bridge != nullptr && _bridge->isClientActive();
        if ( bListening && text.empty() == false )
            _bridge->announce( text, priority );
    }

    namespace
    {
        /** @brief 화면 하나의 접근성 노드를 스냅샷에 덧붙입니다(포커스 위젯을 알아 둔다). */
        void appendScreen( const UISubsystem& ui, const UIScreen& screen, UIAccessibilitySnapshot& inoutSnapshot )
        {
            // 포커스는 한 화면에만 있다. 노드 번호는 스냅샷 전체의 번호라 `appendTree` 가 정한 `_focusedNode` 가 그대로 쓰인다.
            const UIFocusManager& focus         = ui.getInputRouter().getFocusManager();
            const WidgetID        focusedWidget = focus.findFocusedTree() == &screen.getTree() ? focus.getFocusedWidget() : kInvalidWidgetID;
            UIAccessibilitySnapshot::appendTree( screen.getTree(), screen.getHandle().getValue(), focusedWidget, inoutSnapshot );
        }
    } // namespace

    void UIAccessibilitySubsystem::collectInteractiveScreens( const vector<unique_ptr<UIScreen>>& listScreen, vector<UIScreen*>& outListScreen )
    {
        outListScreen.clear();
        const uint32 floor = UIScreenStack::getInputBarrierIndex( listScreen );
        for ( uint32 index = static_cast<uint32>( listScreen.size() ); index > floor; --index )
        {
            UIScreen& screen = *listScreen[index - 1];
            if ( screen.receivesInput() )
                outListScreen.push_back( &screen );
        }
    }

    void UIAccessibilitySubsystem::populateSnapshot( const UISubsystem& ui, UIAccessibilitySnapshot& outSnapshot )
    {
        outSnapshot.clear();
        const vector<unique_ptr<UIScreen>>& listScreen = ui.getScreens();
        vector<UIScreen*>                   listInteractive;
        collectInteractiveScreens( listScreen, listInteractive );
        for ( const UIScreen* pScreen : listInteractive )
        {
            appendScreen( ui, *pScreen, outSnapshot );
        }
        // 오버레이(알림, 자막): 입력을 받지 않지만 읽을 글이다. 맨 뒤에 둔다.
        for ( size_t index = listScreen.size(); index > 0; --index )
        {
            const UIScreen& screen = *listScreen[index - 1];
            if ( screen.isClosing() == false && screen.receivesPointer() == false )
                appendScreen( ui, screen, outSnapshot );
        }
    }

    const UIAccessibilitySnapshot& UIAccessibilitySubsystem::getOrCreateSnapshot()
    {
        if ( _bSnapshotValid == false && _pUI != nullptr )
        {
            populateSnapshot( *_pUI, *_snapshot );
            _bSnapshotValid = SW_TRUE;
        }
        return *_snapshot;
    }

    void UIAccessibilitySubsystem::updateFocus( [[maybe_unused]] RealSeconds unscaledDeltaTime )
    {
        _bSnapshotValid = SW_FALSE; // 화면 · 위젯이 바뀌었을 수 있다 — 다음 물음에 새로 뽑는다
        if ( _bridge != nullptr )
            _bridge->onUIUpdated();
        const bool bListening = _bridge != nullptr && _bridge->isClientActive();
        if ( bListening == false )
        {
            // 붙지 않은 동안 바뀐 포커스는 다시 붙을 때 새로 알린다.
            _focusScreen = kInvalidUIScreenHandle;
            _focusWidget = kInvalidWidgetID;
            return;
        }
        const UIFocusManager& focus   = _pUI->getInputRouter().getFocusManager();
        const WidgetTree*     pTree   = focus.findFocusedTree();
        const UIScreen*       pScreen = pTree != nullptr ? pTree->getScreen() : nullptr;
        const UIScreenHandle  screen  = pScreen != nullptr ? pScreen->getHandle() : kInvalidUIScreenHandle;
        const WidgetID        widget  = pScreen != nullptr ? focus.getFocusedWidget() : kInvalidWidgetID;
        if ( screen == _focusScreen && widget == _focusWidget )
            return;
        const UIAccessibleFocus previous{ _focusScreen.getValue(), _focusWidget };
        _focusScreen = screen;
        _focusWidget = widget;
        _bridge->notifyFocusChanged( previous, UIAccessibleFocus{ screen.getValue(), widget } );
    }

    // 스크린 리더 — 알림이 이것으로 읽힌다.
    SW_ENGINE_SUBSYSTEM_SLOT( UIAccessibilitySubsystem );
    SW_ENGINE_SUBSYSTEM( UIAccessibilitySubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
