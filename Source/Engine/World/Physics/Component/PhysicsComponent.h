/**
 * @file PhysicsComponent.h
 * @brief 강체 물리 컴포넌트(바디 · 관절 · 캐릭터, 2D · 3D)의 기반입니다 — 씬의 물리(`ScenePhysicsSubsystem`)에 등록되고, 프레임마다 정해진 순서로 불립니다.
 * @details 컴포넌트는 틱하지 않습니다(병렬 틱에서 물리 씬을 만지면 같은 그룹의 다른 오브젝트가 스케줄에 따라 다른 자리를 본다). 매니저가 틱 ·
 *          트랜스폼 적용이 끝난 뒤 게임 스레드에서 `ScenePhysicsSubsystem::step` 을 부르고, 그것이 틱 시스템의 고정 스텝 그룹(`FixedStepGroup`)을 차례로 돕니다.
 *          컴포넌트는 등록 자리(`onRegister`)에서 쓰는 그룹마다 메서드를 명시 등록하고(`registerFixedStep<&T::메서드>( manager, 그룹 )`), 고정 스텝 목록
 *          (`FixedStepTickList`)이 단계(바디 Early → 관절 Normal → 캐릭터 Late) 순으로 메서드별 일괄 함수를 부른다(가상 호출이 아니다). 엔진 타입은 아래 이름을 쓴다:
 *
 *          1. `onPhysicsFrameBegin` — 시작 전이면 아무것도 하지 않고, 시작했으면 바디를 만들거나(처음) 트랜스폼의 바깥 변화(코드가 옮김 ·
 *             `teleportTo`)를 바디로 옮깁니다.
 *          2. 고정 스텝마다 `onPrePhysicsStep`(키네마틱 목표 · 캐릭터 이동) → 씬 step → 그 스텝에 깨어 있던 강체만 자세 기록(`ScenePhysicsSubsystem` 가
 *             백엔드의 `getMovedBodies` 를 돈다 — 정적 · 잠든 바디는 부르지 않는다) → `onPostPhysicsStep`.
 *          3. `onPhysicsFrameEnd`(보간 비 `FixedStepContext::getAlpha`) — 마지막 두 스텝 사이를 보간한 자세를 트랜스폼에 씁니다(유니티 Rigidbody interpolation).
 *
 *          바디는 플레이 중에만 있습니다(편집 중에는 시뮬레이션하지 않는다). 컴포넌트를 끄거나 플레이가 끝나면 백엔드 객체를 놓습니다(`releasePhysics`).
 *          핸들은 런타임 값이라 저장하지 않습니다 — 핫 리로드 · 되돌리기로 다시 만든 컴포넌트는 새 바디를 만듭니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SpatialGridLayerDesc;
    class GameObjectManager;
    class ScenePhysicsSubsystem;
    class StateIO;

    /**
     * @brief 월드 배율이 셰이프 칸마다 먹이는 배율입니다(`PhysicsComponent::computeShapeScale3D` · `computeShapeScale2D`). 모두 절댓값이다.
     * @details `makeScaledShape` 와 에디터 모양 손잡이(`ShapeScale=Physics`)가 이 값 하나를 읽어, 그리는 모양이 곧 시뮬레이션하는 모양이다.
     */
    struct PhysicsShapeScale
    {
        float3  _halfExtents{ 1.0f, 1.0f, 1.0f }; ///< 상자 반 크기(축마다. 2D 는 Z 가 1)
        float32 _radius{ 1.0f };                  ///< 구 · 캡슐이 아닌 반지름(3D 원기둥 · 원은 max(X, Z), 2D 원은 max(X, Y))
        float32 _sphereRadius{ 1.0f };            ///< 구 반지름(3D 는 세 축 중 큰 쪽, 2D 는 `_radius`)
        float32 _capsuleRadius{ 1.0f };           ///< 캡슐 반지름(3D 는 `_radius`, 2D 는 X)
        float32 _halfHeight{ 1.0f };              ///< 캡슐 · 원기둥 반 높이(Y)
    };

    /**
     * @brief 바깥(코드 · 부모)이 바꾼 트랜스폼의 몫입니다(`PhysicsComponent::consumeTransformChange`). 바꾸지 않은 몫은 시뮬레이션의 것을 잇는다.
     * @details 그린 자리 · 회전은 두 스텝 사이를 보간한 값이라, 회전만 쓴 코드의 트랜스폼에서 자리까지 바디로 옮기면 걸은 · 날아간 만큼이 되돌아간다(반대도 같다).
     *          "바뀌었다" 하나만 돌려주면 받는 쪽이 몫을 가리지 않고 통째로 옮길 수 있어 몫마다 답한다.
     */
    struct PhysicsTransformChange
    {
        uint8 _bAny{ SW_FALSE };           ///< 무엇이든(배율 포함) 바뀌었다
        uint8 _bPlanePosition{ SW_FALSE }; ///< 자리 X · Y
        uint8 _bDepth{ SW_FALSE };         ///< 자리 Z
        uint8 _bTilt{ SW_FALSE };          ///< 회전 X · Y
        uint8 _bPlaneAngle{ SW_FALSE };    ///< 회전 Z

        /** @brief 순간이동처럼 모두 바깥의 것입니다. */
        static PhysicsTransformChange makeAll() { return PhysicsTransformChange{ SW_TRUE, SW_TRUE, SW_TRUE, SW_TRUE, SW_TRUE }; }

        bool hasChanged() const { return _bAny == SW_TRUE; }
        bool hasPosition() const { return _bPlanePosition == SW_TRUE || _bDepth == SW_TRUE; }
        bool hasRotation() const { return _bTilt == SW_TRUE || _bPlaneAngle == SW_TRUE; }
        bool hasPlanePosition() const { return _bPlanePosition == SW_TRUE; }
        bool hasPlaneAngle() const { return _bPlaneAngle == SW_TRUE; }
    };

    REFLECT( Abstract, Category = "Physics", DisplayName = "Physics Component", Tooltip = "Base of rigid body, joint and character components", Meta = "Icon=Physics, IconColor=Physics" )
    class SW_API PhysicsComponent : public SceneComponent
    {
    public:
        // 물리 컴포넌트가 함께 쓰는 자세 · 셰이프 도우미입니다.
        /**
         * @brief 월드 행렬을 자리 · 회전 · 배율로 풉니다. 배율 축이 하나라도 0 이면 회전을 알 수 없어 오류를 남기고(오브젝트마다 한 번) false 이며 출력은 건드리지 않습니다.
         * @details 0 배율을 1 로 바꿔 이어 가지 않는다(폴백 금지 — 그림은 점인데 물리는 원래 크기로 남는다). 크기 0 셰이프는 백엔드(Jolt · Box2D · PhysX)도 짓지 못한다.
         *          부르는 쪽은 그 일(바디 · 관절 만들기, 자세 쓰기, 그리기)을 이번에 건너뛰고, 시뮬레이션 중인 바디는 놓는다 — 배율이 돌아오면 다시 만든다.
         */
        [[nodiscard]] static bool readWorldPose( const SceneComponent& component, float3& outPosition, quaternion& outRotation, float3& outScale );
        /**
         * @brief 자리 · 회전 · 배율을 월드 트랜스폼으로 씁니다. 부모가 없으면 행렬을 만들어 다시 풀지 않고 로컬 값에 바로 씁니다.
         * @details 배율은 부르는 쪽이 들고 있는 값이다(트랜스폼 변경 번호가 같으면 지난번에 읽은 배율 그대로). 쓴 값을 다시 읽어 비교하지 않는다 —
         *          바깥 이동은 변경 번호가 알린다(`PhysicsComponent::consumeTransformChange`).
         */
        static void writeWorldPose( SceneComponent& component, const float3& position, const quaternion& rotation, const float3& scale );
        /** @brief Z 축 둘레 각입니다(2D 물리의 회전). */
        static float32 getAngle2D( const quaternion& rotation );
        /** @brief Z 축 둘레 각의 회전입니다. */
        static quaternion makeRotation2D( float32 angle );
        /** @brief 3D 셰이프의 칸별 배율입니다(상자는 축마다, 반지름은 가로 축 중 큰 쪽, 구는 세 축 중 큰 쪽, 높이는 Y). */
        static PhysicsShapeScale computeShapeScale3D( const float3& scale );
        /** @brief 2D 셰이프(XY)의 칸별 배율입니다(상자는 X · Y, 캡슐 반지름은 X, 다른 반지름은 X · Y 중 큰 쪽, 높이는 Y). */
        static PhysicsShapeScale computeShapeScale2D( const float3& scale );
        /** @brief 셰이프를 월드 배율로 키웁니다(`computeShapeScale3D`, 자리 · 점은 부호를 지닌 축마다). */
        static PhysicsShapeDesc3D makeScaledShape( const PhysicsShapeDesc3D& shape, const float3& scale );
        /** @brief 2D 셰이프를 월드 배율(XY)로 키웁니다. */
        static PhysicsShapeDesc2D makeScaledShape( const PhysicsShapeDesc2D& shape, const float3& scale );

        REFLECT_BODY();

        explicit PhysicsComponent( GameObject& owner, PhysicsComponentPhase phase );
        ~PhysicsComponent() override = default;

        /**
         * @brief 3D 캐릭터 컨트롤러 · 3D 강체가 등록 동안 올리는 씬 공간 색인 층입니다(`SceneSpatialGridSubsystem`, XZ, 자리는 이 컴포넌트의 월드 자리).
         * @details 거르기(움직이는 강체인지, 캐릭터와 한 오브젝트인지)는 읽는 쪽이 지금 상태로 한다 — 바디 종류가 바뀌어도 항목을 옮기지 않는다. 사용자(지역 볼륨)가 하나라도 있으면 맞춘다.
         */
        static const SpatialGridLayerDesc& getCharacterSpatialLayer();
        static const SpatialGridLayerDesc& getBodySpatialLayer();

        /** @brief 플레이가 끝나면 백엔드 객체를 놓습니다. */
        void onEndPlay() override;
        /** @brief 다음 물리 프레임에 바디를 그 자리로 순간이동시키고 보간을 끊습니다. `ResetPhysics` 면 운동도 지웁니다(`resetMotion`). */
        void onTeleported( TeleportType type ) override;
        /** @brief 값이 바뀌면(에디터 · 코드) 다음 물리 프레임에 백엔드 객체를 다시 만듭니다. */
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief 등록된 씬의 물리입니다(등록 전이면 nullptr). */
        ScenePhysicsSubsystem* findScenePhysics() const { return _pScenePhysics; }
        /**
         * @brief 시뮬레이션에 들 상태인지입니다 — 시작했고, 켜졌고, 지워지는 중이 아니고, 바닥 없는 스트리밍 셀 위라 쥐지 않았다(`_bStreamingHeld`).
         * @details 물리 아닌 공간 판정(지역 볼륨 후보 `ZoneOccupantIndex`)도 이것으로 고른다 — 바디를 놓은 물체는 물리 트리거에서 나가므로 지역에서도 같이 나간다(트리거 계약 한 규칙).
         */
        bool isSimulated() const;

        // 씬 물리(`ScenePhysicsSubsystem`)가 물리 프레임 · 수명 · 리플레이 키에서 부르는 자리입니다.
        /** @brief 고정 스텝 안의 차례(바디 → 관절 → 캐릭터)입니다. */
        PhysicsComponentPhase getPhase() const { return _phase; }
        /** @brief 바닥이 없는 자리라 쥐거나 풉니다(`isSimulated`). 스트리밍 바닥을 보는 씬 물리만 부른다. */
        void setStreamingHeld( const OwnerKey<ScenePhysicsSubsystem>& /*key*/, bool bHeld ) { _bStreamingHeld = bHeld; }
        /** @brief 씬 물리의 단계 목록 @p inoutList 끝에 듭니다. 제 자리 번호는 이 컴포넌트가 듭니다. */
        void addToPhaseList( const OwnerKey<ScenePhysicsSubsystem>& key, vector<PhysicsComponent*>& inoutList );
        /** @brief 단계 목록에서 상수 시간에 빠지고 끝 원소가 그 자리로 옵니다. 든 적이 없으면 false 입니다. */
        [[nodiscard]] bool removeFromPhaseList( const OwnerKey<ScenePhysicsSubsystem>& key, vector<PhysicsComponent*>& inoutList );
        /** @brief 바닥 없는 자리 목록에 들었으면 true 입니다. 몸 아래 받쳐 줄 충돌이 있으면 쥐지 않으므로 `_bStreamingHeld` 와 다르다. */
        bool isFloorMissing() const { return _floorMissingIndex != constant::InvalidIndex::kUint32; }
        /** @brief 바닥 없는 자리 목록 @p inoutList 끝에 듭니다. 이미 들었으면 부르지 않는다(`isFloorMissing`). */
        void addToFloorMissingList( const OwnerKey<ScenePhysicsSubsystem>& key, vector<PhysicsComponent*>& inoutList );
        /** @brief 바닥 없는 자리 목록에서 상수 시간에 빠지고 끝 원소가 그 자리로 옵니다. 든 적이 없으면 할 일이 없습니다. */
        void removeFromFloorMissingList( const OwnerKey<ScenePhysicsSubsystem>& key, vector<PhysicsComponent*>& inoutList );
        /** @brief 바닥(스트리밍 셀)이 없으면 떨어지는 물체면 true 입니다 — 물리가 그 동안 쥔다(`_bStreamingHeld`). 기본은 false(정적 · 키네마틱 · 관절은 떨어지지 않는다). */
        virtual bool needsStreamingFloor() const { return false; }
        /**
         * @brief 바닥(스트리밍 셀)이 없는 자리에서 받쳐 줄 충돌을 찾을 몸 모양(오브젝트 로컬, 월드 배율 @p scale 을 먹인 것)을 @p outListShape 끝에 더합니다. `needsStreamingFloor` 가 true 인 형식이 낸다.
         * @details 몸 모양을 아래로 쓸어 찾는다(`ScenePhysicsSubsystem::StreamingFloorHold`) — 자리 하나의 광선은 비탈 · 가장자리에 걸친 큰 바디의 받침을 놓친다.
         */
        virtual void collectStreamingFloorShapes( const float3& /*scale*/, vector<PhysicsShapeDesc3D>& /*outListShape*/ ) const {}
        /**
         * @brief 리플레이 키의 시뮬레이션 상태를 백엔드에 얹은 직후(첫 스텝 앞) 부릅니다(`ScenePhysicsSubsystem::PendingRestore`). 기본은 할 일 없음.
         * @details 바디는 그 프레임의 트랜스폼으로 다시 지어진 뒤 키의 자세로 되돌아간다. 트랜스폼에서 잡아 둔 값(키네마틱 이동의 출발 자세)은 되돌린 자세로 맞춰야 첫 스텝이 기록과 같다.
         */
        virtual void onSimulationStateRestored( ScenePhysicsSubsystem& /*physics*/ ) {}
        /**
         * @brief 스텝이 적고 다음 스텝 앞의 프레임이 읽는 값(보간하는 앞 · 마지막 스텝 자세, 마지막 걸음의 결과)을 리플레이 키에 싣고 되읽습니다. 기본은 실을 것 없음.
         * @details 트랜스폼에는 두 스텝 사이를 그린 값만 있다. 되돌린 뒤 스텝 자세를 그 값에서 다시 잡으면 스텝이 없는 프레임(프레임이 고정 스텝보다 짧다)에 쓴 자세가 기록과 갈린다.
         *          `onPhysicsFrameEnd` 에서 보간한 자세를 쓰는 형식(`ScenePhysicsSubsystem::PoseWriteBatch`)은 그 보간의 두 끝을 여기에 싣는다.
         *          쓸 때 칸을 하나도 쓰지 않으면 키에 실리지 않는다(정적 · 잠든 바디). 읽기는 두 번 온다(`ScenePhysicsSubsystem::restoreSimulationState`):
         *          되돌린 직후(백엔드 객체가 아직 없다 — 첫 물리 프레임 앞의 틱과 상태 해시가 읽는 값)와 백엔드 상태를 얹은 뒤(`onSimulationStateRestored` 다음).
         */
        virtual void serializeStepState( StateIO& /*io*/ ) {}
        /**
         * @brief 틱이 쌓고 다음 물리 프레임이 꺼내는 입력(대기 중인 요청 · 유지하는 요청 · 지난 물리 프레임의 필드)을 리플레이 키에 싣고 되읽습니다. 기본은 실을 것 없음.
         * @details 입력 칸은 컴포넌트와 함께 새로 서므로 싣지 않으면 스텝이 없는 프레임에 쌓인 요청(점프 · 루트 모션 …)이 되돌린 뒤 사라진다.
         *          읽기는 되돌린 직후 한 번뿐이다(`ScenePhysicsSubsystem::restoreSimulationState`) — 그 뒤의 틱이 쌓는 입력을 덮지 않는다. 스텝이 쓰는 값은 `serializeStepState` 에 싣는다.
         */
        virtual void serializeInputState( StateIO& /*io*/ ) {}
        /**
         * @brief 백엔드 객체(바디 · 관절 · 캐릭터)를 놓습니다. 몇 번 불려도 됩니다.
         * @details 고정 스텝 훅과 달리 가상 그대로다 — 스텝마다가 아니라 해제 · 플레이 끝에 한 번 부르는 수명 훅이라 일괄 호출로 얻을 것이 없다(언리얼 `OnDestroyPhysicsState` 자리).
         */
        virtual void releasePhysics( ScenePhysicsSubsystem& /*physics*/ ) {}
        /**
         * @brief 지금 트랜스폼 자리의 3D 정적 바디(막는 것, 트리거 아님)를 서술해 @p outListBody 에 붙입니다. 시작 전(편집 중)에도 불립니다.
         * @details `ScenePhysicsSubsystem::createStaticScene3D` 가 오프라인 베이크(라이트 프로브)의 가림 씬을 이것으로 세운다. 움직이는 바디는 내지 않는다 —
         *          베이크에는 정적인 것만 든다(유니티 Contribute GI · 언리얼 Lightmass 의 Static 과 같은 나눔).
         */
        virtual void appendStaticBodies3D( const ScenePhysicsSubsystem& /*physics*/, vector<PhysicsBodyDesc3D>& /*outListBody*/ ) const
        {
        }
        /** @brief 이 컴포넌트가 트랜스폼에 쓴 뒤 부릅니다 — 자기 쓰기를 다음 프레임에 바깥 이동으로 보지 않게. */
        void markTransformSynced();

    protected:
        /** @brief `TeleportType::ResetPhysics` 순간이동이 부릅니다 — 이어받은 운동을 다음 물리 프레임에 지운다(틱 워커에서도 불리므로 입력 칸에 넘긴다). 기본은 할 일 없음. */
        virtual void resetMotion() {}
        /** @brief 순간이동 표시를 읽고 지웁니다. */
        bool consumeTeleport() { return _bTeleportPending.exchange( false, std::memory_order_acq_rel ); }
        /** @brief 다음 물리 프레임에 백엔드 객체를 다시 만들게 합니다(게임 스레드 — 세터 · 속성 변경). */
        void requestRebuild() { _bRebuildPending = true; }
        /** @brief 다시 만들라는 표시를 읽고 지웁니다. */
        bool consumeRebuild()
        {
            const bool bRebuild = _bRebuildPending;
            _bRebuildPending    = false;
            return bRebuild;
        }
        /**
         * @brief 다음 물리 프레임이 `consume*` 로 꺼낼 것(다시 만들기 · 순간이동 · 월드 변경 번호)이 있으면 true 입니다. 지우지 않습니다.
         * @details 트랜스폼이 깨끗하면 읽기만 하므로 워커에서 불러도 됩니다(캐릭터 프레임 시작의 앞 절반).
         */
        bool hasPendingPhysicsChange() const
        {
            return _bRebuildPending || _bTeleportPending.load( std::memory_order_acquire ) || getWorldTransformVersion() != _syncedTransformVersion;
        }
        /** @brief 씬의 물리에 등록합니다(바디는 시작한 뒤 첫 물리 프레임에 생긴다). */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 백엔드 객체를 놓고 등록을 풉니다. */
        void onUnregister( GameObjectManager& manager ) override;
        /**
         * @brief 마지막으로 맞춘 뒤 바깥이 바꾼 트랜스폼의 몫을 보고(칸의 변경 번호, `getWorldTransformVersion`) 지금 값으로 맞춥니다.
         * @details 번호가 같으면 로컬 값도 월드 행렬도 보지 않는다 — 정적 · 잠든 바디 대부분이 이 비교 하나로 끝난다. 자기 쓰기는 `markTransformSynced` 로
         *          맞춰 두므로 바깥(코드 · 부모)이 옮긴 것만 답한다. 몫은 맞출 때 적어 둔 로컬 값과의 값 비교다(적은 값을 그대로 다시 읽으므로 허용치가 없다).
         *          부모가 있으면(붙거나 떨어졌어도) 월드가 바뀐 까닭을 로컬 값으로 가를 수 없어 모두 바깥의 것이다.
         */
        [[nodiscard]] PhysicsTransformChange consumeTransformChange();
        /**
         * @brief 월드 원점 이동이 자리를 @p delta 만큼 옮긴 것 말고는 바깥이 트랜스폼을 바꾸지 않았으면, 지금 값으로 맞추고 순간이동 표시를 지운 뒤 true 입니다.
         * @details 그린 자리는 두 스텝 사이라, 원점 이동을 순간이동처럼 트랜스폼에서 다시 맞추면 움직이던 몸이 한 스텝치까지 뒤로 간다. true 면 부르는 쪽이 시뮬레이션의 자리를
         *          그대로 @p delta 만큼 옮긴다(언리얼 `ApplyWorldOffset` 이 바디를 자기 자리에서 옮기는 것과 같다). 부모가 있으면 까닭을 가를 수 없어 false 다.
         */
        [[nodiscard]] bool absorbWorldOriginShift( const float3& delta );
        /**
         * @brief 백엔드 셰이프를 지은 월드 배율과 @p worldScale 이 다른지입니다(축마다 상대 허용치 — 회전한 행렬을 풀 때의 반올림은 같다고 본다).
         * @details 셰이프는 지을 때 배율을 굽는다. 배율은 호출 순서(세터 · 재생성 요청)가 아니라 값으로 다룬다 — 물리 프레임 시작 훅이 마지막으로 읽은
         *          배율과 지은 배율을 비교해 다르면 다시 짓는다(언리얼 `UpdateBodyScale` 은 트랜스폼 갱신마다 셰이프를 바꾸고, Godot 은 바디 배율을 경고만 한다).
         */
        bool isShapeScaleStale( const float3& worldScale ) const;
        /** @brief 백엔드 셰이프를 @p scale 로 지었다고 적습니다(바디 · 캐릭터를 만든 직후). */
        void markShapeScale( const float3& scale ) { _shapeScale = scale; }
        /**
         * @brief 백엔드 바디 · 캐릭터를 만든 직후 부릅니다. 등록 뒤 처음이면 이 오브젝트가 물리에 막 나타났다고 물리에 알린다(`ScenePhysicsSubsystem::markObjectSpawned`).
         * @details 그 바디의 첫 스텝 겹침 진입이 "안에서 생김"(`OverlapInfo::_bOtherSpawnedInside`)이 된다. 다시 켜짐 · 다시 짓기 · 스트리밍 쥠 풀림은 같은 등록의 둘째 바디라 알리지 않는다
         *          — 트리거 계약의 나타남(스폰 · 로그인 · 불러오기 · 셀 오름)만 남는다.
         */
        void markBodyCreated();

        /**
         * @brief 메서드 @p TMethod 를 고정 스텝 그룹 @p group 에 등록합니다 — 등록 자리(`onRegister`, 기반의 `onRegister` 뒤)에서 쓰는 그룹마다 한 번 부른다.
         * @details 서명은 `void ( T::* )( const FixedStepContext& )` 여야 컴파일된다(`FixedStepMethodClass`) — 이름은 자유이고, 등록하지 않은 메서드는 불리지 않는다.
         *          단계는 이 컴포넌트의 것(`getFixedStepPhase`)이다. 해제(`onUnregister`)가 모든 그룹을 함께 뺀다. 프레임 틱 `registerSubTick` ·
         *          사건 `GameObjectEvents::listen<&T::메서드>` 와 같은 모양이다(유니티 `FixedUpdate` · Godot `_physics_process` 의 자리).
         */
        template <auto TMethod>
        void registerFixedStep( GameObjectManager& manager, FixedStepGroup group )
        {
            registerFixedStepFunction( manager, group, &FixedStepContext::runBatch<TMethod> );
        }

        /** @brief 일괄 함수 @p pFunction 을 이 컴포넌트의 그룹 @p group 으로 고정 스텝 목록에 넣습니다(`registerFixedStep`). 같은 형식을 묶음으로 받아 나눠 돌리는 훅은 제 일괄 함수를 바로 넣습니다. 이미 있으면 오류를 남깁니다. */
        void registerFixedStepFunction( GameObjectManager& manager, FixedStepGroup group, FixedStepBatchFunction pFunction );

    private:
        /** @brief 고정 스텝 그룹 안의 단계입니다(바디 Early → 관절 Normal → 캐릭터 Late — `FixedStepTickList` 의 차례). */
        TickPhase getFixedStepPhase() const;

    private:
        ScenePhysicsSubsystem* _pScenePhysics;
        PROPERTY( NoSave )
        uint32 _phaseListIndex; ///< 씬 물리의 단계 목록 자리(`addToPhaseList` · `removeFromPhaseList` 만 적는다)
        PROPERTY( NoSave )
        uint32 _floorMissingIndex; ///< 바닥 없는 자리 목록의 자리(`isFloorMissing`, 게임 스레드)
        PROPERTY( NoSave )
        uint32 _syncedTransformVersion; ///< 마지막으로 맞춘 월드 변경 번호(`consumeTransformChange`). 처음 0 — 칸의 번호는 받을 때 1 이상이라 첫 비교는 "바뀜"
        PROPERTY( NoSave )
        float3 _syncedLocalPosition; ///< 마지막으로 맞춘 때의 로컬 자리(`consumeTransformChange` 가 바깥이 바꾼 몫을 가른다)
        PROPERTY( NoSave )
        float3 _syncedLocalRotation; ///< 마지막으로 맞춘 때의 로컬 회전
        PROPERTY( NoSave )
        float3 _shapeScale; ///< 백엔드 셰이프를 지은 월드 배율(`isShapeScaleStale`). 바디 · 캐릭터가 없으면 뜻이 없다
        PROPERTY( NoSave )
        PhysicsComponentPhase _phase;
        PROPERTY( NoSave )
        uint8 _bRebuildPending : 1; ///< 게임 스레드에서만 읽고 쓴다(속성 변경 → 다음 물리 프레임)
        /**
         * @brief 밑의 스트리밍 셀이 올라 있지 않고 몸 아래 받쳐 줄 충돌도 없어 시뮬레이션에서 뺐다. 씬 물리만 쓴다(`setStreamingHeld`, 게임 스레드 — 단계 훅보다 앞).
         * @details 쥔 동안은 시뮬레이션 밖이라(`isSimulated`) 다음 물리 프레임에 바디를 놓고, 풀면 지금 트랜스폼에서 다시 만든다 — 운동은 0 에서 다시 시작한다.
         *          런타임은 `isSimulated` 로만 읽어 getter 가 없다. 감시 값 · 테스트는 개발 구성 반사 칸으로 읽는다(`TypeInfo::requireCodeProperty`).
         */
        PROPERTY( NoSave )
        uint8 _bStreamingHeld : 1;
        PROPERTY( NoSave )
        uint8 _bSyncedParented : 1; ///< 마지막으로 맞춘 때 부모가 있었다
        PROPERTY( NoSave )
        uint8 _bBodyCreated : 1; ///< 등록 뒤 백엔드 객체를 한 번이라도 만들었다(`markBodyCreated` — 첫 바디만 나타남이다)
        PROPERTY( NoSave )
        atomic<bool> _bTeleportPending; ///< 틱 중 다른 워커가 세울 수 있어 원자값이다
        PROPERTY( NoSave )
        SlotHandle _spatialEntry; ///< 씬 공간 색인 항목(3D 캐릭터 · 강체만, 등록 ~ 해제)
    };
} // namespace sw
