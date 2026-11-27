/**
 * @file BoxCollider2DComponent.h
 * @brief 2D 박스 콜라이더 컴포넌트입니다 — 씬의 2D 물리(Box2D) 안의 센서 바디 하나로 겹침을 냅니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Physics/Component/PhysicsComponent.h"
#include "Engine/Physics/PhysicsBodyType.h"
#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
} // namespace sw

namespace sw
{
    /**
     * @struct BoxCollider2DShape
     * @brief 2D 박스 콜라이더의 월드 상자 하나입니다 — 중심, 회전을 든 두 단위 축, 축마다 월드 반 크기. 판정(점 · 상자 · 겹침 · 쓸기)과 Box2D 바디가 같은 값을 쓴다.
     * @details 오너의 회전 · 배율을 따른다(유니티 `BoxCollider2D` · Box2D `b2MakeOffsetBox` 와 같다). 축 정렬 상자 질의(`overlapsBounds( min, max )`)는 축이 월드 축인 상자로 견준다.
     */
    struct SW_API BoxCollider2DShape
    {
        float2 _center{};
        float2 _axisX{ 1.0f, 0.0f }; ///< 로컬 X 의 월드 방향(단위)
        float2 _axisY{ 0.0f, 1.0f }; ///< 로컬 Y 의 월드 방향(단위)
        float2 _halfExtents{};       ///< 축마다 월드 반 크기

        /** @brief 축이 월드 축인 상자 [@p minB, @p maxB] 입니다. */
        static BoxCollider2DShape makeAxisAligned( const float2& minB, const float2& maxB );
        /** @brief 월드 X 에서 로컬 X 까지의 각(라디안, Box2D 바디 회전)입니다. */
        float32 getAngle() const;
        /** @brief 상자를 덮는 축 정렬 상자입니다(경계 · 스트리밍 · 피킹). */
        void computeBounds( float2& outMin, float2& outMax ) const;
        /** @brief @p point 가 상자 안(경계 포함)이면 true 입니다. */
        bool containsPoint( const float2& point ) const;
        /** @brief 두 상자가 겹치면(경계 포함) true 입니다 — 분리축 넷(두 상자의 축)으로 측정한다. */
        bool overlaps( const BoxCollider2DShape& other ) const;
        /**
         * @brief 이 상자를 @p delta 만큼 옮길 때 가만히 있는 @p other 에 처음 닿는 비율(0 ~ 1)을 구합니다 — 분리축 넷의 들어감 · 나감 시점(연속 판정의 상대 운동 쓸기).
         * @return 닿지 않으면 false 입니다. 처음부터 겹쳤으면 비율 0 으로 true 입니다.
         */
        bool sweep( const float2& delta, const BoxCollider2DShape& other, float32& outFraction ) const;
    };
} // namespace sw

namespace sw
{
    struct SweptOverlap2D;

    class GameObjectManager;
    class ScenePhysicsSubsystem;

    /**
     * @class BoxCollider2DComponent
     * @brief 상자 하나의 2D 콜라이더입니다(유니티 `BoxCollider2D` 의 트리거 쪽, Godot `Area2D`). 상자는 오너의 회전 · 배율을 따른다.
     * @details 플레이 중에는 씬의 2D 물리 씬에 키네마틱 센서 바디를 하나 둡니다. 막는 콜라이더도 트리거도 센서입니다(`PhysicsBodyDesc::_bOverlapOnly`) —
     *          Box2D 는 키네마틱끼리 접촉을 만들지 않으므로, 센서여야 콜라이더끼리 겹침이 납니다. 그래서 이 콜라이더는 강체를 막지 않고 겹침만 냅니다
     *          (겹침 사건 `GameObjectEvents::_overlapBegin` · `_overlapEnd`, `OverlapInfo::_bOtherTrigger` 로 트리거를 가린다). 질의(광선 · 쓸기)에서는 트리거가 아닌 콜라이더가 막는 것으로 보입니다.
     *
     *          바디는 상자(`getWorldShape`)를 그대로 따릅니다 — 매 물리 프레임 처음(`onPhysicsFrameBegin`)에 자리 · 각을 옮기고, 크기 · 레이어 · 트리거가 바뀌면
     *          다시 만듭니다. 크기는 반 크기다(언리얼 `UBoxComponent::BoxExtent` · Box2D `b2MakeBox` 와 같은 규약, 다른 2D 셰이프 `PhysicsShapeDesc2D::_halfExtents` 와 같다).
     *
     *          연속 판정(`_bContinuous`, 투사체): Box2D 센서는 연속 충돌이 없으므로, 지난 자리에서 지금 자리까지 상자를 쓸어 지나친 것을
     *          닿은 시점 순서로 알립니다(`ScenePhysicsSubsystem::queueSweptOverlap2D`, 시작과 끝을 함께). 지금 자리에서도 겹친 것은 센서가 시작을 냅니다.
     *          가만히 있던 상대는 Box2D 쓸기(`shapeCastAll`)로, 같은 프레임에 움직인 상대는 두 이동의 차이(상대 운동, Box2D 총알 TOI)로 측정합니다.
     *          첫 프레임의 출발점은 시작할 때(`onBeginPlay`)의 자리입니다 — 바디가 첫 물리 프레임에 생겨도 시작 뒤 첫 틱의 이동이 쓸립니다.
     *          순간이동(`SceneComponent::teleportTo`)한 프레임은 쓸지 않습니다.
     */
    REFLECT( Category = "Physics 2D", DisplayName = "Box Collider 2D", Tooltip = "2D Box collision volume", Meta = "Icon=Collider, IconColor=Physics" )
    class SW_API BoxCollider2DComponent : public PhysicsComponent
    {
        friend class ScenePhysicsSubsystem; ///< 콜라이더 목록 자리(`_colliderIndex`)를 적고, 모든 콜라이더를 옮긴 뒤 연속 판정의 쓸기를 부른다

    public:
        REFLECT_BODY();
        /** @brief 씬 물리의 콜라이더 목록에 없다는 표시입니다. */
        static constexpr uint32 kNotRegistered = constant::invalid_index::kUint32;

        BoxCollider2DComponent();
        ~BoxCollider2DComponent() override = default;

        /** @brief 씬 물리에 등록하고(바디는 시작한 뒤 첫 물리 프레임에 생긴다) 콜라이더 목록에 듭니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 바디를 놓고 콜라이더 목록 · 씬 물리에서 빠집니다. */
        void onUnregister( GameObjectManager& manager ) override;
        /** @brief 지금 자리를 연속 판정의 첫 출발점으로 둡니다(바디는 첫 물리 프레임에 생긴다 — 그 사이의 이동도 쓸린다). */
        void onBeginPlay() override;

        /** @brief 충돌 프로필 이름입니다(`physicssettings.xml` 의 `CollisionProfileDef`). 시작한 뒤에 바꿔도 다음 물리 프레임부터 그 프로필로 걸러집니다. */
        const hashed_string& getLayer() const { return _layer; }
        void                 setLayer( const hashed_string& layer ) { _layer = layer; }

        /**
         * @brief 연속 판정인지입니다(유니티 `Rigidbody2D.collisionDetectionMode = Continuous` · 언리얼 `bUseContinuousCollision`).
         * @details 켜면 지난 물리 프레임의 자리에서 지금 자리까지 상자를 쓸어, 한 프레임에 얇은 콜라이더를 건너뛴 것도 겹침으로 냅니다. 빠른 것(투사체)에만 켭니다.
         *          순간이동은 `SceneComponent::teleportTo` 로 합니다 — 그냥 옮기면 그 길도 쓸립니다.
         */
        bool isContinuous() const { return _bContinuous; }
        void setContinuous( bool bContinuous ) { _bContinuous = bContinuous; }

        /**
         * @brief 트리거인지입니다(유니티 `Collider.isTrigger` · 언리얼 Overlap 반응).
         * @details 트리거도 겹침 이벤트는 냅니다 — 받는 쪽이 `OverlapInfo::_bOtherTrigger` 로 가립니다. 투사체 · 공격 판정은 트리거에 막히지도 피해를
         *          주지도 않습니다(감지 범위 · 구역 볼륨이 총알을 먹지 않는다). 트리거는 질의(광선 · 쓸기)에도 보이지 않습니다.
         */
        bool isTrigger() const { return _bTrigger; }
        void setTrigger( bool bTrigger ) { _bTrigger = bTrigger; }

        /** @brief 소유자 위치를 기준으로 한 콜라이더 중심 오프셋입니다. */
        float2 getOffsetPosition() const { return _offsetPos; }
        void   setOffsetPosition( const float2& offset ) { _offsetPos = offset; }

        /** @brief 콜라이더 상자의 반 크기입니다(로컬 — 오너의 회전 · 배율을 받는다). */
        float2 getHalfExtents() const { return _halfExtents; }
        void   setHalfExtents( const float2& halfExtents ) { _halfExtents = halfExtents; }

        /** @brief 물리가 판정하는 월드 상자(중심 · 축 · 반 크기)입니다. */
        BoxCollider2DShape getWorldShape() const;
        /** @brief 판정 상자(`getWorldShape`)를 덮는 축 정렬 상자입니다. */
        void getBounds( float2& outMin, float2& outMax ) const;
        /** @brief 판정 상자를 덮는 구입니다. 중심의 Z 는 컴포넌트의 월드 Z 입니다. */
        bool getWorldBounds( float3& outCenter, float32& outRadius ) const override;
        /** @brief 판정 상자를 덮는 축 정렬 상자(`getBounds`)입니다. 깊이는 없습니다(월드 Z 한 점). */
        bool getWorldBox( AABB& outBox ) const override;
        /**
         * @brief 두 판정 상자(`getWorldShape`)가 겹치는지입니다 — 순수 기하, 레이어를 보지 않습니다(유니티 `Collider2D.Distance` 의 겹침).
         * @details 바디 등록 여부와 무관하게 지금 상자로 측정합니다. 에디터 히트 테스트 · 배치 검사처럼 "공간이 겹치는가" 를 물을 때 씁니다.
         */
        bool overlapsBounds( const BoxCollider2DComponent* pOther ) const;
        /** @brief 판정 상자가 축 정렬 상자 [@p minB, @p maxB] 와 겹치는지입니다(경계 포함, 순수 기하). */
        bool overlapsBounds( const float2& minB, const float2& maxB ) const;
        /** @brief 판정 상자가 @p point 를 담는지입니다(경계 포함, 순수 기하). */
        bool containsPoint( const float2& point ) const;
        /**
         * @brief 두 콜라이더가 물리 규칙으로 겹치는지입니다 — 상자가 겹치고 레이어 행렬이 그 쌍을 허용해야 합니다(유니티 `Collider2D.IsTouching`).
         * @details 지금 상자로 측정합니다 — 바디가 아직 없어도(시작 전 · 에디터) 같은 답을 냅니다. 레이어 행렬은 등록된 씬의 2D 물리 씬의 것이고(`getLayerCollision`),
         *          어느 쪽도 2D 씬이 없으면 기본 행렬(모든 쌍 허용)입니다.
         */
        bool isTouching( const BoxCollider2DComponent* pOther ) const;

    protected:
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;

    private:
        /** @brief 지금 상자(@p shape — 반 크기는 Box2D 의 가장 작은 크기로 넓힌 것) · 레이어 · 트리거로 바디를 만듭니다. */
        void createBody( ScenePhysicsSubsystem& physics, const BoxCollider2DShape& shape );
        /** @brief 이번 물리 프레임에 바디가 옮겨졌는지입니다(출발점 `_frameFromCenter` 와 바디 중심이 다르다). 순간이동한 프레임은 옮겨지지 않은 것으로 봅니다. */
        bool hasMovedThisFrame() const { return _body.isValid() && _frameFromCenter != _bodyCenter; }
        /**
         * @brief 연속 판정 — 이번 프레임의 출발점에서 바디 중심까지 상자를 쓸어 지나친 것을 씬 물리에 알립니다(`ScenePhysicsSubsystem::queueSweptOverlap2D`).
         * @details 가만히 있던 바디는 Box2D 쓸기로, @p listMoved (이번 프레임에 움직인 콜라이더, 자기 포함)는 두 이동의 차이로 측정한다. 움직인 바디를 Box2D
         *          쓸기로 측정하면 상대가 이번 자리에 선 채로 측정돼 길을 가로질러 건너간 상대를 놓친다. 출발점에서 이미 겹친 것(닿은 시점 0)과 도착점에서도
         *          겹친 것은 뺀다 — 앞은 지난 프레임의 센서가, 뒤는 이번 프레임의 센서가 시작을 낸다. 모든 콜라이더의 `onPhysicsFrameBegin` 뒤에 부른다.
         */
        void sweepPassedBodies( ScenePhysicsSubsystem& physics, const vector<BoxCollider2DComponent*>& listMoved );
        /** @brief 바디의 상자(반 크기 `_bodyHalfExtent`, 축 `_bodyAxisX`)를 중심 @p center 에 둔 것입니다(쓸기의 출발 · 도착 상자). */
        BoxCollider2DShape makeBodyShape( const float2& center ) const;
        /** @brief 이 콜라이더와 상대 바디가 지나치며 겹친 기록 하나를 만듭니다(`sweepPassedBodies`). */
        SweptOverlap2D makeSweptOverlap( PhysicsBodyHandle otherBody, uint64 otherUserData, float32 hitFraction, bool bOtherTrigger ) const;
        /** @brief `_layer` 가 충돌 프로필 표에 있는지 봅니다(`PhysicsNameValidation`). */
        void validateLayer( ValidationContext& context ) const;

        /**
         * @brief 콜라이더 오프셋 · 반 크기입니다(오너 로컬).
         * @details 판정 상자(`getWorldShape`)는 물리 프레임과 에디터의 기즈모 · 히트 테스트가 매 프레임 부르므로, 문자열이 아니라 float2 PROPERTY 로 듭니다.
         *          씬 뷰 모양 · 손잡이는 반 크기의 선언(`Shape=Box`)이 그린다 — 다른 2D 셰이프와 같은 규칙(Physics2D 배율, 오너 회전)이다.
         */
        PROPERTY( Category = "Collider", DisplayName = "Offset Position", Tooltip = "Collider center offset from the owner" )
        float2 _offsetPos;
        PROPERTY( Category = "Collider", DisplayName = "Half Extents", Tooltip = "Collider box half size (local; follows the owner rotation and scale)", Units = m,
                  Meta = "Shape=Box, ShapeCenter=_offsetPos, ShapeScale=Physics2D" )
        float2 _halfExtents;
        PROPERTY( Category = "Collider", DisplayName = "Collision Profile", Tooltip = "Collision profile name from the physics settings (object channel and responses)", Validate = validateLayer, Meta = "NameSource=CollisionProfile" )
        hashed_string _layer;
        PROPERTY( Category = "Collider", DisplayName = "Continuous", Tooltip = "Sweep the box from its last physics frame so a fast mover cannot pass through a thin collider" )
        bool _bContinuous;
        PROPERTY( Category = "Collider", DisplayName = "Is Trigger", Tooltip = "Reports overlaps but does not block - projectiles and attacks ignore it" )
        bool _bTrigger;

        SW_TRANSIENT PhysicsBodyHandle _body;              ///< 2D 씬의 센서 바디(시작 전 · 꺼짐이면 무효)
        SW_TRANSIENT float2            _bodyCenter;        ///< 바디에 준 마지막 중심(이번 프레임의 도착점)
        SW_TRANSIENT float2            _bodyHalfExtent;    ///< 바디를 만든 반 크기(바뀌면 셰이프만 간다)
        SW_TRANSIENT float2            _bodyAxisX;         ///< 바디에 준 마지막 로컬 X 방향(각) — 쓸기 상자가 같은 회전이다
        SW_TRANSIENT float2            _sweepOrigin;       ///< 다음 물리 프레임의 출발점 — 시작할 때의 자리, 그 뒤로는 지난 프레임의 중심
        SW_TRANSIENT float2            _frameFromCenter;   ///< 이번 물리 프레임의 출발점(순간이동했거나 출발점이 없으면 도착점과 같다)
        SW_TRANSIENT float2            _bodyOffsetPos;     ///< 바디 상자를 잰 때의 `_offsetPos`(세터가 표시를 남기지 않아 값으로 비교한다)
        SW_TRANSIENT float2            _bodyHalfExtents;   ///< 바디 상자를 잰 때의 `_halfExtents`
        SW_TRANSIENT hashed_string     _bodyLayerName;     ///< 바디를 만든 프로필 이름(바뀌면 다시 만든다)
        SW_TRANSIENT uint8             _bodyLayer;         ///< 바디를 만든 프로필의 레이어 번호
        SW_TRANSIENT bool              _bBodyTrigger;      ///< 바디를 만든 트리거 여부
        SW_TRANSIENT bool              _bSweepOriginValid; ///< `_sweepOrigin` 이 있는지(시작 전 · 바디를 놓은 뒤에는 없다 — 다시 켠 콜라이더는 꺼진 자리에서 쓸리지 않는다)
        SW_TRANSIENT uint32            _colliderIndex;     ///< 씬 물리의 콜라이더 목록 자리(`ScenePhysicsSubsystem::registerCollider2D`). 없으면 `kNotRegistered`
    };
} // namespace sw
