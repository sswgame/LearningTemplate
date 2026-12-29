#include "pch.h"

#include "Engine/UI/Overlay/UINotificationSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/UI/Accessibility/UIAccessibilitySubsystem.h"
#include "Engine/UI/Document/UIBindingDef.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct UINotificationSubsystemInternal
        {
            static constexpr utf8 kStackName[]   = "Stack";
            static constexpr utf8 kMessageName[] = "Message";
            static constexpr utf8 kCountName[]   = "Count";

            static const utf8* getTypeClass( UINotificationType type )
            {
                switch ( type )
                {
                    case UINotificationType::Info:
                        return "notification info";
                    case UINotificationType::Achievement:
                        return "notification achievement";
                    case UINotificationType::Warning:
                        return "notification warning";
                    case UINotificationType::Hint:
                        return "notification hint";
                }
                return "notification info";
            }

            /** @brief 올린 차례가 @p order 인 항목의 위젯 이름입니다. @p part 가 비면 항목 루트(`<번호>`), 아니면 `<번호>.<part>`(`Message`, `Count`)입니다. */
            static hashed_string getEntryWidgetName( uint64 order, string_view part = string_view{} )
            {
                const string root = to_string( order );
                return hashed_string( part.empty() ? root : UIDocumentCacheSubsystem::makePrefixedName( root, part ) );
            }
        };
    } // namespace

    UINotificationSubsystem::UINotificationSubsystem()
        : _notificationSink{ *this }
        , _visibleList{}
        , _queuedList{}
        , _fadingList{}
        , _pUI{ nullptr }
        , _updateSubscription{}
        , _nextOrder{ 0 }
        , _screen{}
    {
    }

    SubsystemInitResult UINotificationSubsystem::initializeSubsystem()
    {
        _pUI                = &engine::EngineScopeUtil::getSubsystem<UISubsystem>();
        _updateSubscription = _pUI->onUpdateAfterScreens().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &UINotificationSubsystem::update, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void UINotificationSubsystem::shutdownSubsystem()
    {
        _updateSubscription.reset();
        clear(); // 화면 스택이 아직 있다(이것이 먼저 내려간다) — 연 화면을 닫는다
        _pUI = nullptr;
    }

    span<const utf8* const> UINotificationSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kDependencies[] = { UISubsystem::kSubsystemName, UIDocumentCacheSubsystem::kSubsystemName, UIAccessibilitySubsystem::kSubsystemName };
        return kDependencies;
    }

    void UINotificationSubsystem::postNotification( const string& text, const Duration duration, const PlayerNotificationType type )
    {
        UINotificationDef notification{};
        notification._text     = text;
        notification._duration = duration;
        if ( type == PlayerNotificationType::Hint )
        {
            notification._type     = UINotificationType::Hint;
            notification._priority = 1; // 힌트는 지금 할 일이라 쌓인 알림보다 먼저
        }
        post( notification );
    }

    void UINotificationSubsystem::post( const UINotificationDef& desc )
    {
        if ( desc._text.empty() )
            return;
        if ( desc._bMergeSameText )
        {
            Entry* pSame = findSameText( desc._text );
            if ( pSame != nullptr )
            {
                ++pSame->_count;
                pSame->_remaining.start( pSame->_desc._duration );
                pSame->_desc._priority = desc._priority > pSame->_desc._priority ? desc._priority : pSame->_desc._priority;
                refreshEntry( *pSame );
                return;
            }
        }
        Entry entry{};
        entry._desc  = desc;
        entry._order = _nextOrder++;
        _queuedList.push_back( std::move( entry ) );
    }

    void UINotificationSubsystem::update( RealSeconds unscaledDeltaTime )
    {
        // 0) 사라지는 중인 항목: 페이드가 끝나면 위젯을 지운다.
        // 시간을 더하고 끝난 것의 뒤처리를 한 번 돈 뒤, 지우는 것은 `removeIf` 한 번이다(한 프레임에 여럿이 끝나도 뒤 원소를 한 번만 옮긴다).
        // 위젯을 지우거나 페이드를 거는 호출은 두 목록을 건드리지 않는다. 남은 순서는 그대로다(보이는 알림의 쌓는 순서).
        const auto isFadeDone = []( const FadingEntry& fading )
        { return fading._fade.isActive() == false; };
        for ( FadingEntry& fading : _fadingList )
        {
            (void)fading._fade.update( unscaledDeltaTime ); // 끝났는지는 isFadeDone 이 본다(removeIf 와 같은 판정)
            if ( isFadeDone( fading ) )
                removeEntryWidget( fading._widget );
        }
        VectorUtil::removeIf( _fadingList, isFadeDone );
        // 1) 보이는 알림의 시간: 끝난 것을 내린다(자리는 바로 비고, 위젯은 페이드 뒤에 지운다).
        const auto isTimeUp = []( const Entry& entry )
        { return entry._remaining.isActive() == false; };
        for ( Entry& entry : _visibleList )
        {
            (void)entry._remaining.update( unscaledDeltaTime ); // 0 초 알림도 한 번 보인 뒤 내리도록 끝남은 isTimeUp 이 본다
            if ( isTimeUp( entry ) )
                startFadeOut( entry ); // 페이드 목록에 더한다(위 순회는 이미 끝났다)
        }
        VectorUtil::removeIf( _visibleList, isTimeUp );
        // 2) 자리가 나면 기다리는 알림을 올린다. 우선순위가 큰 것이 먼저이고, 같으면 먼저 온 것이 먼저다.
        while ( _visibleList.size() < kMaxVisible && _queuedList.empty() == false )
        {
            size_t best = 0;
            for ( size_t index = 1; index < _queuedList.size(); ++index )
            {
                const Entry& candidate              = _queuedList[index];
                const Entry& current                = _queuedList[best];
                const bool   bEarlierAtSamePriority = candidate._desc._priority == current._desc._priority && candidate._order < current._order;
                if ( candidate._desc._priority > current._desc._priority || bEarlierAtSamePriority )
                    best = index;
            }
            Entry entry = std::move( _queuedList[best] );
            VectorUtil::removeAt( _queuedList, best );
            entry._remaining.start( entry._desc._duration );
            _visibleList.push_back( std::move( entry ) );
            showEntry( _visibleList.back() );
        }
        announceVisible();
        // 3) 보일 것이 없으면 화면을 닫는다(오버레이라 입력과 무관하며, 열고 닫는 비용은 알림 단위로 든다).
        const bool bIdleScreenOpen = _visibleList.empty() && _fadingList.empty() && _screen.isHeld();
        if ( bIdleScreenOpen )
            _screen.reset();
    }

    void UINotificationSubsystem::announceVisible()
    {
        UIScreen* pScreen = _screen.find();
        if ( pScreen == nullptr )
            return;
        for ( Entry& entry : _visibleList )
        {
            if ( entry._bAnnounced )
                continue;
            const TextWidget* pMessage = pScreen->getTree().findWidget<TextWidget>( UINotificationSubsystemInternal::getEntryWidgetName( entry._order, UINotificationSubsystemInternal::kMessageName ) );
            if ( pMessage == nullptr || pMessage->getDisplayText().empty() )
                continue; // 아직 배치 전이다 — 다음 갱신에 다시 본다
            const UIAnnouncePriority priority = entry._desc._type == UINotificationType::Warning ? UIAnnouncePriority::Assertive : UIAnnouncePriority::Polite;
            engine::EngineScopeUtil::getSubsystem<UIAccessibilitySubsystem>().announce( pMessage->getDisplayText(), priority );
            entry._bAnnounced = true;
        }
    }

    void UINotificationSubsystem::clear()
    {
        _visibleList.clear();
        _queuedList.clear();
        _fadingList.clear();
        _screen.reset();
    }

    void UINotificationSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            clear();
    }

    const utf8* UINotificationSubsystem::findGameInstanceStateName() const
    {
        return _visibleList.empty() && _queuedList.empty() && _fadingList.empty() ? nullptr : "notifications";
    }

    UINotificationSubsystem::Entry* UINotificationSubsystem::findSameText( const string& text )
    {
        for ( Entry& entry : _visibleList )
        {
            if ( entry._desc._text == text )
                return &entry;
        }
        return VectorUtil::findIf( _queuedList, [&]( Entry& entry )
        { return entry._desc._text == text; } );
    }

    void UINotificationSubsystem::showEntry( Entry& entry )
    {
        using Internal    = UINotificationSubsystemInternal;
        UIScreen* pScreen = _screen.getOrCreate( *_pUI, _pUI->getEngineDefaultAssets()._uiNotifications.get() );
        if ( pScreen == nullptr )
            return; // 문서를 열지 못했다. 오류는 한 번 남겼다
        PanelWidget* pStack = pScreen->getTree().findWidget<PanelWidget>( Internal::kStackName );
        if ( pStack == nullptr )
        {
            SW_LOG_ERROR_ID( "UINotificationSubsystem.NotificationDocumentNoPanel", "[UI] Notification document %# has no '%#' panel", _pUI->getEngineDefaultAssets()._uiNotifications.get().c_str(), Internal::kStackName );
            _screen.markFailed();
            return;
        }
        // 같은 조각을 항목마다 붙이므로 붙이기 전에 이름을 항목 번호로 가른다(붙은 뒤에는 "name is used twice" 경고가 난다).
        const hashed_string          rootName = UINotificationSubsystemInternal::getEntryWidgetName( entry._order );
        vector<UIBindingDef>         bindings;
        expected<unique_ptr<Widget>> built = engine::EngineScopeUtil::getSubsystem<UIDocumentCacheSubsystem>().instantiateFragment( _pUI->getEngineDefaultAssets()._uiNotificationEntry.get(), pStack->computeTreeDepth(),
                                                                                                                                    rootName.c_str(), bindings );
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UINotificationSubsystem.NotificationEntryFailed", "[UI] Notification entry failed: %#", built.error() );
            return;
        }
        unique_ptr<Widget> widget = std::move( *built );
        widget->setStyleClass( Internal::getTypeClass( entry._desc._type ) );
        widget->setName( rootName );
        entry._widget = widget->getID();
        widget->setOpacity( 0.0f ); // 페이드로 들어온다(움직임 줄이기이면 아래 트윈이 바로 1 을 쓴다)
        (void)pStack->addChild( std::move( widget ) );
        if ( pScreen->getAnimationPlayer().tween( entry._widget, "_opacity", "1", kFadeSeconds, BlendCurve::EaseOut ) == false )
        {
            Widget* pAdded = pScreen->getTree().findWidgetByID( entry._widget );
            if ( pAdded != nullptr )
                pAdded->setOpacity( 1.0f ); // 트윈을 걸지 못하면 보이지 않는 채로 남지 않게 한다
        }
        refreshEntry( entry );
    }

    void UINotificationSubsystem::refreshEntry( const Entry& entry )
    {
        using Internal = UINotificationSubsystemInternal;
        // 연 화면이 없으면 고칠 위젯도 없다 — 기동 전(`_pUI` 가 아직 없다)에 같은 글이 다시 와 합치기만 한 경우다(`announceVisible` 과 같은 기준).
        UIScreen* pScreen = _screen.find();
        Widget*   pEntry  = pScreen != nullptr ? pScreen->getTree().findWidgetByID( entry._widget ) : nullptr;
        if ( pEntry == nullptr )
            return; // 아직 기다리는 중이다
        TextWidget* pMessage = castTo<TextWidget>( pEntry->findDescendant( UINotificationSubsystemInternal::getEntryWidgetName( entry._order, Internal::kMessageName ) ) );
        if ( pMessage != nullptr )
            pMessage->setText( entry._desc._text );
        TextWidget* pCount = castTo<TextWidget>( pEntry->findDescendant( UINotificationSubsystemInternal::getEntryWidgetName( entry._order, Internal::kCountName ) ) );
        if ( pCount != nullptr )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "x%#", entry._count );
            pCount->setText( textBuilder.toString() );
            pCount->setVisibility( entry._count > 1 ? WidgetVisibility::Visible : WidgetVisibility::Collapsed );
        }
    }

    void UINotificationSubsystem::startFadeOut( const Entry& entry )
    {
        UIScreen* pScreen = _screen.find();
        Widget*   pWidget = pScreen != nullptr ? pScreen->getTree().findWidgetByID( entry._widget ) : nullptr;
        if ( pWidget == nullptr )
            return; // 위젯을 만들지 못했던 항목이다
        if ( gv_uiReduceMotion || pScreen->getAnimationPlayer().tween( entry._widget, "_opacity", "0", kFadeSeconds, BlendCurve::EaseIn ) == false )
        {
            removeEntryWidget( entry._widget );
            return;
        }
        FadingEntry fading{};
        fading._widget = entry._widget;
        fading._fade.start( kFadeSeconds );
        _fadingList.push_back( fading );
    }

    void UINotificationSubsystem::removeEntryWidget( const WidgetID& widget )
    {
        UIScreen*    pScreen = _screen.find();
        Widget*      pWidget = pScreen != nullptr ? pScreen->getTree().findWidgetByID( widget ) : nullptr;
        PanelWidget* pParent = pWidget != nullptr ? pWidget->getParent() : nullptr;
        if ( pParent != nullptr )
            (void)pParent->removeChild( pWidget ); // 부모에서 찾은 위젯이라 항상 제거된다
    }

    SW_ENGINE_SUBSYSTEM_SLOT( UINotificationSubsystem );
    SW_ENGINE_SUBSYSTEM( UINotificationSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        UINotificationSubsystem&    service  = scope.emplaceSubsystem<UINotificationSubsystem>();
        [[maybe_unused]] const bool bExposed = scope.exposeMember<IPlayerNotificationSink>( service, service.getPlayerNotificationSink() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
