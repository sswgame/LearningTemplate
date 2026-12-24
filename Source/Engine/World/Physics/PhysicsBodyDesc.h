/**
 * @file PhysicsBodyDesc.h
 * @brief 바디, 관절, 캐릭터를 만드는 서술자입니다. 2D 와 3D 가 같은 템플릿 하나를 쓰고, 차원 트레이트(`PhysicsDimension3D`, `PhysicsDimension2D`)가
 *        벡터, 회전, 각속도, 셰이프 타입만 바꿉니다.
 * @details 서술자는 런타임 값이다(데이터 파일에 쓰지 않는다). 재질과 레이어는 이름이 아니라 씬이 아는 값으로 넘긴다.
 *          백엔드와 관계없는 검증은 서술자의 `validate` 가 하고, 씬 인터페이스의 공통 입구(`createBody` 등)가 백엔드에 넘기기 전에 부른다.
 *          재질은 이름으로 씬의 재질 테이블에서 찾고(`PhysicsSettings`, 없으면 오류를 남기고 만들지 않는다), 레이어는 번호다(`PhysicsSettings::findLayerIndex`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/RigidTransform.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

namespace sw
{
    /** @brief 3D 물리의 차원 트레이트입니다. */
    struct PhysicsDimension3D
    {
        using Vector    = float3;
        using Rotation  = quaternion; ///< 바디 회전이다.
        using Angular   = float3;     ///< 각속도와 토크다(축 × 크기).
        using ShapeDesc = PhysicsShapeDesc3D;
        using Scene     = IPhysicsScene3D; ///< 이 차원의 씬 인터페이스다(3D 만의 기능까지 든다).

        /** @brief 씬이 시뮬레이션 상태(속도 · 잠 · 접촉 캐시)를 바이트로 뜨고 되돌리는지입니다(`IPhysicsScene::supportsSimulationState`). */
        static constexpr bool kSupportsSimulationState = true;

        /** @brief 이 차원이 만들 수 있는 관절 종류인지 봅니다. 3D 는 모든 종류를 만듭니다. */
        static constexpr bool supportsJoint( PhysicsJointType ) { return true; }
    };
} // namespace sw

namespace sw
{
    /** @brief 2D 물리의 차원 트레이트입니다. XY 평면이며, 회전은 Z 축 둘레의 각(라디안)입니다. */
    struct PhysicsDimension2D
    {
        using Vector    = float2;
        using Rotation  = float32;
        using Angular   = float32;
        using ShapeDesc = PhysicsShapeDesc2D;
        using Scene     = IPhysicsScene2D; ///< 이 차원의 씬 인터페이스다. 바퀴 차 · 소프트 바디 · 부력은 Box2D 에 없어 선언도 없다.

        /** @brief Box2D v3 에는 월드 상태를 뜨는 API 가 없어 2D 씬은 접촉 캐시를 리플레이 키에 싣지 못합니다. */
        static constexpr bool kSupportsSimulationState = false;

        /** @brief 이 차원이 만들 수 있는 관절 종류인지 봅니다. 평면에는 스윙이 없어 Cone 을, Box2D 3 에는 도르래 관절이 없어 Pulley 를 만들지 않습니다. */
        static constexpr bool supportsJoint( PhysicsJointType type ) { return type != PhysicsJointType::Cone && type != PhysicsJointType::Pulley; }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 바디 하나를 만드는 값입니다.
     * @details 셰이프가 둘 이상이면 컴파운드 바디다. `_sharedShape` 가 유효하면 `_listShape` 대신 미리 만든 셰이프를 쓴다
     *          (`createShape`. 같은 형태의 파편이나 탄피를 대량으로 만들 때 셰이프를 다시 만들지 않는다).
     */
    template <typename TDimension>
    struct PhysicsBodyDesc
    {
        using Vector    = typename TDimension::Vector;
        using Rotation  = typename TDimension::Rotation;
        using Angular   = typename TDimension::Angular;
        using ShapeDesc = typename TDimension::ShapeDesc;

        vector<ShapeDesc>  _listShape;
        Vector             _position{};
        Rotation           _rotation{};
        Vector             _linearVelocity{};
        Angular            _angularVelocity{};
        uint64             _userData{ 0 };           ///< 이벤트와 질의 결과가 돌려주는 값이다(엔진은 소유 오브젝트 id 를 싣는다).
        hashed_string      _material{};              ///< 셰이프가 재질을 지정하지 않았을 때의 재질 이름이다(비면 물리 설정의 `_defaultMaterial`).
        PhysicsShapeHandle _sharedShape{};           ///< 미리 만든 셰이프다(`createShape`). 유효하면 `_listShape` 를 보지 않는다.
        float32            _mass{ 0.0f };            ///< 0 이면 셰이프 부피 × 밀도를 쓴다.
        float32            _linearDamping{ 0.05f };  ///< 선속도 감쇠(1/초)
        float32            _angularDamping{ 0.05f }; ///< 각속도 감쇠(1/초)
        float32            _gravityFactor{ 1.0f };   ///< 중력 배율(0 이면 떠 있다)
        PhysicsBodyType    _type{ PhysicsBodyType::Dynamic };
        uint8              _layer{ 0 };        ///< 충돌 레이어 번호다(`PhysicsSettings::findLayerIndex`).
        bool               _bTrigger{ false }; ///< 감지만 하고 막지 않는다(유니티 isTrigger, Jolt sensor, Box2D sensor).
        /**
         * @brief 막지 않고 겹침만 낸다(Box2D 센서)는 표시입니다. `_bTrigger` 와 달리 이벤트 · 질의에서 트리거로 치지 않습니다.
         * @details 막는 콜라이더도 겹침만 측정하는 2D 콜라이더(`BoxCollider2DComponent`)가 쓴다 — 막는 것과 트리거가 모두 센서여야 키네마틱끼리도 겹침이 난다.
         *          이 쌍의 이벤트는 겹침(`PhysicsContactEvent::isOverlap`)이고, 트리거를 빼는 질의(`PhysicsQueryFilter::_bIncludeTriggers`)에도 보인다.
         *          Jolt 는 센서로 만들지만 이벤트에 트리거로 알린다(3D 에서 쓰는 곳이 없다).
         */
        bool _bOverlapOnly{ false };
        bool _bContinuous{ false };      ///< 빠른 바디가 얇은 바디를 지나치지 않도록 연속 충돌로 측정한다(Jolt LinearCast, Box2D bullet).
        bool _bAllowSleep{ true };       ///< 멈추면 잠들어 시뮬레이션 비용을 내지 않는다.
        bool _bAllowTypeChange{ false }; ///< Static 으로 만든 바디를 나중에 Kinematic 이나 Dynamic 으로 바꿀 수 있게 한다(Jolt 는 만들 때 정한다).
        bool _bLockRotation{ false };    ///< 회전하지 않는다(2D 캐릭터, 3D 는 관성을 무한으로 둔다).

        /**
         * @brief 서술이 맞는지 봅니다. 레이어 번호가 `CollisionLayers::kLayerCount` 아래이고, 자세 · 속도가 유한하며, 질량 · 감쇠가 0 이상인 유한한 값이고 중력 배율이 유한해야 한다.
         *        미리 만든 셰이프가 없으면 셰이프 목록(`validateShapes`)을 보고, 3D 동적 바디는 삼각 메시를 쓰지 못한다(부피가 없다).
         *        틀리면 오류(`PhysicsScene.*`)를 남기고 false 입니다. 미리 만든 셰이프의 핸들 · 모양은 씬이 본다.
         * @details NaN 은 Release 에서 백엔드까지 그대로 가서 Jolt · Box2D 의 넓은 단계 트리를 깨뜨린다. 언리얼 `FBodyInstance` 도 만들 때 자세의 NaN 을 거절한다.
         */
        [[nodiscard]] bool validate() const;
        /** @brief 셰이프 목록이 비지 않았고 셰이프마다 크기(반 크기 · 반지름 · 반 높이)가 0 이상, 자리 · 점이 유한한지 봅니다(`createShape` · `setBodyShape`). 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool validateShapes( span<const ShapeDesc> listShape );
        /** @brief 컴파운드 자식 목록이 비지 않았는지 봅니다(`createCompoundShape`). 비면 오류를 남기고 false 입니다. 자식 핸들은 씬이 본다. */
        [[nodiscard]] static bool validateCompoundChildren( span<const PhysicsShapeHandle> listChild );
    };

    using PhysicsBodyDesc3D = PhysicsBodyDesc<PhysicsDimension3D>;
    using PhysicsBodyDesc2D = PhysicsBodyDesc<PhysicsDimension2D>;
    extern template struct SW_API_EXTERN_TEMPLATE PhysicsBodyDesc<PhysicsDimension3D>;
    extern template struct SW_API_EXTERN_TEMPLATE PhysicsBodyDesc<PhysicsDimension2D>;
} // namespace sw

namespace sw
{
    /**
     * @brief 관절 하나를 만드는 값입니다. 위치와 축은 월드 공간입니다(만드는 순간의 두 바디 자세를 기준으로 고정됩니다).
     * @details 축 하나(`_axis`)가 종류마다 다른 뜻을 가진다. Hinge 는 회전축, Slider 는 이동축, Cone 은 비틀림 축(뼈 방향)이다.
     *          Cone 의 스윙 한계는 `_normalAxis`(비틀림 축에 수직) 둘레와 그 둘에 수직인 축 둘레로 따로 준다.
     *          `_bodyB` 가 무효면 월드에 붙는다. 2D 는 `_axis` 의 XY 만 보고, Hinge 축은 항상 Z 다.
     */
    template <typename TDimension>
    struct PhysicsJointDesc
    {
        using Vector = typename TDimension::Vector;

        PhysicsBodyHandle _bodyA{};
        PhysicsBodyHandle _bodyB{};       ///< 무효면 월드에 붙는다.
        Vector            _anchor{};      ///< 관절 위치다(월드).
        Vector            _anchorB{};     ///< Distance · Pulley 가 쓴다. B 쪽 점(월드)이다. 나머지는 `_anchor` 하나를 함께 쓴다.
        Vector            _fixedPointA{}; ///< Pulley 만 쓴다. A 쪽 로프가 지나는 바퀴 점(월드)이다.
        Vector            _fixedPointB{}; ///< Pulley 만 쓴다. B 쪽 바퀴 점(월드)이다. 윈치(B 가 월드)는 `_anchorB` 와 같게 둔다.
        Vector            _axis{};        ///< Hinge 는 회전축, Slider 는 이동축, Cone 은 비틀림 축이다(월드, 정규화).
        Vector            _normalAxis{};  ///< Cone 만 쓴다. 비틀림 축에 수직인 기준 축이다(월드, 정규화).
        PhysicsJointMotor _motor{};
        float32           _minLimit{ 0.0f };         ///< Hinge 각, Slider 거리, Distance · Pulley 길이, Cone 비틀림 각의 아래 한계다. Pulley 는 한계를 끄면 지을 때 길이가 로프다.
        float32           _maxLimit{ 0.0f };         ///< 위 한계다.
        float32           _swingLimitNormal{ 0.0f }; ///< Cone 만 쓴다. `_normalAxis` 둘레 스윙 반각이다(라디안).
        float32           _swingLimitPlane{ 0.0f };  ///< Cone 만 쓴다. 나머지 축 둘레 스윙 반각이다(라디안).
        PhysicsJointType  _type{ PhysicsJointType::Fixed };
        bool              _bLimitsEnabled{ false };          ///< Hinge, Slider, Distance 에서 한계를 적용한다(Cone 은 항상 적용한다).
        bool              _bCollideConnectedBodies{ false }; ///< 연결된 두 바디끼리 충돌한다(기본은 false 이며, 래그돌 이웃 뼈가 그렇다).

        /**
         * @brief 이 차원이 만들 수 있는 종류인지(`TDimension::supportsJoint`), 점 · 축이 유한한지, 종류별 값이 백엔드가 받는 값인지(`isHingeUsable` · `isSliderUsable` ·
         *        `isDistanceUsable` · `isConeAxesUsable` · `isConeLimitsUsable`) 봅니다. 아니면 오류(`PhysicsScene.*`)를 남기고 false 입니다. 바디 핸들은 씬이 본다.
         */
        [[nodiscard]] bool validate() const;

        /**
         * @brief Cone 관절이면 비틀림 축과 기준 축이 서로 수직인 단위 축인지 봅니다. 다른 종류는 true 입니다.
         * @details Jolt 5.6 `SwingTwistConstraint` 의 조건이다(2D 는 Cone 을 만들지 않아 `supportsJoint` 가 먼저 거절한다).
         */
        [[nodiscard]] bool isConeAxesUsable() const
        {
            if ( _type != PhysicsJointType::Cone )
                return true;
            const bool bUnitAxes = MathUtil::abs( _axis.getLength() - 1.0f ) <= MathUtil::kCoarseEpsilon && MathUtil::abs( _normalAxis.getLength() - 1.0f ) <= MathUtil::kCoarseEpsilon;
            return bUnitAxes && MathUtil::abs( _axis.dot( _normalAxis ) ) <= MathUtil::kCoarseEpsilon;
        }

        /** @brief Cone 관절이면 비틀림 한계가 [-π, π] 안의 아래 <= 위이고 스윙 반각이 [0, π] 인 유한한 값인지 봅니다. 다른 종류는 true 입니다. */
        [[nodiscard]] bool isConeLimitsUsable() const
        {
            if ( _type != PhysicsJointType::Cone )
                return true;
            const bool bTwist = MathUtil::isFinite( _minLimit ) && MathUtil::isFinite( _maxLimit ) && -MathUtil::kPi <= _minLimit && _minLimit <= _maxLimit && _maxLimit <= MathUtil::kPi;
            return bTwist && 0.0f <= _swingLimitNormal && _swingLimitNormal <= MathUtil::kPi && 0.0f <= _swingLimitPlane && _swingLimitPlane <= MathUtil::kPi;
        }

        /**
         * @brief Distance 관절이면 두 점이 유한하고 0 보다 멀며, 한계를 켰으면 0 <= 아래 <= 위인 유한한 값인지 봅니다. 다른 종류는 true 입니다.
         * @details 두 백엔드 입구(`createJoint`)가 같은 규칙으로 거절한다. Box2D 3.2 는 0 이하 · 무한 길이를 거절하고, Jolt 5.6 은 아래 > 위를 단언하며
         *          음수 한계를 "지금 거리" 로 바꿔 읽는다(`DistanceConstraintSettings::mMinDistance`). 둘 다 Release 에서는 그대로 짓는다.
         */
        [[nodiscard]] bool isDistanceUsable() const
        {
            if ( _type != PhysicsJointType::Distance )
                return true;
            const float32 length = ( _anchorB - _anchor ).getLength();
            if ( MathUtil::isFinite( length ) == false || length <= 0.0f )
                return false;
            return _bLimitsEnabled == false || ( MathUtil::isFinite( _minLimit ) && MathUtil::isFinite( _maxLimit ) && 0.0f <= _minLimit && _minLimit <= _maxLimit );
        }

        /**
         * @brief Pulley 관절이면 바퀴 점이 유한하고 로프 길이가 있으며, 한계를 켰으면 0 <= 아래 <= 위 · 위 > 0 인 유한한 값인지 봅니다. 다른 종류는 true 입니다.
         * @details Jolt 5.6 `PulleyConstraint::SetLength` 는 0 <= 아래 <= 위를 단언한다.
         */
        [[nodiscard]] bool isPulleyUsable() const
        {
            if ( _type != PhysicsJointType::Pulley )
                return true;
            const float32 length = ( _anchor - _fixedPointA ).getLength() + ( _anchorB - _fixedPointB ).getLength();
            if ( MathUtil::isFinite( length ) == false || length <= 0.0f )
                return false;
            return _bLimitsEnabled == false || ( MathUtil::isFinite( _minLimit ) && MathUtil::isFinite( _maxLimit ) && 0.0f <= _minLimit && _minLimit <= _maxLimit && 0.0f < _maxLimit );
        }

        /**
         * @brief Hinge 관절이고 한계를 켰으면 아래 [-0.99π, 0] · 위 [0, 0.99π] · 아래 < 위인 유한한 값인지 봅니다. 다른 종류 · 끈 한계는 true 입니다.
         * @details 두 백엔드가 다 받는 교집합이다. 0 은 지을 때의 각이다. Jolt 5.6 `HingeConstraint::SetLimits` 는 아래 [-π, 0] · 위 [0, π] 를, 생성자는 아래 != 위(같으면
         *          Fixed 를 쓰라)를 단언하고, Box2D 3.2 `b2CreateRevoluteJoint` 는 아래 <= 위를 단언하고 ±0.99π 밖을 말없이 자른다. 같은 한계는 Jolt 단언에 걸리므로 아래 < 위로 둔다.
         */
        [[nodiscard]] bool isHingeUsable() const
        {
            if ( _type != PhysicsJointType::Hinge || _bLimitsEnabled == false )
                return true;
            constexpr float32 kMaxAngle = 0.99f * MathUtil::kPi;
            return MathUtil::isFinite( _minLimit ) && MathUtil::isFinite( _maxLimit ) && -kMaxAngle <= _minLimit && _minLimit <= 0.0f && 0.0f <= _maxLimit && _maxLimit <= kMaxAngle &&
                   _minLimit < _maxLimit;
        }

        /**
         * @brief Slider 관절이면 이동축이 유한하고 길이가 있으며, 한계를 켰으면 아래 <= 0 <= 위 · 아래 < 위인 유한한 값인지 봅니다. 다른 종류는 true 입니다.
         * @details 0 은 지을 때의 자리(저작한 자리)다. 두 백엔드 입구(`createJoint`)가 같은 규칙으로 거절한다. Jolt 5.6 은 `SliderConstraint::SetLimits` 에서 아래 <= 0 <= 위를,
         *          생성자에서 아래 != 위를 단언하고 0 축은 `NormalizedOr` 로 Y 축이 된다. Box2D 3.2 는 아래 <= 위만 단언하고 0 축은 관절 프레임의 회전이 되지 못한다.
         *          언리얼 Prismatic 의 선형 한계는 기준 자리를 가운데 둔 대칭 범위라 늘 0 을 품는다. 유니티 SliderJoint2D 는 아무 범위나 받아 기준 밖이면 첫 스텝에 몸을 끌어당기므로, 두 백엔드가 다 받는 언리얼 쪽을 따른다.
         */
        [[nodiscard]] bool isSliderUsable() const
        {
            if ( _type != PhysicsJointType::Slider )
                return true;
            const float32 axisLength = _axis.getLength();
            if ( MathUtil::isFinite( axisLength ) == false || axisLength <= MathUtil::kEpsilon )
                return false;
            return _bLimitsEnabled == false || ( MathUtil::isFinite( _minLimit ) && MathUtil::isFinite( _maxLimit ) && _minLimit <= 0.0f && 0.0f <= _maxLimit && _minLimit < _maxLimit );
        }
    };

    using PhysicsJointDesc3D = PhysicsJointDesc<PhysicsDimension3D>;
    using PhysicsJointDesc2D = PhysicsJointDesc<PhysicsDimension2D>;
    extern template struct SW_API_EXTERN_TEMPLATE PhysicsJointDesc<PhysicsDimension3D>;
    extern template struct SW_API_EXTERN_TEMPLATE PhysicsJointDesc<PhysicsDimension2D>;
} // namespace sw

namespace sw
{
    /**
     * @brief 캐릭터 컨트롤러 하나를 만드는 값입니다. 캡슐은 위(+Y)로 섭니다. `_position` 은 캡슐 바닥(발)입니다.
     * @details 3D 는 계단을 오르고 바닥에 붙는 가상 캐릭터를, 2D 는 캡슐을 쓸어 닿은 평면을 푸는 무버를 쓴다.
     *          둘 다 시뮬레이션 바디가 아니라 질의로 움직이는 키네마틱 컨트롤러이며, 유니티의 CharacterController 에 해당한다.
     */
    template <typename TDimension>
    struct PhysicsCharacterDesc
    {
        using Vector = typename TDimension::Vector;

        Vector  _position{};
        uint64  _userData{ 0 };
        float32 _radius{ 0.3f };
        float32 _halfHeight{ 0.6f };                        ///< 원기둥 부분의 반 높이다. 키는 2 × (반 높이 + 반지름)이다.
        float32 _maxSlopeAngle{ MathUtil::kHalfPi * 0.5f }; ///< 걸어 오를 수 있는 가장 가파른 바닥이다(라디안, 기본 45 도).
        float32 _stepHeight{ 0.3f };                        ///< 걸어 오를 수 있는 가장 높은 턱이다(미터). 2D 는 쓰지 않는다.
        float32 _mass{ 70.0f };                             ///< 밀어낼 때의 질량이다(3D).
        float32 _maxStrength{ 100.0f };                     ///< 동적 바디를 미는 가장 큰 힘이다(3D, 뉴턴).
        uint8   _layer{ 0 };
        /**
         * @brief 캐릭터를 따라다니는 속 바디(키네마틱, 같은 캡슐)를 둔다(3D 는 Jolt `mInnerBodyShape`, 2D 는 겹침 전용 센서 바디 — 막거나 밀지 않는다). 천 · 헤어 같은 소프트 바디와 센서가 캐릭터를 몸으로 느낀다.
         * @details 켜는 것이 기본이다(감사 S-7) — 끄면 캐릭터는 이동 질의로만 세계와 닿아 트리거에 잡히지 않고 소프트 바디가 몸을 뚫고 지나간다.
         *          속 바디는 다른 움직이는 바디를 더 세게 밀 수 있어 끌 수 있다. 언리얼 캡슐(실제 바디) · Jolt 샘플(속 바디)과 같은 기본이다.
         */
        bool _bInnerBody{ true };

        /** @brief 캡슐을 지을 수 있는지(`validateCapsule`), 레이어 번호가 범위 안인지, 자리 · 비탈 · 턱 · 질량 · 미는 힘이 유한하고 0 이상인지 봅니다. 틀리면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validate() const;
        /** @brief 반지름이 0 보다 크고 반 높이가 0 이상인 유한한 값인지 봅니다(`createCharacter` · `setCharacterSize`). 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool validateCapsule( float32 radius, float32 halfHeight );
    };

    using PhysicsCharacterDesc3D = PhysicsCharacterDesc<PhysicsDimension3D>;
    using PhysicsCharacterDesc2D = PhysicsCharacterDesc<PhysicsDimension2D>;
    extern template struct SW_API_EXTERN_TEMPLATE PhysicsCharacterDesc<PhysicsDimension3D>;
    extern template struct SW_API_EXTERN_TEMPLATE PhysicsCharacterDesc<PhysicsDimension2D>;
} // namespace sw

namespace sw
{
    /** @brief 캐릭터 이동 한 번의 결과입니다. */
    template <typename TDimension>
    struct PhysicsCharacterState
    {
        using Vector = typename TDimension::Vector;

        /** @brief 옮긴 거리로 셈한 속도의 반올림보다 큰 차이(m/s)입니다 — 원점에서 1 km 떨어진 자리의 60 Hz 스텝에서도 반올림(약 0.004)이 이보다 작다. */
        static constexpr float32 kBlockedSpeedTolerance = 0.01f;

        Vector            _position{};     ///< 발 위치다.
        Vector            _velocity{};     ///< 이번 이동에서 실제로 난 속도다. 움직이는 바닥이 실어 나른 몫(`_groundBody` 의 속도)은 뺀 바닥 기준 속도다.
        Vector            _groundNormal{}; ///< 서 있으면 바닥 법선이다.
        PhysicsBodyHandle _groundBody{};   ///< 딛고 선 바디다. 서 있지 않으면 비어 있다. 이 바디가 움직이면 `moveCharacter` 가 그 속도를 실어 준다.
        /// 이번 이동에서 바닥이 실어 나른 속도(`_velocity` 에서 뺀 몫)다. 바닥을 떠나는 스텝에 컴포넌트가 이것을 관성으로 잇는다.
        Vector  _carriedVelocity{};
        float32 _groundYawRate{ 0.0f }; ///< 디딘 바닥이 위 축(3D Y, 2D Z) 둘레로 도는 각속도(rad/s)다. 3D 컴포넌트가 캐릭터 방향을 따라 돌린다.
        bool    _bGrounded{ false };

        /** @brief 위로 @p verticalSpeed 로 오르려던 이동이 막혔는지(천장)입니다. 반올림만큼 모자란 것은 막힌 것이 아니다 — 스텝마다 깎으면 점프가 조금씩 낮아진다. */
        [[nodiscard]] bool isRiseBlocked( float32 verticalSpeed ) const { return verticalSpeed > 0.0f && _velocity._y < verticalSpeed - kBlockedSpeedTolerance; }
    };

    using PhysicsCharacterState3D = PhysicsCharacterState<PhysicsDimension3D>;
    using PhysicsCharacterState2D = PhysicsCharacterState<PhysicsDimension2D>;

    /** @brief 일괄 이동(`IPhysicsScene::moveCharacters`)의 한 칸입니다. 캐릭터 하나와 이번 스텝의 바닥 기준 속도(`moveCharacter` 의 @p velocity 와 같다)입니다. */
    template <typename TDimension>
    struct PhysicsCharacterMove
    {
        PhysicsCharacterHandle      _character{};
        typename TDimension::Vector _velocity{};
    };

    using PhysicsCharacterMove3D = PhysicsCharacterMove<PhysicsDimension3D>;
    using PhysicsCharacterMove2D = PhysicsCharacterMove<PhysicsDimension2D>;
} // namespace sw

namespace sw
{
    /** @brief 스텝 뒤 바디 하나의 자세 · 속도입니다(`IPhysicsScene::readBodyStates`). */
    template <typename TDimension>
    struct PhysicsBodyState
    {
        typename TDimension::Vector   _position{};
        typename TDimension::Rotation _rotation{};
        typename TDimension::Vector   _linearVelocity{};
        typename TDimension::Angular  _angularVelocity{};
    };

    using PhysicsBodyState3D = PhysicsBodyState<PhysicsDimension3D>;
    using PhysicsBodyState2D = PhysicsBodyState<PhysicsDimension2D>;
} // namespace sw

namespace sw
{
    /** @brief 바디 하나에 거는 부력 한 번입니다(`IPhysicsScene::applyBuoyancy`, 3D 만). 언리얼 Water 의 `BuoyancyComponent` 자리입니다. */
    struct PhysicsBuoyancyDesc
    {
        float3  _surfacePoint{};                    ///< 수면 위의 한 점(월드)
        float3  _surfaceNormal{ 0.0f, 1.0f, 0.0f }; ///< 수면 법선(위쪽, 정규화)
        float32 _buoyancy{ 1.1f };                  ///< 유체 밀도 ÷ 바디 밀도. 1 이면 떠 있지도 가라앉지도 않고, 클수록 높이 뜬다
        float32 _linearDrag{ 0.5f };                ///< 잠긴 몫의 선 끌림(1/초)
        float32 _angularDrag{ 0.05f };              ///< 잠긴 몫의 회전 끌림(1/초)
        float3  _fluidVelocity{ 0.0f, 0.0f, 0.0f }; ///< 유체의 흐름(월드, 미터/초). 강물이 떠 있는 것을 끌고 간다
    };
} // namespace sw

namespace sw
{
    /** @brief 구동 차축 짝에서 바퀴가 없는 쪽입니다(외바퀴 차축). */
    inline constexpr int32 kPhysicsNoWheel = -1;

    /** @brief 바퀴 하나입니다(차체 바디 기준이며 차체의 앞은 +Z, 위는 +Y). 3D 만 지원합니다. */
    struct PhysicsWheelDesc
    {
        float3  _position{}; ///< 서스펜션이 가장 짧을 때 바퀴 중심이 붙는 위치다(차체 기준).
        float32 _radius{ 0.35f };
        float32 _width{ 0.25f };
        float32 _suspensionMinLength{ 0.1f };  ///< 단위는 미터다.
        float32 _suspensionMaxLength{ 0.35f }; ///< 단위는 미터다.
        float32 _suspensionFrequency{ 1.5f };  ///< 스프링 고유 진동수(Hz)
        float32 _suspensionDamping{ 0.5f };    ///< 감쇠비다.
        float32 _maxSteerAngle{ 0.0f };        ///< 라디안이다. 0 이면 조향하지 않는 바퀴다.
        float32 _maxBrakeTorque{ 1500.0f };    ///< N·m
        float32 _maxHandBrakeTorque{ 0.0f };   ///< N·m 이다. 0 이면 핸드브레이크가 걸리지 않는 바퀴다.
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 바퀴 차 하나입니다. 이미 만든 동적 차체 바디에 바퀴, 엔진, 변속, 디퍼렌셜을 붙입니다(언리얼 Chaos Vehicle).
     * @details 디퍼렌셜은 바퀴 둘씩(구동 바퀴 목록의 짝, 0 과 1 이 한 차축) 묶는다. 외바퀴 차축(이륜차)은 짝의 한쪽이 `kPhysicsNoWheel` 이다. 구동 목록이 비면 엔진이 바퀴에
     *          닿지 않는 차(트레일러)다. 2D 물리에는 없다(무효 핸들).
     */
    struct SW_API PhysicsWheeledVehicleDesc
    {
        vector<PhysicsWheelDesc> _listWheel;
        vector<int32>            _listDrivenAxle;            ///< 구동 차축의 바퀴 쌍이다. `[왼쪽, 오른쪽, 왼쪽, 오른쪽 ...]` 의 인덱스를 담는다.
        float32                  _engineMaxTorque{ 500.0f }; ///< N·m
        float32                  _engineMinRpm{ 1000.0f };
        float32                  _engineMaxRpm{ 6000.0f };
        float32                  _maxPitchRollAngle{ MathUtil::kPi };               ///< 뒤집히지 않게 위 방향을 묶는 원뿔 반각(π 면 끔)
        float32                  _maxLeanAngle{ 0.0f };                             ///< 라디안. 0 보다 크면 이륜차다(기울임 · 균형, Jolt `MotorcycleController`)
        vector<float32>          _listGearRatio{ 2.66f, 1.78f, 1.3f, 1.0f, 0.74f }; ///< 전진 1단부터의 기어비(양수)
        vector<float32>          _listReverseGearRatio{ -2.9f };                    ///< 후진 기어비(음수)
        float32                  _finalDriveRatio{ 3.42f };                         ///< 디퍼렌셜 감속비
        float32                  _gearSwitchTime{ 0.5f };                           ///< 자동 변속에 드는 시간(초)

        /**
         * @brief 바퀴가 1 ~ `kPhysicsMaxWheelPoseCount` 개이고, 구동 차축이 바퀴 쌍이며, 그 인덱스가 바퀴 범위 안이고, 엔진 · 변속 · 바퀴 값이 유한하며 범위 안인지 봅니다. 틀리면 오류를 남기고 false 입니다. 차체 바디는 씬이 본다.
         * @details 상태(`PhysicsVehicleState`)의 바퀴 자세 칸이 고정 배열이라 그보다 많은 바퀴는 자세가 조용히 빠진다. 만들 때 거절한다.
         */
        [[nodiscard]] bool validate() const;
    };
} // namespace sw

namespace sw
{
    /** @brief 바퀴 차 하나의 최대 바퀴 수입니다(여섯 차축 트럭까지). 바퀴 자세 상태를 매 프레임 복사하므로 힙 없는 고정 배열이다. */
    inline constexpr uint32 kPhysicsMaxWheelPoseCount = 12;

    /** @brief 바퀴 차의 지금 상태입니다. */
    struct PhysicsVehicleState
    {
        uint32         _wheelCount{ 0 };                           ///< `_arrWheelPose` 에서 채워진 바퀴 수(바퀴 서술자 순서)
        RigidTransform _arrWheelPose[kPhysicsMaxWheelPoseCount]{}; ///< 차체 기준 바퀴 자세(바퀴 메시의 로컬 변환). 서스펜션이 압축하면 아래로 내려가고 조향 · 굴러간 각이 회전에 들어간다
        float32        _forwardSpeed{ 0.0f };                      ///< 차체 앞 방향 속도(m/s)
        float32        _engineRpm{ 0.0f };
        int32          _gear{ 0 }; ///< 0 은 중립이고, 음수는 후진이다.
        uint32         _groundedWheelCount{ 0 };
        float32        _throttleInput{ 0.0f }; ///< 백엔드가 쓰고 있는 운전 입력(−1..1, 램프 · 소리가 읽는다)
        float32        _steerInput{ 0.0f };    ///< −1..1, 오른쪽이 +
        float32        _brakeInput{ 0.0f };    ///< 0..1
    };

    /** @struct VehicleDriveModifier @brief 부위 손상이 주행 성능에 먹이는 값입니다. 바퀴 차 · 키네마틱 차가 운전 입력에 먹입니다. */
    struct VehicleDriveModifier
    {
        float32 _throttleScale{ 1.0f };
        float32 _steerScale{ 1.0f };
        float32 _steerBias{ 0.0f }; ///< 손상 쪽으로 쏠리는 조향(오른쪽 +)

        /** @brief 운전 입력에 먹입니다. 진행 방향 반대로 당기는 입력(브레이크)은 줄이지 않는다. */
        void apply( float32& inoutThrottle, float32& inoutSteer, float32 forwardSpeed ) const
        {
            if ( inoutThrottle * forwardSpeed >= 0.0f )
                inoutThrottle *= _throttleScale;
            inoutSteer = MathUtil::clamp( inoutSteer * _steerScale + _steerBias, -1.0f, 1.0f );
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 스킨 구속 정점 하나가 따르는 뼈 하나와 그 가중치입니다. */
    struct PhysicsSoftBodySkinWeight
    {
        uint32  _jointIndex{ 0 }; ///< `PhysicsSoftBodyDesc::_listInverseBind` 의 자리
        float32 _weight{ 0.0f };  ///< 0..1. 한 정점의 가중치 합은 1 이어야 한다(만들 때 확인한다)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 스킨 구속 정점 하나입니다(헤어 카드 · 옷).
     * @details 매 스텝 그 정점의 스킨 위치(뼈 가중 합)에서 `_maxDistance` 안으로 끌어당긴다. 0 이면 스킨 위치에 붙는다(고정 정점과 같지만 여러 뼈를 따른다).
     */
    struct PhysicsSoftBodySkinnedVertex
    {
        static constexpr uint32 kMaxWeightCount = 4; ///< 정점 하나의 뼈 수 상한(백엔드가 static_assert 로 맞춘다)

        uint32                    _vertex{ 0 };
        PhysicsSoftBodySkinWeight _arrWeight[kMaxWeightCount]{};
        uint32                    _weightCount{ 0 };
        float32                   _maxDistance{ 0.0f }; ///< 스킨 위치에서 벗어날 수 있는 거리(m)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 소프트 바디 하나입니다(천 · 헤어 카드). 정점과 삼각형으로 주고, 변마다 늘어남 · 비틀림 · 굽힘 구속을 만듭니다(언리얼 Chaos Cloth). 3D 만 지원합니다.
     * @details 고정 정점(`_listPinnedVertex`)은 질량이 없어 시뮬레이션이 움직이지 않고, `setSoftBodyPinnedTransform` 이 준 자세를 따른다(유니티 Cloth 의
     *          max distance 0 정점 · 언리얼 Chaos Cloth 의 고정 가중치에 해당한다). 컴플라이언스는 강성의 역수(m/N)이고 0 이면 늘어나지 않는다.
     */
    struct SW_API PhysicsSoftBodyDesc
    {
        vector<float3> _listVertex;        ///< 정점(바디 기준 자세의 로컬)
        vector<uint32> _listTriangleIndex; ///< 삼각형마다 정점 인덱스 셋
        vector<uint32> _listPinnedVertex;  ///< 움직이지 않고 자세를 따르는 정점의 인덱스
        /// @brief 뼈를 따르는 정점(`setSoftBodySkinningPose` 가 프레임마다 뼈 자세를 준다). 고정 정점과 겹치면 안 된다.
        vector<PhysicsSoftBodySkinnedVertex> _listSkinnedVertex;
        /// @brief 뼈마다 바인드 자세의 역행렬(서술자 로컬 → 뼈 로컬). `_listSkinnedVertex` 가 있으면 비어 있으면 안 된다.
        vector<float4x4> _listInverseBind;
        float3           _position{}; ///< 처음 자세(월드)
        quaternion       _rotation{};
        float32          _vertexMass{ 0.05f };       ///< 고정되지 않은 정점 하나의 질량(kg)
        float32          _stretchCompliance{ 0.0f }; ///< 변 늘어남(0 이면 늘어나지 않는다)
        float32          _shearCompliance{ 0.0f };   ///< 사각형 대각선 비틀림
        float32          _bendCompliance{ 1.0e-3f }; ///< 이웃 삼각형 사이 굽힘 — 공유 변 맞은편 두 정점 사이 거리 구속(음수면 굽힘 구속을 만들지 않는다)
        float32          _linearDamping{ 0.1f };
        float32          _friction{ 0.2f };
        float32          _gravityFactor{ 1.0f };
        float32          _vertexRadius{ 0.01f }; ///< 정점의 충돌 반지름(m). 다른 바디 표면에서 이만큼 떨어진다
        uint32           _iterationCount{ 5 };   ///< 스텝마다 구속을 푸는 횟수
        uint64           _userData{ 0 };         ///< 주인 오브젝트 id(`PhysicsBodyDesc::_userData` 와 같은 뜻). 리플레이 키의 물리 상태가 이 값과 차례로 소프트 바디를 짝짓는다
        uint8            _layer{ 0 };

        /**
         * @brief 백엔드와 관계없이 서술이 맞는지 봅니다. 1 이상의 반복 수, 정점 · 온전한 삼각형 · 양의 유한한 질량, 정점 · 삼각형 수 상한, 유한한 자세 · 정점,
         *        0 이상인 컴플라이언스(굽힘 제외) · 감쇠 · 마찰 · 반지름, 레이어 범위, 인덱스 범위, 되풀이 없는 고정 정점, 스킨 구속, 정점을 되풀이하는 삼각형.
         *        틀리면 오류(`PhysicsScene.SoftBody*`)를 남기고 false 입니다. `IPhysicsScene::createSoftBody` 가 백엔드에 넘기기 전에 부른다.
         */
        [[nodiscard]] bool validate() const;
    };
} // namespace sw
