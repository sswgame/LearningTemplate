#include "pch.h"

#include "Game/Framework/Runtime/Character/Camera/PhotoModeCamera.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"

namespace sw
{
    namespace
    {
        struct PhotoModeControlsInternal
        {
            /** @brief 켠 동안 게임 입력 레이어를 막는 칸의 이름입니다(액션이 없는 빈 레이어). */
            static constexpr const utf8* kBlockLayer = "PhotoMode";
            /** @brief 포토 모드 입력 맵(`engine/input/photomode.input.xml`)의 액션 이름입니다. 맵 파일과 이 표가 계약이다. */
            static constexpr const utf8* kMoveAction     = "Photo.Move";
            static constexpr const utf8* kRiseAction     = "Photo.Rise";
            static constexpr const utf8* kLookAction     = "Photo.Look";
            static constexpr const utf8* kRollAction     = "Photo.Roll";
            static constexpr const utf8* kZoomAction     = "Photo.Zoom";
            static constexpr const utf8* kExposureAction = "Photo.Exposure";

            /** @brief 맵에 액션이 모두 있으면 true 입니다. 빠진 이름마다 오류를 남긴다(맵에 없는 액션 질의는 로그 없이 0 이라 조작이 조용히 멈춘다). */
            [[nodiscard]] static bool hasActions( const InputMap& inputMap, string_view mapPath )
            {
                bool bComplete = true;
                for ( const utf8* pAction : { kMoveAction, kRiseAction, kLookAction, kRollAction, kZoomAction, kExposureAction } )
                {
                    if ( inputMap.getActionHandle( hashed_string( pAction ) ).isValid() )
                        continue;
                    SW_LOG_ERROR_ID( "PhotoModeControls.MissingAction", "Photo mode input map '%#' has no action '%#'", mapPath, pAction );
                    bComplete = false;
                }
                return bComplete;
            }
        };
    } // namespace

    PhotoModeControls::PhotoModeControls()
        : _pInputMap{}
        , _inputBlock{}
    {
    }

    PhotoModeControls::~PhotoModeControls() = default;

    bool PhotoModeControls::start()
    {
        stop();
        // 조작 맵은 엔진 데이터다. 읽지 못하면 움직이지 못하는 자유 카메라를 켜지 않는다.
        const EngineDefaultAssets* pDefaultAssets = game::findSubsystem<EngineDefaultAssets>();
        if ( pDefaultAssets == nullptr )
        {
            SW_LOG_ERROR_ID( "PhotoModeControls.NeedsEngine", "Photo mode controls need the engine default assets for their input map" );
            return false;
        }
        const string_view    mapPath  = pDefaultAssets->_photoModeInputMap.get();
        unique_ptr<InputMap> inputMap = make_unique<InputMap>();
        if ( inputMap->loadFromAsset( AssetID{ mapPath } ) == false )
        {
            SW_LOG_ERROR_ID( "PhotoModeControls.MapNotRead", "Photo mode input map '%#' could not be read", mapPath );
            return false;
        }
        if ( PhotoModeControlsInternal::hasActions( *inputMap, mapPath ) == false )
            return false;
        InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        inputMap->setInputManager( pInput );
        // 게임이 멈춰도 조종자는 프레임마다 의도를 만든다. 막지 않으면 자유 카메라를 돌리는 입력이 폰의 시선 · 발동으로도 샌다.
        if ( pInput != nullptr )
        {
            inputMap->shareAccessibilitySettings( pInput->getInputMap() ); // 축 반전 · 감도 · 데드존은 플레이어의 것이다
            _inputBlock = pInput->pushSharedLayer( hashed_string( PhotoModeControlsInternal::kBlockLayer ), true );
        }
        _pInputMap = std::move( inputMap );
        return true;
    }

    void PhotoModeControls::stop()
    {
        _pInputMap.reset();
        _inputBlock.reset();
    }

    PhotoModeInput PhotoModeControls::read( float32 unscaledDeltaTime )
    {
        using Internal = PhotoModeControlsInternal;
        PhotoModeInput input;
        if ( _pInputMap == nullptr || game::findSubsystem<InputSubsystem>() == nullptr )
            return input;
        _pInputMap->update( unscaledDeltaTime );
        const GameInputView inputMap( *_pInputMap, game::findSubsystem<IInputCaptureQuery>() ); // 메뉴가 먹은 입력과 모달 아래의 입력은 보지 않는다
        const hashed_string zoomAction( Internal::kZoomAction );
        const hashed_string exposureAction( Internal::kExposureAction );
        input._move = inputMap.getVector2D( hashed_string( Internal::kMoveAction ) );
        input._rise = inputMap.getAxis1D( hashed_string( Internal::kRiseAction ) );
        input._look = inputMap.getVector2D( hashed_string( Internal::kLookAction ) );
        input._roll = inputMap.getAxis1D( hashed_string( Internal::kRollAction ) );
        if ( inputMap.wasActionTriggered( zoomAction ) ) // 휠은 굴린 프레임, 패드 버튼 축은 누름 · 반복마다 한 칸
            input._zoomNotches = inputMap.getAxis1D( zoomAction );
        if ( inputMap.wasActionTriggered( exposureAction ) )
        {
            const float32 exposureInput = inputMap.getAxis1D( exposureAction );
            input._exposureSteps        = exposureInput > 0.0f ? 1.0f : ( exposureInput < 0.0f ? -1.0f : 0.0f );
        }
        return input;
    }

    PhotoModeCamera::PhotoModeCamera()
        : _settings{}
        , _rotation{}
        , _position{}
        , _yaw{ 0.0f }
        , _pitch{ 0.0f }
        , _roll{ 0.0f }
        , _fieldOfViewY{ 0.0f }
        , _orthoHeight{ 0.0f }
        , _exposureOffset{ 0.0f }
        , _bOrthographic{ SW_FALSE }
        , _bActive{ SW_FALSE }
    {
    }

    void PhotoModeCamera::begin( const CameraPose& from )
    {
        _rotation      = from._rotation;
        _position      = from._position;
        _fieldOfViewY  = from._fieldOfViewY;
        _orthoHeight   = from._orthoHeight;
        _bOrthographic = from._bOrthographic == SW_TRUE;
        // 요 · 피치 · 롤은 `makeFromYawPitchRoll` 의 역(`getEulerAngles`)이다 — 롤도 읽어야 둘러보기를 시작해도 기울기가 남는다.
        const float3 euler = from._rotation.getEulerAngles();
        _pitch             = euler._x;
        _yaw               = euler._y;
        _roll              = euler._z;
        _exposureOffset    = 0.0f;
        _bActive           = SW_TRUE;
    }

    void PhotoModeCamera::end()
    {
        _bActive = SW_FALSE;
    }

    void PhotoModeCamera::applyInput( const PhotoModeInput& input, float32 deltaTime )
    {
        if ( _bActive == false )
            return;
        const float32 elapsed = MathUtil::max( deltaTime, 0.0f );
        if ( _bOrthographic )
        {
            // 2D: 화면의 오른쪽 · 위로 옮긴다. 화면 높이에 비례해 빨라져서 확대해도 화면 기준 속도가 같다.
            const float3  right    = float3::transform( float3{ 1.0f, 0.0f, 0.0f }, _rotation );
            const float3  up       = float3::transform( float3{ 0.0f, 1.0f, 0.0f }, _rotation );
            const float32 distance = _settings._orthoPanScreensPerSecond * elapsed * _orthoHeight;
            _position              = _position + ( right * input._move._x + up * input._move._y ) * distance;
            if ( input._zoomNotches != 0.0f )
                _orthoHeight = MathUtil::clamp( _orthoHeight * MathUtil::pow( _settings._zoomStep, input._zoomNotches ), _settings._minOrthoHeight, _settings._maxOrthoHeight );
        }
        else
        {
            const bool bLooked = input._look._x != 0.0f || input._look._y != 0.0f;
            if ( bLooked )
            {
                _yaw   = MathUtil::wrapAngle( _yaw + input._look._x * _settings._lookSensitivity );
                _pitch = MathUtil::clamp( _pitch + input._look._y * _settings._lookSensitivity, -_settings._pitchLimit, _settings._pitchLimit );
            }
            if ( input._roll != 0.0f )
                _roll = MathUtil::wrapAngle( _roll + input._roll * _settings._rollSpeed * elapsed );
            // 입력이 없으면 켤 때의 방향을 그대로 둔다(피치 한계 밖이던 시점도 건드리기 전까지는 그대로).
            if ( bLooked || input._roll != 0.0f )
                _rotation = quaternion::makeFromYawPitchRoll( _yaw, _pitch, _roll );
            // 수평 이동은 요 기준(앞 +Z, 오른쪽 +X 에서 돈다), 오르내림은 월드 위다.
            const float3  forward  = float3{ MathUtil::sin( _yaw ), 0.0f, MathUtil::cos( _yaw ) };
            const float3  right    = float3{ MathUtil::cos( _yaw ), 0.0f, -MathUtil::sin( _yaw ) };
            const float3  up       = float3{ 0.0f, 1.0f, 0.0f };
            const float32 distance = _settings._moveSpeed * elapsed;
            _position              = _position + ( forward * input._move._y + right * input._move._x + up * input._rise ) * distance;
            if ( input._zoomNotches != 0.0f )
                _fieldOfViewY = MathUtil::clamp( _fieldOfViewY * MathUtil::pow( _settings._zoomStep, input._zoomNotches ), _settings._minFieldOfViewY, _settings._maxFieldOfViewY );
        }
        if ( input._exposureSteps != 0.0f )
            _exposureOffset = MathUtil::clamp( _exposureOffset + input._exposureSteps * _settings._exposureStep, -_settings._maxExposureOffset, _settings._maxExposureOffset );
    }

    CameraPose PhotoModeCamera::makePose( const CameraPose& base ) const
    {
        if ( _bActive == false )
            return base;
        CameraPose pose    = base;
        pose._position     = _position;
        pose._rotation     = _rotation;
        pose._fieldOfViewY = _fieldOfViewY;
        pose._orthoHeight  = _orthoHeight;
        pose._postProcess._exposureCompensation += _exposureOffset;
        return pose;
    }
} // namespace sw
