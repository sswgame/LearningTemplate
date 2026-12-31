/**
 * @file FractureBaseComponent.h
 * @brief 쪼갠 조각을 런타임에 다루는 컴포넌트의 공통 기반입니다. 3D `FractureComponent` 와 2D `Fracture2DComponent` 가 상속하며, 구조 상태(`DestructionState`)를 보관하고 피해 사건을 받아 바디와 렌더링을 바꿉니다.
 * @details 온전할 때는 오브젝트의 메시 하나가 그리기 하나다. 이 컴포넌트는 그리지도 않고 바디도 갖지 않는다. 충돌은 오브젝트의 `RigidBodyComponent` 가 맡는다.
 *          처음 떨어진 조각이 생기면(그룹이 갈라지면) 쪼갠 상태로 바뀐다. 오브젝트의 메시를 숨기고 강체 컴포넌트를 끈 뒤,
 *          조각마다 본 하나를 둔 스킨드 메시 둘(겉면과 안쪽 면, 슬롯마다 그리기 하나, `RenderUnits`)을 같은 오브젝트에 붙인다.
 *          앵커에 붙은 조각은 조각마다 정적 바디를 한 번에 만든다. 미리 만들어 둔 껍질 셰이프를 나눠 쓴다.
 *          떨어진 그룹은 그룹마다 동적 바디 하나(조각 껍질의 컴파운드)를 만든다.
 *          그룹이 갈라지면 이전 바디를 지우고, 갈라진 덩어리마다 자세와 속도(질량 중심의 선속도 + 각속도 × 거리)를 이어받는 새 바디를 만든다.
 *
 *          예산과 정리(Chaos 의 Remove on Sleep). 떨어진 그룹이 잠든 채 `sleepRemoveTime` 이 지나면 바디를 제거한다.
 *          `keepCollisionVolume` 이상인 큰 덩어리는 잠든 바디를 남겨 충돌을 유지한다.
 *          작은 파편(`smallDebrisVolume` 미만)은 `lifetime` 이 지난 뒤 `fadeTime` 동안 줄어들며 사라진다.
 *          떨어진 그룹의 바디가 `maxBodies` 를 넘으면 이 오브젝트의 가장 오래된 작은 파편부터, 씬 상한(물리 설정 `_maxDebrisBodyCount`)을 넘으면 씬 전체에서 그렇게 고른 파편(`DebrisBudget`)이 사라진다.
 *          움직이는 바디도 없고 사라지는 중인 조각도 없으면, 현재 자세를 정적 메시 둘에 베이크하고 스킨드 메시를 숨긴다(프레임 비용 0).
 *          다시 피해를 받으면 스킨드 메시로 돌아간다.
 *
 *          피해. `applyDamage`(메시 공간), `applyPointDamageAtWorld`, `applyRadialDamageAtWorld`, `applyRaycastDamage` 는 어느 틱에서든 불러도 된다.
 *          요청은 잠금 아래 쌓이고 다음 물리 프레임부터 게임 스레드에서 쌓인 차례대로 적용된다. 한 프레임에 몰리면 예산만큼씩 여러 프레임에 나눠 적용한다(`processPendingEvents`).
 *          충돌(막는 접촉 시작 사건 `GameObjectEvents::_collisionBegin` 의 충격량)은 권한이 있을 때(`_bAuthority`)만 사건이 된다.
 *          권한 쪽이 적용한 사건은 `getEventLog()` 에 쌓인다(`EventLog::kMaxEvents` 개까지). 다른 기계가 이 사건을 같은 순서로 `applyDamage` 에 넘기면 같은 상태가 된다.
 *
 *          나눔. 컴포넌트는 사건의 차례와 수명(시작 · 쪼갬 · 놓기)만 정한다. 구조는 `DestructionState`(물리 · 렌더링을 모른다), 적용한 사건은 `EventLog`,
 *          그룹마다의 바디와 자세는 `GroupBodies`, 조각 그리기는 `RenderUnits`, 네트워크가 쌓고 읽는 것은 `NetworkSync` 가 갖는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Destruction/DestructionDamageEvent.h"
#include "Engine/World/Destruction/DestructionProfile.h"
#include "Engine/World/Destruction/DestructionState.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/Scene/DebrisBudget.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class FractureSurfaceSlot : uint8;

    struct CollisionInfo;
    struct DestructionRandom;
    struct FractureAsset;
    struct FractureGraph;
    struct WorldOrigin;

    class FractureLeafShapeCacheSubsystem;
    class GameObjectManager;
    class IFracturePhysics;
    class Material;
    class Mesh;
    class MeshComponent;
    class SkeletalMeshComponent;
    class ValidationContext;

    /** @brief 어느 조각을 땅에 붙은(앵커) 것으로 볼지 정합니다. 앵커 볼륨(`_listAnchorVolume`)은 항상 추가로 적용합니다. */
    ENUM()
    enum class FractureAnchorMode : uint8
    {
        None = 0, ///< 앵커가 없다. 통째로 동적이다(상자, 통).
        Bottom,   ///< 가장 낮은 면에서 `_anchorTolerance` 안에 닿는 조각이다(벽, 기둥).
        World,    ///< 시작할 때 다른 오브젝트의 정적 바디에 닿은 조각이다.
    };

    /** @brief 앵커 볼륨 하나(오브젝트 로컬 상자)입니다. 무게 중심이 안에 있는 조각은 앵커가 됩니다. */
    REFLECT()
    struct SW_API FractureAnchorVolume
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Box centre in object space", Units = m )
        float3 _center{};
        PROPERTY( Tooltip = "Box half size", Units = m, Meta = "Shape=Box, ShapeCenter=_center, ShapeScale=Transform" )
        float3 _halfExtents{ 0.5f, 0.5f, 0.5f };
    };

    /**
     * @brief 떨어진 그룹 하나의 현재 자세입니다. 네트워크 복제가 읽습니다.
     * @details 자리는 모두 절대다 — 서버와 클라이언트의 월드 원점이 다르다(클라이언트는 자기 카메라를 따라 옮긴다). 컴포넌트가 담고 쓸 때 `WorldOrigin` 으로 옮긴다.
     */
    struct FractureGroupPose
    {
        float3     _position{}; ///< 그룹 자세의 위치다(오브젝트 원점이 있는 절대 위치).
        float3     _center{};   ///< 절대 질량 중심이다. 보간과 오차는 이 값으로 본다. 원점은 덩어리에서 멀 수 있어서 회전하면 크게 움직인다.
        quaternion _rotation{};
        uint32     _groupID{ 0 };
        float32    _volume{ 0.0f };       ///< 배율을 곱한 부피다. 덩어리(`isChunkVolume`)면 서버가 자세를 보낸다.
        uint8      _bResting{ SW_FALSE }; ///< 잠들었거나 바디를 제거했다(멈췄다).
        uint8      _bGone{ SW_FALSE };    ///< 사라졌다
        uint8      _bDriven{ SW_FALSE };  ///< 네트워크가 자세를 정한다(클라이언트의 덩어리, 키네마틱).
        uint8      _bHasBody{ SW_FALSE }; ///< 바디가 있다(충돌한다).
        uint8      _layer{ 0 };           ///< 바디의 물리 레이어다.
    };

    REFLECT( Abstract, Category = "Physics", DisplayName = "Fracture Base", Tooltip = "Base of the 3D and 2D destructible components" )
    class SW_API FractureBaseComponent : public PhysicsComponent
    {
    public:
        /** @brief 오브젝트의 월드 자세(메시 공간 → 월드)입니다. 배율은 축 배율 절댓값의 평균 하나입니다. */
        struct ObjectPose
        {
            float3     _position{};
            quaternion _rotation{};
            float32    _scale{ 1.0f };
        };

        /**
         * @class EventLog
         * @brief 권한 쪽이 적용한 사건의 기록입니다. 받는 쪽은 같은 순서로 `applyDamage` 합니다. 사건 번호는 구조 상태의 번호(`DestructionState::getEventCount`)와 같습니다.
         */
        class SW_API EventLog
        {
        public:
            /** @brief 드는 최대 사건 수입니다. 차면 앞 절반을 버린다 — 못 받은 쪽은 해시 대조 뒤의 스냅샷이 바로잡는다. */
            static constexpr size_t kMaxEvents = 1024;

            /** @brief 적용한 사건 하나와, 그 사건이 맞힌 떨어진 그룹의 적용 직전 자세입니다. 앵커 그룹이거나 그룹이 없으면 자세가 비어 있습니다. */
            struct Entry
            {
                DestructionDamageEvent      _event{};
                optional<FractureGroupPose> _groupPose{};
            };

            EventLog();

            /** @brief 기록을 비우고 다음 사건을 @p firstEvent 번으로 셉니다. 그 앞 사건은 상태가 통째로 담았습니다(새로 시작한 상태면 0, 스냅샷을 받았으면 그 사건 수). */
            void restart( uint32 firstEvent );
            void record( const DestructionDamageEvent& event, const optional<FractureGroupPose>& groupPose );

            const vector<Entry>& getEntries() const { return _listEntry; }
            /** @brief 기록 첫 사건의 번호입니다. */
            uint32 getFirstEvent() const { return _firstEvent; }
            /** @brief 다음에 적힐 사건의 번호입니다. */
            uint32 getNextEvent() const { return _firstEvent + static_cast<uint32>( _listEntry.size() ); }

        private:
            vector<Entry> _listEntry;
            uint32        _firstEvent;
        };

        /**
         * @class GroupBodies
         * @brief 쪼갠 뒤 그룹마다의 바디 · 자세 · 수명입니다. 떨어진 그룹은 동적 바디 하나, 앵커 그룹은 잎마다 정적 바디를 갖고, 물리 어댑터와 잎 셰이프 묶음도 여기가 쥡니다.
         * @details 무엇이 한 그룹이고 무엇이 붙어 있는지는 구조 상태(`DestructionState`)가 정한다. 이 클래스는 그 결과를 받아 바디를 만들고 지우고 옮긴다.
         *          어떤 사건을 언제 적용할지, 그리기, 네트워크 권한은 알지 못한다.
         */
        REFLECT( DevReflect )
        class SW_API GroupBodies
        {
        public:
            REFLECT_BODY( DevReflect );

            /** @brief 그룹 하나의 바디, 자세, 수명입니다. */
            struct GroupState
            {
                float3             _position{};      ///< 그룹 자세다(오브젝트 원점이 있는 월드 위치).
                quaternion         _rotation{};      ///< 그룹 자세의 회전이다.
                float3             _drivePosition{}; ///< 네트워크가 정한 목표 자세다(`_bDriven`).
                quaternion         _driveRotation{};
                PhysicsBodyHandle  _body{};  ///< 떨어진 그룹은 동적 바디 하나를 가진다. 앵커 그룹은 비어 있고 정적 바디는 잎 테이블(`_listLeafStaticBody`)에 있다.
                PhysicsShapeHandle _shape{}; ///< 떨어진 그룹의 컴파운드 셰이프다(바디와 함께 놓는다).
                uint32             _groupID{ 0 };
                uint32             _spawnOrder{ 0 }; ///< 만든 순서다(예산이 모자라면 오래된 것부터 고른다).
                float32            _volume{ 0.0f };  ///< 배율을 곱한 부피다(세제곱미터).
                float32            _age{ 0.0f };
                float32            _sleepTime{ 0.0f };
                float32            _fade{ 1.0f }; ///< 1 = 온전, 0 = 사라짐(본 배율)
                uint8              _bAnchored{ SW_FALSE };
                uint8              _bFrozen{ SW_FALSE }; ///< 바디를 제거했다(자세 고정).
                uint8              _bFading{ SW_FALSE };
                uint8              _bGone{ SW_FALSE };        ///< 사라졌다(그리지 않는다).
                uint8              _bDriven{ SW_FALSE };      ///< 네트워크가 자세를 정한다. 바디는 키네마틱이고 스텝마다 목표로 옮긴다.
                uint8              _bPoseChanged{ SW_FALSE }; ///< 조각 자세를 마지막으로 쓴 뒤 움직였거나 옅어졌다(`writePiecePoses` 가 이 그룹의 잎만 다시 쓴다).
                uint8              _layer{ 0 };               ///< 떨어진 그룹 바디의 물리 레이어다(덩어리, 파편).
            };

            /** @brief 바디를 만드는 동안만 쓰는 바깥 것입니다. 그룹 바디는 이것을 들고 있지 않습니다. */
            struct SpawnContext
            {
                const DestructionState& _state;
                ScenePhysicsSubsystem&  _scene;
                hashed_string           _staticLayer{};
                hashed_string           _chunkLayer{};
                hashed_string           _debrisLayer{};
                uint64                  _ownerObjectID{ 0 }; ///< 바디의 사용자 값이다(접촉이 이 오브젝트로 돌아온다).
            };

            GroupBodies();
            ~GroupBodies();
            GroupBodies( const GroupBodies& )            = delete;
            GroupBodies& operator=( const GroupBodies& ) = delete;

            /** @brief @p scene 의 3D(@p b2D 면 2D) 물리에 바디를 만들 어댑터를 세웁니다. 이미 있으면 그대로 둡니다. 그 물리 씬이 없으면 false 입니다. */
            [[nodiscard]] bool createPhysics( ScenePhysicsSubsystem& scene, bool b2D );
            /** @brief 물리 어댑터입니다. 세우기 전이거나 놓은 뒤면 nullptr 입니다. */
            IFracturePhysics* findPhysics() const { return _physics.get(); }
            /** @brief 바디 · 셰이프 · 파편 장부의 몫 · 어댑터를 모두 놓습니다. 그룹 자세는 남습니다. @p pScene 은 씬이 이미 없으면 nullptr 입니다(장부도 없다). */
            void release( ScenePhysicsSubsystem* pScene );
            /** @brief 잎 @p leafCount 개의 온전한 상태로 시작합니다. 잎 셰이프는 다음 `prepareLeafShapes` 가 다시 받습니다. */
            void reset( uint32 leafCount );

            /**
             * @brief 배율 @p scale 의 잎 충돌 셰이프(볼록 껍질) 묶음을 나눠 받습니다(`FractureLeafShapeCacheSubsystem` — 같은 에셋 · 배율 · 프로필 값이면 한 벌). 같은 배율로 이미 받았으면 아무것도 하지 않습니다.
             * @details 껍질 셰이프 생성이 깨지는 프레임 비용의 대부분이다(200 조각 벽 약 11 ms). 그래서 온전한 동안 워커가 굽고 프레임마다 예산만큼 물리 씬에 올린다(`warmLeafShapes`).
             *          깨질 때는 정적 바디와 떨어진 덩어리(`createCompoundShape`)가 만들어 둔 잎 셰이프를 나눠 쓴다.
             * @param pTable 등록된 씬의 잎 셰이프 표입니다. nullptr 이면 받지 않습니다.
             */
            void prepareLeafShapes( FractureLeafShapeCacheSubsystem* pTable, const shared_ptr<const FractureAsset>& asset, const DestructionProfile& profile, float32 scale );
            /**
             * @brief 온전한 동안 잎 셰이프를 예산(`gv_fractureShapeWarmMicroseconds`) 안에서 미리 짓습니다. 다 짓지 못한 채 깨야 하면(`processPendingEvents`) 바디를 만들며 짓습니다.
             * @details 상태를 시작할 때 한꺼번에 지으면 첫 프레임이 파괴물 수에 비례해 길어지고(쇼케이스 잎 312 개 ~20 ms),
             *          깨질 때까지 미루기만 하면 그 비용이 깨지는 프레임으로 옮겨 간다. 그 사이의 온전한 프레임에 나눠 짓는다.
             */
            void warmLeafShapes();
            /** @brief 깨질 때 새로 지을 잎 셰이프가 없으면 true 입니다(묶음을 받지 않았어도 true). */
            bool isLeafShapesReady() const;

            /** @brief 오브젝트를 넘겨받습니다. 처음 그룹은 @p pose 에서 온전한 바디의 속도를 이어받아 생깁니다. */
            void activate( const ObjectPose& pose, const float3& linearVelocity, const float3& angularVelocity );
            /**
             * @brief 사건 하나의 결과(@p change)로 그룹 바디를 고칩니다. 갈라진 그룹은 부모의 운동을 이어받고, 사건의 충격이 @p scatterSeed 로 흩어집니다.
             * @return 붙어 있는 조각의 형태가 바뀌었으면 true 입니다(처음 쪼갰거나, 붙은 그룹이 갈라졌거나 떨어졌다). 떨어진 덩어리끼리의 갈라짐은 false 입니다.
             */
            [[nodiscard]] bool applyChange( const SpawnContext& context, const DestructionChange& change, const DestructionDamageEvent& event, uint64 scatterSeed );
            /**
             * @brief 그룹을 모두 놓고 구조 상태의 그룹마다 다시 만듭니다. 떨어진 그룹은 @p listPose(번호 오름차순)의 자세에서 속도 없이 생깁니다.
             * @param bFollowSender 자세가 온 덩어리를 그 자리에 키네마틱으로 둡니다(받는 쪽 — 멈춘 덩어리의 자세는 다시 오지 않는다).
             */
            void restore( const SpawnContext& context, const vector<FractureGroupPose>& listPose, const WorldOrigin& origin, bool bFollowSender );
            /** @brief 떨어진 그룹의 자세를 읽고 수명, 수면, 페이드, 예산을 진행합니다. 움직인 것이 있으면 true 입니다. */
            [[nodiscard]] bool update( float32 deltaTime, const DestructionDebrisParams& debris, DebrisBudget& budget );
            /** @brief 네트워크가 자세를 정하는 바디를 이번 스텝 동안 목표로 옮깁니다. */
            void moveDrivenBodies( float32 fixedDeltaTime );
            /** @brief 네트워크의 자세 목표를 그룹에 반영합니다. 처음 받은 그룹은 바디를 키네마틱으로 바꿉니다. 없거나 사라졌거나 앵커인 그룹은 건너뜁니다. */
            void applyDriveTargets( const DestructionState& state, const vector<FractureGroupPose>& listTarget, const WorldOrigin& origin );
            /**
             * @brief 사건이 맞힌 그룹 @p groupID 가 떨어진 그룹이면 보낸 쪽 자세(@p pSenderPose, 없으면 nullptr)로 옮기고, 그 사건 자세를 반환합니다.
             *        그룹이 없거나 앵커 그룹이면 비어 있습니다(그룹 번호 0 으로 대신하지 않는다).
             */
            optional<FractureGroupPose> syncHitGroup( uint32 groupID, const FractureGroupPose* pSenderPose, const WorldOrigin& origin );
            /** @brief 월드 원점이 옮겨진 만큼 자세를 옮깁니다(바디는 물리 씬이 옮긴다). */
            void applyWorldOffset( const float3& delta );
            /**
             * @brief 바뀐 그룹(쪼개졌거나 옮겨졌으면 모두)의 잎마다 본 로컬 변환을 @p inoutListPiecePose 에 다시 씁니다.
             * @return 쪼갤 때의 자리에서 가장 멀리 간 그룹의 거리(메시 공간)입니다. 움직이지 않은 그룹까지 덮습니다.
             */
            float32 writePiecePoses( const FractureGraph& graph, vector<BoneTransform>& inoutListPiecePose );

            /** @brief 쪼갤 때의 오브젝트 자세입니다. 붙어 있는 조각의 정적 바디가 이 자세에 놓입니다. */
            const ObjectPose& getObjectPose() const { return _objectPose; }
            /** @brief 그룹이 바뀌어 모든 잎의 자세를 다시 써야 하면 true 입니다. */
            bool isPoseDirty() const { return _bPoseDirty == SW_TRUE; }
            /** @brief 사라지는 중인 그룹이 있으면 true 입니다. */
            bool isFading() const;
            /** @brief 바디가 갓 떨어져 나온(@p graceTime 안) 덩어리의 것이면 true 입니다. 무효 바디 · 정적 조각은 false 입니다. */
            bool isNewlySpawned( PhysicsBodyHandle body, Duration graceTime ) const;
            /** @brief 떨어진(앵커가 아닌) 그룹들의 현재 자세입니다. 그룹 번호 순입니다. */
            void collectPoses( const DestructionState& state, const WorldOrigin& origin, vector<FractureGroupPose>& outListPose ) const;
            /**
             * @brief 월드의 한 지점이 @p hitBody 를 맞힌 사건 @p source 를 그 그룹의 메시 공간으로 옮깁니다. 바디를 모르면(이미 빠진 파편이거나 광선이 아닌 요청) 붙은 구조를 기준으로 합니다.
             * @return 옮길 그룹이 없으면 비어 있습니다.
             */
            [[nodiscard]] optional<DestructionDamageEvent> makePointEvent( const DestructionState& state, const DestructionDamageEvent& source, const float3& worldPoint, const float3& worldDirection,
                                                                           PhysicsBodyHandle hitBody ) const;
            /** @brief 월드 폭발 @p source 를, 반경 안에 잎이 든 그룹마다 그 그룹의 자세로 사건 하나씩 바꿔 @p outListEvent 에 더합니다. 떨어진 덩어리는 현재 위치에서 맞습니다. */
            void collectRadialEvents( const DestructionState& state, const DestructionDamageEvent& source, const float3& worldCenter, vector<DestructionDamageEvent>& outListEvent ) const;

        private:
            /** @brief 사라진 그룹을 지웁니다. 지운 그룹의 사본은 @p outListRemoved 에, 파괴할 바디는 @p outListDestroy 에 담습니다. */
            void removeGroups( const DestructionChange& change, DebrisBudget& budget, vector<PhysicsBodyHandle>& outListDestroy, vector<GroupState>& outListRemoved );
            /** @brief 그룹 하나의 바디를 @p outListDestroy 에 담고(파편 장부에서도 내린다) 셰이프를 파괴한 뒤 두 핸들을 비웁니다. */
            void releaseGroup( GroupState& inoutGroup, DebrisBudget* pBudget, vector<PhysicsBodyHandle>& outListDestroy );
            /** @brief 새 그룹을 만듭니다. 부모 바디의 운동을 이어받고, 떨어진 그룹이면 사건의 충격을 더해 동적 바디를 짓습니다. */
            void createGroup( const SpawnContext& context, const DestructionGroup& group, bool bFirst, const vector<GroupState>& listRemoved, const DestructionDamageEvent& event, DestructionRandom& random );
            /** @brief 사건의 충격이 그룹에 주는 선속도 변화를 반환합니다(같은 시드와 사건이면 같은 흩기). */
            float3 computeImpactVelocity( const DestructionState& state, const DestructionGroup& group, const quaternion& rotation, const DestructionDamageEvent& event, DestructionRandom& random ) const;
            /** @brief 떨어진 그룹 하나의 동적 바디를 만듭니다(앵커 그룹은 `syncStaticBodies` 가 잎마다). */
            void spawnBody( const SpawnContext& context, const DestructionGroup& group, const float3& linearVelocity, const float3& angularVelocity, GroupState& inoutGroup );
            /** @brief 그룹이 바뀐 뒤 정적 바디를 맞추고, @p inoutListDestroy 를 파괴하고, 잎 테이블을 다시 만듭니다. */
            void applyGroupLayout( const SpawnContext& context, vector<PhysicsBodyHandle>& inoutListDestroy );
            /** @brief 앵커 그룹의 잎에만 정적 바디가 있게 맞춥니다. 남은 바디는 그대로 두므로 붙은 벽이 갈라져도 다시 만들지 않습니다. */
            void syncStaticBodies( const SpawnContext& context, vector<PhysicsBodyHandle>& inoutListDestroy );
            /** @brief 그룹마다 자세 · 수면 · 수명 · 페이드를 진행하고 없앨 바디를 @p outListDestroy 에 모으며 살아 있는 바디 수를 @p outLiveBodyCount 에 더합니다. 움직인 것이 있으면 true 입니다. */
            bool advance( float32 deltaTime, const DestructionDebrisParams& debris, DebrisBudget& budget, vector<PhysicsBodyHandle>& outListDestroy, uint32& outLiveBodyCount );
            /** @brief 오브젝트 · 전역 바디 수를 넘으면 작은 것 · 오래된 것부터 페이드시키고 없앨 바디를 @p outListDestroy 에 모읍니다. 바꾼 것이 있으면 true 입니다. */
            bool evictOverBudget( const DestructionDebrisParams& debris, DebrisBudget& budget, uint32 liveBodyCount, vector<PhysicsBodyHandle>& outListDestroy );
            /** @brief 월드 점을 그룹의 메시 공간으로 옮깁니다. */
            float3 toMeshSpace( const GroupState& group, const float3& worldPoint ) const;
            /** @brief 그룹 번호의 상태입니다. 없으면 nullptr 입니다. */
            GroupState*       findGroupState( uint32 groupID );
            const GroupState* findGroupState( uint32 groupID ) const;
            /** @brief 맞은 그룹 @p pHit 의 사건 자세입니다. 그룹이 없거나 앵커 그룹이면 비어 있습니다(그룹 번호 0 으로 대신하지 않는다). */
            [[nodiscard]] FUNCTION( TestCallable )
            static optional<FractureGroupPose> makeEventGroupPose( const FractureBaseComponent::GroupBodies::GroupState* pHit, const WorldOrigin& origin );
            /** @brief 바디가 속한 그룹 번호입니다. 무효 바디이거나 이 파괴물의 바디가 아니면 비어 있습니다(그룹 번호 0 으로 대신하지 않는다). */
            [[nodiscard]] FUNCTION( TestCallable )
            optional<uint32> findGroupOfBody( const DestructionState& state, PhysicsBodyHandle body ) const;

        private:
            unique_ptr<IFracturePhysics> _physics;
            PROPERTY( NoSave )
            vector<GroupState> _listGroup; ///< 그룹 번호 오름차순이다.
            PROPERTY( NoSave )
            vector<PhysicsBodyHandle> _listLeafStaticBody; ///< 잎마다 정적 바디다(앵커 그룹의 잎만).
            PROPERTY( NoSave )
            vector<uint32> _listGroupOfLeaf; ///< 잎에서 `_listGroup` 인덱스로 가는 테이블이다(그룹이 바뀔 때마다 다시 만든다).
            ObjectPose     _objectPose;
            float3         _intactLinearVelocity; ///< 넘겨받을 때 온전한 바디의 속도다.
            float3         _intactAngularVelocity;
            float32        _leafShapeScale; ///< 쥔 잎 셰이프 묶음의 배율이다(0 = 아직 받지 않았다).
            uint32         _nextSpawnOrder;
            DebrisOwnerID  _debrisOwner; ///< 씬 파편 장부의 주인 번호(첫 바디를 올릴 때 받는다)
            uint8          _bPoseDirty;  ///< 그룹이 바뀌어 모든 잎의 자세를 다시 쓴다
        };

        /**
         * @class RenderUnits
         * @brief 쪼갠 오브젝트의 조각 그리기입니다. 잎마다 본 자세를 들고, 슬롯(겉면, 안쪽 면)마다 스킨드 메시 하나로 그리다가 멈추면 쉬는 자세를 베이크한 정적 메시로 바꿉니다.
         * @details 조각이 수백 개여도 한 번의 그리기로 처리한다 — 조각마다 본 하나(강체 스킨, 가중치 1)를 둔 스킨드 메시와 스켈레톤, 쉬는 자세를 베이크한 정적 메시.
         *          Chaos 의 Geometry Collection 이 조각마다 본 변환으로 그리는 것에 해당한다. GPU 스키닝(모프 풀의 스킨 구간)이 정점을 옮긴다.
         *          본 i 의 레퍼런스 포즈는 조각 무게 중심으로의 이동이고 역 바인드는 그 반대다.
         *          그래서 단위 포즈가 곧 쪼개기 전 모습이다. 런타임은 본 로컬 = (이동, 회전, 축소 배율)을 쓴다(`makeBoneTransform`).
         *          붙인 컴포넌트는 핸들로 들고 쓸 때마다 오브젝트의 매니저로 찾는다. 사라졌으면 그 슬롯을 건너뛴다.
         */
        class SW_API RenderUnits
        {
        public:
            struct PieceMeshes; ///< 에셋마다 한 벌인 조각 스켈레톤 · 스킨드 메시(워커가 짓는다). 정의는 FractureBaseComponent.cpp

            RenderUnits();
            ~RenderUnits();
            RenderUnits( const RenderUnits& )            = delete;
            RenderUnits& operator=( const RenderUnits& ) = delete;

            /** @brief 잎마다의 자세를 쪼개기 전으로 되돌립니다. */
            void resetPiecePoses( const FractureAsset& asset );
            /** @brief @p asset 의 스킨드 메시를 나눠 받습니다. 처음 받는 에셋이면 워커가 짓기 시작하고, `create` 가 합류합니다. */
            void preparePieceMeshes( const shared_ptr<const FractureAsset>& asset );
            /** @brief 워커가 스킨드 메시를 다 지어 `create` 가 기다리지 않으면 true 입니다. */
            bool isPieceMeshesReady() const;
            /**
             * @brief 조각마다 본 하나를 둔 스킨드 메시 컴포넌트를 슬롯마다 @p owner 에 붙입니다. 재질은 안쪽 면이면 @p interiorMaterialPath, 아니면 온전한 메시(@p pIntact)의 것을 씁니다.
             *        슬롯의 삼각형이 없으면 그 슬롯은 만들지 않습니다. `preparePieceMeshes` 뒤에 부릅니다.
             */
            void create( GameObject& owner, const MeshComponent* pIntact, const hashed_string& interiorMaterialPath );
            /** @brief 움직였으면(@p bMoved) 조각 자세를 @p bodies 에서 받아 스킨드 메시에 쓰고, 한동안 멈춰 있으면 정적 메시로 바꿉니다. */
            void update( GameObject& owner, const shared_ptr<const FractureAsset>& asset, GroupBodies& bodies, bool bMoved );
            /** @brief 잎마다 지금 본 로컬 변환(오브젝트 메시 공간)입니다. */
            const vector<BoneTransform>& getPiecePoses() const { return _listPiecePose; }

            /**
             * @brief 조각마다 본 로컬 변환(@p listPose, 잎 순)을 정점에 베이크한 정적 메시를 만듭니다. 쉬는 파편을 정적 메시로 합칠 때 씁니다. 배율이 0 인 조각은 뺍니다.
             *        남는 삼각형이 없으면 nullptr 를 반환합니다.
             */
            static shared_ptr<Mesh> createBakedMesh( const FractureAsset& asset, FractureSurfaceSlot slot, vector_reference<const BoneTransform> listPose );
            /**
             * @brief 조각 하나의 본 로컬 변환을 반환합니다. 메시 공간 점 p 를 `회전( p - 무게 중심 ) × 배율 + 회전( 무게 중심 ) + 이동` 으로 보냅니다.
             * @param rotation 오브젝트 기준 회전입니다(쪼개기 전에는 단위 회전입니다).
             * @param offset 오브젝트(메시) 공간의 이동입니다.
             */
            static BoneTransform makeBoneTransform( const float3& centroid, const quaternion& rotation, const float3& offset, float32 scale );

        private:
            struct BakeJob; ///< 쉬는 자세를 정적 메시로 굽는 워커 일. 정의는 FractureBaseComponent.cpp

            /** @brief 본 자세를 스킨드 메시에 쓰고 본 팔레트를 바로 다시 계산합니다. 경계 반경은 에셋 반경에 @p maxOffset 을 더한 값입니다. */
            void writePoses( const GameObject& owner, const FractureAsset& asset, float32 maxOffset );
            /** @brief 넘겨 둔 굽기(`_bakeJob`)에 합류해 정적 메시를 보이고 스킨드 메시를 숨기거나(@p bBaked), 정적 메시를 숨기고 스킨드 메시로 돌아갑니다. */
            void setBaked( GameObject& owner, bool bBaked );
            /** @brief @p owner 의 매니저로 핸들의 컴포넌트를 찾습니다. 사라졌으면 nullptr 입니다(이 .cpp 안에서만 부르므로 정의도 .cpp 에 둔다). */
            template <typename T>
            static T* findOwnedComponent( const GameObject& owner, TComponentHandle<T> handle );

        private:
            vector<BoneTransform>                   _listPiecePose; ///< 잎마다 본 로컬 변환이다.
            shared_ptr<PieceMeshes>                 _pieceMeshes;   ///< 같은 에셋의 파괴물과 나눠 쓰는 스킨드 메시 원본이다.
            TComponentHandle<SkeletalMeshComponent> _arrSkinnedUnit[2];
            TComponentHandle<MeshComponent>         _arrBakedUnit[2];
            unique_ptr<BakeJob>                     _bakeJob;         ///< 처음 멈출 때 만든다(부서지지 않은 파괴물은 갖지 않는다).
            uint32                                  _stillFrameCount; ///< 움직인 것이 없었던 연속 프레임 수다(베이크 판정).
            uint8                                   _bBaked;
        };

        /**
         * @class NetworkSync
         * @brief 네트워크와 주고받는 것입니다. 받는 쪽의 최근 상태 해시, `driveGroup` 이 쌓은 자세 목표, 스냅샷 바이트 형식을 맡습니다.
         * @details 물리와 렌더링을 모르므로 엔진 없이 테스트할 수 있다. 자세 목표는 어느 스레드에서든 쌓고, 게임 스레드의 물리 프레임이 한 번에 꺼내 간다(잠금 아래).
         *          구조 상태와 사건 기록은 건드리지 않는다. 결정성은 사건 순서가 정하고, 이 클래스는 그 순서를 바꾸지 않는다.
         */
        class SW_API NetworkSync
        {
        public:
            static constexpr uint32          kRecentHashCount = 64; ///< 받는 쪽이 사건마다 기록해 두는 최근 상태 해시 수다.
            static constexpr StateFormatDesc kFormat{ "SWFS" };     ///< 스냅샷 바이트의 머리(표 · 판)다.
            /** @brief 받는 스냅샷 바이트의 상한입니다. 조각 수 상한(`FractureSettings::kMaxPieceCount`)의 상태 · 자세는 이보다 한참 작다. */
            static constexpr size_t kMaxSnapshotBytes = size_t{ 4 } * 1024 * 1024;
            /** @brief 한 물리 프레임 동안 쌓아 둘 수 있는 피해 · 스냅샷 수입니다. 넘친 것은 버리고, 어긋난 상태는 해시 대조 뒤의 스냅샷이 바로잡는다. */
            static constexpr size_t kMaxPendingDamage = 1024;
            /** @brief 쌓아 둘 수 있는 자세 목표 수입니다. 목표는 그룹마다 하나라 그룹 수 상한(조각 수 상한 `FractureSettings::kMaxPieceCount`)과 같다. 넘으면 꾸민 그룹 번호다. */
            static constexpr size_t kMaxDriveTargets = 4096;

            NetworkSync();

            /** @brief 사건 수 @p eventCount 에 이르렀을 때의 상태 해시를 기록합니다. 처음 기록할 때 `kRecentHashCount` 슬롯을 잡습니다. */
            void recordStateHash( uint32 eventCount, uint64 hash );
            /** @brief 기록한 최근 해시 중 사건 수 @p eventCount 의 것을 찾습니다. 없으면 false 입니다. */
            [[nodiscard]] bool tryGetStateHash( uint32 eventCount, uint64& outHash ) const;

            /**
             * @brief 그룹 하나의 자세 목표를 쌓습니다. 같은 그룹의 목표가 이미 있으면 새 것으로 바꿉니다. 어느 스레드에서든 부를 수 있습니다.
             * @return 다른 그룹의 목표가 이미 `kMaxDriveTargets` 개 쌓였으면 쌓지 않고 false 입니다.
             */
            [[nodiscard]] bool queueDriveTarget( const FractureGroupPose& target );
            /** @brief 쌓인 자세 목표를 모두 꺼냅니다. 쌓인 순서 그대로입니다. */
            void takeDriveTargets( vector<FractureGroupPose>& outListTarget );

            /** @brief 구조 상태 바이트(`DestructionState::writeSnapshot`)와 떨어진 그룹 자세를 스냅샷 바이트로 씁니다. 사라진 그룹은 번호와 사라짐 비트만 씁니다. */
            static void writeSnapshot( const vector<uint8>& stateBytes, const vector<FractureGroupPose>& listPose, vector<uint8>& outBytes );
            /**
             * @brief `writeSnapshot` 이 쓴 바이트를 읽습니다. 구조 상태 바이트는 해석하지 않고 그대로 돌려줍니다(그래프에 맞는지는 부르는 쪽이 봅니다).
             * @return 머리의 표 · 판이 다르거나 · 구조 상태 바이트가 없거나 잘렸거나 · 그룹 자세가 잘렸거나 ·
             *         자세가 `kMaxDriveTargets` 개를 넘거나 · 그룹 번호가 오름차순이 아니거나 · 그룹 회전이 단위 사원수가 아니면(`MathUtil::kCoarseEpsilon`) `Invalid` 입니다.
             *         어느 부분에서 졌는지는 @p outStateBytes 가 말한다: 비었으면 머리 · 상태 바이트, 남았으면 자세다(그때 @p outListPose 는 비운다).
             */
            [[nodiscard]] static ReadResult readSnapshot( const vector<uint8>& bytes, vector<uint8>& outStateBytes, vector<FractureGroupPose>& outListPose );

        private:
            mutable mutex                                     _driveMutex;
            vector<FractureGroupPose> _listPendingDriveTarget SW_GUARDED_BY( _driveMutex ); ///< `queueDriveTarget` 이 쌓은 목표다(그룹마다 마지막 것, 쌓인 순서).
            /// 그룹 번호 → `_listPendingDriveTarget` 의 자리. 같은 그룹을 찾으려고 쌓인 것을 훑으면 그룹 4096 개의 스냅샷 하나가 800 만 번을 견준다(쌓기마다 선형).
            unordered_map<uint32, uint32> _mapPendingDriveSlot SW_GUARDED_BY( _driveMutex );
            KeyedRingBuffer<uint64>                            _listRecentHash; ///< 사건 수로 찾는 최근 상태 해시다. 받는 쪽만 쓰므로 처음 기록할 때 슬롯을 잡는다.
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( FractureBaseComponent );

        explicit FractureBaseComponent( GameObject& owner );
        ~FractureBaseComponent() override;

        /**
         * @brief 부서진 상태(`makeNetworkSnapshot` — 끊김 · 쌓인 변형 · 떨어진 그룹의 자세)입니다. 맞은 적이 없으면 빈 바이트입니다(데이터에서 다시 시작한다).
         * @details 온전한 메시와 강체는 쪼갤 때 꺼져 그대로 실리므로, 이 상태가 없으면 불러온 벽이 조각도 메시도 없이 사라진다. 떨어진 그룹의 속도 · 나이는 싣지 않는다(조각은 그 자리에서 다시 쉰다).
         *          읽은 상태는 피해 사건으로 쌓였다가 시작하는 물리 프레임에 적용된다. 그 동안 쓰기는 읽은 바이트를 그대로 쓴다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        /** @brief 데이터(프로필 · 파쇄 에셋)를 워커에 미리 요청합니다(`requestData`). 코드로 붙인 컴포넌트는 `onPostLoad` 를 받지 않는다. */
        void onBeginPlay() override;
        /** @brief 읽은 경로로 데이터를 워커에 미리 요청합니다(`requestData`). 플레이 시작보다 앞서 불려 읽을 시간이 있습니다. */
        void onPostLoad() override { requestData(); }

        /** @brief 쪼갤 때의 자세와 그룹 자세를 옮깁니다(바디는 물리 씬이 옮긴다). */
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 메시 공간 피해 사건 하나를 쌓습니다. 다음 물리 프레임에 적용하며, 어느 틱에서든 부를 수 있습니다. */
        void applyDamage( const DestructionDamageEvent& event );
        /**
         * @brief 받은 사건과, 그 사건이 맞힌 떨어진 그룹의 보낸 쪽 자세를 함께 쌓습니다(네트워크). 적용하기 전에 그 그룹을 그 자세로 옮긴다.
         *        그러면 갈라진 조각은 받는 쪽의 늦은 자세가 아니라, 보낸 쪽이 갈랐던 위치에서 생성된다.
         */
        void applyDamage( const DestructionDamageEvent& event, const FractureGroupPose& groupPose );
        /** @brief 월드의 폭발 피해를 줍니다. 붙은 구조와 반경 안의 떨어진 덩어리마다 사건을 하나씩 만듭니다. */
        void applyRadialDamageAtWorld( const float3& worldCenter, float32 radius, float32 strain, float32 impulse );

        /**
         * @brief 월드 구(@p worldCenter, @p radius)가 이 오브젝트의 조각 경계 구에 닿는지 반환합니다. 폭발이 벽 같은 큰 오브젝트의 가장자리만 스쳐도 맞게 하려는 것입니다.
         *        파쇄 데이터를 아직 읽지 않았으면 오브젝트 원점까지의 거리로 판정합니다.
         */
        bool isReachedBy( const float3& worldCenter, float32 radius ) const;
        /** @brief 쪼갠 상태로 바뀌었는지 반환합니다. 처음 떨어진 조각이 생긴 뒤에 true 입니다. */
        FUNCTION( Watch = "Fracture.Fractured", Tooltip = "1 once the fracture component on target has broken" )
        bool isFractured() const { return _bFractured == SW_TRUE; }
        /** @brief 잎이 앵커까지 이어진 그룹에 속하면 true 입니다. 쪼갠 뒤 그 위치에 정적 바디로 서 있는 조각입니다. 쪼개기 전이면 false 입니다. */
        bool isLeafInAnchoredGroup( uint32 leaf ) const;
        /** @brief 쪼갤 때의 오브젝트 자세(메시 공간에서 월드로, 선택한 배율 포함)입니다. 붙어 있는 조각의 정적 바디가 이 자세에 놓입니다. */
        float4x4 makeFracturedObjectMatrix() const;
        /** @brief 파쇄 데이터를 읽었거나 읽는 중인지입니다. 읽는 중에 준 피해는 쌓였다가 상태가 서면 적용되므로, 부수는 쪽은 둘을 가르지 않습니다. 읽은 에셋은 `findAsset` 입니다. */
        bool                    hasFractureData() const { return _asset != nullptr || _dataLoads.isEmpty() == false; }
        const DestructionState& getState() const { return _state; }
        const EventLog&         getEventLog() const { return _eventLog; }
        const FractureAsset*    findAsset() const { return _asset.get(); }
        /** @brief `findAsset` 의 에셋을 함께 쥡니다(컴포넌트보다 오래 읽는 워커 일). 다시 읽어도 제자리에서 바꾸지 않고 떼어 내므로 워커가 읽어도 됩니다. */
        shared_ptr<const FractureAsset> shareAsset() const { return _asset; }
        /** @brief 잎마다 지금 본 로컬 변환(오브젝트 메시 공간)입니다. */
        const vector<BoneTransform>& getPiecePoses() const { return _renderUnits.getPiecePoses(); }

        /** @brief 충돌이 사건을 만들지 정하는 권한입니다. 받는 쪽(클라이언트)은 끄고 받은 사건만 적용합니다. */
        void setAuthority( bool bAuthority ) { _bAuthority = bAuthority; }
        void setAnchorMode( FractureAnchorMode mode ) { _anchorMode = mode; }
        void setProfilePath( string_view path ) { _profilePath = path; }

        // --- 네트워크(Game_NetClientServer 의 DestructionReplication 이 쓴다) ----------------------------------------------------------

        /** @brief 상태를 시작했는지 반환합니다(데이터를 다 읽은 뒤의 물리 프레임부터). 그 전의 사건과 스냅샷은 쌓였다가 시작하면 적용됩니다. */
        bool isStateReady() const { return _bStateReady == SW_TRUE; }
        /** @brief 아직 적용하지 않은 피해나 스냅샷이 있는지 반환합니다(다음 프레임으로 넘긴 것 포함). 해시를 비교하기 전에 확인합니다. */
        bool hasPendingDamage() const;
        /** @brief 이 부피(배율을 곱한 세제곱미터)의 떨어진 그룹이 덩어리인지 반환합니다. 프로필의 `keepCollisionVolume` 이상이면 덩어리이고, 서버가 자세를 보냅니다. 그보다 작으면 꾸밈용 파편입니다. */
        bool isChunkVolume( float32 volume ) const { return volume >= getProfile()._debris._keepCollisionVolume; }
        /**
         * @brief 받는 쪽(권한 없음)이 사건 수 @p eventCount 에 이르렀을 때의 상태 해시를 반환합니다(최근 `NetworkSync::kRecentHashCount` 개). 없으면 false 를 반환합니다.
         * @details 사건은 물리 프레임마다 모아서 적용하므로, 서버가 보낸 (사건 수, 해시)와 같은 순간이 현재 상태로 오지 않을 수 있다.
         *          그래서 사건마다 해시를 기록해 둔다.
         */
        [[nodiscard]] bool tryGetRecentStateHash( uint32 eventCount, uint64& outHash ) const;
        /** @brief 파괴 재질 테이블입니다. 상태를 시작할 때 공유 프로필에서 받은 값입니다(시작 전에는 기본값). */
        const DestructionProfile& getProfile() const { return _state.getProfile(); }
        /** @brief 떨어진(앵커가 아닌) 그룹들의 현재 자세입니다. 그룹 번호 순입니다. */
        void collectGroupPoses( vector<FractureGroupPose>& outListPose ) const;
        /**
         * @brief 늦게 참가했거나 상태가 어긋났을 때 바로잡는 스냅샷입니다. 구조 상태(`DestructionState::writeSnapshot`)와 떨어진 그룹의 자세, 사라짐 여부를 담습니다.
         * @details 사건열을 처음부터 다시 돌리지 않는다. 받는 쪽은 `applyNetworkSnapshot` 한 번으로 같은 해시, 같은 그룹, 같은 위치의 덩어리가 된다.
         */
        void makeNetworkSnapshot( vector<uint8>& outBytes ) const;
        /** @brief 스냅샷을 쌓습니다. `NetworkSync::kMaxSnapshotBytes` 를 넘으면 버립니다. 다음 물리 프레임에서 앞서 쌓인 사건 뒤에 적용하며, 바디와 렌더링을 그룹마다 다시 만듭니다. */
        void applyNetworkSnapshot( const uint8* pData, size_t size );
        /**
         * @brief 떨어진 그룹 하나의 자세를 네트워크가 정합니다(클라이언트의 덩어리). @p absoluteCenter 는 절대 질량 중심입니다. 그 바디는 키네마틱이 되고 스텝마다 이 자세로 옮겨집니다.
         * @details 그룹이 아직 없거나(사건이 오기 전) 사라졌으면 아무것도 하지 않는다. 다음 물리 프레임에 반영된다.
         */
        void driveGroup( uint32 groupID, const float3& absoluteCenter, const quaternion& rotation );

    protected:
        /** @brief 2D 물리(Box2D)를 쓰는지입니다. */
        virtual bool uses2DPhysics() const = 0;
        /** @brief 파쇄 데이터를 반환합니다(3D 는 `.fracture` 캐시, 2D 는 다각형을 그 자리에서 쪼갭니다). 없으면 nullptr 입니다. */
        virtual shared_ptr<const FractureAsset> loadFracture() = 0;
        /** @brief `loadFracture` 가 읽을 파일을 워커에 미리 요청해 @p inoutLoads 에 더합니다. 읽을 파일이 없는 종류(2D)는 두지 않습니다. */
        virtual void requestFracture( AssetReadySet& /*inoutLoads*/ ) const {}
        /** @brief 파쇄 데이터를 다시 받아야 하는지입니다(핫 리로드). 쪼갠 뒤에는 묻지 않습니다. */
        virtual bool isFractureStale() const { return false; }
        /** @brief 쥔 프로필을 받은 뒤 프로필 캐시가 다시 읽었는지 봅니다(제자리 다시 읽기 — 상태가 든 값을 새로 받아야 한다). */
        bool isProfileStale() const { return _profileReload.isStale(); }
        /** @brief 붙어 있는 조각의 형태가 바뀌었을 때 불립니다. 처음 쪼갰을 때, 붙은 그룹이 갈라졌을 때, 떨어졌을 때, 쪼갠 상태의 스냅샷을 적용했을 때입니다. 게임 스레드의 물리 프레임 안에서 호출됩니다. */
        virtual void onAnchoredShapeChanged() {}

        void onPhysicsFrameBegin( const FixedStepContext& context );
        void onPrePhysicsStep( const FixedStepContext& context );
        void onPostPhysicsStep( const FixedStepContext& context );
        void onPhysicsFrameEnd( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 아직 적용하지 않은 피해 하나입니다. 월드 요청은 물리 프레임에서 그 시점의 자세로 메시 공간 사건이 됩니다. */
        struct PendingDamage
        {
            ENUM()
            enum class Type : uint8
            {
                Mesh = 0,    ///< 메시 공간 사건 그대로다(네트워크로 받은 것).
                WorldPoint,  ///< 월드의 맞은 지점이다.
                WorldRadial, ///< 월드 폭발이다.
                Snapshot,    ///< 상태 스냅샷이다(`applyNetworkSnapshot`). 앞뒤 사건과 받은 순서대로 적용한다.
            };

            vector<uint8>          _snapshotBytes{}; ///< Snapshot 의 바이트다.
            FractureGroupPose      _groupPose{};     ///< Mesh 사건이 맞힌 떨어진 그룹의, 보낸 쪽 자세다(`_bHasGroupPose`). 적용 전에 그 그룹을 이 위치로 옮긴다.
            DestructionDamageEvent _event{};         ///< Mesh 면 그대로 쓰고, 아니면 변형, 반경, 충격량만 쓴다.
            float3                 _absolutePoint{}; ///< 월드 중심의 절대 자리다 — 여러 프레임 기다리는 동안 월드 원점이 옮겨져도 같은 곳이다(`WorldOrigin`).
            float3                 _worldDirection{};
            PhysicsBodyHandle      _hitBody{};
            Type                   _type{ Type::Mesh };
            uint8                  _bHasGroupPose{ SW_FALSE };
        };

        /**
         * @brief 상태를 시작할 때 읽을 데이터를 워커에 미리 요청하고 핸들을 쥡니다. 이미 시작했으면 하지 않습니다.
         * @details 상태는 읽기가 끝난 뒤의 물리 프레임에 선다. 결정적 실행은 요청한 자리에서 읽기를 끝내므로 늘 첫 물리 프레임이다.
         */
        void requestData();
        /** @brief 데이터, 테이블, 앵커로 상태를 시작합니다. */
        [[nodiscard]] bool initializeState();
        /** @brief 앵커 잎을 오브젝트 자세 @p pose 로 정합니다(모드와 볼륨). */
        void computeAnchors( const ObjectPose& pose, vector<uint8>& outListAnchor ) const;
        /**
         * @brief 쌓인 사건을 쌓인 차례대로 적용하고, 바뀐 그룹의 바디와 렌더링을 고칩니다.
         * @details 예산(`gv_fractureShapeWarmMicroseconds`, 파괴물이 모두 나눠 쓴다)이 다 차면 나머지는 다음 프레임에 잇고, 온전한 것은 워커가 껍질 · 조각 메시를 다 지은 뒤에 깬다
         *          (Chaos 도 부서짐을 비동기 물리 스레드에서 풀어 몇 프레임 뒤에 보인다). 구조 상태와 해시는 사건 차례만으로 정해져 적용한 프레임과 무관하다.
         *          바디가 생기는 프레임까지 같아야 하는 결정적 실행과 리플레이 기록 · 재생(`ScenePhysicsSubsystem::isSyncStepRequired`)은 미루지 않고 이 프레임에 모두 적용한다.
         */
        void processPendingEvents( ScenePhysicsSubsystem& physics );
        /** @brief 쌓인 것 하나(피해 · 스냅샷)를 지금 적용합니다. */
        void applyPending( ScenePhysicsSubsystem& physics, const PendingDamage& pending );
        /** @brief 상태를 시작할 때 맡긴 껍질 · 조각 메시를 워커가 다 지었으면 true 입니다. 이미 깨졌으면 늘 true 입니다. */
        [[nodiscard]] bool isReadyToFracture() const;
        /** @brief 오브젝트의 지금 자세(월드)를 읽습니다. 배율 축이 0 이면 비어 있습니다(`PhysicsComponent::readWorldPose`). */
        [[nodiscard]] optional<ObjectPose> readObjectPose() const;
        /** @brief 처음 떨어진 조각이 생겼을 때 호출합니다. 오브젝트의 메시와 강체를 넘겨받고 조각 렌더링과 바디를 만듭니다. 오브젝트 자세를 읽지 못하면 false 입니다. */
        [[nodiscard]] bool activate();
        /** @brief 바디를 만들 때 `GroupBodies` 에 넘길 이 오브젝트의 값입니다. */
        GroupBodies::SpawnContext makeSpawnContext( ScenePhysicsSubsystem& physics ) const;
        /** @brief 이 씬의 월드 원점입니다(네트워크로 주고받는 절대 자리를 옮긴다). 매니저가 없으면 0 입니다. */
        WorldOrigin getManagerWorldOrigin() const;
        /** @brief 메시 공간 사건 하나를 상태에 적용하고, 기록과 그룹 바디를 고칩니다. */
        void applyMeshEvent( ScenePhysicsSubsystem& physics, const DestructionDamageEvent& event, const FractureGroupPose* pGroupPose = nullptr );
        /** @brief 월드 요청 하나를 현재 자세로 메시 공간 사건들로 바꿉니다. */
        void convertWorldDamage( const PendingDamage& pending, vector<DestructionDamageEvent>& outListEvent ) const;
        /** @brief 넘겨받은 온전한 메시(`_intactMesh`)를 찾습니다. 없거나 사라졌으면 nullptr 입니다. */
        MeshComponent* resolveIntactMesh() const;
        /** @brief 쌓인 스냅샷 하나를 지금 적용합니다. 상태를 바꾸고 그룹 바디와 렌더링을 다시 만듭니다. */
        void applySnapshotNow( ScenePhysicsSubsystem& physics, const vector<uint8>& bytes );
        /** @brief 받는 쪽이면 현재 상태의 (사건 수, 해시)를 최근 해시 테이블에 기록합니다. */
        void recordRecentStateHash();
        /** @brief 피해 · 스냅샷을 쌓습니다. 이번 프레임에 `NetworkSync::kMaxPendingDamage` 개가 찼으면 버리고 한 번 경고합니다. */
        void queuePending( PendingDamage&& pending );

    private:
        /** @brief 막는 접촉 시작(`GameObjectEvents::_collisionBegin`)의 충격량을 피해 사건으로 쌓습니다. 권한이 있을 때만입니다. */
        void handleCollisionBegin( const CollisionInfo& collision );

    private:
        Subscription _collisionSubscription; ///< 막는 접촉 시작 구독(`handleCollisionBegin`)
        PROPERTY( Required, Category = "Fracture", DisplayName = "Profile", Tooltip = "Destruction profile (*.destruction.xml)" )
        AssetRef<DestructionProfile> _profilePath;
        PROPERTY( Category = "Fracture", DisplayName = "Interior Material", Tooltip = "Material of the cut faces; empty uses the outer one" )
        AssetRef<Material> _interiorMaterialPath;
        PROPERTY( DefaultName, Category = "Fracture", DisplayName = "Static Layer", Tooltip = "Physics layer of pieces still attached to the anchors", NameSource = CollisionProfile )
        hashed_string _staticLayer{ "Static" };
        PROPERTY( DefaultName, Category = "Fracture", DisplayName = "Chunk Layer", Tooltip = "Physics layer of falling chunks that keep collision", NameSource = CollisionProfile )
        hashed_string _chunkLayer{ "Default" };
        PROPERTY( DefaultName, Category = "Fracture", DisplayName = "Debris Layer", Tooltip = "Physics layer of small debris", NameSource = CollisionProfile )
        hashed_string _debrisLayer{ "Debris" };
        PROPERTY( Category = "Fracture", DisplayName = "Anchor Volumes", Tooltip = "Object-space boxes; pieces whose centre is inside are anchored" )
        vector<FractureAnchorVolume> _listAnchorVolume{};
        PROPERTY( Category = "Fracture", DisplayName = "Seed", Tooltip = "Scatter seed (send it with the damage events to sync)" )
        uint32 _seed{ 1 };
        PROPERTY( Category = "Fracture", DisplayName = "Anchor Tolerance", Min = 0.0, Tooltip = "Bottom mode: distance above the lowest face that still counts", Units = m )
        float32 _anchorTolerance{ 0.05f };
        PROPERTY( Category = "Fracture", DisplayName = "Anchor Mode", Tooltip = "Which pieces hold the rest up" )
        FractureAnchorMode _anchorMode{ FractureAnchorMode::None };
        PROPERTY( Category = "Fracture", DisplayName = "Authority", Tooltip = "Physics impacts create damage events (turn off on network clients)" )
        uint8 _bAuthority : 1;

        shared_ptr<const FractureAsset>    _asset;
        FractureLeafShapeCacheSubsystem*   _pLeafShapeTable; ///< 등록된 씬의 잎 셰이프 표(등록되지 않았으면 nullptr)
        SharedAssetRef<DestructionProfile> _pProfile;        ///< 상태를 시작할 때 받은 프로필(공유 캐시의 한 벌). 구조 상태는 그때의 값을 따로 든다
        PROPERTY( CustomSave )
        DestructionState _state;
        PROPERTY( NoSave )
        EventLog _eventLog;
        PROPERTY( CustomSave )
        GroupBodies _groupBodies;
        PROPERTY( NoSave )
        RenderUnits _renderUnits;
        PROPERTY( NoSave )
        NetworkSync _networkSync;
        PROPERTY( NoSave )
        vector<uint8> _restoredSnapshotBytes; ///< 읽었지만 아직 적용하지 않은 부서진 상태(`serializeState`)
        PROPERTY( NoSave )
        LockedSwapQueue<PendingDamage, NetworkSync::kMaxPendingDamage> _pendingDamage; ///< 맞은 사건(물리 콜백 · 네트워크가 쌓고 틱이 가져간다)
        PROPERTY( NoSave )
        vector<PendingDamage> _listDeferredDamage; ///< 큐에서 꺼냈지만 예산이 차 다음 프레임으로 넘긴 사건(쌓인 차례)
        PROPERTY( NoSave )
        TComponentHandle<MeshComponent> _intactMesh; ///< 넘겨받아 숨긴 온전한 메시
        PROPERTY( NoSave )
        AssetReloadWatch<DestructionProfile> _profileReload; ///< 프로필을 받을 때의 프로필 캐시 다시 읽기 횟수
        PROPERTY( NoSave )
        AssetReadySet _dataLoads; ///< 미리 요청한 데이터(`requestData`). 상태를 시작하면 놓는다
        PROPERTY( NoSave )
        float32 _frameSimulatedTime; ///< 이번 물리 프레임에 진행한 고정 스텝 시간이다(수명과 페이드에 쓰며 결정적이다).
        PROPERTY( CustomSave )
        uint8 _bStateReady;
        PROPERTY( NoSave )
        uint8 _bFractured;
        PROPERTY( NoSave )
        uint8 _bFractureMissing; ///< 데이터(파쇄 에셋 · 프로필)를 받지 못했다. 캐시 세대가 바뀔 때까지 다시 묻지 않는다.
    };
} // namespace sw
