#include "pch.h"

#include "Game/Framework/Client/Marker/HealthBarComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/UI/Layout/OverlayPanel.h"
#include "Engine/UI/Widgets/SliderWidget.h"
#include "Engine/UI/World/WidgetComponent.h"

#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    namespace
    {
        /** @brief @p current 를 @p target 쪽으로 옮깁니다. 속도가 0 이하면 바로 갑니다(지수 접근 — 프레임 속도에 덜 민감합니다). */
        float32 approach( float32 current, float32 target, float32 speed, float32 deltaTime )
        {
            if ( speed <= 0.0f )
                return target;
            return MathUtil::lerp( current, target, MathUtil::saturate( speed * deltaTime ) );
        }
    } // namespace
} // namespace sw

namespace sw
{
    HealthBarComponent::HealthBarComponent()
        : _spawnRatio{ 0.0f }
        , _bSpawnVisible{ SW_FALSE }
        , _bVisible{ SW_FALSE }
        , _bShowWhenHurt{ SW_FALSE }
        , _bHideWhenDead{ SW_FALSE }
        , _bWarnedNoWidgetComponent{ SW_FALSE }
        , _bRatioResyncPending{ SW_FALSE }
    {
    }

    SpawnStateReset HealthBarComponent::resetToSpawnState()
    {
        if ( hasBegunPlay() == false )
            return SpawnStateReset::Reset;
        _bVisible            = _bSpawnVisible;
        _bRatioResyncPending = true;
        resetRatio( readStartRatio() );
        return SpawnStateReset::Reset;
    }

    float32 HealthBarComponent::readStartRatio() const
    {
        const GameObject*    pOwner  = getOwner();
        const IHealthSource* pSource = pOwner != nullptr ? pOwner->findInterface<IHealthSource>() : nullptr;
        if ( pSource != nullptr && pSource->getHealthReading()._bHasHealth == SW_TRUE )
            return pSource->getHealthRatio();
        return _spawnRatio;
    }

    void HealthBarComponent::onBeginPlay()
    {
        Component::onBeginPlay();

        // 같은 오브젝트의 체력 원천이 있으면 그 비율에서 시작한다 — 원천보다 먼저 시작하든, 맞은 뒤에 붙든 같다. 원천이 없으면 저장된 칸이다.
        GameObject* pOwner = getOwner();
        _spawnRatio        = MathUtil::saturate( _hpRatio ); // 원천이 없을 때의 시작 비율(저장된 칸)
        _hpRatio           = MathUtil::saturate( readStartRatio() );
        _remainRatio       = _hpRatio;
        _targetRatio       = _hpRatio;
        _bSpawnVisible     = _bVisible;

        // 막대 위젯을 화면 마커에 넣는다(마커가 아직 UI 시스템에 묶이지 않았으면 묶일 때 붙는다). 끝날 때는 마커가 위젯을 지운다 — 다시 시작하면 다시 짓는다.
        WidgetComponent* pWidget            = findWidgetComponent();
        const bool       bWarnMissingWidget = pWidget == nullptr && pOwner != nullptr && _bWarnedNoWidgetComponent == false;
        if ( pWidget != nullptr && pWidget->getContent() == nullptr )
        {
            pWidget->setContent( createBarWidget() );
        }
        else if ( bWarnMissingWidget )
        {
            _bWarnedNoWidgetComponent = true;
            SW_LOG_WARNING_ID( "HealthBarComponent.HPBarNoWidgetComponent", "HP bar on '%#' has no WidgetComponent on its object - the bar is not drawn", pOwner->getName().c_str() );
        }
        refreshWidgets();
    }

    void HealthBarComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bRatioResyncPending )
        {
            // 풀에서 다시 켜진 첫 틱이다 — 꺼낸 쪽이 정한 지금 체력에서 흔적 없이 시작한다(갓 시작한 바와 같다).
            _bRatioResyncPending = false;
            resetRatio( readStartRatio() );
        }

        // 채움: 줄 때는 맞은 순간 줄고, 늘 때는 차오른다. 흔적: 채움보다 길면 채움까지 줄고, 짧아질 일은 없다(채움을 따라간다).
        const float32 previousHPRatio     = _hpRatio;
        const float32 previousRemainRatio = _remainRatio;
        if ( _targetRatio < _hpRatio )
            _hpRatio = _targetRatio;
        else
            _hpRatio = approach( _hpRatio, _targetRatio, _lerpSpeed, context.getDeltaTime().count() );
        if ( _remainRatio < _hpRatio )
            _remainRatio = _hpRatio;
        else
            _remainRatio = approach( _remainRatio, _hpRatio, _lerpSpeed, context.getDeltaTime().count() );

        // 비율이 그대로면(가득 찬 · 멈춘 바 대부분) 틱 뒤 큐에 일을 올리지 않는다. 보임 · 색 바꿈은 setVisible · onPropertyChanged 가 따로 올린다.
        if ( _hpRatio != previousHPRatio || _remainRatio != previousRemainRatio )
            scheduleRefresh();
    }

    void HealthBarComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( hasBegunPlay() )
            refreshWidgets();
    }

    void HealthBarComponent::onOwnerActiveInHierarchyChanged()
    {
        if ( hasBegunPlay() )
            refreshWidgets();
    }

    void HealthBarComponent::onHealthChanged( const HealthChangedEvent& event )
    {
        switch ( event._kind )
        {
            case HealthChangeKind::Reset:
            {
                resetRatio( event._ratio );
                break;
            }
            case HealthChangeKind::Changed:
            {
                if ( _bShowWhenHurt && event._ratio < _targetRatio )
                    setVisible( true );
                setTargetRatio( event._ratio );
                break;
            }
            case HealthChangeKind::Died:
            {
                // 쓰러짐도 줄어든 것이다 — 숨기지 않는 바는 한 방에 쓰러진 적에서도 보인다.
                setTargetRatio( event._ratio );
                if ( _bHideWhenDead )
                    setVisible( false );
                else if ( _bShowWhenHurt )
                    setVisible( true );
                break;
            }
        }
    }

    void HealthBarComponent::setTargetRatio( float32 ratio )
    {
        _targetRatio = MathUtil::saturate( ratio );
    }

    void HealthBarComponent::resetRatio( float32 ratio )
    {
        _targetRatio = MathUtil::saturate( ratio );
        _hpRatio     = _targetRatio;
        _remainRatio = _targetRatio;
        if ( hasBegunPlay() )
            scheduleRefresh();
    }

    void HealthBarComponent::setVisible( bool bVisible )
    {
        _bVisible = bVisible;
        if ( hasBegunPlay() )
            scheduleRefresh();
    }

    WidgetComponent* HealthBarComponent::findWidgetComponent() const
    {
        const GameObject* pOwner = getOwner();
        return pOwner != nullptr ? pOwner->getComponent<WidgetComponent>() : nullptr;
    }

    unique_ptr<Widget> HealthBarComponent::createBarWidget()
    {
        // 겹침 패널 — 자식이 패널 전체를 채운다. 아래가 흔적(바탕 포함), 위가 채움(바탕 없음). 마커는 클릭을 막지 않는다.
        unique_ptr<OverlayPanel> panel = sw::make_unique<OverlayPanel>();
        panel->setVisibility( WidgetVisibility::HitTestInvisible );
        for ( uint32 index = 0; index < 2; ++index )
        {
            unique_ptr<ProgressBarWidget> bar = sw::make_unique<ProgressBarWidget>();
            bar->setVisibility( WidgetVisibility::HitTestInvisible );
            (void)panel->addChild( std::move( bar ) );
        }
        return panel;
    }

    ProgressBarWidget* HealthBarComponent::findBar( uint32 index ) const
    {
        const WidgetComponent* pWidget = findWidgetComponent();
        const PanelWidget*     pPanel  = pWidget != nullptr ? castTo<PanelWidget>( pWidget->getContent() ) : nullptr;
        if ( pPanel == nullptr || index >= pPanel->getChildCount() )
            return nullptr;
        return castTo<ProgressBarWidget>( pPanel->getChild( index ) );
    }

    void HealthBarComponent::scheduleRefresh()
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = ( pOwner != nullptr ) ? pOwner->getManager() : nullptr;
        if ( pManager == nullptr )
            return;
        // 핸들로 다시 찾는다 — 그 사이 지워졌으면(구조 변경 큐가 먼저 돈다) 아무것도 하지 않는다.
        const TComponentHandle<HealthBarComponent> handle{ this };
        pManager->executeOrDeferPostTickOnScene( [handle]( GameObjectManager& sceneManager )
        {
            HealthBarComponent* pResolved = sceneManager.resolveComponent( handle );
            if ( pResolved != nullptr )
                pResolved->refreshWidgets();
        } );
    }

    void HealthBarComponent::refreshWidgets()
    {
        WidgetComponent* pWidget = findWidgetComponent();
        if ( pWidget == nullptr )
            return;
        pWidget->setHidden( ( _bVisible && isActive() ) == false );
        ProgressBarWidget* pTrail = findBar( kTrailBarIndex );
        ProgressBarWidget* pFill  = findBar( kFillBarIndex );
        if ( pTrail == nullptr || pFill == nullptr )
            return;
        const float32 fillEnd = MathUtil::saturate( _hpRatio );
        pTrail->setPercent( MathUtil::max( fillEnd, MathUtil::saturate( _remainRatio ) ) );
        // UI 는 감마 공간이라 적은 sRGB 그대로 넘긴다.
        pTrail->setFillColor( _trailColor.toEncoded() );
        pTrail->setBackgroundColor( _backgroundColor.toEncoded() );
        pFill->setPercent( fillEnd );
        pFill->setFillColor( _fillColor.toEncoded() );
        pFill->setBackgroundColor( float4{} );
    }

    void HealthBarComponent::HealthListenerPort::onHealthChanged( const HealthChangedEvent& event )
    {
        getPortOwner<HealthBarComponent>( *this, offsetof( HealthBarComponent, _healthListenerPort ) ).onHealthChanged( event );
    }
} // namespace sw
