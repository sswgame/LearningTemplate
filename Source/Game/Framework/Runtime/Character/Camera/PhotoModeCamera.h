/**
 * @file PhotoModeCamera.h
 * @brief 포토 모드의 자유 카메라(입력으로 움직이는 시점과 렌즈 값)를 계산하는 순수 로직을 정의합니다.
 * @details 2D(직교)와 3D(원근)가 같은 코어를 쓴다. 직교 시점은 이동과 줌(화면 높이)만 받고, 원근 시점은 둘러보기와 시야각 줌도 받는다.
 *          `PhotoModeCamera` 는 컴포넌트, 입력 맵, 시간 배율을 모른다. 입력은 `PhotoModeControls`(엔진 포토 모드 조작 맵)가 모으고,
 *          포토 모드(`CameraDirectorComponent`)와 리플레이 자유 시점(`ReplaySubsystem`)이 둘을 함께 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class InputMap;
    struct CameraPose;

    /** @brief 포토 모드 한 프레임의 입력입니다. 단위는 입력 맵 값 그대로입니다. */
    struct PhotoModeInput
    {
        float2  _move{};                ///< 화면 기준 수평 이동(x 는 오른쪽, y 는 앞)
        float32 _rise{ 0.0f };          ///< 위(+)와 아래(-) 이동. 직교 시점은 무시한다
        float2  _look{};                ///< 둘러보기 이동량(마우스 델타). 직교 시점은 무시한다
        float32 _roll{ 0.0f };          ///< 기울이기(+ 시계 반대 방향, 누른 동안). 직교 시점은 무시한다
        float32 _zoomNotches{ 0.0f };   ///< 휠 칸 수(위로 굴리면 +, 가까이)
        float32 _exposureSteps{ 0.0f }; ///< 노출 보정 단계 수(+ 는 밝게)
    };
} // namespace sw

namespace sw
{
    /** @brief 포토 모드의 조절 값입니다. 기본값은 일반적인 자유 카메라 감각입니다. 디렉터 컴포넌트가 이 값 하나를 속성으로 듭니다. */
    REFLECT()
    struct PhotoModeSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Camera move speed in a perspective view (m/s)" )
        float32 _moveSpeed{ 5.0f };
        PROPERTY( Min = 0.0, Tooltip = "Pan speed in an orthographic view (screen heights per second)" )
        float32 _orthoPanScreensPerSecond{ 0.5f };
        PROPERTY( Min = 0.0, Tooltip = "Look sensitivity (rad per input unit)" )
        float32 _lookSensitivity{ 0.0025f };
        PROPERTY( Min = 0.0, Tooltip = "Roll speed (rad/s)" )
        float32 _rollSpeed{ 1.0f };
        PROPERTY( Min = 0.01, Max = 1.0, Tooltip = "Scale per wheel notch applied to the field of view or ortho height (below 1 zooms in)" )
        float32 _zoomStep{ 0.9f };
        PROPERTY( Min = 0.0, Tooltip = "Minimum vertical field of view (rad)" )
        float32 _minFieldOfViewY{ 0.17f };
        PROPERTY( Min = 0.0, Tooltip = "Maximum vertical field of view (rad)" )
        float32 _maxFieldOfViewY{ 1.75f };
        PROPERTY( Min = 0.0, Tooltip = "Minimum ortho height", Units = m )
        float32 _minOrthoHeight{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Maximum ortho height", Units = m )
        float32 _maxOrthoHeight{ 500.0f };
        PROPERTY( Min = 0.0, Tooltip = "Exposure change per step", Meta = "Units=EV" )
        float32 _exposureStep{ 0.25f };
        PROPERTY( Min = 0.0, Tooltip = "Exposure compensation limit (+/- EV)", Meta = "Units=EV" )
        float32 _maxExposureOffset{ 4.0f };
        PROPERTY( Min = 0.0, Tooltip = "Pitch limit (+/- rad) so the view does not flip over the vertical" )
        float32 _pitchLimit{ 1.55f };
    };
} // namespace sw

namespace sw
{
    /**
     * @class PhotoModeCamera
     * @brief 켤 때의 포즈에서 시작해 입력으로 위치, 방향, 시야각(직교면 화면 높이), 노출 보정을 바꾸고, 바탕 포즈 위에 덮은 포즈를 냅니다.
     * @details 언리얼 포토 모드 플러그인 · 유니티 Cinemachine FreeLook 디버그 카메라와 같은 자유 시점이다.
     *          상태는 켬/끔 하나뿐이다. 끄면 값은 버리고, 바탕 포즈(디렉터가 낸 원래 포즈)는 건드리지 않았으므로 되돌릴 것이 없다.
     *          방향은 요, 피치, 롤이며, 앞은 요 0, 피치 0 에서 +Z 다(`CameraMode` 의 `makeFromYawPitchRoll` 과 같은 규약). 켤 때의 롤은 이어받아
     *          둘러보기가 지우지 않고, 기울이기 입력이 바꾼다(포토 모드의 더치 앵글).
     */
    class SW_GAME_API PhotoModeCamera
    {
    public:
        PhotoModeCamera();

        /** @brief @p from 에서 시작합니다. 이미 켜 있으면 지금 포즈에서 다시 시작합니다. */
        void begin( const CameraPose& from );
        /** @brief 끕니다. 값은 버립니다. */
        void end();
        bool isActive() const { return _bActive; }

        /** @brief 입력을 @p deltaTime(게임이 멈춰도 흐르는 실제 경과 시간) 만큼 적용합니다. 꺼 있으면 아무 일도 하지 않습니다. */
        void applyInput( const PhotoModeInput& input, float32 deltaTime );
        /** @brief @p base 를 바탕으로 위치, 방향, 시야각이나 화면 높이를 덮고 노출 보정을 더한 포즈입니다. 꺼 있으면 @p base 그대로입니다. */
        CameraPose makePose( const CameraPose& base ) const;

        void                     setSettings( const PhotoModeSettings& settings ) { _settings = settings; }
        const PhotoModeSettings& getSettings() const { return _settings; }
        const float3&            getPosition() const { return _position; }
        /** @brief 자리를 @p delta 만큼 옮깁니다(월드 원점 이동). */
        void              applyWorldOffset( const float3& delta ) { _position += delta; }
        float32           getYaw() const { return _yaw; }
        float32           getPitch() const { return _pitch; }
        float32           getRoll() const { return _roll; }
        const quaternion& getRotation() const { return _rotation; }
        float32           getFieldOfViewY() const { return _fieldOfViewY; }
        float32           getOrthoHeight() const { return _orthoHeight; }
        float32           getExposureOffset() const { return _exposureOffset; }

    private:
        PhotoModeSettings _settings;
        quaternion        _rotation; ///< 지금 방향. 직교 시점은 켤 때 그대로 쓰고, 원근 시점은 둘러보거나 기울이면 요, 피치, 롤로 다시 만든다
        float3            _position;
        float32           _yaw;
        float32           _pitch;
        float32           _roll;
        float32           _fieldOfViewY;
        float32           _orthoHeight;
        float32           _exposureOffset;
        uint8             _bOrthographic : 1;
        uint8             _bActive       : 1;
    };

    /**
     * @class PhotoModeControls
     * @brief 자유 카메라 조작입니다. 엔진 포토 모드 입력 맵(`EngineDefaultAssets::_photoModeInputMap`)을 읽어 들고, 켠 동안 게임 입력 레이어를 막아 폰에 새지 않게 합니다.
     * @details 언리얼 `ASpectatorPawn` 의 입력 컴포넌트 자리다. 포토 모드와 리플레이 자유 시점이 같은 맵 · 같은 액션 계약(`Photo.Move` 등)을 쓴다. 게임 스레드에서만 씁니다.
     */
    class SW_GAME_API PhotoModeControls
    {
    public:
        PhotoModeControls();
        ~PhotoModeControls();
        PhotoModeControls( const PhotoModeControls& )            = delete;
        PhotoModeControls& operator=( const PhotoModeControls& ) = delete;

        /**
         * @brief 맵을 읽고 게임 입력 레이어를 막습니다. 이미 켜져 있으면 다시 읽습니다.
         * @return 엔진 기본 에셋이 없거나, 맵을 못 읽거나, 액션이 빠졌으면 까닭을 남기고 false 입니다(꺼진 채로 둔다).
         */
        [[nodiscard]] bool start();
        /** @brief 맵을 버리고 입력 막기를 풉니다. 꺼져 있으면 할 일이 없습니다. */
        void stop();
        bool isStarted() const { return _pInputMap != nullptr; }
        /** @brief 맵을 @p unscaledDeltaTime 만큼 갱신하고 이번 프레임 입력을 읽습니다. 꺼져 있거나 입력 시스템이 없으면 빈 입력입니다. 메뉴가 먹은 입력은 보지 않는다. */
        PhotoModeInput read( float32 unscaledDeltaTime );

    private:
        unique_ptr<InputMap> _pInputMap;
        Subscription         _inputBlock; ///< 켠 동안 게임 입력 레이어를 막는 칸(`InputSubsystem::pushSharedLayer`)
    };
} // namespace sw
