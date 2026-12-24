#include "pch.h"

#include "Game/Framework/Client/Mark/MarkComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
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
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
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
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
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

    bool MarkComponent::markAhead( const string& kindName )
    {
        const optional<MarkKind> kind = tryParseEnum<MarkKind>( kindName.c_str() );
        if ( kind.has_value() == false || *kind == MarkKind::Count )
            return false;
        return placeAhead( *kind );
    }

    bool MarkComponent::placeAhead( MarkKind kind )
    {
        const optional<float3> position = findAimPoint();
        return position.has_value() && markAt( kind, *position );
    }

    optional<float3> MarkComponent::findAimPoint() const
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
                return hit._point;
        }
        const float4x4 world   = pScene->getWorldMatrix();
        const float3   forward = float3::transformVector( float3::Forward, world );
        const float3   flat{ forward._x, 0.0f, forward._z };
        const float3   direction = flat.getLengthSquared() > 0.0f ? flat.normalize() : float3::Forward;
        return world.getTranslation() + direction * _rules._reach;
    }

    bool MarkComponent::markAt( MarkKind kind, const float3& position )
    {
        const MarkResult result = _board.place( kind, position, _rules );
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
