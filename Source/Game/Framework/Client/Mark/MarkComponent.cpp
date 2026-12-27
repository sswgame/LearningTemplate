#include "pch.h"

#include "Game/Framework/Client/Mark/MarkComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/Color.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/OcclusionSilhouetteComponent.h"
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
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"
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

            static float4 getColor( PingKind kind )
            {
                switch ( kind )
                {
                    case PingKind::Enemy:
                    {
                        return kEnemyColor;
                    }
                    case PingKind::Danger:
                    {
                        return kDangerColor;
                    }
                    case PingKind::Move:
                    {
                        return kMoveColor;
                    }
                    case PingKind::Item:
                    {
                        return kItemColor;
                    }
                    case PingKind::Help:
                    case PingKind::Count:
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
        , _spotIndex{}
        , _wheelIndex{}
        , _pingIndex{}
        , _board{}
        , _sentBoard{}
        , _listMarker{}
        , _listOutlined{}
        , _listTeamMark{}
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
        {
            destroyMarkers( *pManager );
            CoopGroupComponent* const pGroup = CoopGroupComponent::find( *pManager );
            if ( pGroup != nullptr && _board.getMarks().empty() == false )
                pGroup->setHostMarks( {} );
        }
        Component::onEndPlay();
    }

    void MarkComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _board.advance( context.getDeltaTime() ) )
            syncMarkers();
        (void)_sentBoard.advance( context.getDeltaTime() ); // 그리지 않는 목록이라 만료돼도 할 일이 없다
        // 협동 파티의 표식은 남의 컴포넌트를 읽으므로 틱 뒤에서 견준다
        context.deferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& manager )
        { component.refreshTeamMarks( manager ); } );
        const bool bFollowsOwn  = VectorUtil::findIf( _board.getMarks(), []( const Mark& mark )
        { return mark._target.isValid(); } ) != nullptr;
        const bool bFollowsTeam = VectorUtil::findIf( _listTeamMark, []( const CoopPing& mark )
        { return mark._target.isValid(); } ) != nullptr;
        if ( bFollowsOwn || bFollowsTeam )
        {
            // 남의 오브젝트를 읽고 마커를 옮기는 일은 틱 뒤에서 한다.
            context.deferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& manager )
            { component.followTargets( manager ); } );
        }
        if ( isSpotHeld() || isSpotting() )
        {
            context.deferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& )
            { component.applySpot(); } );
        }
        const bool bPressed = wasPressed( _wheelIndex, _wheelButton ) || wasPressed( _pingIndex, _pingButton );
        if ( bPressed == false )
            return;
        // 화면을 열고 광선을 쏘는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( MarkComponent& component, GameObjectManager& )
        { component.applyInput(); } );
    }

    void MarkComponent::applyInput()
    {
        if ( wasPressed( _wheelIndex, _wheelButton ) )
            (void)openMarkWheel();
        if ( wasPressed( _pingIndex, _pingButton ) )
            (void)pingAhead();
    }

    bool MarkComponent::pingAhead()
    {
        // 상황 핑(에이펙스): 단추 하나의 뜻을 조준한 것이 정한다. 아군이 아닌 전투원이면 적 지목, 아니면 이동
        GameObjectHandle               target;
        const optional<float3>         position = findAimPoint( target );
        const GameObjectManager* const pManager = findManager();
        const GameObject* const        pTarget  = pManager != nullptr && target.isValid() ? pManager->resolveGameObject( target ) : nullptr;
        const bool                     bEnemy   = pTarget != nullptr && CoopGroupComponent::isAlly( getOwner(), *pTarget ) == false;
        return position.has_value() && markAt( bEnemy ? PingKind::Enemy : PingKind::Move, *position, bEnemy ? target : GameObjectHandle{} );
    }

    bool MarkComponent::isSpotHeld() const
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        return pPawn != nullptr && pPawn->isButtonDown( _spotIndex );
    }

    void MarkComponent::applySpot()
    {
        const bool bHeld = isSpotHeld();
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
        (void)markAt( PingKind::Enemy, *position, target ); // 도배 제한이면 다음 틱에 다시 본다
    }

    bool MarkComponent::hasTargetMark( const GameObjectHandle& target ) const
    {
        const auto isTarget = [target]( const Mark& mark )
        { return mark._target == target; };
        return VectorUtil::findIf( _board.getMarks(), isTarget ) != nullptr || VectorUtil::findIf( _sentBoard.getMarks(), isTarget ) != nullptr;
    }

    bool MarkComponent::wasPressed( optional<int32> button, const hashed_string& action ) const
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr )
            return pPawn->wasButtonTriggered( std::move( button ) );
        // 폰이 없는 오브젝트(걷는 캐릭터가 없는 협동 맵의 공유 상태)는 이 기계의 입력 맵을 읽는다. UI 가 먹은 입력은 거른다
        const InputSubsystem* const pInput = action.empty() ? nullptr : game::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
            return false;
        return GameInputView( pInput->getInputMap(), game::findSubsystem<IInputCaptureQuery>() ).wasActionTriggered( action );
    }

    void MarkComponent::refreshTeamMarks( GameObjectManager& manager )
    {
        CoopGroupComponent* const pGroup = CoopGroupComponent::find( manager );
        // 이 기계의 표식은 협동 파티의 다른 사람에게 보낼 목록으로 넘긴다(클라이언트의 `_board` 는 비어 있다 — 요청은 `_sentBoard` 에 든다).
        // shortcut: 협동 월드의 MarkComponent 는 하나라고 본다, 둘 이상 두는 맵이 생기면 주인별로 넘긴다
        if ( pGroup != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, manager ) )
        {
            vector<CoopPing> listOwn;
            for ( const Mark& mark : _board.getMarks() )
            {
                listOwn.push_back( CoopPing{ mark._position, mark._kind, mark._target } );
            }
            pGroup->setHostMarks( std::move( listOwn ) );
        }
        vector<CoopPing> listMark = pGroup != nullptr ? pGroup->collectVisibleMarks() : vector<CoopPing>{};
        if ( listMark == _listTeamMark )
            return;
        _listTeamMark = std::move( listMark );
        rebuildMarkers( manager );
    }

    bool MarkComponent::markAhead( const string& kindName )
    {
        const optional<PingKind> kind = tryParseEnum<PingKind>( kindName.c_str() );
        if ( kind.has_value() == false || *kind == PingKind::Count )
            return false;
        return placeAhead( *kind );
    }

    bool MarkComponent::placeAhead( PingKind kind )
    {
        GameObjectHandle       target;
        const optional<float3> position = findAimPoint( target );
        const GameObjectHandle tagged   = kind == PingKind::Enemy ? target : GameObjectHandle{};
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
        {
            rebuildMarkers( manager );
            return;
        }
        // 팀 표식의 마커는 자기 표식 뒤에 있다(`rebuildMarkers`)
        for ( size_t index = 0; index < _listTeamMark.size(); ++index )
        {
            const GameObjectHandle      target  = _listTeamMark[index]._target;
            const GameObject* const     pTarget = target.isValid() ? manager.resolveGameObject( target ) : nullptr;
            const SceneComponent* const pRoot   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
            const size_t                slot    = _board.getMarks().size() + index;
            GameObject* const           pMarker = slot < _listMarker.size() ? manager.resolveGameObject( _listMarker[slot] ) : nullptr;
            SceneComponent* const       pScene  = pMarker != nullptr ? pMarker->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr && pScene != nullptr )
                pScene->setWorldPosition( pRoot->getWorldPosition() );
        }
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
                if ( pHit != nullptr && CoopGroupComponent::canTag( *pHit ) )
                    outTarget = pHit->getHandle();
                return hit._point;
            }
        }
        const float4x4 world   = pScene->getWorldMatrix();
        const float3   forward = float3::transformVector( float3::Forward, world );
        const float3   flat{ forward._x, 0.0f, forward._z };
        const float3   direction = flat.getLengthSquared() > 0.0f ? flat.normalized() : float3::Forward;
        return world.getTranslation() + direction * _rules._reach;
    }

    bool MarkComponent::markAt( PingKind kind, const float3& position, const GameObjectHandle& target )
    {
        // 협동 파티의 클라이언트는 서버에 청하고, 돌아온 팀 표식을 그린다. 서버(리슨 서버의 호스트)는 제 보드를 팀에 넘기고 제 동료에게 명령한다
        const GameObjectManager* const pManager = findManager();
        CoopGroupComponent* const      pGroup   = pManager != nullptr ? CoopGroupComponent::find( *pManager ) : nullptr;
        const bool                     bClient  = pGroup != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) == false;
        // 클라이언트도 서버 규칙으로 보드에 먼저 적는다: 서버가 버릴 요청은 보내지 않고, 쌍안경 · 발견 표시가 매 틱 다시 청해 거두지 않는다.
        PingBoard&       board  = bClient ? _sentBoard : _board;
        const MarkRules& rules  = bClient ? pGroup->getMarkRules() : _rules;
        const MarkResult result = board.place( kind, position, rules, target );
        if ( result == MarkResult::TooSoon )
            return false;
        if ( bClient )
        {
            pGroup->submitMark( kind, position, target );
            return true;
        }
        if ( pGroup != nullptr && result == MarkResult::Placed )
            pGroup->commandHostParty( kind, position, target );
        syncMarkers();
        return true;
    }

    bool MarkComponent::openMarkWheel()
    {
        UISubsystem* const pUI = game::findSubsystem<UISubsystem>();
        if ( pUI == nullptr || _screen.find() != nullptr )
            return false;
        vector<string> listLabel;
        for ( int32 index = 0; index < static_cast<int32>( PingKind::Count ); ++index )
        {
            listLabel.push_back( string( getEnumName( static_cast<PingKind>( index ) ) ) );
        }
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RadialMenuScreen::SelectDelegate onSelect = SW_DELEGATE_METHOD( RadialMenuScreen::SelectDelegate, &MarkComponent::selectKind, this );

        _screen = UIOwnedScreen( *pUI, RadialMenuScreen::open( *pUI, _wheelDocument.path(), listLabel, onSelect ) );
        return _screen.isHeld();
    }

    void MarkComponent::selectKind( int32 index )
    {
        if ( 0 <= index && index < static_cast<int32>( PingKind::Count ) )
            (void)placeAhead( static_cast<PingKind>( index ) );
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
        for ( const GameObjectHandle handle : _listOutlined )
        {
            const GameObject* const pTarget = manager.resolveGameObject( handle );
            if ( pTarget == nullptr )
                continue;
            // 대상이 제 실루엣을 가졌으면 그 값으로 돌려놓는다
            const OcclusionSilhouetteComponent* const pOwn     = pTarget->getComponent<OcclusionSilhouetteComponent>();
            const InstanceHighlight                   restored = pOwn != nullptr ? pOwn->makeHighlight() : InstanceHighlight{};
            pTarget->forEachComponentOfType<MeshComponent>( [&restored]( MeshComponent* pMesh )
            { pMesh->setSilhouette( restored ); } );
        }
        _listOutlined.clear();
        for ( const GameObjectHandle handle : _listMarker )
        {
            manager.destroyGameObject( handle );
        }
        _listMarker.clear();
    }

    void MarkComponent::rebuildMarkers( GameObjectManager& manager )
    {
        destroyMarkers( manager );
        // `followTargets` 가 번호로 짝짓으므로 자기 표식을 먼저 둔다
        for ( const Mark& mark : _board.getMarks() )
        {
            createMarker( manager, mark._kind, mark._position );
            outlineTarget( manager, mark._kind, mark._target );
        }
        for ( const CoopPing& mark : _listTeamMark )
        {
            // 대상이 있으면 보낸 때의 자리가 아니라 대상의 지금 자리에 선다
            const GameObject* const     pTarget = mark._target.isValid() ? manager.resolveGameObject( mark._target ) : nullptr;
            const SceneComponent* const pRoot   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
            createMarker( manager, mark._kind, pRoot != nullptr ? pRoot->getWorldPosition() : mark._position );
            outlineTarget( manager, mark._kind, mark._target );
        }
    }

    void MarkComponent::createMarker( GameObjectManager& manager, PingKind kind, const float3& position )
    {
        GameObject* const pObject = manager.createGameObject( hashed_string( "PingMark" ) );
        if ( pObject == nullptr )
            return;
        pObject->setTransient( true ); // 잠깐 있는 표시라 세이브 · 상태 해시에 넣지 않는다
        SceneComponent* const pRoot = pObject->addComponent<SceneComponent>();
        if ( pRoot != nullptr )
            pRoot->setWorldPosition( position );
        const float4                  color = MarkComponentInternal::getColor( kind );
        MinimapMarkerComponent* const pDot  = pObject->addComponent<MinimapMarkerComponent>();
        if ( pDot != nullptr )
            pDot->setStyle( color, true );
        // 화면 표시: 이름 · 거리(m), 화면 밖이면 가장자리 화살표.
        ObjectiveMarkerComponent* const pLabel = pObject->addComponent<ObjectiveMarkerComponent>();
        if ( pLabel != nullptr )
        {
            pLabel->setArrowColor( SRGBColor{ color._x, color._y, color._z, color._w } );
            pLabel->setLabel( getEnumName( kind ) );
        }
        _listMarker.push_back( pObject->getHandle() );
    }

    void MarkComponent::outlineTarget( GameObjectManager& manager, PingKind kind, const GameObjectHandle& target )
    {
        const GameObject* const pTarget = target.isValid() ? manager.resolveGameObject( target ) : nullptr;
        // 자기 표식과 팀 표식이 같은 대상을 가리키면 한 번만 건다
        if ( pTarget == nullptr || VectorUtil::addUnique( _listOutlined, target ) == false )
            return;
        // 태그한 대상은 벽 너머에서도 윤곽이 보인다(에이펙스 · 배틀필드의 스팟). shortcut: 태그 뒤에 붙는 메시는 다음 표식 변화 때 받는다
        const float4      color = MarkComponentInternal::getColor( kind );
        InstanceHighlight highlight{};
        highlight._style   = InstanceHighlightStyle::OccludedOutline;
        highlight._color   = Color::decodeSRGB( float3{ color._x, color._y, color._z } );
        highlight._opacity = color._w;
        pTarget->forEachComponentOfType<MeshComponent>( [&highlight]( MeshComponent* pMesh )
        { pMesh->setSilhouette( highlight ); } );
    }
} // namespace sw
