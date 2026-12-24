#include "pch.h"

#include "Game/Framework/Client/Mark/MarkComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/HUD/MinimapMarkerComponent.h"
#include "Game/Framework/Client/Marker/ObjectiveMarkerComponent.h"
#include "Game/Framework/Client/Wheel/RadialMenuScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct MarkComponentInternal
        {
            static constexpr float4 kEnemyColor{ 0.95f, 0.2f, 0.2f, 1.0f };
            static constexpr float4 kDangerColor{ 1.0f, 0.6f, 0.1f, 1.0f };
            static constexpr float4 kMoveColor{ 0.3f, 0.6f, 1.0f, 1.0f };
            static constexpr float4 kHelpColor{ 0.3f, 0.9f, 0.4f, 1.0f };
            static constexpr float4 kItemColor{ 0.9f, 0.8f, 0.3f, 1.0f };

            static float4 getColor( MarkKind kind )
            {
                switch ( kind )
                {
                    case MarkKind::Enemy:
                    {
                        return kEnemyColor;
                    }
                    case MarkKind::Danger:
                    {
                        return kDangerColor;
                    }
                    case MarkKind::Move:
                    {
                        return kMoveColor;
                    }
                    case MarkKind::Item:
                    {
                        return kItemColor;
                    }
                    case MarkKind::Help:
                    case MarkKind::Count:
                    {
                        break;
                    }
                }
                return kHelpColor;
            }
        };
    } // namespace

    MarkComponent::MarkComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
        , _wheelIndex{}
        , _pingIndex{}
        , _board{}
        , _listMarker{}
        , _bSpotting{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( true );
    }

    MarkComponent::~MarkComponent() = default;

    void MarkComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _wheelButton.empty() == false )
            _wheelIndex = PawnComponent::findOwnerButton( *this, _wheelButton );
        if ( _pingButton.empty() == false )
            _pingIndex = PawnComponent::findOwnerButton( *this, _pingButton );
        if ( _spotButton.empty() == false )
            _spotIndex = PawnComponent::findOwnerButton( *this, _spotButton );
    }

    void MarkComponent::onEndPlay()
    {
        _screen                           = UIOwnedScreen{};
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
            destroyMarkers( *pManager );
        Component::onEndPlay();
    }

    void MarkComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _board.advance( context.getDeltaTime() ) )
            syncMarkers();
        if ( VectorUtil::findIf( _board.getMarks(), []( const Mark& mark )
        { return mark._target.isValid(); } ) != nullptr )
        {
            // 남의 오브젝트를 읽고 마커를 옮기는 일은 틱 뒤에서 한다.
            context.deferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& manager )
            { component.followTargets( manager ); } );
        }
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        const bool bHeld = pPawn->isButtonDown( _spotIndex );
        if ( bHeld || isSpotting() )
        {
            context.deferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& )
            { component.applySpot(); } );
        }
        const bool bPressed = pPawn->wasButtonTriggered( _wheelIndex ) || pPawn->wasButtonTriggered( _pingIndex );
        if ( bPressed == false )
            return;
        // 화면을 열고 광선을 쏘는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& )
        { component.applyInput(); } );
    }

    void MarkComponent::applyInput()
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        if ( pPawn->wasButtonTriggered( _wheelIndex ) )
            (void)openMarkWheel();
        if ( pPawn->wasButtonTriggered( _pingIndex ) )
            (void)placeAhead( MarkKind::Move );
    }

    void MarkComponent::applySpot()
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        const bool                 bHeld = pPawn != nullptr && pPawn->isButtonDown( _spotIndex );
        if ( bHeld != isSpotting() )
        {
            _bSpotting                                = bHeld ? SW_TRUE : SW_FALSE;
            FirstPersonCameraComponent* const pCamera = getOwner().getComponent<FirstPersonCameraComponent>();
            if ( pCamera != nullptr )
                pCamera->setMagnification( bHeld ? _spotMagnification : 1.0f );
        }
        if ( bHeld == false )
            return;
        GameObjectHandle       target;
        const optional<float3> position = findAimPoint( target );
        const bool             bNothing = position.has_value() == false || target.isValid() == false;
        // 같은 대상을 다시 세우면 거두므로(핑의 토글) 이미 단 적은 건너뛴다.
        if ( bNothing || hasTargetMark( target ) )
            return;
        (void)markAt( MarkKind::Enemy, *position, target ); // 도배 제한이면 다음 틱에 다시 본다
    }

    bool MarkComponent::hasTargetMark( const GameObjectHandle& target ) const
    {
        return VectorUtil::findIf( _board.getMarks(), [target]( const Mark& mark )
        { return mark._target == target; } ) != nullptr;
    }

    bool MarkComponent::markAhead( const string& kindName )
    {
        const optional<MarkKind> kind = tryParseEnum<MarkKind>( kindName.c_str() );
        if ( kind.has_value() == false || *kind == MarkKind::Count )
            return false;
        return placeAhead( *kind );
    }

    bool MarkComponent::placeAhead( MarkKind kind )
    {
        GameObjectHandle       target;
        const optional<float3> position = findAimPoint( target );
        const GameObjectHandle tagged   = kind == MarkKind::Enemy ? target : GameObjectHandle{};
        return position.has_value() && markAt( kind, *position, tagged );
    }

    void MarkComponent::followTargets( GameObjectManager& manager )
    {
        bool bRemoved = false;
        for ( size_t index = _board.getMarks().size(); index > 0; --index )
        {
            const GameObjectHandle target = _board.getMarks()[index - 1]._target;
            if ( target.isValid() == false )
                continue;
            const GameObject* const     pTarget  = manager.resolveGameObject( target );
            const SceneComponent* const pRoot    = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
            const optional<float3>      position = pRoot != nullptr ? optional<float3>{ pRoot->getWorldPosition() } : nullopt;
            if ( _board.updateTargetPosition( index - 1, position ) )
            {
                bRemoved = true;
                continue;
            }
            GameObject* const     pMarker = index - 1 < _listMarker.size() ? manager.resolveGameObject( _listMarker[index - 1] ) : nullptr;
            SceneComponent* const pScene  = pMarker != nullptr ? pMarker->getPrimarySceneComponent() : nullptr;
            if ( pScene != nullptr )
                pScene->setWorldPosition( *position );
        }
        if ( bRemoved )
            rebuildMarkers( manager );
    }

    optional<float3> MarkComponent::findAimPoint( GameObjectHandle& outTarget ) const
    {
        const GameObjectManager* const pManager = findManager();
        const SceneComponent* const    pScene   = findOwnerScene();
        const bool                     bInScene = pManager != nullptr && pScene != nullptr;
        if ( bInScene == false )
            return nullopt;
        // 화면 가운데(게임 카메라의 시선)가 닿는 자리. 닿는 것이 없으면 캐릭터 앞 `_reach`.
        const CameraComponent* const pCamera = pManager->getCameraRegistry().selectCamera( CameraRole::Game );
        if ( pCamera != nullptr )
        {
            const float3                   eye = pCamera->getCameraPosition();
            const ScenePhysicsRaycastQuery query{ *pManager };
            WorldRayHit                    hit;
            if ( query.raycast( eye, eye + pCamera->getCameraForward() * _rules._aimDistance, getOwner().getObjectID(), hit ) )
            {
                const GameObject* const pHit = pManager->findGameObjectByID( hit._objectID );
                if ( pHit != nullptr )
                {
                    const bool bFighter  = pHit->getComponent<AbilitySystemComponent>() != nullptr;
                    const bool bHittable = pHit->findInterface<IHittable>() != nullptr;
                    if ( bFighter || bHittable )
                        outTarget = pHit->getHandle();
                }
                return hit._point;
            }
        }
        const float4x4 world   = pScene->getWorldMatrix();
        const float3   forward = float3::transformVector( float3::Forward, world );
        const float3   flat{ forward._x, 0.0f, forward._z };
        const float3   direction = flat.getLengthSquared() > 0.0f ? flat.normalize() : float3::Forward;
        return world.getTranslation() + direction * _rules._reach;
    }

    bool MarkComponent::markAt( MarkKind kind, const float3& position, const GameObjectHandle& target )
    {
        const MarkResult result = _board.place( kind, position, _rules, target );
        if ( result == MarkResult::TooSoon )
            return false;
        syncMarkers();
        return true;
    }

    bool MarkComponent::openMarkWheel()
    {
        UISubsystem* const pUI = game::findSubsystem<UISubsystem>();
        if ( pUI == nullptr || _screen.find() != nullptr )
            return false;
        vector<string> listLabel;
        for ( int32 index = 0; index < static_cast<int32>( MarkKind::Count ); ++index )
        {
            listLabel.push_back( string( getEnumName( static_cast<MarkKind>( index ) ) ) );
        }
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RadialMenuScreen::SelectDelegate onSelect = SW_DELEGATE_METHOD( RadialMenuScreen::SelectDelegate, &MarkComponent::selectKind, this );

        _screen = UIOwnedScreen( *pUI, RadialMenuScreen::open( *pUI, _wheelDocument.path(), listLabel, onSelect ) );
        return _screen.isHeld();
    }

    void MarkComponent::selectKind( int32 index )
    {
        if ( 0 <= index && index < static_cast<int32>( MarkKind::Count ) )
            (void)placeAhead( static_cast<MarkKind>( index ) );
    }

    string MarkComponent::describeKinds() const
    {
        StringBuilder<constant::buffer::kMax256> builder;
        for ( const Mark& mark : _board.getMarks() )
        {
            builder.appendFormat( "%#%#", builder.view().empty() ? "" : ",", getEnumName( mark._kind ) );
        }
        return builder.view().empty() ? string( "-" ) : string( builder.view() );
    }

    void MarkComponent::syncMarkers()
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& manager )
        { component.rebuildMarkers( manager ); } );
    }

    void MarkComponent::destroyMarkers( GameObjectManager& manager )
    {
        for ( const GameObjectHandle handle : _listMarker )
        {
            manager.destroyGameObject( handle );
        }
        _listMarker.clear();
    }

    void MarkComponent::rebuildMarkers( GameObjectManager& manager )
    {
        destroyMarkers( manager );
        for ( const Mark& mark : _board.getMarks() )
        {
            GameObject* const pObject = manager.createGameObject( hashed_string( "PingMark" ) );
            if ( pObject == nullptr )
                continue;
            pObject->setTransient( true ); // 잠깐 있는 표시라 세이브 · 상태 해시에 넣지 않는다
            SceneComponent* const pRoot = pObject->addComponent<SceneComponent>();
            if ( pRoot != nullptr )
                pRoot->setWorldPosition( mark._position );
            const float4                  color = MarkComponentInternal::getColor( mark._kind );
            MinimapMarkerComponent* const pDot  = pObject->addComponent<MinimapMarkerComponent>();
            if ( pDot != nullptr )
                pDot->setStyle( color, true );
            // 화면 표시: 이름 · 거리(m), 화면 밖이면 가장자리 화살표.
            ObjectiveMarkerComponent* const pLabel = pObject->addComponent<ObjectiveMarkerComponent>();
            if ( pLabel != nullptr )
            {
                pLabel->setArrowColor( SRGBColor{ color._x, color._y, color._z, color._w } );
                pLabel->setLabel( getEnumName( mark._kind ) );
            }
            _listMarker.push_back( pObject->getHandle() );
        }
    }
} // namespace sw
