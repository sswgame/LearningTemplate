#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControllerComponent.h"

namespace sw
{
    namespace
    {
        struct PawnComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "PAWN" };

            /** @brief 조종 회전 오프셋 고정소수점의 한 라디안입니다(0.00001 rad 간격 — 프레임 사이에 쌓이는 반동은 수 라디안을 넘지 않는다). */
            static constexpr float32 kRotationOffsetUnitsPerRadian = 100000.0f;
            static constexpr float32 kMaxRotationUnits             = 2147483520.0f; ///< int32 안의 가장 큰 float32(2^31 − 128)

            /**
             * @brief 라디안을 고정소수점 칸으로 바꿉니다(0 쪽으로 자른다 — 예전 캐스트와 같은 값). 2 만 라디안을 넘는 각 · NaN 은 int32 변환이 정의되지 않은 동작이라 실수에서 먼저 자른다.
             * @details 각은 게임 코드(반동 · 시점 요청)가 넘기고 감지 않은 누적각일 수 있다. NaN 은 0 칸(돌리지 않음)이다.
             */
            static int32 toRotationUnits( float32 radians )
            {
                const float32 units = radians * kRotationOffsetUnitsPerRadian;
                if ( units >= kMaxRotationUnits )
                    return static_cast<int32>( kMaxRotationUnits );
                if ( units <= -kMaxRotationUnits )
                    return -static_cast<int32>( kMaxRotationUnits );
                if ( ( units > -kMaxRotationUnits ) == false )
                    return 0;
                return static_cast<int32>( units );
            }

            /** @brief @p name 의 인덱스입니다. 의도 칸 수(@p slotCount) 밖이면 비어 있다. 그 칸은 조종자가 채우지 않아 늘 꺼져 있으므로 없는 이름과 같이 알린다. */
            static optional<int32> findName( const vector<hashed_string>& listName, const hashed_string& name, int32 slotCount )
            {
                const optional<int32> index = VectorUtil::findIndex<int32>( listName, name );
                return index.has_value() && *index < slotCount ? index : nullopt;
            }

            /** @brief @p pawn 을 쥔 조종자입니다. 쥐지 않았거나 매니저 밖이면 nullptr 입니다. */
            static ControllerComponent* findController( const PawnComponent& pawn )
            {
                GameObjectManager* pManager = pawn.isPossessed() ? pawn.findMutableManager() : nullptr;
                return pManager != nullptr ? pManager->resolveComponent( pawn.getController() ) : nullptr;
            }
        };

        const StatefulComponentAutoRegister<PawnComponent> s_pawnComponentStateRegistration{ "PawnComponent" };
    } // namespace

    PawnComponent::PawnComponent( GameObject& owner )
        : Component{ owner }
        , _intent{}
        , _controller{}
        , _ridingController{}
        , _yawOffsetUnits{ 0 }
        , _pitchOffsetUnits{ 0 }
        , _requestedYawUnits{ 0 }
        , _requestedPitchUnits{ 0 }
        , _bRotationRequested{ false }
        , _inputPeer{ 0 }
        , _pendingControllerYaw{ 0.0f }
        , _pendingControllerPitch{ 0.0f }
        , _bAutoPossessDone{ SW_FALSE }
        , _bLockMouse{ SW_FALSE }
        , _bPendingControllerRotation{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void PawnComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)ControlSystem::getOrCreate( manager ); // 시스템을 있게만 한다 — 관리자가 쥔다
    }

    void PawnComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 되살린 폰에 세운 조종자의 상태가 실려 왔으면 조종자를 지금 세운다(언리얼 `APawn::PostInitializeComponents` 의 `SpawnDefaultController` 자리).
        // 다음 조종 프레임까지 미루면 그 앞의 시작 단계가 짝 없는 상태를 버리고, 조종자의 첫 판단이 입히기보다 먼저 돈다.
        GameObject&              owner    = getOwner();
        GameObjectManager* const pManager = findMutableManager();
        const bool               bWants   = pManager != nullptr && _autoPossess == PawnAutoPossess::AI && _bAutoPossessDone == SW_FALSE && owner.isActiveInHierarchy();
        if ( bWants && hasRestoredDerivedState( kSpawnedControllerKey ) )
            ControlSystem::autoPossessPawn( *pManager, *this );
    }

    void PawnComponent::onUnregister( GameObjectManager& manager )
    {
        // 시스템이 없으면 씬을 비우는 중이다(시스템이 먼저 떨어진다) — 조종자도 곧 지워지므로 끈만 버린다.
        if ( ControlSystem::find( manager ) != nullptr && _controller.isValid() )
            releaseController( manager );
        _controller = TComponentHandle<ControllerComponent>{};
        ControlSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void PawnComponent::releaseController( GameObjectManager& manager )
    {
        ControllerComponent* pController = manager.resolveComponent( _controller );
        if ( pController == nullptr )
            return;
        pController->unpossess();
        // 자동 빙의가 이 폰을 위해 세운 조종자는 폰과 함께 간다(지연 삭제 — 지금 지우는 중인 목록을 건드리지 않는다). 다시 켜지면 새로 세운다.
        if ( pController->isSpawnedForPawn() )
            manager.destroyGameObject( &pController->getOwner() );
    }

    SpawnStateReset PawnComponent::resetToSpawnState()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            releaseController( *pManager );
        _controller = TComponentHandle<ControllerComponent>{};
        _intent     = ControlIntent{};
        _yawOffsetUnits.store( 0, std::memory_order_relaxed );
        _pitchOffsetUnits.store( 0, std::memory_order_relaxed );
        _requestedYawUnits.store( 0, std::memory_order_relaxed );
        _requestedPitchUnits.store( 0, std::memory_order_relaxed );
        _bRotationRequested.store( false, std::memory_order_relaxed );
        _bAutoPossessDone           = SW_FALSE;
        _bPendingControllerRotation = SW_FALSE;
        return SpawnStateReset::Reset;
    }

    optional<int32> PawnComponent::findButton( const hashed_string& name ) const
    {
        return PawnComponentInternal::findName( _listButton, name, ControlIntent::kButtonCount );
    }

    int32 PawnComponent::getButtonCount() const
    {
        return MathUtil::min( static_cast<int32>( _listButton.size() ), ControlIntent::kButtonCount );
    }

    optional<int32> PawnComponent::findOwnerButton( const Component& component, const hashed_string& name )
    {
        const PawnComponent* const pPawn = name.empty() == false ? component.getOwner().getComponent<PawnComponent>() : nullptr;
        return pPawn != nullptr ? pPawn->findNamedButton( name ) : nullopt;
    }

    optional<int32> PawnComponent::findNamedButton( const hashed_string& name ) const
    {
        if ( name.empty() )
            return nullopt;
        const optional<int32> button = findButton( name );
        if ( button.has_value() == false )
        {
            // 적은 이름이 스키마에 없으면 그 기능이 말없이 꺼진다 — 오타를 알린다. 틱마다 묻는 길이라 이름마다 한 번이다.
            const string_view nameText{ name.c_str() };
            SW_LOG_ERROR_ONCE_FOR_ID( "Pawn.ButtonUnknown", nameText, "'%#': 버튼 '%#' 이 폰의 입력 스키마에 없다 - 그 버튼을 쓰는 기능이 돌지 않는다", getOwner().getName().c_str(), name.c_str() );
        }
        return button;
    }

    optional<int32> PawnComponent::findAnalog( const hashed_string& name ) const
    {
        return PawnComponentInternal::findName( _listAnalog, name, ControlIntent::kAnalogCount );
    }

    void PawnComponent::addControlRotationOffset( float32 deltaYaw, float32 deltaPitch )
    {
        _yawOffsetUnits.fetch_add( PawnComponentInternal::toRotationUnits( deltaYaw ), std::memory_order_relaxed );
        _pitchOffsetUnits.fetch_add( PawnComponentInternal::toRotationUnits( deltaPitch ), std::memory_order_relaxed );
    }

    void PawnControlState::serializeState( StateIO& io )
    {
        io.value( _controlYaw );
        io.value( _controlPitch );
        io.value( _controllerYaw );
        io.value( _controllerPitch );
        io.value( _requestedYawUnits );
        io.value( _requestedPitchUnits );
        io.value( _yawOffsetUnits );
        io.value( _pitchOffsetUnits );
        io.flag( _bRotationRequested );
        (void)io.validate( MathUtil::isFinite( _controlYaw ) && MathUtil::isFinite( _controlPitch ) && MathUtil::isFinite( _controllerYaw ) && MathUtil::isFinite( _controllerPitch ) );
    }

    void PawnComponent::serializeState( StateIO& io )
    {
        PawnControlState state;
        if ( io.isWriting() )
        {
            state = captureControlState();
            if ( state.isEmpty() )
                return;
        }
        io.header( PawnComponentInternal::kStateFormat );
        io.value( state );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            restoreControlState( state );
    }

    PawnControlState PawnComponent::captureControlState() const
    {
        const ControllerComponent* pController = PawnComponentInternal::findController( *this );
        PawnControlState           state;
        state._controlYaw          = _intent._controlYaw;
        state._controlPitch        = _intent._controlPitch;
        const bool bPending        = pController == nullptr && _bPendingControllerRotation == SW_TRUE;
        state._controllerYaw       = pController != nullptr ? pController->getControlYaw() : ( bPending ? _pendingControllerYaw : _intent._controlYaw );
        state._controllerPitch     = pController != nullptr ? pController->getControlPitch() : ( bPending ? _pendingControllerPitch : _intent._controlPitch );
        state._bRotationRequested  = _bRotationRequested.load( std::memory_order_acquire ) ? SW_TRUE : SW_FALSE;
        state._requestedYawUnits   = state._bRotationRequested == SW_TRUE ? _requestedYawUnits.load( std::memory_order_relaxed ) : 0;
        state._requestedPitchUnits = state._bRotationRequested == SW_TRUE ? _requestedPitchUnits.load( std::memory_order_relaxed ) : 0;
        state._yawOffsetUnits      = _yawOffsetUnits.load( std::memory_order_relaxed );
        state._pitchOffsetUnits    = _pitchOffsetUnits.load( std::memory_order_relaxed );
        return state;
    }

    void PawnComponent::restoreControlState( const PawnControlState& state )
    {
        _intent._controlYaw   = state._controlYaw;
        _intent._controlPitch = state._controlPitch;
        // 쥔 조종자는 뜬 회전을 지금 받는다. 다음 조종 프레임의 요청으로 넘기면 고정소수점으로 잘려 기록과 갈리고, 다시 뜬 상태도 입힌 바이트와 달라진다.
        // 아직 쥐지 않은 폰은 회전을 맡아 두고 다음 빙의가 받는다(`ControllerComponent::possess`). 자동 빙의 조종자는 `onBeginPlay` 에서야 서므로,
        // 의도의 회전으로 대신하면 기록 때 조종자가 쥐던 회전과 갈려 시작 단계 뒤 상태가 입힌 바이트와 달라진다.
        ControllerComponent* pController = PawnComponentInternal::findController( *this );
        if ( pController != nullptr )
            pController->setControlRotation( state._controllerYaw, state._controllerPitch );
        _pendingControllerYaw       = state._controllerYaw;
        _pendingControllerPitch     = state._controllerPitch;
        _bPendingControllerRotation = pController == nullptr ? SW_TRUE : SW_FALSE;
        // 뜬 때 남은 요청 · 오프셋이 그 위에 선다. 키 직전에 스폰해 아직 빙의 전인 적의 `launch` 요청이 여기 남는다 — 버리면 다음 틱의 조종 요가 기록과 갈린다.
        if ( state._bRotationRequested == SW_TRUE )
        {
            _requestedYawUnits.store( state._requestedYawUnits, std::memory_order_relaxed );
            _requestedPitchUnits.store( state._requestedPitchUnits, std::memory_order_relaxed );
            _bRotationRequested.store( true, std::memory_order_release );
        }
        else
        {
            _bRotationRequested.store( false, std::memory_order_release ); // 제자리 복원이면 지금 프레임의 요청이 남아 있을 수 있다
        }
        _yawOffsetUnits.store( state._yawOffsetUnits, std::memory_order_relaxed );
        _pitchOffsetUnits.store( state._pitchOffsetUnits, std::memory_order_relaxed );
    }

    void PawnComponent::requestControlRotation( float32 yaw, float32 pitch )
    {
        _requestedYawUnits.store( PawnComponentInternal::toRotationUnits( MathUtil::wrapAngle( yaw ) ), std::memory_order_relaxed );
        _requestedPitchUnits.store( PawnComponentInternal::toRotationUnits( pitch ), std::memory_order_relaxed );
        _yawOffsetUnits.store( 0, std::memory_order_relaxed );
        _pitchOffsetUnits.store( 0, std::memory_order_relaxed );
        _bRotationRequested.store( true, std::memory_order_release );
    }

    void PawnComponent::onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link )
    {
        if ( &traveler != &getOwner() )
            return;
        requestControlRotation( link.transformYaw( _intent._controlYaw ), _intent._controlPitch );
    }

    void PawnComponent::clearMotion()
    {
        const float32 yaw     = _intent._controlYaw;
        const float32 pitch   = _intent._controlPitch;
        _intent               = ControlIntent{};
        _intent._controlYaw   = yaw;
        _intent._controlPitch = pitch;
    }

    float2 PawnComponent::consumeControlRotationOffset()
    {
        const float32 scale      = PawnComponentInternal::kRotationOffsetUnitsPerRadian;
        const int32   yawUnits   = _yawOffsetUnits.exchange( 0, std::memory_order_relaxed );
        const int32   pitchUnits = _pitchOffsetUnits.exchange( 0, std::memory_order_relaxed );
        return float2{ static_cast<float32>( yawUnits ) / scale, static_cast<float32>( pitchUnits ) / scale };
    }

    bool PawnComponent::consumeControlRotationRequest( float2& outRotation )
    {
        if ( _bRotationRequested.exchange( false, std::memory_order_acquire ) == false )
            return false;
        const float32 scale = PawnComponentInternal::kRotationOffsetUnitsPerRadian;
        outRotation         = float2{ static_cast<float32>( _requestedYawUnits.load( std::memory_order_relaxed ) ) / scale,
                                      static_cast<float32>( _requestedPitchUnits.load( std::memory_order_relaxed ) ) / scale };
        return true;
    }

    void PawnComponent::applyPendingControlRotation()
    {
        float2 requested{};
        if ( consumeControlRotationRequest( requested ) )
        {
            _intent._controlYaw   = requested._x;
            _intent._controlPitch = requested._y;
        }
        const float2 offset   = consumeControlRotationOffset();
        _intent._controlYaw   = MathUtil::wrapAngle( _intent._controlYaw + offset._x );
        _intent._controlPitch = MathUtil::clamp( _intent._controlPitch + offset._y, -_maxPitch.radians(), _maxPitch.radians() );
    }

    optional<uint32> PawnComponent::findPlayerIndex( PawnAutoPossess autoPossess )
    {
        switch ( autoPossess )
        {
            case PawnAutoPossess::None:
            case PawnAutoPossess::AI:
                return nullopt;
            case PawnAutoPossess::Player0:
                return 0u;
            case PawnAutoPossess::Player1:
                return 1u;
            case PawnAutoPossess::Player2:
                return 2u;
            case PawnAutoPossess::Player3:
                return 3u;
        }
        return nullopt;
    }

    GameObject* PawnComponent::findControllerObject( const GameObjectManager& manager, const GameObject& pawnObject )
    {
        const PawnComponent*       pPawn       = pawnObject.getComponent<PawnComponent>();
        const ControllerComponent* pController = pPawn != nullptr ? manager.resolveComponent( pPawn->getController() ) : nullptr;
        if ( pController == nullptr && pPawn != nullptr )
            pController = manager.resolveComponent( pPawn->_ridingController );
        return pController != nullptr ? &pController->getOwner() : nullptr;
    }

    string PawnComponent::describeController() const
    {
        const ControllerComponent* const pController = PawnComponentInternal::findController( *this );
        const GameObject* const          pOwner      = pController != nullptr ? &pController->getOwner() : nullptr;
        return pOwner != nullptr ? string( pOwner->getName().c_str() ) : string( "none" );
    }
} // namespace sw
