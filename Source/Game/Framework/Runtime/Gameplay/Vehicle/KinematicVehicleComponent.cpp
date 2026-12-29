#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include <utility>

namespace sw
{
    namespace
    {
        struct KinematicVehicleComponentInternal
        {
            /** @brief 땅 광선을 차 위 몇 미터에서 쏘는지 나타냅니다. */
            static constexpr float32 kProbeAbove = 2.0f;
            /** @brief 땅 광선의 길이입니다(미터). */
            static constexpr float32         kProbeLength = 50.0f;
            static constexpr StateFormatDesc kStateFormat{ "KVEH" };
        };

        const StatefulComponentAutoRegister<KinematicVehicleComponent> s_kinematicVehicleComponentStateRegistration{ "KinematicVehicleComponent" };
    } // namespace

    KinematicVehicleComponent::PhysicsGround::PhysicsGround()
        : _pManager{ nullptr }
        , _pSurfaceTable{}
        , _ownerID{ 0 }
        , _fallbackHeight{ 0.0f }
        , _probeTop{ 0.0f }
    {
    }

    float32 KinematicVehicleComponent::PhysicsGround::sampleHeight( float32 x, float32 z ) const
    {
        using Internal                        = KinematicVehicleComponentInternal;
        const ScenePhysicsSubsystem* pPhysics = _pManager != nullptr ? &_pManager->getSubsystem<sw::ScenePhysicsSubsystem>() : nullptr;
        const IPhysicsScene3D*       pScene   = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        if ( pScene == nullptr )
            return _fallbackHeight;
        IPhysicsScene3D::CastHit hit;
        const float3             origin{ x, _probeTop, z };
        PhysicsQueryFilter       filter{ pPhysics->getGroundQueryLayerMask() }; // 걸을 수 있는 세계만 — 앞의 캐릭터 · 파편에 올라타지 않는다
        filter._ignoreUserData = _ownerID;                                      // 제 몸은 땅이 아니다 — 겹침용 키네마틱 바디를 단 차가 제 지붕을 딛고 틱마다 떠올랐다
        if ( pScene->raycast( origin, float3{ 0.0f, -1.0f, 0.0f }, Internal::kProbeLength, filter, hit ) == false )
            return _fallbackHeight;
        return _probeTop - hit._distance;
    }

    VehicleSurface KinematicVehicleComponent::PhysicsGround::sampleSurface( float32 x, float32 z ) const
    {
        using Internal = KinematicVehicleComponentInternal;
        VehicleSurface surface;
        SurfaceSample  sample;
        if ( _pManager == nullptr || _pSurfaceTable == nullptr )
            return surface;
        const float3 from{ x, _probeTop, z };
        const float3 to{ x, _probeTop - Internal::kProbeLength, z };
        if ( SurfaceSample::trySampleBelow( *_pManager, *_pSurfaceTable, from, to, _ownerID, false, sample ) == false || sample._pType == nullptr )
            return surface; // 맞은 것이 없다 — 평면 위(구름 저항 0). 표에 없는 재질은 질의가 이름마다 오류를 남겼다
        surface._rollingResistance = sample._pType->_rollingResistance;
        surface._gripScale         = sample._pType->_gripScale;
        return surface;
    }

    KinematicVehicleComponent::KinematicVehicleComponent( GameObject& owner )
        : Component{ owner }
        , _motor{}
        , _restore{}
        , _ground{}
        , _teleport{}
        , _listFrameEvent{}
        , _lastInput{}
        , _autoInput{}
        , _driveModifier{}
        , _bUsePhysicsGround{ SW_TRUE }
        , _bReady{ SW_FALSE }
    {
    }

    KinematicVehicleComponent::~KinematicVehicleComponent() = default;

    void KinematicVehicleComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bReady                     = false;
        GameObject&           owner = getOwner();
        const SceneComponent* pRoot = findOwnerScene();
        if ( pRoot == nullptr )
            return;

        const shared_ptr<const KinematicVehicleSettings> pTuning = _tuning.load().snapshot();
        if ( pTuning == nullptr )
        {
            SW_LOG_ERROR_ID( "KinematicVehicle.TuningMissing", "'%#': vehicle tuning '%#' did not load; the vehicle does not move", owner.getName().c_str(), _tuning.c_str() );
            return;
        }
        // 버튼 이름은 튜닝이 켠 모듈의 것만 요구한다 — 끈 모듈의 버튼은 폰 스키마에 둘 까닭이 없다(공중 제어를 끈 삼륜차의 점프). 적은 이름의 오타는 `findOwnerButton` 이 알린다.
        const bool bDriftUnbound = pTuning->_drift._bEnabled && _driftButton.empty();
        const bool bBoostUnbound = pTuning->_boost._bEnabled && _boostButton.empty();
        const bool bJumpUnbound  = pTuning->_airControl._bEnabled && _jumpButton.empty();
        const bool bDriveUnbound = bDriftUnbound || bBoostUnbound;
        if ( bDriveUnbound || bJumpUnbound )
        {
            SW_LOG_ERROR_ID( "KinematicVehicle.ModuleButtonMissing", "'%#': 튜닝 '%#' 이 켠 모듈의 버튼 이름이 비어 있다(드리프트 %# · 부스트 %# · 점프 %#) - 탈것이 움직이지 않는다", owner.getName().c_str(),
                             _tuning.c_str(), bDriftUnbound ? "없음" : "있음", bBoostUnbound ? "없음" : "있음", bJumpUnbound ? "없음" : "있음" );
            return;
        }
        const float3 start      = pRoot->getWorldPosition();
        _ground._pManager       = _bUsePhysicsGround ? owner.getMutableManager() : nullptr;
        _ground._ownerID        = owner.getObjectID();
        _ground._fallbackHeight = start._y;
        _ground._probeTop       = start._y + KinematicVehicleComponentInternal::kProbeAbove;
        if ( _bUsePhysicsGround )
        {
            _ground._pSurfaceTable = SurfaceTypeCatalog::findDefault();
            if ( _ground._pSurfaceTable == nullptr )
                return; // 표를 읽지 못했다 — `findDefault` 가 오류를 남겼다. 표면 없이 달리지 않는다
        }
        _motor.setSettings( *pTuning );
        _motor.setGround( &_ground );
        _motor.reset( start, pRoot->getLocalRotation()._y );
        (void)_teleport.consume( *pRoot ); // 시작 전의 순간이동은 시작 자리에 이미 들었다
        if ( pTuning->_rail._bEnabled && attachRail() == false )
            return;
        (void)_restore.open( *this );
        _bReady = true;
    }

    void KinematicVehicleComponent::serializeState( StateIO& io )
    {
        const GameObject&        owner    = getOwner();
        const GameObjectManager* pManager = findManager();
        if ( _restore.writeBeforeOpen( io ) || pManager == nullptr )
            return; // 시작하지 않은 모터는 실을 것이 없다
        // 뜬 때와 되돌릴 때의 월드 원점이 다를 수 있다 — 자리는 절대로 싣는다. 사본에 받아 끝까지 맞을 때만 옮긴다.
        const WorldOrigin&    origin = pManager->getWorldOrigin();
        KinematicVehicleMotor motor  = _motor;
        const SceneComponent* pRoot  = owner.getPrimarySceneComponent();
        if ( io.isWriting() && pRoot != nullptr )
        {
            // 다음 틱 전에 뜨면 순간이동이 아직 모터에 없다 — `onTick` 과 같이 사본에 옮긴다
            SceneTeleportCursor cursor = _teleport;
            if ( const optional<TeleportType> teleport = cursor.consume( *pRoot ) )
            {
                motor.rebindRail( findRailPath() ); // 곡선 포인터는 지난 걸음에 빌린 것이다
                if ( *teleport == TeleportType::ResetPhysics )
                    motor.reset( pRoot->getWorldPosition(), pRoot->getLocalRotation()._y );
                else
                    motor.setPosition( pRoot->getWorldPosition() );
            }
        }
        motor.setPosition( origin.toAbsolute( motor.getPosition() ) );
        io.header( KinematicVehicleComponentInternal::kStateFormat );
        io.value( motor );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() == false )
            return;
        motor.setPosition( origin.toLocal( motor.getPosition() ) );
        _motor = std::move( motor );
        if ( pRoot != nullptr )
            (void)_teleport.consume( *pRoot ); // 트랜스폼 복원의 순간이동은 되돌린 자리다 — 다음 틱이 모터를 멈추지 않게
    }

    const SplinePath* KinematicVehicleComponent::findRailPath() const
    {
        const GameObjectManager* pManager = findManager();
        const GameObject*        pRail    = pManager != nullptr && _rail.isValid() ? pManager->resolveGameObject( _rail ) : nullptr;
        const SplineComponent*   pSpline  = pRail != nullptr ? pRail->getComponent<SplineComponent>() : nullptr;
        const SplinePath* const  pPath    = pSpline != nullptr ? &pSpline->getWorldPath() : nullptr;
        return pPath != nullptr && pPath->isValid() ? pPath : nullptr;
    }

    bool KinematicVehicleComponent::attachRail()
    {
        const SplinePath* const pPath = findRailPath();
        if ( pPath == nullptr )
        {
            SW_LOG_ERROR_ID( "KinematicVehicle.RailMissing", "'%#': the rail module needs a Rail object with a spline of two or more points; the vehicle does not move",
                             getOwnerName().c_str() );
            return false;
        }
        _motor.setRail( pPath );
        return true;
    }

    bool KinematicVehicleComponent::rebindRail()
    {
        if ( _motor.getSettings()._rail._bEnabled == false )
            return true;
        // 곡선은 레일 오브젝트의 것이다 — 걸음마다 핸들로 다시 찾는다(빌리면 포인터, 들면 핸들). 레일이 지워지거나 셀과 함께 내려가면 멈춘다.
        const SplinePath* const pPath = findRailPath();
        _motor.rebindRail( pPath );
        if ( pPath != nullptr )
            return true;
        SW_LOG_ERROR_ID( "KinematicVehicle.RailLost", "'%#': 레일 오브젝트가 사라졌거나 쓸 수 있는 스플라인이 없다 - 탈것이 멈춘다", getOwnerName().c_str() );
        _bReady = false;
        return false;
    }

    KinematicVehicleInput KinematicVehicleComponent::toVehicleInput( const ControlIntent& intent, float32 vehicleYaw, optional<int32> driftIndex, optional<int32> boostIndex, optional<int32> jumpIndex )
    {
        // 가고 싶은 월드 방향을 차 기준으로 바꾼다. 앞 성분은 페달, 옆 성분은 조향이다(배 · 바퀴 차와 같은 투영).
        const float2          localMove = intent.computeLocalMove( OrientationUtil::computeLookDirection( vehicleYaw, 0.0f ) );
        KinematicVehicleInput input{};
        input._throttle      = localMove._y;
        input._steer         = localMove._x;
        input._bDriftHeld    = intent.isDown( driftIndex ) ? SW_TRUE : SW_FALSE;
        input._bBoostPressed = intent.wasTriggered( boostIndex ) ? SW_TRUE : SW_FALSE;
        input._bJumpPressed  = intent.wasTriggered( jumpIndex ) ? SW_TRUE : SW_FALSE;
        return input;
    }

    void KinematicVehicleComponent::onWorldOriginShifted( const float3& delta )
    {
        _motor.setPosition( _motor.getPosition() + delta );
    }

    void KinematicVehicleComponent::carryBy( const float3& offset )
    {
        _motor.setPosition( _motor.getPosition() + offset );
        SceneComponent* pRoot = findOwnerScene();
        if ( pRoot != nullptr )
            pRoot->setWorldPosition( _motor.getPosition() );
    }

    void KinematicVehicleComponent::onTick( TickContext& context )
    {
        using Internal = KinematicVehicleComponentInternal;
        Component::onTick( context );
        _listFrameEvent.clear();
        const PawnComponent* pPawn    = getOwner().getComponent<PawnComponent>();
        SceneComponent*      pRoot    = findOwnerScene();
        const bool           bStopped = pRoot == nullptr || _bReady == false;
        if ( bStopped || rebindRail() == false )
            return;
        // 자리는 모터의 것이다 — 순간이동(문 · 리스폰)은 모터가 받아야 다음 쓰기가 도로 되돌리지 않는다. 운동을 지우는 순간이동이면 모터도 멈춘다.
        if ( const optional<TeleportType> teleport = _teleport.consume( *pRoot ) )
        {
            if ( *teleport == TeleportType::ResetPhysics )
                _motor.reset( pRoot->getWorldPosition(), pRoot->getLocalRotation()._y );
            else
                _motor.setPosition( pRoot->getWorldPosition() );
        }
        const ControlIntent         intent = pPawn != nullptr ? pPawn->getIntent() : ControlIntent{};
        const KinematicVehicleInput input  = _autoInput.has_value() ? *_autoInput : toVehicleInput( intent, _motor.getYaw(), PawnComponent::findOwnerButton( *this, _driftButton ), PawnComponent::findOwnerButton( *this, _boostButton ), PawnComponent::findOwnerButton( *this, _jumpButton ) );
        _ground._probeTop                  = _motor.getPosition()._y + Internal::kProbeAbove;
        _lastInput                         = input;
        KinematicVehicleInput driven       = input;
        _driveModifier.apply( driven._throttle, driven._steer, _motor.getForwardSpeed() );
        (void)_motor.advance( driven, context.getDeltaTime() );
        _motor.pollEvents( _listFrameEvent );

        pRoot->setWorldPosition( _motor.getPosition() );
        float3 rotation = pRoot->getLocalRotation();
        rotation._y     = _motor.getYaw();
        pRoot->setLocalRotation( rotation );
    }

    bool KinematicVehicleComponent::receiveBoost( Duration duration )
    {
        if ( duration <= Duration::zero() || _motor.getSettings()._boost._bEnabled == false )
            return false;
        _motor.startBoost( duration );
        return true;
    }
} // namespace sw
