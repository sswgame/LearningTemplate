/**
 * @file CameraPresetCatalog.h
 * @brief 데이터로 적는 카메라 프리셋과 그 프리셋을 읽는 `CameraPresetCatalog` 를 정의합니다.
 * @details 프리셋은 XML 자식 원소 하나가 섹션 하나이다.
 *          섹션은 시점(`<View>`), 렌즈(`<Lens>`), 감쇠(`<Damping>`), 들어오기 블렌드(`<BlendIn>`), 입력(`<Input>`), 제약(`<Confiner>`),
 *          프레이밍(`<Framing>`), 충돌(`<Collision>`), 가림(`<Occlusion>`), 손떨림(`<Noise>`), 훑기(`<Sweep>`), 돌리 레일(`<Dolly>`), 카메라별 후처리(`<PostProcess>`)가 있다.
 *          섹션을 더하려면 구조체 하나와 원소 하나를 더하면 된다.
 *          프리셋 사이의 블렌드 표도 여기서 읽는다. 프리셋을 포즈로 푸는 계산은 `CameraModeState.h` 에 있다.
 *          Cinemachine 의 가상 카메라(Body, Aim, Lens, Noise, Confiner, Deoccluder, Composer)와 Custom Blends, 언리얼의 카메라 모드와 SpringArm 을 참고했다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Curve/SplinePath.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Rendering/Graphics/View/CameraFieldOfView.h"
#include "Engine/Rendering/Renderer/Interface/InstanceCameraFade.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPoseBlender.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 상황 한 줄(`<Map from="thirdperson" to="thirdperson_aim"/>`)입니다. `from` 이 `*` 면 아무 선택 프리셋입니다. */
    REFLECT()
    struct SW_GAME_API CameraContextMap
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _from{};
        PROPERTY( Required )
        hashed_string _to{};
    };

    class XMLNode;

    struct XMLSourceText;

    /** @brief 프리셋이 카메라를 놓는 방식입니다. 값은 `CameraPresetModeInfo` 의 칸 차례(스스로 놓기, 연결에서 컷, 포즈 옮기기, 입력 돌리기)입니다. */
    ENUM( Data = "CameraPresetModeInfo" )
    enum class CameraPresetMode : uint8
    {
        Fixed        ENUMERATOR( Data = { true, false, false, false } ) = 0, ///< 오프셋이 곧 월드 위치다(CCTV). 회전은 요와 피치이거나, `aim` 이 고른 점이나 대상을 본다. `<Sweep>` 으로 좌우로 훑는다
        OrthoTopDown ENUMERATOR( Data = { false, true, false, false } ),     ///< 월드 고정 요 · 피치로 초점 둘레에서 내려다보는 직교 시점(렌즈가 무엇이든 직교)
        Orbit        ENUMERATOR( Data = { false, false, true, true } ),      ///< 월드 고정 요 · 피치로 초점 둘레에서 초점을 본다(입력으로 돌리고 당긴다)
        Follow       ENUMERATOR( Data = { false, false, true, false } ),     ///< 대상의 요에 더한 요로 대상 뒤에서 초점을 본다
        FirstPerson  ENUMERATOR( Data = { false, false, true, false } ),     ///< 눈은 대상 위치에 대상 요로 돌린 오프셋을 더한 곳이다. 회전은 대상의 요와 피치에 프리셋의 요와 피치를 더한다
        ThirdPerson  ENUMERATOR( Data = { false, false, true, false } ),     ///< 어깨 너머 시점이다. 대상의 요와 피치를 따라 어깨 피벗(대상 요로 돌린 오프셋)에서 거리만큼 물러난다. 스프링 암(`<Collision>`)이 벽 앞으로 당긴다
        FollowXY     ENUMERATOR( Data = { false, true, false, false } ),     ///< 2D(XY 평면, +Y 가 위)다. 초점의 X, Y 에 오프셋 X, Y 를 더한 위치에 서고 Z 는 오프셋 Z(카메라 평면) 그대로다. 회전은 요와 피치(0 이면 +Z 를 본다)이고, 따라가는 속도는 `<Damping>` 이다
        Dolly        ENUMERATOR( Data = { true, true, false, false } ),      ///< 돌리 레일이다. 카메라가 `<Dolly>` 곡선 위에서 대상에 가장 가까운 점에 서서 대상을 본다(Cinemachine Spline Dolly, 언리얼 Rig Rail)
        Count,
    };

    /** @brief 카메라 방식 하나의 성질입니다. 방식별 자리 잡기는 `CameraModeState.cpp` 의 `placeByMode` 가 한다. */
    struct SW_GAME_API CameraPresetModeInfo
    {
        bool _bPlacesItself{ false };     ///< 위치를 스스로 정한다(피벗에서 물러나지 않는다)
        bool _bCutsOnLink{ false };       ///< 연결(포털)을 지나면 포즈를 옮기지 않고 컷한다
        bool _bMapsPoseOnLink{ false };   ///< 연결을 지나면 조준과 포즈를 함께 옮긴다
        bool _bTurnsInputOnLink{ false }; ///< 연결을 지나면 월드 기준 입력(요 · 팬)도 돌린다

        static const CameraPresetModeInfo& get( CameraPresetMode mode );
    };

    /** @brief `Fixed` 프리셋이 무엇을 보는지입니다. */
    ENUM()
    enum class CameraAimMode : uint8
    {
        Angles = 0, ///< 요 · 피치 그대로
        Point,      ///< `lookAt` 의 월드 점
        Target,     ///< 대상(초점)
    };

    /** @brief 시점 섹션(`<View>`)입니다. 각의 XML 글은 도입니다(`Radians`). 피치는 +가 아래를 보는 쪽이며 `CameraComponent::lookAt` 과 같습니다. */
    REFLECT()
    struct SW_GAME_API CameraViewDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Pivot offset from the focus (Fixed: world position, FirstPerson / ThirdPerson / Follow: offset in the target's yaw frame)", Units = m )
        float3 _offset{};
        PROPERTY( Tooltip = "World point a Fixed camera looks at when Aim is Point", Units = m )
        float3 _lookAt{};
        PROPERTY( Tooltip = "Downward viewing angle" )
        Radians _pitch{};
        PROPERTY( Tooltip = "Angle from +Z towards +X (Follow / FirstPerson / ThirdPerson: added to the target's yaw)" )
        Radians _yaw{};
        PROPERTY( Min = 0.0, Tooltip = "Distance from the pivot to the camera", Units = m )
        float32 _distance{ 10.0f };
        PROPERTY( Min = 0.0, Tooltip = "Character height this view was framed for; the pivot offset and the distance scale with the target's height (0: same for every size)", Units = m )
        float32 _referenceHeight{ 0.0f };
        PROPERTY()
        CameraPresetMode _mode{ CameraPresetMode::Orbit };
        PROPERTY( Tooltip = "What a Fixed camera looks at" )
        CameraAimMode _aim{ CameraAimMode::Angles };
        PROPERTY( Tooltip = "Hide the target's head, hair and face parts from this camera (close and inspect views); FirstPerson always hides them" )
        bool _bHideTargetHead{ false };

        /**
         * @brief 키가 @p targetHeight(m)인 대상에게 거리에 곱할 배율입니다(오프셋은 `computeOffsetScale`). 기준 키를 적지 않았거나 대상의 키를 모르면(0) 1 입니다.
         * @details 월드 자리로 읽는 오프셋(고정 시점 · 2D 의 카메라 평면 · 레일 없는 돌리)에는 곱하지 않는다. 직교 시점의 거리도 화면 크기를 바꾸지 않아 그대로다.
         */
        float32 computeTargetScale( float32 targetHeight ) const { return hasHeightScale( targetHeight ) ? targetHeight / _referenceHeight : 1.0f; }
        /**
         * @brief 피벗 오프셋에 곱할 배율입니다. 기준 키를 적은 시점은 키의 비율이고, 적지 않은 시점은 몸 배율 @p bodyScale(`IBodyScaleSource`)이라 큰 몸의 어깨 · 눈높이를 맞춥니다.
         * @details 키에는 몸 배율이 이미 들어 있어 둘을 함께 곱하지 않는다.
         */
        float32 computeOffsetScale( float32 targetHeight, float32 bodyScale ) const { return hasHeightScale( targetHeight ) ? computeTargetScale( targetHeight ) : bodyScale; }

    private:
        bool hasHeightScale( float32 targetHeight ) const { return _referenceHeight > 0.0f && targetHeight > 0.0f; }
    };

    /**
     * @brief 렌즈 섹션(`<Lens>`)입니다.
     * @details 물리 렌즈 값은 언리얼 CineCameraComponent 의 Filmback, Lens Settings, Focus Settings 에 해당한다.
     *          초점 길이(`_focalLength`)를 적으면 시야각은 센서 높이에서 구하고(`computeFieldOfViewY`), 적지 않으면(0) `_fieldOfViewY` 를 그대로 쓴다.
     *          더치(`_dutch`)는 화면을 기울이는 롤이다. 초점 거리, 조리개, 센서 높이는 포즈에 실려 피사계 심도 패스가 읽고(조리개 0 = 피사계 심도 없음),
     *          렌즈 시프트는 카메라 컴포넌트의 투영 행렬을 비대칭으로 옮긴다(`CameraComponent::getProjectionMatrix`).
     *          초점 길이로 구한 화각은 칸 범위로 막을 수 없어(센서 높이와 함께 정해진다) 읽기 검사(`validateRead`)가 카메라 범위(`CameraFieldOfView`) 밖을 거절한다.
     */
    REFLECT( ReadValidate = validateRead )
    struct SW_GAME_API CameraLensDef
    {
        REFLECT_BODY();

        /** @brief 초점 길이 상한(mm)입니다. 언리얼 CineCamera 렌즈 설정의 기본 최대 초점 길이와 같다. 이 길이에서도 화각이 범위 안인지는 센서 높이에 달려 읽기 검사가 본다. */
        static constexpr float64 kMaxFocalLength = 1000.0;

        PROPERTY( Min = CameraFieldOfView::kMinDegrees, Max = CameraFieldOfView::kMaxDegrees, Tooltip = "Vertical field of view" )
        Radians _fieldOfViewY{ Radians::fromRadians( 0.70f ) };
        PROPERTY( Min = 0.1, Tooltip = "Visible height of the orthographic view", Units = m )
        float32 _orthoHeight{ 10.0f };
        PROPERTY( Min = 0.01, Units = m )
        float32 _nearPlane{ 0.1f };
        PROPERTY( Min = 1.0, Units = m )
        float32 _farPlane{ 100.0f };
        PROPERTY()
        bool _bOrthographic{ SW_FALSE };
        PROPERTY( Min = 0.0, Max = kMaxFocalLength, Tooltip = "Focal length; 0 uses the field of view instead", Units = mm )
        float32 _focalLength{ 0.0f };
        PROPERTY( Tooltip = "Sensor (filmback) width and height; 36 x 24 is full frame", Units = mm )
        float2 _sensorSize{ 36.0f, 24.0f };
        PROPERTY( Min = 0.0, Tooltip = "Distance the lens focuses at (depth of field)", Units = m )
        float32 _focusDistance{ 10.0f };
        PROPERTY( Min = 0.0, Tooltip = "Aperture f-number; smaller is a shallower depth of field, 0 is a pinhole (no depth of field)" )
        float32 _aperture{ 0.0f };
        PROPERTY( Tooltip = "Projection centre shift as a fraction of the screen (shift lens); +x moves the view right, +y up" )
        float2 _lensShift{};
        PROPERTY( Tooltip = "Roll of the view (Dutch angle)" )
        Radians _dutch{};

        /** @brief 초점 길이가 있으면 센서 높이로 구한 수직 시야각, 없으면 `_fieldOfViewY` 입니다. */
        float32 computeFieldOfViewY() const;
        /** @brief 초점 길이로 구한 화각이 카메라 범위(`CameraFieldOfView`) 밖이면 오류를 적어 읽기를 거절합니다(`REFLECT( ReadValidate )`). */
        void validateRead( ValidationContext& context ) const;
    };

    /**
     * @brief 카메라가 목표를 따라가는 스프링입니다(질량 1). 강성 0 이면 바로 붙습니다.
     * @details 언리얼 SpringArm 의 Lag Speed · Cinemachine 의 Damping 은 시간 상수 하나라 넘쳤다 돌아오는 움직임을 적지 못한다. 여기서는 강성과 감쇠비로 적는다.
     *          프레임 동안 목표가 곧게 움직인다고 보고 운동 방정식을 그대로 푼다(적분하지 않는다). 그래서 프레임을 어떻게 나누어도 같은 궤적이고 강성이 커도 터지지 않는다.
     *          등속 목표에는 `2 × 감쇠비 ÷ √강성` 초만큼 뒤처진다.
     */
    REFLECT()
    struct SW_GAME_API CameraSpringDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Pull towards the target per unit of offset (1/s2); 0 snaps" )
        float32 _stiffness{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "1 is the fastest approach that never overshoots; below 1 it swings past the target, above 1 it creeps in" )
        float32 _dampingRatio{ 1.0f };

        /** @brief 등속 목표에 @p lag 만큼 뒤처지는 임계 감쇠 스프링입니다. */
        [[nodiscard]] static CameraSpringDef makeCriticalDamping( Duration lag );

        /**
         * @brief @p deltaTime 만큼 나아갑니다. 그 사이 목표는 @p targetMove 만큼 옮겨 갔습니다.
         * @param inoutOffset 들어올 때는 지난 목표에서, 나갈 때는 지금 목표에서 본 어긋남입니다.
         * @param inoutVelocity 값의 속도(목표의 속도를 빼지 않은 것)입니다.
         * @details 시간이 흐르지 않았으면 값은 제자리이고 어긋남만 목표가 간 만큼 바뀐다.
         */
        void step( float32& inoutOffset, float32& inoutVelocity, float32 targetMove, float32 deltaTime ) const;
        void step( float3& inoutOffset, float3& inoutVelocity, const float3& targetMove, float32 deltaTime ) const;
    };

    /**
     * @brief 감쇠 섹션(`<Damping>`)입니다. 위치와 회전이 저마다의 스프링으로 따라갑니다. 적지 않은 쪽은 바로 붙고, 렌즈는 감쇠하지 않습니다.
     * @code
     *     <Damping><position stiffness="100" dampingRatio="1"/><orientation stiffness="400" dampingRatio="1"/></Damping>
     * @endcode
     */
    REFLECT()
    struct SW_GAME_API CameraDampingDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Spring the camera position follows with" )
        CameraSpringDef _position{};
        PROPERTY( Tooltip = "Spring the camera orientation follows with" )
        CameraSpringDef _orientation{};
    };

    /**
     * @brief 입력 섹션(`<Input>`)입니다. 모드가 입력을 어떻게 받는지 정하며, 값이 0 인 필드는 그 입력을 받지 않습니다.
     * @details 마우스 시점은 요와 피치 오프셋에 더한다(1인칭, 3인칭, 궤도).
     *          휠은 원근 시점에서는 거리를, 직교 시점에서는 직교 높이를 배수로 바꾼다.
     *          이동 키는 초점을 요 기준으로 옮긴다.
     *          회전 키(Q/E)는 요를 한 단계씩 돌리고, `rotateTime` 로 부드럽게 따라간다.
     *          값의 범위는 `<Confiner>` 가 자른다.
     */
    REFLECT()
    struct SW_GAME_API CameraInputDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Radians per pixel of mouse movement; 0 ignores the mouse" )
        float32 _lookSensitivity{ 0.0f };
        PROPERTY( Min = 0.0, Max = 0.99, Tooltip = "Distance / ortho height factor per wheel notch (below 1); 0 ignores the wheel" )
        float32 _zoomStep{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Focus pan speed with WASD / arrows; 0 ignores them", Units = "m/s" )
        float32 _panSpeed{ 0.0f };
        PROPERTY( Tooltip = "Yaw change per Q/E press; 0 ignores them" )
        Radians _rotateStep{};
        PROPERTY( Min = 0.0, Tooltip = "Time constant the shown yaw follows a Q/E step with", Units = s )
        Duration _rotateTime{ Duration::fromSeconds( 0.15 ) };
        PROPERTY( Tooltip = "Mouse turns the view only while the right button is held (orbit drag)" )
        bool _bLookWhileHeld{ false };
    };

    /**
     * @brief 제약 섹션(`<Confiner>`)입니다. Cinemachine 의 Confiner 와 언리얼의 피치 한계에 해당합니다.
     * @details 피치와 줌은 입력이 넘지 못하는 범위이다. 상자는 카메라 위치를 그 안에 둔다. 직교 시점에서는 초점의 X, Z 를 둔다.
     */
    REFLECT()
    struct SW_GAME_API CameraConfinerDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Lowest pitch (up is negative)" )
        Radians _pitchMin{ Radians::fromRadians( -MathUtil::kHalfPi ) };
        PROPERTY( Tooltip = "Highest pitch (down is positive)" )
        Radians _pitchMax{ Radians::fromRadians( MathUtil::kHalfPi ) };
        PROPERTY( Min = 0.0, Tooltip = "Closest distance / smallest ortho height; 0 has no limit", Units = m )
        float32 _zoomMin{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Farthest distance / largest ortho height; 0 has no limit", Units = m )
        float32 _zoomMax{ 0.0f };
        PROPERTY( Tooltip = "Lowest corner of the box the camera stays in", Units = m )
        optional<float3> _boundsMin{};
        PROPERTY( Tooltip = "Highest corner of the box the camera stays in", Units = m )
        optional<float3> _boundsMax{};
        PROPERTY( Tooltip = "Keep the camera (ortho: the focus X and Z) inside the box" )
        bool _bBounds{ false };
    };

    /**
     * @brief 프레이밍 섹션(`<Framing>`)입니다. Cinemachine 의 Composer 와 Group Framing 에 해당합니다.
     * @details 대상이 화면의 어디에 오는지, 얼마나 움직여야 카메라가 돌아가는지(데드존과 소프트존)를 정한다.
     *          움직이는 쪽을 미리 보는 look-ahead 와, 여러 대상을 다 담도록 그룹 반지름에 맞춰 물러나는 동작도 여기서 정한다.
     *          화면 위치와 존은 화면 비율(0..1, 왼쪽 위가 0)이다.
     *          조준은 대상을 보는 모드(궤도, 따라가기, 대상을 보는 고정)만 쓰고, 그룹 맞추기는 거리를 가진 모드와 직교 시점이 쓴다.
     */
    REFLECT()
    struct SW_GAME_API CameraFramingDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Where the target sits on screen (0..1, top-left origin)" )
        float2 _screenPosition{ 0.5f, 0.5f };
        PROPERTY( Tooltip = "Screen fraction around the screen position where the target moves without turning the camera" )
        float2 _deadZone{ 0.0f, 0.0f };
        PROPERTY( Tooltip = "Screen fraction the target never leaves; outside the dead zone the camera turns with the damping" )
        float2 _softZone{ 0.8f, 0.8f };
        PROPERTY( Min = 0.0, Tooltip = "Time constant of turning towards the target outside the dead zone", Units = s )
        Duration _damping{};
        PROPERTY( Min = 0.0, Tooltip = "Aim at where the target will be after this time", Units = s )
        Duration _lookAheadTime{};
        PROPERTY( Min = 0.0, Tooltip = "Time constant smoothing the look-ahead", Units = s )
        Duration _lookAheadSmoothing{ Duration::fromSeconds( 0.2 ) };
        PROPERTY( Min = 0.0, Tooltip = "Back off so the target group radius times this fits on screen; 0 keeps the distance" )
        float32 _groupPadding{ 0.0f };
        PROPERTY( Tooltip = "Turn the camera to keep the target at the screen position" )
        bool _bCompose{ false };
    };

    /**
     * @brief 충돌 섹션(`<Collision>`)입니다. 언리얼의 SpringArm 과 Cinemachine 의 Deoccluder 에 해당합니다.
     * @details 피벗에서 카메라까지 구를 쓸어 막히면 `<pull>` 스프링으로 그 앞까지 당기고, 막힘이 풀리면 `<recover>` 스프링으로 돌아간다.
     *          당김은 적지 않으면 바로다. 벽 안이 한 프레임도 보이지 않게 하려는 것이다.
     */
    REFLECT()
    struct SW_GAME_API CameraCollisionDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Radius of the probe sphere", Units = m )
        float32 _radius{ 0.2f };
        PROPERTY( Min = 0.0, Tooltip = "Closest the arm pulls in", Units = m )
        float32 _minDistance{ 0.3f };
        PROPERTY( Tooltip = "Spring the arm pulls in with when something blocks it; a stiffness of 0 pulls in at once" )
        CameraSpringDef _pull{};
        PROPERTY( Tooltip = "Spring the arm eases back out with once the way is clear" )
        CameraSpringDef _recover{ CameraSpringDef::makeCriticalDamping( Duration::fromSeconds( 0.3 ) ) };
        PROPERTY( Name = "layers", Tooltip = "Physics layers that block the arm (required, like the SpringArm probe channel)" )
        vector<hashed_string> _listLayer{}; ///< 막는 물리 레이어. `<Collision>` 이 있으면 반드시 적는다(비면 프리셋을 넣지 않는 오류, 감사 G-11)
        PROPERTY( Tooltip = "Sweep the arm against the scene" )
        bool _bEnabled{ SW_FALSE };
    };

    /**
     * @brief 가림 섹션(`<Occlusion>`)입니다. 대상 초점(피벗)에서 카메라까지 가린 물체를 스프링 암처럼 당기지 않고 디더로 흐리거나 구멍을 냅니다.
     * @details 언리얼 게임들이 카메라와 폰 사이의 물체를 찾아 머티리얼 디더로 페이드하는 것, Cinemachine Deoccluder 의 Transparent Layers(암을 막지 않는 레이어)와 같은 자리다.
     *          레이어는 스프링 암과 같은 규칙이다 — 섹션이 있으면 반드시 적고, 대상 자신은 늘 빠진다. 벽을 흐리려면 그 레이어를 `<Collision layers>` 에서 빼고 여기에 적는다.
     *          들어갈 때와 나올 때 모두 `fade` 동안 불투명도가 1 과 `opacity` 사이를 곧게 오간다.
     */
    REFLECT()
    struct SW_GAME_API CameraOcclusionDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "How occluders between the target and the camera are shown (Fade: whole mesh, Hole: a screen circle around the target)" )
        CameraOcclusionMode _mode{ CameraOcclusionMode::None };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Hole radius as a fraction of the screen height" )
        float32 _holeRadius{ 0.2f };
        PROPERTY( Name = "layers", Tooltip = "Physics layers whose objects fade instead of blocking (required, like the Collision layers)" )
        vector<hashed_string> _listLayer{};
        PROPERTY( Min = 0.0, Tooltip = "Radius of the probe sphere", Units = m )
        float32 _radius{ 0.1f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Pixels kept of an occluder once faded (Hole: at the circle centre)" )
        float32 _opacity{ 0.25f };
        PROPERTY( Min = 0.0, Tooltip = "Time to fade in and out", Units = s )
        Duration _fade{ Duration::fromSeconds( 0.25 ) };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Width of the hole's soft edge as a fraction of the screen height" )
        float32 _holeSoftness{ 0.08f };
        PROPERTY( Min = 0.0, Tooltip = "The followed target dithers away as the camera comes closer than this (0: off, for first person and fixed views)", Units = m )
        float32 _nearFadeDistance{ 0.0f };

        /**
         * @brief 카메라가 대상 초점에서 @p distance 일 때 대상에 남기는 픽셀 비율(0..1)입니다. `_nearFadeDistance` 에서 1, 그 절반에서 0 이다.
         * @details 카메라가 대상 속으로 들어가면 안쪽 면이 화면을 덮는다(암이 벽에 밀릴 때). 상용 게임처럼 다가올수록 디더로 지운다.
         */
        float32 computeNearOpacity( float32 distance ) const
        {
            if ( _nearFadeDistance <= 0.0f )
                return 1.0f;
            return MathUtil::saturate( distance / ( _nearFadeDistance * 0.5f ) - 1.0f );
        }
    };

    /**
     * @brief 손떨림 섹션(`<Noise>`)입니다. Cinemachine 의 Basic Multi Channel Perlin 에 해당합니다.
     * @details 채널마다 위상이 다른 1D 펄린 잡음이 위치와 회전을 흔든다.
     *          같은 시드와 같은 시간이면 같은 값이 나오므로 테스트와 리플레이에서 쓸 수 있다.
     *          회전은 피치, 요, 롤이며 XML 글은 도다(`EulerAngles`).
     */
    REFLECT()
    struct SW_GAME_API CameraNoiseDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Position amplitude along the camera's right, up and forward", Units = m )
        float3 _positionAmplitude{};
        PROPERTY( Tooltip = "Rotation amplitude (pitch, yaw, roll)" )
        EulerAngles _rotationAmplitude{};
        PROPERTY( Min = 0.0, Tooltip = "Noise frequency", Units = Hz )
        float32 _frequency{ 0.5f };
        PROPERTY( Tooltip = "Noise seed; the same seed gives the same shake" )
        uint32 _seed{ 0 };

        /** @brief 시간 @p time(초)에서 평가해 오프셋을 냅니다. 채널(위치 셋, 회전 셋)마다 다른 시드 스트림의 1D 펄린(`Noise::samplePerlin1D`)을 씁니다. */
        [[nodiscard]] CameraShakeOffset computeOffset( float32 time ) const;
    };

    /**
     * @brief 머리 흔들림 섹션(`<HeadBob>`)입니다. 1인칭으로 걸을 때 화면이 위아래 · 좌우로 흔들리는 것이며, 언리얼의 걷기 카메라 셰이크(진동 셰이크),
     *        유니티 FPS 템플릿의 head bob 에 해당합니다.
     * @details 위상은 대상이 수평으로 간 거리로 간다(시간이 아니다). 그래서 걸음 빠르기와 흔들림이 어긋나지 않는다.
     *          한 주기(`_strideLength`, 왼발과 오른발 두 걸음)에 위아래는 두 번, 좌우는 한 번 흔든다.
     *          크기는 수평 빠르기가 `_referenceSpeed` 일 때 최대이고, 멈추면 `_blendTime` 시간 상수로 0 이 된다. 한 평가에 한 주기보다 멀리 간 것은 순간 이동으로 보고 넣지 않는다.
     *          사용자 설정 `gameplay.headBob`(`gv_cameraHeadBob`)을 끄면 0 이다. 진폭이 0 이면(기본) 없다.
     * @code
     *     <HeadBob verticalAmplitude="0.03" lateralAmplitude="0.015" strideLength="1.6" referenceSpeed="4" blendTime="0.15"/>
     * @endcode
     */
    REFLECT()
    struct SW_GAME_API CameraHeadBobDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Up and down bob at full speed; 0 turns it off", Units = m )
        float32 _verticalAmplitude{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Side sway at full speed", Units = m )
        float32 _lateralAmplitude{ 0.0f };
        PROPERTY( Min = 0.1, Tooltip = "Distance walked in one bob cycle (two steps)", Units = m )
        float32 _strideLength{ 1.6f };
        PROPERTY( Min = 0.01, Tooltip = "Horizontal speed at which the bob reaches full amplitude", Units = "m/s" )
        float32 _referenceSpeed{ 4.0f };
        PROPERTY( Min = 0.0, Tooltip = "Time constant the amplitude follows the speed with", Units = s )
        Duration _blendTime{ Duration::fromSeconds( 0.15 ) };
    };

    /** @brief 훑기 섹션(`<Sweep>`)입니다. 요를 사인 곡선으로 오가는 CCTV 팬이며 고정 모드와 궤도 모드에서 씁니다. */
    REFLECT()
    struct SW_GAME_API CameraSweepDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Half the sweep angle" )
        Radians _yawAmplitude{};
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Start phase as a fraction of the period" )
        float32 _phase{ 0.0f };
        PROPERTY( Min = 0.01, Tooltip = "Time of one full sweep there and back", Units = s )
        Duration _period{ Duration::fromSeconds( 8 ) };
    };

    /**
     * @brief 돌리 레일 섹션(`<Dolly>`)입니다. `Dolly` 모드의 카메라가 서는 곡선입니다(Cinemachine Spline Dolly, 언리얼 Rig Rail).
     * @details 조절점은 월드 위치이다. 카메라는 곡선 위에서 대상 초점에 가장 가까운 점에 서고, `_pathOffset` 만큼 곡선을 따라 앞뒤로 옮긴다.
     *          곡선은 모드 상태가 처음 풀 때 한 번 만들어 둔다(`CameraModeState`). 레일을 따라 미끄러지는 빠르기는 `<Damping>` 이 정한다.
     * @code
     *     <Dolly type="CatmullRom" closed="false" pathOffset="-2">
     *         <Point position="0 2 -10"/>
     *         <Point position="10 3 -5"/>
     *         <Point position="20 2 -10"/>
     *     </Dolly>
     * @endcode
     */
    REFLECT()
    struct SW_GAME_API CameraDollyDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Rail control points (world)", Units = m )
        vector<float3> _listPoint{};
        PROPERTY( Tooltip = "Distance along the rail added to the point nearest the target", Units = m )
        float32 _pathOffset{ 0.0f };
        PROPERTY( Tooltip = "How the control points are joined" )
        SplineType _type{ SplineType::CatmullRom };
        PROPERTY( Tooltip = "The rail loops back to its first point" )
        bool _bClosed{ false };
    };

    /**
     * @brief 프리셋 하나입니다.
     * @code
     *     <Preset id="topdown">
     *         <View mode="OrthoTopDown" pitch="30" yaw="45" distance="250" offset="0,0,0"/>
     *         <Lens orthographic="true" orthoHeight="110" nearPlane="0.1" farPlane="625"/>
     *         <Damping><position stiffness="100"/><orientation stiffness="400"/></Damping>
     *         <Input zoomStep="0.85" panSpeed="40" rotateStep="90"/>
     *         <Confiner zoomMin="25" zoomMax="220"/>
     *         <BlendIn curve="EaseInOut" duration="0.6"/>
     *     </Preset>
     * @endcode
     * @details 섹션의 속성 이름은 섹션 구조체의 칸 이름이다(`XMLFields::readProperties`). 각은 라디안, 벡터는 쉼표로 잇는다.
     *          `<BlendIn>` 이 없으면 카탈로그의 `<DefaultBlend>` 를 쓰며, 읽을 때 채운다.
     */
    REFLECT()
    struct SW_GAME_API CameraPresetDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        BlendCurveDef _blendIn{};
        PROPERTY()
        CameraViewDef _view{};
        PROPERTY()
        CameraLensDef _lens{};
        PROPERTY()
        CameraConfinerDef _confiner{};
        PROPERTY()
        CameraDampingDef _damping{};
        PROPERTY()
        CameraInputDef _input{};
        PROPERTY()
        CameraFramingDef _framing{};
        PROPERTY()
        CameraCollisionDef _collision{};
        PROPERTY()
        CameraOcclusionDef _occlusion{};
        PROPERTY()
        CameraNoiseDef _noise{};
        PROPERTY()
        CameraHeadBobDef _headBob{};
        PROPERTY()
        CameraSweepDef _sweep{};
        PROPERTY()
        CameraDollyDef _dolly{};
        PROPERTY()
        PostProcessSettings _postProcess{};
    };

    /**
     * @brief 카메라가 따라가는 대상과 그 카메라가 그리는 화면의 비율입니다.
     * @details 월드 초점, 대상이 보는 요와 피치(라디안, 피치는 +가 아래), 대상 그룹의 반지름을 담는다.
     *          여러 대상을 담을 때는 `makeGroup` 이 초점을 그룹의 가운데로, 반지름을 그룹을 감싸는 구의 반지름으로 채운다.
     *          화면 비율은 프레이밍의 가로 위치와 존을 각으로 바꿀 때 쓴다. 디렉터가 카메라의 출력(렌더 텍스처, 창, 화면 사각형)에서 채운다.
     */
    struct CameraTarget
    {
        /** @brief 화면 비율을 모를 때(창이 없는 테스트, 서버) 쓰는 가로/세로 값입니다. */
        static constexpr float32 kDefaultAspectRatio = 16.0f / 9.0f;
        /** @brief 화면 비율의 하한입니다. 0 이나 음수(크기가 0 인 창)로 나누지 않게 합니다. */
        static constexpr float32 kMinAspectRatio = 0.01f;

        float3      _focus{};
        float32     _yaw{ 0.0f };
        float32     _pitch{ 0.0f };
        float32     _height{ 0.0f };                     ///< 대상 캐릭터가 선 키(m). 0 이면 모른다(그룹 · 캐릭터가 아닌 대상)
        float32     _groupRadius{ 0.0f };                ///< 0 이면 대상 하나
        float32     _scale{ 1.0f };                      ///< 대상의 몸 배율(`IBodyScaleSource`). 대상에서 잰 오프셋에 곱해 큰 몸의 어깨 · 눈높이를 맞춘다
        float32     _aspectRatio{ kDefaultAspectRatio }; ///< 카메라 화면의 가로/세로
        WorldOrigin _worldOrigin{};                      ///< 프리셋이 적은 월드 자리(고정 자리 · 보는 점 · 경계 · 레일 — 절대)를 지금 씬 자리로 옮긴다

        /** @brief 점 여럿을 담는 대상을 만듭니다. 초점은 점들을 감싸는 상자의 가운데이고, 반지름은 그 가운데에서 가장 먼 점까지입니다. 점이 없으면 기본값입니다. */
        [[nodiscard]] SW_GAME_API static CameraTarget makeGroup( const float3* pPoint, uint32 pointCount );
    };

    /**
     * @class CameraPresetCatalog
     * @brief `<CameraPresetCatalog>` XML 의 프리셋과 블렌드 표입니다.
     * @code
     *     <CameraPresetCatalog>
     *         <DefaultBlend curve="SmoothStep" duration="0.5"/>
     *         <Preset id="orbit"> ... </Preset>
     *         <Blend from="topdown" to="orbit" curve="Cut"/>
     *         <Context name="Aim" priority="10" action="Aim">
     *             <Map from="orbit" to="orbit_aim"/>
     *         </Context>
     *     </CameraPresetCatalog>
     * @endcode
     * @details 모르는 속성, 원소, 열거자 이름과 범위 밖 값은 오류이고 카탈로그 전체가 실패한다.
     *          상황의 `<Map>` 이 카탈로그에 없는 프리셋을 불러도 오류다(켜는 순간 조용히 아무 일도 없게 두지 않는다).
     */
    class SW_GAME_API CameraPresetCatalog : public GameCatalog<CameraPresetDef, XMLCatalog<CameraPresetCatalog>>
    {
        friend class XMLCatalog<CameraPresetCatalog>;

    public:
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kPresetElement = "Preset";
        static constexpr const utf8* kViewElement   = "View";

        /**
         * @brief 상황 하나(`<Context>`)입니다. 켜져 있으면 지금 선택 프리셋(`from`)을 다른 프리셋(`to`)으로 바꿔 보입니다.
         * @details 언리얼 Lyra 의 카메라 모드 스택(능력이 모드를 밀어 넣고 우선순위가 이긴다), Cinemachine 의 State-Driven Camera(상태 → 가상 카메라)와 같은 자리다.
         *          바꾸는 블렌드는 프리셋 사이 블렌드 표(`getBlend`)를 그대로 쓴다.
         */
        struct ContextDef
        {
            hashed_string            _name{};
            hashed_string            _action{};
            int32                    _priority{ 0 };
            vector<CameraContextMap> _listMap{};
        };

        /** @brief 이 데이터 종류입니다(등록은 `CameraPresetCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<CameraPresetCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "camerapresets", AssetTypeDesc::PathRule{ {}, {}, ".cameras.xml" }, {} );
        CameraPresetCatalog();

        void clear();

        /**
         * @brief @p from 에서 @p to 로 갈 때의 블렌드입니다.
         * @details 덮어쓰기 표(정확히 맞는 줄, `from="*"`, `to="*"` 순), @p to 프리셋의 들어오기 블렌드, 카탈로그 기본 순으로 찾는다.
         *          Cinemachine 의 Custom Blends 와 같은 순서이다.
         */
        const BlendCurveDef& getBlend( const hashed_string& from, const hashed_string& to ) const;

        /** @brief 상황 표입니다(적은 순서). */
        const vector<ContextDef>& getContextList() const { return _listContext; }
        /** @brief 이름이 @p name 인 상황입니다. 없으면 nullptr 입니다. */
        const ContextDef* findContext( const hashed_string& name ) const;
        /**
         * @brief 선택 프리셋 @p selected 에 켜진 상황 @p listActive 를 적용한 프리셋입니다. 맞는 줄이 없으면 @p selected 그대로입니다.
         * @details 켜진 상황 가운데 @p selected(또는 `*`)의 줄이 있는 것 중 우선순위가 가장 큰 것이 이긴다. 같으면 먼저 적은 상황이다.
         */
        hashed_string resolveContextPreset( const hashed_string& selected, const vector<hashed_string>& listActive ) const;
        /** @brief @p id 가 어느 상황의 바꿀 프리셋(`to`)이면 true 입니다. 순환(`CameraDirectorComponent::activateNextPreset`)이 건너뜁니다 — 상황이 켜고 끄는 프리셋이다. */
        bool isContextPreset( const hashed_string& id ) const;

        /** @brief 지수 감쇠의 이번 스텝 비율(1 - e^(-dt/τ))입니다. 시간 상수가 0 이하면 1(바로 따라붙음)이고, 시간이 0 이하면 0 입니다. */
        static float32 computeDampingAlpha( Duration timeConstant, float32 deltaTime );

    private:
        /** @brief 프리셋 사이 블렌드 덮어쓰기 한 줄(`<Blend from="a" to="b" curve="Cut"/>`)입니다. `*` 는 아무 프리셋입니다. */
        struct BlendRule
        {
            hashed_string _from{};
            hashed_string _to{};
            BlendCurveDef _blend{};
        };

    private:
        static constexpr const utf8* kXMLRootName = "CameraPresetCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadDefaultBlend( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadPreset( const XMLNode& node, const XMLSourceText& source, ValidationContext& context );
        [[nodiscard]] bool           loadBlendRule( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadContext( const XMLNode& node, ValidationContext& issues );
        /** @brief 상황 줄이 부르는 프리셋이 카탈로그에 있는지 봅니다(프리셋은 상황보다 뒤에 적어도 되어 다 읽은 뒤에 본다). 없는 줄마다 @p issues 에 오류를 적고 false 입니다. */
        [[nodiscard]] bool validateContextList( ValidationContext& issues ) const;

    private:
        vector<BlendRule>  _listBlendRule;
        vector<ContextDef> _listContext;
        BlendCurveDef      _defaultBlend;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<CameraPresetCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, CameraPresetCatalog );
} // namespace sw
