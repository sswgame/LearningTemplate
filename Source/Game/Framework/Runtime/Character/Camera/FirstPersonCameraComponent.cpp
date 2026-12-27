#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Camera/CameraModeState.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraShakeOffset.h"
#include "Game/Framework/Runtime/Character/Camera/CameraUserSettings.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        /** @brief 눈 자리 · 흔들림 위상을 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentAutoRegister<FirstPersonCameraComponent> s_firstPersonCameraComponentStateRegistration{ "FirstPersonCameraComponent" };
    } // namespace

    float3 FirstPersonLook::computeViewModelPosition( const float3& eyePosition, const float3& offset ) const
    {
        // 롤이 없으니 시점의 오른쪽은 수평이고, 위는 앞 × 오른쪽이다 — 카메라 로컬 축과 같다.
        const float3 forward = getForward();
        const float3 right   = getFlatRight();
        const float3 up      = forward.cross( right );
        return eyePosition + right * offset._x + up * offset._y + forward * offset._z;
    }

    FirstPersonCameraComponent::FirstPersonCameraComponent( GameObject& owner )
        : Component{ owner }
        , _look{}
        , _restore{}
        , _pendingDeltaTime{ 0.0f }
    {
    }

    void FirstPersonCameraComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _look.setMaxPitch( _maxPitch.radians() ) == false )
            SW_LOG_ERROR_ID( "FirstPersonCameraComponent.FirstPersonCameraMaxPitchOutside", "FirstPersonCamera: the Max Pitch %# is outside [0, pi/2] - the pitch limit stays at its default", _maxPitch.radians() );
        // 받은 상태를 먼저 연다. 아래 시작 값은 새 판에서만 두므로 연 값을 덮지 않는다.
        const bool bFresh = _restore.open( *this ) == GameStateInitResult::Fresh;
        // 시작 시점은 폰의 조종 회전으로도 넘긴다. 조종자가 쥐면 이 값에서 이어 간다.
        // 되살린 폰은 조종 회전을 상태로 받았다. 시작 시점으로 덮지 않고 그 회전을 시점으로 받는다.
        const PawnComponent* pPawn = findPawn();
        if ( bFresh == false && pPawn != nullptr )
            _look.setAngles( pPawn->getIntent()._controlYaw, pPawn->getIntent()._controlPitch );
        else
            setAngles( _yaw.radians(), _pitch.radians() );
        // 눈은 카메라가 놓인 자리에서 시작한다. 몸을 움직이는 컴포넌트가 첫 틱에 넣는다. 되살린 카메라는 읽은 눈 자리 · 흔들림 위상에서 잇는다.
        if ( bFresh )
        {
            const CameraComponent* pCamera = getOwner().getComponent<CameraComponent>();
            if ( pCamera != nullptr )
                _eyePosition = pCamera->getLocalPosition();
            _modeState.reset(); // 눈 자리가 정해지기 전의 평가가 흔들림 위상에 거리를 넣지 않게
        }
        applyToCamera();
    }

    void FirstPersonCameraComponent::onEndPlay()
    {
        _restore.close();
        Component::onEndPlay();
    }

    void FirstPersonCameraComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void FirstPersonCameraComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* pPawn = findPawn();
        if ( pPawn != nullptr )
        {
            const ControlIntent& intent = pPawn->getIntent();
            _look.setAngles( intent._controlYaw, intent._controlPitch );
        }
        _pendingDeltaTime += MathUtil::max( 0.0f, context.getDeltaTime().count() );
        applyToCamera();
    }

    void FirstPersonCameraComponent::onWorldOriginShifted( const float3& delta )
    {
        const CameraComponent* pCamera = getOwner().getComponent<CameraComponent>();
        if ( pCamera == nullptr || pCamera->getParent() != nullptr )
            return; // 눈 자리는 카메라의 부모 공간이다 — 부모가 함께 옮았다
        _eyePosition += delta;
        _modeState._bobPreviousFocus += delta;
    }

    void FirstPersonCameraComponent::setEyePosition( const float3& eyePosition )
    {
        _eyePosition = eyePosition;
        applyToCamera();
    }

    void FirstPersonCameraComponent::setAngles( float32 yaw, float32 pitch )
    {
        _look.setAngles( yaw, pitch );
        PawnComponent* pPawn = findPawn();
        if ( pPawn != nullptr )
            pPawn->requestControlRotation( _look.getYaw(), _look.getPitch() );
        applyToCamera();
    }

    void FirstPersonCameraComponent::addRecoil( float32 pitchKick, float32 yawKick )
    {
        const float32 yawBefore   = _look.getYaw();
        const float32 pitchBefore = _look.getPitch();
        _look.addRecoil( pitchKick, yawKick );
        // 폰이 있으면 실제로 돈 양(피치 한계에서 잘린 뒤)을 조종 회전에도 쌓는다 — 다음 틱의 시점이 조종자의 값으로 돌아와도 반동이 남는다.
        PawnComponent* pPawn = findPawn();
        if ( pPawn != nullptr )
            pPawn->addControlRotationOffset( MathUtil::wrapAngle( _look.getYaw() - yawBefore ), _look.getPitch() - pitchBefore );
        applyToCamera();
    }

    void FirstPersonCameraComponent::setViewModel( const hashed_string& componentName, const float3& offset, float32 yawOffset )
    {
        _viewModelName      = componentName;
        _viewModelOffset    = offset;
        _viewModelYawOffset = Radians::fromRadians( yawOffset );
        applyToCamera();
    }

    void FirstPersonCameraComponent::setViewModelKick( float32 kick )
    {
        _viewModelKick = MathUtil::clamp( kick, 0.0f, 1.0f );
    }

    void FirstPersonCameraComponent::setViewModelReach( float32 reach )
    {
        _viewModelReach = MathUtil::max( reach, 0.0f ); // 음수면 뷰 모델이 눈 뒤로 넘어간다
    }

    float3 FirstPersonCameraComponent::computeViewModelLocalPosition( const float3& offset, float32 reach, const float3& kickOffset, float32 kick )
    {
        return offset * reach + kickOffset * kick;
    }

    void FirstPersonCameraComponent::setMagnification( float32 magnification )
    {
        _magnification        = MathUtil::max( magnification, 1.0f );
        MeshComponent* pModel = findViewModel();
        if ( pModel != nullptr )
            pModel->setVisible( _magnification <= 1.0f );
        applyToCamera();
    }

    Radians FirstPersonCameraComponent::computeMagnifiedFieldOfView( Radians fieldOfView, float32 magnification )
    {
        return Radians::fromRadians( 2.0f * MathUtil::atan2( MathUtil::tan( fieldOfView.radians() * 0.5f ) / MathUtil::max( magnification, 1.0f ), 1.0f ) );
    }

    void FirstPersonCameraComponent::applyToCamera()
    {
        CameraComponent* pCamera = getOwner().getComponent<CameraComponent>();
        if ( pCamera != nullptr )
        {
            // 1인칭은 카메라 모드(`CameraPresetMode::FirstPerson`)다 — 눈 자리와 시점을 대상으로 넣어 디렉터 · 데이터 프리셋과 같은 계산으로 푼다.
            // 시점의 피치는 위가 + 이고 모드의 피치는 아래가 + 다. 눈 자리는 카메라의 부모 공간 값이라 포즈도 로컬로 쓴다(부모가 움직이면 따라간다).
            CameraPresetDef def;
            def._view._mode         = CameraPresetMode::FirstPerson;
            def._lens._fieldOfViewY = computeMagnifiedFieldOfView( _fieldOfViewY, _magnification );
            def._lens._nearPlane    = _nearPlane;
            def._lens._farPlane     = _farPlane;
            CameraTarget target;
            target._focus                     = _eyePosition;
            target._yaw                       = _look.getYaw();
            target._pitch                     = -_look.getPitch();
            const CameraUserSettings settings = CameraUserSettings::makeFromGlobalVariables();
            CameraPose               pose     = settings.applyFieldOfView( def._view._mode, CameraModeState::evaluatePreset( def, target ) );
            if ( settings._bHeadBob )
                pose = CameraPose::applyShake( pose, CameraModeState::computeHeadBob( _headBob, _eyePosition, _pendingDeltaTime, _modeState ) );
            _pendingDeltaTime = 0.0f;
            CameraPose::applyToCameraLocal( *pCamera, pose );
        }
        MeshComponent* pViewModel = findViewModel();
        if ( pViewModel == nullptr || pCamera == nullptr )
            return;
        // 카메라의 자식이면 로컬 자리만 두면 시점을 따라간다. 아니면 붙인다(틱 중이면 엔진이 틱 뒤로 미룬다).
        if ( pViewModel->getParent() != pCamera )
            (void)pViewModel->attachToComponent( pCamera, AttachRule::KeepRelative ); // 붙일 수 없는 부모면 false — 뷰모델은 제자리에 남는다
        // 반동은 카메라 공간에서 뒤로 밀고 앞을 든다. 오일러는 롤 → 피치 → 요 순이라 요 오프셋 앞의 피치 · 롤은 모델 축 기준이다 — 카메라 X 축 둘레의 작은 각(위가 −)을
        // 요만큼 돌린 모델 축으로 나눠 넣는다(요 180° 면 피치 +, 0° 면 피치 −, 그 사이는 롤이 받는다).
        const float32 yawOffset = _viewModelYawOffset.radians();
        const float32 kickPitch = -_viewModelKickPitch.radians() * _viewModelKick;
        pViewModel->setLocalPosition( computeViewModelLocalPosition( _viewModelOffset, _viewModelReach, _viewModelKickOffset, _viewModelKick ) );
        pViewModel->setLocalRotation( float3{ kickPitch * MathUtil::cos( yawOffset ), yawOffset, kickPitch * MathUtil::sin( yawOffset ) } );
    }

    PawnComponent* FirstPersonCameraComponent::findPawn() const
    {
        return getOwner().getComponent<PawnComponent>();
    }

    MeshComponent* FirstPersonCameraComponent::findViewModel() const
    {
        const GameObject& owner = getOwner();
        if ( _viewModelName.empty() )
            return nullptr;
        return owner.findComponentByName<MeshComponent>( _viewModelName );
    }

    FirstPersonLook::FirstPersonLook()
        : _yaw{ 0.0f }
        , _pitch{ 0.0f }
        , _maxPitch{ Radians::fromDegrees( kDefaultMaxPitchDegrees ).radians() }
    {
    }

    void FirstPersonLook::addMouseDelta( float32 deltaX, float32 deltaY, float32 sensitivity )
    {
        setAngles( _yaw + deltaX * sensitivity, _pitch - deltaY * sensitivity );
    }

    void FirstPersonLook::addRecoil( float32 pitchKick, float32 yawKick )
    {
        setAngles( _yaw + yawKick, _pitch + pitchKick );
    }

    void FirstPersonLook::setAngles( float32 yaw, float32 pitch )
    {
        _yaw   = MathUtil::wrapAngle( yaw ); // 오래 돌아도 실수 정밀도가 줄지 않게 감는다
        _pitch = MathUtil::clamp( pitch, -_maxPitch, _maxPitch );
    }

    bool FirstPersonLook::setMaxPitch( float32 maxPitch )
    {
        const bool bInRange = 0.0f <= maxPitch && maxPitch <= MathUtil::kPi * 0.5f; // NaN 도 거절한다
        if ( bInRange == false )
        {
            SW_LOG_ERROR_ID( "FirstPersonLook.FirstPersonLookRefusedMaxPitch", "FirstPersonLook: refused max pitch %# - it must be within [0, pi/2]", maxPitch );
            return false;
        }
        _maxPitch = maxPitch;
        _pitch    = MathUtil::clamp( _pitch, -_maxPitch, _maxPitch );
        return true;
    }

    float3 FirstPersonLook::getFlatRight() const
    {
        return float3{ MathUtil::cos( _yaw ), 0.0f, -MathUtil::sin( _yaw ) };
    }

    float3 FirstPersonLook::computeMoveDirection( float32 forwardAxis, float32 rightAxis ) const
    {
        const float3  move   = getFlatForward() * forwardAxis + getFlatRight() * rightAxis;
        const float32 length = move.getLength();
        return length > 1.0f ? move * ( 1.0f / length ) : move;
    }
} // namespace sw
