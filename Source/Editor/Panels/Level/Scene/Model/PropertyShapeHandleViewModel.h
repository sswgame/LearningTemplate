/**
 * @file PropertyShapeHandleViewModel.h
 * @brief 선언형 모양 손잡이의 Model 쪽입니다 — 컴포넌트 프로퍼티 메타(`Shape=` · `ShapeRange=`)를 읽어 모양 선 · 손잡이를 값으로 모으고,
 *        손잡이 도구(View `PropertyShapeVisualizer.cpp`)가 보낸 명령(잡기 · 끌기 · 놓기)을 프로퍼티 편집 요청(`PropertyEditRequest`)으로 적용해 끌기 하나를 되돌리기 하나로 남깁니다.
 * @details 메타 문법은 기존 커스텀 메타(`Meta = "Key=Value, Key2=Value2"`)를 그대로 쓴다 — 파서 · 런타임 메타데이터는 바뀌지 않는다.
 *          - `PROPERTY( …, Meta = "Shape=Sphere" ) float32 _radius;`
 *          - `PROPERTY( …, Meta = "Shape=Box" ) float3 _halfExtents;`
 *          - `PROPERTY( …, Meta = "Shape=Cone, ShapeRange=_radius" ) Radians _outerConeAngle;`(반각 — 각 형식, 길이는 같은 타입의 float32 프로퍼티)
 *          - `PROPERTY( …, Meta = "Shape=Arrow" ) float3 _localDirection;`
 *          - `PROPERTY( …, Meta = "Shape=Points,ShapeScale=Transform" ) vector<float3> _listControlPoint;`(점마다 손잡이 하나 — 점을 더하고 빼는 것은 인스펙터의 목록 칸이다)
 *          - `PROPERTY( …, Meta = "Shape=Circle" ) float32 _outerRadius;`(로컬 XY 평면 — 2D)
 *          - `PROPERTY( …, Meta = "Shape=Capsule, ShapeRange=_halfHeight, ShapeOrigin=Base" ) float32 _radius;`(축 로컬 +Y, `Base` 면 바닥이 원점)
 *          - `PROPERTY( …, Meta = "Shape=Rect, ShapeRange=_sourceHeight" ) float32 _sourceWidth;`(로컬 XY 사각형 — 너비 · 높이는 온 크기, 가운데가 원점)
 *          - `PROPERTY( …, Meta = "Shape=Point" ) float3 _seatOffset;`(원점에서 그 자리까지의 선 · 십자 · 끌 손잡이. float2 면 XY 평면)
 *          - `PROPERTY( …, Meta = "Shape=Spots, ShapeOrigin=Scene" ) vector<float3> _listSpawn;`(이어지지 않는 자리마다 십자와 손잡이)
 *          - `PROPERTY( …, Meta = "Shape=Sector, ShapeRange=_sightRange, ShapeAxes=Yaw" ) Radians _sightHalfAngle;`(XZ 평면 부채꼴 — 수평으로 재는 시야)
 *          - `PROPERTY( …, Meta = "Shape=Heading, ShapeAxes=World" ) Radians _direction;`(+X 에서 +Z 쪽으로 도는 수평 방향)
 *          - `PROPERTY( …, Meta = "Shape=SoundRange" ) hashed_string _event;`(그 사운드 이벤트의 감쇠 최소 · 최대 거리, 손잡이 없음)
 *          - `REFLECT( …, Meta = "Shape=Box" )` 를 씬 컴포넌트 형식에 적으면 오브젝트 배율이 곧 크기인 단위 상자(±0.5)를 그린다(데칼 · 지역 안개). 크기는 배율 기즈모로 고쳐 손잡이가 없다.
 *          - `Shape=None` 은 뷰포트에 그리지 않기로 정한 값이다(씬의 자리가 아닌 거리 · 크기 · 각). 공간 형식의 칸이 이것도 모양도 없으면 테스트(`EverySpatialPropertyDeclaresItsShape`)가 진다 —
 *            빠뜨린 것과 정한 것을 가른다. 색은 `Color` · `ColorHDR`, 곡선은 형식(`FloatCurve`)이 편집기를 고른다.
 *          - `ShapeScale=Physics` · `ShapeScale=Physics2D` 는 값을 쓰는 쪽이 월드 배율을 먹이는 규칙(`PhysicsComponent::makeScaledShape`)으로 그리고, 손잡이는 배율을 나눠 되쓴다.
 *            적지 않으면 배율을 보지 않는다(점광 반경 · 오디오 존 · 부력 상자처럼 쓰는 쪽이 값을 미터 그대로 쓴다).
 *            `ShapeScale=Transform` 은 쓰는 쪽이 오너 로컬 공간에서 판정할 때다(월드 행렬 그대로) — 자리 · 점 목록 · 상자 · 구 · 원기둥만 받고, 구 · 원기둥은 축마다 배율이 달라 타원체 · 타원 기둥이 된다(지역 볼륨).
 *            `ShapeScale=Half` 는 저장 값이 온 크기인 상자다(가운데가 원점, 예: 호수 · 풀 영역).
 *          - `ShapeAxes=World` 는 회전을 보지 않는다(축 정렬 부피, 예: 오디오 존). `ShapeAxes=Yaw` 는 요만 따른다(세운 부피, 예: 내비 장애물. Detour 상자는 요만 돈다).
 *            `ShapeAxes=Ground` 는 XY 평면 모양을 월드 XZ 에 눕힌다(수평 반지름의 원, 저장 순서가 x · z 인 float2). `ShapeOrigin=Scene` 은 값이 절대 자리일 때다(월드 원점을 옮긴 씬에서도 맞는다).
 *            프로퍼티의 `EditCondition` 이 거짓이면 그 모양을 그리지 않는다(모양 열거로 갈리는 부피).
 *          - `PROPERTY( …, Meta = "Shape=Box|Cylinder, ShapeSelector=_shape, ShapeCenter=_center" ) float3 _halfExtents;` — 값 하나를 여러 모양이 함께 쓰면
 *            열거 프로퍼티(`ShapeSelector=`)의 열거자 이름이 그릴 모양을 고른다(적은 모양마다 같은 이름의 열거자가 있어야 하고, 적지 않은 열거자를 고르면
 *            이 프로퍼티는 그리지 않는다). `ShapeRange=` 는 적은 모양 가운데 원뿔 · 부채꼴 · 캡슐 · 사각형에만 쓰인다. `ShapeCenter=` 는
 *            틀 원점에서 옮기는 오프셋 프로퍼티다(컴포넌트의 월드 행렬로 옮긴다 — 쓰는 쪽 `float3::transform( _center, world )` 와 같다). 그 칸이 스스로
 *            배율 없는 `Shape=Point` 를 적었으면 오프셋에도 배율을 먹이지 않는다(부유체 자리).
 *          - `ShapeRotation=<float3 프로퍼티>` 는 틀 안에서 모양을 돌리는 오일러 각(라디안, `quaternion::makeFromYawPitchRoll` 과 같은 순서)이다. 원점 오프셋 다음에 든다.
 *            Radians 프로퍼티면 로컬 XY 평면의 한 각이다(2D 셰이프 `_localAngle`, Box2D `b2MakeRot` 와 같은 방향).
 *          - 값 형식: 상자 · 화살표 · 원기둥은 float3 또는 float2(2D — 상자는 XY 사각형이고 Z 손잡이가 없다), 숫자 모양(구 · 원 · 캡슐)은 float32 또는 벡터 칸의 x 다
 *            (지역 볼륨 `Shape=Box|Sphere|Cylinder` 는 반 크기 float3 하나를 나눠 쓴다). `ShapeCenter=` 는 float3 또는 float2 다.
 *          - 구조체 시퀀스(`vector<PhysicsShapeDesc3D> _listShape` · 2D `vector<PhysicsShapeDesc2D>`)는 원소 형식의 선언을 원소마다 그린다. 원소 형식에 선언이 있으면 시퀀스에 따로 적을 것이 없다.
 *            구조체 칸 하나(볼륨 모양 `VolumeShape _volume`)도 같은 길로 그 칸 자리에서 그린다.
 *            손잡이는 (시퀀스, 원소 자리, 필드)를 들고, 되돌리기 · 알림은 시퀀스 단위다. 강체 셰이프는 이 길로 그린다
 *            (`Shape=Box, ShapeSelector=_type, ShapeCenter=_localPosition, ShapeRotation=_localRotation, ShapeScale=Physics`).
 *          틀은 컴포넌트(씬 컴포넌트가 아니면 오브젝트의 주 씬 컴포넌트)의 월드 위치 · 회전이다. 에셋 원소(래그돌 바디)는 부르는 쪽이 틀을 준다(`collectInstanceHandles`).
 *          쓰기는 인스펙터와 같은 편집 요청 길을 지나 허용 범위(`Min` · `Max`)와 알림(`onPropertyChanged`)이 같다. ImGui 를 모릅니다.
 *          층: 편집 요청이 인스펙터 Model(Panels 층)에 있어 이 기능도 Panels 층(씬 뷰 패널 곁)에 둔다 — 시각화 등록은 층을 가리지 않는다.
 *          언리얼은 형식마다 `FComponentVisualizer` 를 등록하고 Godot 은 `EditorNode3DGizmoPlugin` 을 형식마다 짓는다. 둘 다 형식마다 손 코드가 든다.
 *          컴포넌트 수 · 모드가 늘 규모를 보고 ezEngine 조작기 속성처럼 프로퍼티 메타 선언 하나로 모았다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Panels/Level/Scene/Model/PropertyShapeValue.h"
#include "Editor/Viewport/Model/Gizmo/EditorHandleDragTracker.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypedAddress.h"

namespace sw
{
    struct EnumInfo;
    struct ISequenceContainerWrapper;
    struct ObjectSnapshot;
    struct PropertyInfo;
    struct Ray;
    struct TypeInfo;

    class Component;
    class GameObjectManager;
    class TypeRegistry;
} // namespace sw

namespace sw::editor
{
    struct EditorViewportVisualizerArgs;
    struct EditorVisualizerDrawList;
    struct PropertyShapeHandleSession;
    enum class EditorSceneEditRoute : uint8; // EditorPlaySessionSubsystem.h — 값으로만 넘겨 헤더를 끌어오지 않는다

    /** @brief 값을 쓰는 쪽이 월드 배율을 먹이는 규칙입니다(`ShapeScale=`). 모양이 쓰는 쪽과 같은 규칙으로 그려야 보이는 모양이 곧 판정하는 모양이다. */
    ENUM()
    enum class PropertyShapeScaleRule : uint8
    {
        None,      ///< 배율을 보지 않는다(기본 — 빛 · 오디오 · 부력)
        Physics,   ///< 3D 물리(`PhysicsComponent::makeScaledShape` 3D): 상자 축마다, 구 최대 축, 캡슐 반지름 max(X, Z) · 반 높이 Y
        Physics2D, ///< 2D 물리(`makeScaledShape` 2D): 상자 X · Y, 원 · 구 max(X, Y), 캡슐 반지름 X · 반 높이 Y
        Transform, ///< 월드 행렬 그대로(`float3::transform( 점, world )`) — 자리 · 점 목록 · 상자 · 구 · 원기둥(구 · 원기둥은 축마다 배율, `PropertyShapeValue::_axisScale`)
        Half,      ///< 저장 값이 반 크기가 아니라 온 크기인 상자(물 · 풀 영역). 오브젝트 배율은 보지 않는다
    };

    /** @brief 모양 틀의 축 규칙입니다(`ShapeAxes=`). */
    ENUM()
    enum class PropertyShapeAxes : uint8
    {
        Local,  ///< 컴포넌트의 회전을 따른다(기본)
        World,  ///< 월드 축 — 회전을 보지 않는다(축 정렬 부피)
        Yaw,    ///< 요만 따른다 — 로컬 X 를 수평면에 눕힌 방향과 월드 위(+Y)
        Ground, ///< 틀의 X · Y 를 월드 X · Z 에 눕힌다 — XY 평면 모양(원 · float2 상자 · float2 자리)을 땅에 그린다. 회전을 보지 않는다
    };

    /** @brief 모양 틀의 원점입니다(`ShapeOrigin=`). */
    ENUM()
    enum class PropertyShapeOrigin : uint8
    {
        Center, ///< 컴포넌트의 자리가 모양의 가운데다(기본)
        Base,   ///< 컴포넌트의 자리가 캡슐의 바닥이다
        Scene,  ///< 절대 자리 0(월드 원점 기준) · 월드 축 · 배율 1 — 값이 오브젝트가 아니라 씬에 놓이는 자리다(시작 자리 · 카메라 초점)
    };

    /** @brief 모양 손잡이 명령 · 순서 — 공통 틀(`EditorHandleDragTracker.h`)에 손잡이 값 `PropertyShapeHandle` 을 넣은 것이다. 명령 종류는 `EditorDragCommandType` 그대로다. */
    using PropertyShapeHandleCommand     = EditorHandleDragCommand<PropertyShapeHandle>;
    using PropertyShapeHandleDragTracker = EditorHandleDragTracker<PropertyShapeHandle>;

    /** @brief 끌기를 마칠 때 할 일입니다(`PropertyShapeHandleViewModel::computeDragResult`). */
    ENUM()
    enum class PropertyShapeDragResult : uint8
    {
        None,   ///< 값이 바뀌지 않았거나 대상이 사라졌다
        Record, ///< 되돌리기를 남긴다
        Lost,   ///< 값은 바뀌었는데 기록할 수 없다(스냅샷이 비었거나, 끄는 중에 플레이가 시작됐거나 편집이 잠겼거나, 손잡이가 사라졌다). 오류로 알린다
    };

    /**
     * @class PropertyShapeHandleViewModel
     * @brief 손잡이 끌기의 적용과 기록입니다(메인 씬 — 메인 선택의 오브젝트).
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API PropertyShapeHandleViewModel
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 손잡이 도구가 이번 프레임에 그릴 값입니다(`gather`). */
        struct ViewState
        {
            GameObjectHandle            _object{};   ///< 손잡이의 오브젝트
            vector<PropertyShapeHandle> _listHandle; ///< 선언마다의 손잡이(월드). 비면 대상이 없거나(플레이 중 포함) 손잡이가 없다
        };

        PropertyShapeHandleViewModel();
        ~PropertyShapeHandleViewModel();
        PropertyShapeHandleViewModel( const PropertyShapeHandleViewModel& )            = delete;
        PropertyShapeHandleViewModel& operator=( const PropertyShapeHandleViewModel& ) = delete;

        /**
         * @brief 손잡이 대상(끄는 중이면 @p dragged, 아니면 메인 선택이 하나일 때 그 오브젝트)의 선언형 모양 손잡이를 @p outState 에 모읍니다(선언 목록은 @p session 의 캐시).
         * @details 플레이 중이면 편집이 막혀 대상이 없다(`_listHandle` 이 빈다).
         */
        static void gather( PropertyShapeHandleSession& session, GameObjectHandle dragged, ViewState& outState );
        /**
         * @brief 인스턴스 @p root(타입 @p type, 컴포넌트가 아닌 에셋 원소도 된다)에 손잡이 @p handle 을 레이 @p ray 로 끈 값을 편집 요청으로 씁니다.
         * @details 원소 필드 손잡이는 (시퀀스, 원소 자리, 필드) 경로로 쓴다. 알림은 부르는 쪽이 `handle.getRootProperty()` 로 한다.
         * @return 값이 바뀌었으면 true 입니다(같은 값 · 풀리지 않는 경로 · 사라진 원소는 false).
         */
        static bool applyDragTo( MutableObjectAddress root, const TypeInfo& type, const PropertyShapeHandle& handle, const Ray& ray, const TypeRegistry& registry );
        /**
         * @brief 손잡이 @p handle 이 고치는 값의 글입니다 — 인스펙터와 같은 이름 · 단위 · 허용 범위(`Radius 5.00 m (0 ~ 100)`). 대상이 사라졌으면 빈 글입니다.
         * @details 화면에서 끌면서 값과 한계를 함께 본다(언리얼 · 유니티의 크기 손잡이는 값을 보이지 않아 인스펙터를 함께 봐야 한다).
         */
        static string describeHandle( MutableObjectAddress root, const TypeInfo& type, const PropertyShapeHandle& handle, const TypeRegistry& registry );
        /** @brief 오브젝트 @p object 의 손잡이 @p handle 이 고치는 값의 글입니다. */
        static string describeHandle( GameObjectHandle object, const PropertyShapeHandle& handle );
        /** @brief 명령들을 차례로 적용합니다. */
        void apply( const vector<PropertyShapeHandleCommand>& listCommand );
        /** @brief 끌기를 마치고 되돌리기를 남긴 횟수입니다(감시 값 `Editor.PropertyShapeCommitCount`). */
        uint32 getCommitCount() const { return _commitCount; }

    private:
        void capture( const PropertyShapeHandleCommand& command );
        void drag( const PropertyShapeHandleCommand& command );
        void end( bool bCommit );
        /**
         * @brief 컴포넌트 @p component 에 손잡이 @p handle 을 레이 @p ray 로 끈 값을 편집 요청으로 씁니다(허용 범위로 자르고 `onPropertyChanged` 로 알린다).
         * @return 값이 바뀌었으면 true 입니다(같은 값 · 풀리지 않는 프로퍼티는 false — 쓰지 않는다).
         */
        FUNCTION( TestCallable )
        static bool applyDrag( Component& component, const PropertyShapeHandle& handle, const Ray& ray, const TypeRegistry& registry );
        /**
         * @brief 끌기를 마칠 때 할 일을 고릅니다. @p bCommit 은 놓기 명령의 커밋, @p bChanged 는 잡은 뒤 값이 바뀌었는지, @p bSnapshot 은 시작 전 스냅샷이 있는지,
         *        @p route 는 지금 씬 편집이 갈 길(`EditorPlaySessionSubsystem::routeSceneEdit`), @p bObjectAlive 는 대상이 살아 있는지다.
         * @details 기록은 `Record` 길에서만 한다. 손잡이는 정지 상태에서만 나오므로(`gather`) 끝에서 `PlayCopy` 면 끄는 중에 플레이가 시작돼 편집 씬의 바뀐 값이 스냅샷에 들어갔다.
         */
        FUNCTION( TestCallable )
        static PropertyShapeDragResult computeDragResult( bool bCommit, bool bChanged, bool bSnapshot, EditorSceneEditRoute route, bool bObjectAlive );

    private:
        unique_ptr<expected<ObjectSnapshot>> _pBefore;     ///< 끌기 전 스냅샷 — 형식은 .cpp 만 본다
        string                               _undoLabel;   ///< 되돌리기 이름("Edit Radius")
        GameObjectHandle                     _object;      ///< 스냅샷을 찍은 대상
        uint32                               _commitCount; ///< 되돌리기를 남긴 끌기 수
        uint8                                _bChanged;    ///< 잡은 뒤 값이 바뀌었다 — 바뀌지 않은 끌기는 기록하지 않는다
    };

    /**
     * @struct PropertyShapeHandleSession
     * @brief 손잡이 도구 한 벌(명령 순서 · 적용 · 이번 프레임 값)입니다. 도구는 시각화 등록 줄의 정적 함수라 `SceneViewSubsystem` 이 소유한다(`getPropertyShapeSession`).
     */
    struct SW_EDITOR_API PropertyShapeHandleSession
    {
        /**
         * @struct Info
         * @brief 프로퍼티 하나의 모양 선언입니다(`Shape=` 메타를 읽은 것). 프로퍼티 포인터는 그 프레임에만 쓴다 — 핫 리로드가 타입을 다시 올리면 낡는다.
         */
        struct SW_EDITOR_API Info
        {
            const PropertyInfo*    _pProperty{ nullptr };              ///< 값 프로퍼티(반지름 · 반 크기 · 반각 · 방향). 형식에 단 선언(`REFLECT( Meta = "Shape=Box" )`)이면 nullptr 이고 단위 상자다
            const PropertyInfo*    _pRangeProperty{ nullptr };         ///< 둘째 값 프로퍼티(`ShapeRange=` — 원뿔 길이 · 캡슐 반 높이). 다른 모양은 nullptr
            const PropertyInfo*    _pCenterProperty{ nullptr };        ///< 원점 오프셋 float3 프로퍼티(`ShapeCenter=`). 없으면 nullptr
            const PropertyInfo*    _pRotationProperty{ nullptr };      ///< 틀 안 회전 float3 오일러 각 프로퍼티(`ShapeRotation=`). 없으면 nullptr
            const PropertyInfo*    _pSelectorProperty{ nullptr };      ///< 모양을 고르는 열거 프로퍼티(`ShapeSelector=`). 없으면 `_type` 하나다
            const EnumInfo*        _pSelectorEnum{ nullptr };          ///< `_pSelectorProperty` 의 열거 정보
            uint16                 _typeMask{ 0 };                     ///< 적은 모양들(`1 << PropertyShapeType`) — 고르는 열거가 이 밖을 고르면 그리지 않는다
            PropertyShapeType      _type{ PropertyShapeType::Sphere }; ///< 고르는 열거가 없을 때의 모양
            PropertyShapeAxes      _axes{ PropertyShapeAxes::Local };
            PropertyShapeOrigin    _origin{ PropertyShapeOrigin::Center };
            PropertyShapeScaleRule _scaleRule{ PropertyShapeScaleRule::None };
            uint8                  _bCenterUnscaled{ SW_FALSE }; ///< `ShapeCenter=` 칸이 배율 없는 `Shape=Point` 다. 그 자리를 쓰는 쪽이 배율을 먹이지 않으므로 오프셋에도 먹이지 않는다

            /**
             * @brief 타입 @p type(상속 포함)의 모양 선언을 @p outListDecl 뒤에 붙입니다(비우지 않는다).
             * @return 선언이 틀리면(모르는 모양 · 값 형식이 맞지 않음 · 원뿔 · 캡슐을 적고 `ShapeRange` 가 없거나 float32 가 아님 · 원뿔 · 캡슐 없는 `ShapeRange` ·
             *         모르는 `ShapeAxes` · `ShapeOrigin` · `ShapeScale` 값 · 캡슐 밖의 `ShapeOrigin=Base` · 각 · 방향 모양의 `ShapeScale` · 자리 · 점 목록 · 상자 · 구 · 원기둥 밖의 `ShapeScale=Transform` ·
             *         물리 규칙이 없는 모양(자리 · 점 목록 · 사각형)의 `Physics` 배율 · 상자 밖의 `ShapeScale=Half` · 상자가 아닌 형식 선언 · 벡터(float3 · float2)가 아닌 `ShapeCenter` · float3 · Radians 가 아닌 `ShapeRotation` ·
             *         `|` 로 여럿 적은 모양에 `ShapeSelector` 가 없음 · 적은 모양과 같은 이름의 열거자가 없음 · 고르는 열거와 함께 쓴 `ShapeOrigin`) 그 오류입니다 — 앞에서 읽은 선언은 남는다.
             *         폴백으로 그리지 않는다: 틀린 선언은 그 타입의 모양 전부를 막고 오류를 남긴다.
             */
            static expected<void> collect( const TypeInfo& type, vector<Info>& outListDecl );
            /**
             * @brief 인스턴스 @p pInstance 의 지금 값으로 틀 @p ownerFrame(컴포넌트의 월드 자세 — `ShapeAxes=World` 면 축을 월드 축으로 바꾸고, `ShapeOrigin=Scene` 이면 원점도 바꾼다) 위의 모양 값을 만듭니다.
             * @details 저장 → 월드 배율은 `_scaleRule` 이 틀의 배율(`PropertyShapeFrame::_scale`)에서 정한다.
             */
            PropertyShapeValue makeValue( const void* pInstance, const PropertyShapeFrame& ownerFrame ) const;
            /** @brief 인스턴스 @p pInstance 가 지금 그리는 모양입니다 — 고르는 열거가 없으면 `_type`, 있으면 그 값의 열거자 이름. 열거자 밖 값이나 적지 않은 모양이면 없음입니다(그리지 않는다). */
            optional<PropertyShapeType> findSelectedType( const void* pInstance ) const;
        };

        /** @brief 형식 안에서 선언을 든 구조체 칸 · 구조체 시퀀스 칸 하나입니다(`PropertyShapeHandleSession::collectNestedProperties`). */
        struct NestedField
        {
            const PropertyInfo*              _pProperty{ nullptr };
            const ISequenceContainerWrapper* _pSequence{ nullptr };  ///< 구조체 시퀀스면 그 래퍼, 구조체 칸 하나면 nullptr
            const TypeInfo*                  _pFieldType{ nullptr }; ///< 칸(또는 원소) 형식 — 선언은 쓸 때 `collectDeclarations` 로 찾는다(표 안 포인터는 삽입이 표를 옮기면 낡는다)
        };

        PropertyShapeHandleDragTracker                      _tracker;
        PropertyShapeHandleViewModel                        _viewModel;
        PropertyShapeHandleViewModel::ViewState             _state;
        vector<PropertyShapeHandleCommand>                  _listCommand;                ///< 이번 프레임에 낸 명령(재사용 버퍼)
        vector<const TypeInfo*>                             _listReportedType;           ///< 틀린 선언을 이미 알린 타입 — 프레임마다 같은 오류를 쌓지 않는다
        unordered_map<const TypeInfo*, vector<Info>>        _mapDeclaration;             ///< 타입마다 모은 선언 — 메타데이터를 프레임마다 다시 풀지 않는다(타입 표 세대가 바뀌면 비운다)
        unordered_map<const TypeInfo*, vector<NestedField>> _mapNestedField;             ///< 타입마다 선언을 든 칸만 추린 목록 — 프레임마다 모든 칸을 형식 표에서 다시 찾지 않는다(`_mapDeclaration` 과 함께 비운다)
        uint32                                              _declarationGeneration{ 0 }; ///< `_mapDeclaration` 을 모은 타입 표 세대(`TypeRegistry::getGeneration`)
        uint32                                              _drawnHandleCount{ 0 };      ///< 지난 프레임에 그린 손잡이 수(감시 값 `Editor.PropertyShapeHandleCount`)
        vector<GameObjectHandle>                            _listShapeOwner;             ///< 선택 가운데 모양 선언이 있는 컴포넌트를 든 오브젝트(`collectShapeOwners`)
        uint64                                              _shapeOwnerDigest{ 0 };      ///< `_listShapeOwner` 를 모은 선택 차례 · 구조 세대 · 타입 표 세대

        /** @brief 타입 @p type 의 선언 목록(캐시 참조)입니다. 틀렸으면 빈 목록이고 그 타입의 첫 오류만 로그로 남긴다. 다음 호출 전까지만 쓴다. */
        const vector<Info>& collectDeclarations( const TypeInfo& type );
        /** @brief 타입 @p type 안에서 선언을 든 구조체 칸 · 구조체 시퀀스 칸 목록(캐시 참조)입니다. 다음 호출 전까지만 쓴다. */
        const vector<NestedField>& collectNestedProperties( const TypeInfo& type );
        /**
         * @brief 선택 @p listHandle 의 앞 `EditorVisualizerDrawList::kMaxDrawnSelectionCount` 개 가운데 모양 선언이 있는 컴포넌트를 든 오브젝트만 선택 차례로 반환합니다(캐시 참조).
         * @details 선택 차례 @p selectionRevision · 구조 세대(컴포넌트 붙이기와 떼기 · 오브젝트 생성과 파괴) · 타입 표 세대가 그대로면 다시 모으지 않는다.
         *          활성 여부는 이 셋이 알리지 않으므로 거르지 않는다. 그리는 쪽이 본다.
         */
        const vector<GameObjectHandle>& collectShapeOwners( const GameObjectManager& manager, const vector<GameObjectHandle>& listHandle, uint64 selectionRevision );
        /**
         * @brief 인스턴스 @p pInstance(타입 @p type)의 선언형 모양 손잡이를 틀 @p frame 위에 모아 @p outListHandle 뒤에 붙입니다(`_componentID` 는 @p componentID).
         * @details 깊이 0 선언과 구조체 시퀀스 원소의 선언을 함께 돈다. 씬 밖 대상(래그돌 미리보기의 바디)이 쓴다. 쓰기는 `PropertyShapeHandleViewModel::applyDragTo`.
         */
        void collectInstanceHandles( const TypeInfo& type, const void* pInstance, const PropertyShapeFrame& frame, uint64 componentID, vector<PropertyShapeHandle>& outListHandle );
    };

    /** @brief 선택된 오브젝트들의 선언형 모양을 선 값으로 모읍니다(시각화 `property_shapes` 의 모으기 — 플레이 중에도 그린다). */
    struct PropertyShapeGatherer
    {
        static void gather( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList );
    };
} // namespace sw::editor
