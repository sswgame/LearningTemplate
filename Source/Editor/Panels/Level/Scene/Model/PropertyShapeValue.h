/**
 * @file PropertyShapeValue.h
 * @brief 프로퍼티 메타로 선언한 모양(`Meta = "Shape=Sphere"`)의 값과 계산입니다 — 월드 틀, 모양 값, 그 모양의 선 · 손잡이, 손잡이를 끈 새 값(ImGui · 씬 없음).
 * @details ezEngine 조작기 · 시각화 속성(`ezSphereManipulatorAttribute` · `ezConeVisualizerAttribute`), 언리얼 `MakeEditWidget`, 유니티 `Handles.RadiusHandle` 자리다 —
 *          컴포넌트가 손 코드 없이 프로퍼티 메타 한 줄로 씬 뷰 모양과 손잡이를 얻는다. 선언을 읽고 값을 쓰는 쪽은 `PropertyShapeHandleViewModel.h`.
 *          손잡이 도구 View 가 셰이프 · 씬 헤더 없이 들 수 있게 값만 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PhysicsShapeScale;
    struct Ray;
} // namespace sw

namespace sw::editor
{
    struct EditorVisualizerDrawList;
    struct EditorVisualizerLine;

    /** @brief 프로퍼티 메타 `Shape=` 가 고르는 모양입니다. */
    ENUM()
    enum class PropertyShapeType : uint8
    {
        Sphere,     ///< float32 반지름 — 세 원. 숫자 모양(구 · 원 · 캡슐)은 float2 · float3 칸에 달면 그 x 를 쓴다(지역 볼륨 `_halfExtents.x`)
        Box,        ///< float3 반 크기 — 상자 12 모서리. float2 면 로컬 XY 사각형이다(2D 셰이프)
        Cone,       ///< float32 반각(rad) + `ShapeRange=` 가 가리키는 float32 길이 — 꼭짓점이 원점, 축은 로컬 +Z(빛 방향과 같다)
        Arrow,      ///< float3 로컬 방향 — 원점에서 그 방향으로 고정 길이 화살표
        Circle,     ///< float32 반지름 — 로컬 XY 평면의 원 하나(2D 빛 · 2D 범위)
        Capsule,    ///< float32 반지름 + `ShapeRange=` 가 가리키는 float32 원기둥 반 높이 — 축은 로컬 +Y(`ShapeOrigin=Base` 면 바닥이 원점, 캐릭터 컨트롤러)
        Cylinder,   ///< float3 하나 — x 반지름 · y 반 높이(z 는 쓰지 않는다), 축은 로컬 +Y 이고 가운데가 원점(내비 장애물 원기둥)
        Points,     ///< `vector<float3>` 로컬 점 목록 — 점을 이은 꺾은선과 점마다의 손잡이(스플라인 조절점 · 강 경로 · 흐름 경로, 언리얼 `MakeEditWidget` 배열 · Godot Path3D 자리)
        Rect,       ///< float32 너비(로컬 X) + `ShapeRange=` 가 가리키는 float32 높이(로컬 Y) — 가운데가 원점인 사각형과 빛이 나가는 쪽(+Z)의 짧은 선(면광원)
        Point,      ///< float3 자리 하나(float2 면 로컬 XY 평면) — 원점에서 그 자리까지의 선과 십자(오프셋 · 링크 끝 · 시작 자리)
        Spots,      ///< `vector<float3>` 서로 이어지지 않는 자리 목록 — 점마다 십자와 손잡이(스폰 자리 · 배치 목록). 이어진 길이면 `Points` 다
        Sector,     ///< Radians 반각 + `ShapeRange=` 가 가리키는 float32 길이 — 로컬 XZ 평면의 부채꼴, 가운데가 로컬 +Z(수평으로 재는 시야 · 범위). 180° 까지 연다
        Heading,    ///< Radians 하나 — 로컬 +X 에서 +Z 쪽으로 도는 수평 방향 화살표(바람 · 물살)
        SoundRange, ///< hashed_string 사운드 이벤트 이름 — 그 이벤트가 쓰는 감쇠 프리셋의 최소 · 최대 거리 구. 프리셋은 여러 이벤트가 함께 써 손잡이가 없다(고치는 곳은 오디오 패널)
        Count
    };

    /** @brief 모양이 값을 담는 칸의 꼴입니다. 받는 형식과 읽는 법은 `PropertyShapeHandleViewModel.cpp` 가 꼴마다 정합니다. */
    ENUM()
    enum class PropertyShapeValueType : uint8
    {
        Number,     ///< float32 (벡터 칸이면 그 x)
        Vector,     ///< float3 · float2
        Angle,      ///< Radians
        PointList,  ///< vector<float3>
        SoundEvent, ///< hashed_string 사운드 이벤트 이름
        Count
    };

    /**
     * @struct PropertyShapeFrame
     * @brief 모양을 놓는 월드 틀입니다 — 원점, 회전만 든 세 단위 축, 축마다의 월드 배율 크기(`_scale`).
     * @details 배율을 값에 먹일지는 그 값을 쓰는 쪽의 규칙이다(`PropertyShapeScaleRule` — 점광 반경 · 오디오 존은 보지 않고, 캐릭터 캡슐은 물리 규칙으로 본다).
     *          축은 배율을 뺀 방향이라 배율은 `_scale` 로만 들어간다.
     */
    struct SW_EDITOR_API PropertyShapeFrame
    {
        float3 _origin{};
        float3 _axisX{ 1.0f, 0.0f, 0.0f };
        float3 _axisY{ 0.0f, 1.0f, 0.0f };
        float3 _axisZ{ 0.0f, 0.0f, 1.0f };
        float3 _scale{ 1.0f, 1.0f, 1.0f }; ///< 로컬 축마다 월드 배율의 크기(부호 없음)
        float3 _sceneOrigin{};             ///< 절대 자리 0 이 놓인 씬 자리(`WorldOrigin::toLocal`) — `ShapeOrigin=Scene` 의 원점
        bool   _bPlaced{ true };           ///< 오브젝트에 자리(씬 컴포넌트)가 있다. 없으면 `ShapeOrigin=Scene` 모양만 그린다

        /** @brief 로컬 축 @p axis(0 X, 1 Y, 2 Z)입니다. */
        const float3& getAxis( uint32 axis ) const;
        /** @brief 로컬 방향을 월드 방향으로 돌립니다. */
        float3 toWorldVector( const float3& local ) const;
        /** @brief 월드 방향을 로컬 방향으로 돌립니다(축이 직교 단위라 내적이 곧 역회전이다). */
        float3 toLocalVector( const float3& world ) const;
    };

    /** @brief 손잡이가 바꾸는 값입니다. */
    ENUM()
    enum class PropertyShapeHandleType : uint8
    {
        Radius,         ///< 구(±X · ±Y · ±Z) · 원(±X · ±Y) · 캡슐(±X · ±Z) 반지름
        BoxExtent,      ///< 상자 반 크기의 한 축
        ConeAngle,      ///< 원뿔 반각 — 테두리 원 위의 점(±X · ±Y)을 축에서 멀리 끌면 넓어진다
        ConeRange,      ///< 원뿔 길이 — 축(+Z) 끝
        ArrowTip,       ///< 화살표 끝 — 끈 자리 쪽으로 방향을 돌린다(길이는 지킨다)
        CapsuleHeight,  ///< 캡슐 원기둥 반 높이 — 축(±Y) 끝의 반구 꼭대기까지의 거리로 끈다
        CylinderRadius, ///< 원기둥 반지름(float3 의 x) — 옆(±X · ±Z)으로 끈다
        Point,          ///< 점 목록의 점 하나(`_elementIndex`) — 잡은 점을 지나 레이에 수직인 평면(보는 면) 위로 끈다
        RectWidth,      ///< 사각형 너비 — 옆(±X) 변의 가운데. 가운데가 원점이라 끈 거리의 두 배가 너비다
        RectHeight,     ///< 사각형 높이(`ShapeRange=` 프로퍼티) — 위아래(±Y) 변의 가운데
        Offset,         ///< 자리 하나(float3 · float2) — `Point` 처럼 보는 면 위로 끈다. float2 면 틀의 XY 평면 위다
        SectorAngle,    ///< 부채꼴 반각 — 옆선 가운데를 틀의 XZ 평면 위로 끈다
        HeadingAngle,   ///< 수평 방향의 각 — 화살표 끝을 틀의 XZ 평면 위로 끈다
    };

    /**
     * @struct PropertyShapeHandle
     * @brief 손잡이 하나입니다. 바꿀 프로퍼티(컴포넌트 id · 이름, 구조체 시퀀스 원소의 필드면 그 시퀀스와 자리), 잡은 때의 틀 · 값, 화면에 그릴 자리를 든다.
     * @details 끄는 동안은 잡은 때의 값으로 계산한다(`computeDraggedNumber` · `computeDraggedVector`).
     */
    struct SW_EDITOR_API PropertyShapeHandle
    {
        PropertyShapeFrame      _frame{};
        float3                  _center{};                        ///< 손잡이 축의 시작점(월드) — 끈 거리를 여기서 잰다
        float3                  _direction{};                     ///< 손잡이 축(월드 단위 벡터)
        float3                  _position{};                      ///< 손잡이 위치(월드)
        float3                  _vector{};                        ///< 잡은 때의 벡터 값(상자 반 크기 · 화살표 로컬 방향)
        hashed_string           _property{};                      ///< 쓰는 프로퍼티. 깊이 0 이름이고, `_listProperty` 가 있으면 그 원소 형식의 필드 이름이다
        hashed_string           _listProperty{};                  ///< 모양이 구조체 시퀀스 원소 · 구조체 칸의 필드일 때 그 칸(깊이 0 이름, 예: 강체 `_listShape` · 볼륨 `_volume`). 깊이 0 선언이면 비어 있다
        uint32                  _listIndex{ 0 };                  ///< `_listProperty` 가 시퀀스일 때 원소 자리(구조체 칸이면 0)
        uint64                  _componentID{ 0 };                ///< 대상 컴포넌트
        float3                  _vectorScale{ 1.0f, 1.0f, 1.0f }; ///< 벡터 값의 저장 → 월드 배율(`BoxExtent` 가 끈 거리를 나눠 저장 값으로 되쓴다)
        float32                 _number{ 0.0f };                  ///< 잡은 때의 float32 값(월드 — `CapsuleHeight` 는 캡슐 반지름을 뺄 때 쓴다)
        float32                 _range{ 0.0f };                   ///< 잡은 때의 둘째 값(월드 — `ConeAngle` 은 꼭짓점에서 테두리 원 중심까지)
        float32                 _numberScale{ 1.0f };             ///< float32 값의 저장 → 월드 배율(끈 거리를 나눠 저장 값으로 되쓴다)
        float32                 _rangeScale{ 1.0f };              ///< 둘째 값의 저장 → 월드 배율
        float32                 _heightSpan{ 1.0f };              ///< `CapsuleHeight` — 축 시작점에서 꼭대기까지가 (반 높이 + 반지름)의 몇 배인지(가운데 원점 1, 바닥 원점 2)
        uint32                  _elementIndex{ 0 };               ///< `Point` — 점 목록에서의 자리
        uint32                  _axis{ 0 };                       ///< 로컬 축(0 X, 1 Y, 2 Z)
        float32                 _sign{ 1.0f };                    ///< 로컬 축의 양(+1)과 음(-1)
        PropertyShapeHandleType _type{ PropertyShapeHandleType::Radius };
        uint8                   _bPlanar{ SW_FALSE }; ///< 벡터 값이 float2 다 — `Offset` 을 틀의 XY 평면 위로 끈다

        /** @brief 값이 벡터 하나이면(상자 반 크기 · 화살표 · 원기둥 · 자리) true, float32 · 점 목록의 원소이면 false 입니다. */
        bool isVectorValue() const
        {
            return _type == PropertyShapeHandleType::BoxExtent || _type == PropertyShapeHandleType::ArrowTip || _type == PropertyShapeHandleType::CylinderRadius ||
                   _type == PropertyShapeHandleType::Offset;
        }
        /** @brief 되돌리기 · 알림(`onPropertyChanged`)의 단위인 깊이 0 프로퍼티입니다. 원소 필드면 그 시퀀스다. */
        const hashed_string& getRootProperty() const { return _listProperty.empty() ? _property : _listProperty; }
        /** @brief 같은 손잡이(같은 컴포넌트 · 시퀀스 원소 · 프로퍼티 · 종류 · 점 자리 · 축 · 부호)이면 true 입니다. 도구가 끄는 손잡이를 강조할 때 본다. */
        bool isSameHandle( const PropertyShapeHandle& other ) const;
        /**
         * @brief 레이 @p ray 가 가리키는 자리로 끈 float32 저장 값입니다(반지름 · 반각 · 길이 — 월드 거리를 그 값의 배율로 나눈다).
         * @details 길이는 월드에서 `PropertyShapeValue::kMinExtent` 로 아래를 막는다. 반각은 0 ~ `PropertyShapeValue::kMaxConeAngle`, 캡슐 반 높이는 0 이상이다.
         *          끈 거리는 손잡이 축 위에서 레이와 가장 가까운 점이다(`Ray::computeClosestAxisParameter`).
         *          부채꼴 반각(0 ~ π) · 수평 방향은 레이가 틀의 XZ 평면과 만난 자리의 각이고, 만나지 않으면 잡은 값이다. 방향은 잡은 값에서 가까운 쪽으로 돈다(0 을 지나도 한 바퀴 튀지 않는다).
         */
        float32 computeDraggedNumber( const Ray& ray ) const;
        /**
         * @brief 레이 @p ray 가 가리키는 자리로 끈 float3 저장 값입니다(상자 반 크기는 그 축만 배율로 나눈다, 화살표는 잡은 길이를 지킨 새 방향이고 잡은 길이가 0 이면 단위 길이).
         * @details 원기둥 반지름은 옆 축 어느 쪽에서 끌어도 x 에, 원기둥 반 높이(`BoxExtent` 축 Y)는 y 에 쓴다. 점(`Point`)은 잡은 점을 지나 레이에 수직인 평면 위의 자리다(배율로 나눈 로컬 점).
         */
        float3 computeDraggedVector( const Ray& ray ) const;
    };

    struct PropertyShapeValue;

    /**
     * @struct PropertyShapeTypeInfo
     * @brief 모양마다의 값 꼴 · 선언 규칙 · 배율 · 선 · 손잡이입니다. 모양을 더할 때는 열거자와 이 표의 줄 하나를 더합니다.
     */
    struct SW_EDITOR_API PropertyShapeTypeInfo
    {
        PropertyShapeValueType _valueType;
        bool                   _bUsesRange;        ///< 둘째 값(`ShapeRange=` — 원뿔 · 부채꼴 길이 · 캡슐 반 높이 · 사각형 높이)을 쓴다
        bool                   _bAcceptsScale;     ///< `ShapeScale=` 을 적을 수 있다(반각 · 방향은 배율과 상관없다)
        bool                   _bAllowsBaseOrigin; ///< `ShapeOrigin=` 을 적을 수 있다
        /** @brief `ShapeScale=Transform` 의 배율을 값에 옮깁니다. 축마다의 배율을 받지 못하는 모양은 nullptr(선언이 거절된다)입니다. */
        void ( *_applyTransformScale )( const float3& scale, PropertyShapeValue& inoutValue );
        /** @brief 물리 규칙의 배율을 값에 옮깁니다. 배율을 먹지 않는 모양은 nullptr 입니다. */
        void ( *_applyPhysicsScale )( const PhysicsShapeScale& shapeScale, PropertyShapeValue& inoutValue );
        void ( *_addLines )( const PropertyShapeValue& value, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList );
        /** @brief 손잡이를 모읍니다. 보여 주기만 하는 모양은 nullptr 입니다. */
        void ( *_collectHandles )( const PropertyShapeValue& value, uint64 componentID, const hashed_string& property, const hashed_string& rangeProperty,
                                   vector<PropertyShapeHandle>& outListHandle );

        /** @brief @p type 의 줄입니다. */
        static const PropertyShapeTypeInfo& find( PropertyShapeType type );
    };

    /**
     * @struct PropertyShapeValue
     * @brief 선언 하나의 지금 값입니다: 모양, 틀, 저장 값(float32 는 `_number`, float3 는 `_vector`), 둘째 값(`_range`: 원뿔 길이 · 캡슐 반 높이),
     *        저장 → 월드 배율(`_numberScale` · `_rangeScale` · `_vectorScale` — 쓰는 쪽 규칙으로 정한다, `PropertyShapeHandleSession::Info::makeValue`).
     */
    struct SW_EDITOR_API PropertyShapeValue
    {
        /** @brief 손잡이를 끌어 줄일 수 있는 가장 작은 길이(m)입니다. 0 이면 모양이 사라져 다시 잡을 수 없다. */
        static constexpr float32 kMinExtent = 0.01f;
        /** @brief 그릴 · 끌 수 있는 원뿔 반각의 끝(rad, 약 87.7°)입니다. 90° 에서 테두리 원이 무한히 커진다. */
        static constexpr float32 kMaxConeAngle = 1.53f;
        /** @brief 화살표 길이(m)입니다 — 방향만 고치는 값이라 길이는 정해 둔다(ezEngine 방향 시각화의 고정 배율 자리). */
        static constexpr float32 kArrowLength = 1.0f;
        /** @brief 화살촉 길이 ÷ 화살표 길이입니다. */
        static constexpr float32 kArrowHeadRatio = 0.2f;
        /** @brief 원 하나를 긋는 선분 수입니다. */
        static constexpr uint32 kCircleSegmentCount = 32;
        /** @brief 자리 하나를 보이는 십자의 반 길이(m)입니다. */
        static constexpr float32 kMarkerHalfSize = 0.15f;
        /** @brief 손잡이를 둘 수 있는 가장 작은 배율입니다. 0 배율은 끈 거리를 저장 값으로 되돌릴 수 없다(물리도 짓지 않는 모양). */
        static constexpr float32 kMinScale = 1.0e-4f;

        PropertyShapeFrame _frame{};
        vector<float3>     _listPoint{}; ///< `Points` 의 저장 값(로컬)
        float3             _vector{};
        float32            _number{ 0.0f };
        float32            _range{ 0.0f };
        float3             _vectorScale{ 1.0f, 1.0f, 1.0f };
        float3             _axisScale{ 1.0f, 1.0f, 1.0f }; ///< 구 · 원기둥의 로컬 축마다 배율(`ShapeScale=Transform`). 축마다 다르면 타원체 · 타원 기둥으로 그리고 손잡이는 각 축 끝이다
        float32            _numberScale{ 1.0f };
        float32            _rangeScale{ 1.0f };
        PropertyShapeType  _type{ PropertyShapeType::Sphere };
        uint8              _bBaseOrigin{ 0 };  ///< 캡슐 바닥이 틀 원점이다(`ShapeOrigin=Base`). 아니면 가운데가 원점이다
        uint8              _bPlanar{ 0 };      ///< 벡터 값이 float2 다(2D 셰이프 반 크기). 상자는 로컬 XY 사각형으로 그리고 Z 쪽 손잡이가 없다
        uint8              _bSceneOrigin{ 0 }; ///< 틀 원점이 절대 자리 0 이다(`ShapeOrigin=Scene`). 원점에서 자리까지의 선은 긋지 않는다(씬을 가로지르기만 한다)

        /** @brief 모양의 선을 @p outDrawList 에 더합니다(@p prototype 의 색 · 굵기 · 역할을 쓴다). */
        void addLines( const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList ) const;
        /**
         * @brief 모양의 손잡이를 @p outListHandle 뒤에 붙입니다(비우지 않는다). 원뿔 길이 · 캡슐 반 높이 손잡이는 @p rangeProperty 를 쓴다.
         * @details 값의 배율이 `kMinScale` 보다 작으면 손잡이가 없다. 구 6, 상자 6(평면 상자 4), 원뿔 5(반각 4 · 길이 1. 길이가 `kMinExtent` 보다 짧으면 반각 손잡이는 없다), 화살표 1, 원 4, 캡슐 6(바닥 원점이면 5, 바닥 쪽 높이 손잡이는 없다),
         *          원기둥 6(반지름 4 · 반 높이 2), 사각형 4(너비 2 · 높이 2), 점 목록은 점마다 1, 자리 1, 부채꼴 3(반각 2 · 길이 1, 짧으면 길이만), 수평 방향 1, 소리 거리 0 이다. 점 손잡이는 방향이 0 이다(축이 없어 그리는 쪽이 밀지 않는다).
         */
        void collectHandles( uint64 componentID, const hashed_string& property, const hashed_string& rangeProperty, vector<PropertyShapeHandle>& outListHandle ) const;
        /** @brief 화살표가 가리키는 월드 단위 방향입니다(로컬 방향이 0 이면 로컬 +Z). */
        float3 computeArrowDirection() const;
        /** @brief 월드 float32 값(저장 값 × 배율)입니다. */
        float32 getWorldNumber() const { return _number * _numberScale; }
        /** @brief 월드 둘째 값입니다. */
        float32 getWorldRange() const { return _range * _rangeScale; }
        /** @brief 월드 벡터 값(축마다 배율을 곱한다)입니다. */
        float3 getWorldVector() const { return float3::multiply( _vector, _vectorScale ); }
        /** @brief 점 목록의 @p index 번째 점(월드)입니다. */
        float3 computeWorldPoint( uint32 index ) const;
        /** @brief 캡슐 가운데(월드)입니다 — 바닥 원점이면 원점에서 +Y 로 (반 높이 + 반지름). */
        float3 computeCapsuleCenter() const;
    };
} // namespace sw::editor
