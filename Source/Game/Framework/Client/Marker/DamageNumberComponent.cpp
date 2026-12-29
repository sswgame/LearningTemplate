#include "pch.h"

#include "Game/Framework/Client/Marker/DamageNumberComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/World/WidgetComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Character/Combat/Damage/Interface/IDamageNumberSink.h"
#include "Game/Framework/Runtime/World/Lifetime/LifeSpanUtil.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    DamageNumberComponent::DamageNumberComponent( GameObject& owner )
        : Component{ owner }
        , _bWarnedNoWidgetComponent{ SW_FALSE }
    {
    }

    void DamageNumberComponent::onBeginPlay()
    {
        Component::onBeginPlay();

        // 흐른 수명은 처음으로 되돌리지 않는다 — 떠 있는 동안 상태를 다시 읽은 숫자(플레이 중 되돌리기 · 핫 리로드)가 수명을 다시 시작하지 않게.
        // 새로 만든 숫자는 0 이다. 알파는 흐른 수명에서 다시 구한다.
        _currentLife = MathUtil::max( _currentLife, 0.0f );
        _alpha       = computeAlpha();

        // 글 위젯을 화면 마커에 넣는다. 끝날 때는 마커가 위젯을 지운다 — 다시 시작하면 다시 짓는다.
        WidgetComponent* pWidget            = getOwner().getComponent<WidgetComponent>();
        const bool       bWarnMissingWidget = pWidget == nullptr && _bWarnedNoWidgetComponent == false;
        if ( pWidget != nullptr && pWidget->getContent() == nullptr )
        {
            unique_ptr<TextWidget> text = sw::make_unique<TextWidget>();
            text->setStyleClass( kStyleClass );
            text->setVisibility( WidgetVisibility::HitTestInvisible );
            pWidget->setContent( std::move( text ) );
        }
        else if ( bWarnMissingWidget )
        {
            _bWarnedNoWidgetComponent = true;
            SW_LOG_WARNING_ID( "DamageNumberComponent.DamageNumberNoWidgetComponent", "Damage number on '%#' has no WidgetComponent on its object - the number is not drawn", getOwner().getName().c_str() );
        }
        refreshWidget();
    }

    void DamageNumberComponent::onTick( TickContext& context )
    {
        Component::onTick( context );

        const bool bExpired = LifeSpanUtil::advance( _currentLife, _lifeTime, context.getDeltaTime().count() );
        if ( _lifeTime > Duration::zero() )
        {
            _alpha            = computeAlpha();
            GameObject& owner = getOwner();

            if ( bExpired )
            {
                // 병렬 틱은 삭제 표시를 세우지 않는다(남의 조회가 스레드 순서에 달린다) — 같은 프레임의 틱 뒤에 지운다.
                context.deferPostTickOnComponent( *this, []( DamageNumberComponent& number, GameObjectManager& manager )
                { manager.destroyGameObject( &number.getOwner() ); } );
                return;
            }

            SceneComponent* pSceneComp = owner.getPrimarySceneComponent();
            if ( pSceneComp != nullptr )
            {
                // 위로 떠오른다 — 월드 위다(돌아가거나 커진 부모 아래에서도). 마커가 이 점을 따라간다.
                float3 worldPosition = pSceneComp->getWorldPosition();
                worldPosition._y += _floatSpeed * context.getDeltaTime().count();
                pSceneComp->setWorldPosition( worldPosition );
            }
        }
        scheduleRefresh();
    }

    void DamageNumberComponent::onPropertyChanged( PropertyName propertyName )
    {
        Component::onPropertyChanged( propertyName );
        if ( hasBegunPlay() )
            refreshWidget();
    }

    void DamageNumberComponent::onOwnerActiveInHierarchyChanged()
    {
        if ( hasBegunPlay() )
            refreshWidget();
    }

    void DamageNumberComponent::setDamageValue( int32 value )
    {
        _damageValue = value;
        if ( hasBegunPlay() )
            scheduleRefresh();
    }

    void DamageNumberComponent::spawnNumber( const GameObjectManager& manager, const float3& position, int32 value )
    {
        manager.executeOrDeferPostTickOnScene( [position, value]( GameObjectManager& sceneManager )
        {
            GameObject* pNumber = sceneManager.createGameObject( hashed_string( "DamageNumber" ) );
            if ( pNumber == nullptr )
                return;
            pNumber->setTransient( true ); // 잠깐 떠오르는 표시다 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
            SceneComponent* pNumberRoot = pNumber->addComponent<SceneComponent>();
            if ( pNumberRoot != nullptr )
                pNumberRoot->setWorldPosition( position );
            // 숫자 가운데가 그 점에 온다.
            WidgetComponent* pMarker = pNumber->addComponent<WidgetComponent>();
            if ( pMarker != nullptr )
                pMarker->setPivot( float2{ 0.5f, 0.5f } );
            DamageNumberComponent* pNumberUI = pNumber->addComponent<DamageNumberComponent>();
            if ( pNumberUI == nullptr )
                return;
            pNumberUI->setDamageValue( value );
        } );
    }

    void DamageNumberComponent::setColor( const SRGBColor& color )
    {
        _color = color;
        if ( hasBegunPlay() )
            scheduleRefresh();
    }

    float32 DamageNumberComponent::computeAlpha() const
    {
        return LifeSpanUtil::computeFade( _currentLife, _lifeTime );
    }

    void DamageNumberComponent::scheduleRefresh()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( DamageNumberComponent& number )
        { number.refreshWidget(); } );
    }

    void DamageNumberComponent::refreshWidget()
    {
        WidgetComponent* pWidget = getOwner().getComponent<WidgetComponent>();
        if ( pWidget == nullptr )
            return;
        pWidget->setHidden( isActiveInHierarchy() == false );
        TextWidget* pText = TypeCastUtil::castTo<TextWidget>( pWidget->getContent() );
        if ( pText == nullptr )
            return;
        pText->setText( to_string( _damageValue ) );
        pText->setColor( float4{ _color._r, _color._g, _color._b, 1.0f } ); // UI 는 감마 공간이라 적은 sRGB 그대로 넘긴다
        pText->setOpacity( MathUtil::saturate( _color._a * _alpha ) );
    }

    /**
     * @class DamageNumberSpawner
     * @brief 게임 코드의 피해 숫자 창구(`IDamageNumberSink`)를 이 컴포넌트로 잇는 클라이언트 쪽 모듈 창구입니다(`SW_MODULE_PROVIDER`). 상태가 없다.
     * @details 이름 해시가 함수 서명 글이라 익명 이름공간이 아닌 `sw` 에 둔다. 전용 서버는 이 소스를 짓지 않아 창구가 없다.
     */
    class DamageNumberSpawner final : public IDamageNumberSink
    {
    public:
        static constexpr const utf8* kModuleProviderName = "DamageNumberSpawner";

        void spawnDamageNumber( const GameObjectManager& manager, const float3& position, int32 value ) override { DamageNumberComponent::spawnNumber( manager, position, value ); }
    };

    SW_MODULE_PROVIDER( Engine, DamageNumberSpawner, IDamageNumberSink );
} // namespace sw
