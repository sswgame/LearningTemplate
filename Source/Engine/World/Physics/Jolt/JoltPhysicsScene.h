/**
 * @file JoltPhysicsScene.h
 * @brief `IPhysicsScene3D` 의 Jolt 구현입니다. Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않습니다(`JoltPhysicsBackend::createScene` 으로만 만듭니다).
 * @details
 *  - 레이어. 엔진 레이어 n 은 Jolt 오브젝트 레이어 2n(움직이지 않는 바디)과 2n+1(움직이는 바디)이고, 넓은 단계 레이어는 정적과 움직임 둘이다.
 *    레이어끼리의 충돌은 `CollisionLayers` 행렬 하나가 정한다. 바디 쌍의 예외는 `PhysicsPairFilter` 를 접촉 검증(`JoltPhysicsScene::ContactListener::OnContactValidate`)에서 확인한다.
 *  - 재질. 셰이프마다 Jolt 재질(마찰, 반발)을 붙이고, 접촉이 생길 때 서브 셰이프의 재질로 섞는다(마찰은 기하 평균, 반발은 큰 쪽). 밀도는 셰이프에 베이크한다.
 *  - 이벤트. Jolt 의 접촉 콜백(`JoltPhysicsScene::ContactListener`)은 잡 스레드에서 온다. 잠근 목록에 모았다가 스텝 뒤 정렬해 `PhysicsContactTracker` 에 넣는다(결정적 순서).
 *    충격량은 접촉이 생길 때 `EstimateCollisionResponse` 로 어림하고, 접촉이 유지되는 동안에는 그 스텝의 어림값을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Spatial/SpatialHashGrid2D.h"

#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/Collision/PhysicsPairFilter.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Jolt/JoltUtil.h"
#include "Engine/World/Physics/PhysicsSettings.h"

#include <Jolt/Jolt.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/PhysicsMaterial.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>

namespace sw
{
    class IPhysicsDebugRenderer;
    class JoltPhysicsScene;

    /** @brief 바디 하나의 엔진 기록입니다(`JoltPhysicsScene` 의 바디 표). */
    struct JoltBodyRecord : PhysicsBodyRecord<PhysicsDimension3D>
    {
        JPH::BodyID _bodyID{};
        /// 캐릭터의 속 바디다(`PhysicsCharacterDesc::_bInnerBody`). Jolt 가 캐릭터와 함께 만들고 지우므로 `destroyBody` · 소멸자는 지우지 않고 `destroyCharacter` 가 표에서만 뺀다.
        bool _bCharacterInner{ false };
    };

    /**
     * @class JoltBodyHandleIndex
     * @brief BodyID 색인 → 엔진 핸들입니다. 콜백(`JoltPhysicsScene::ContactListener::OnContactRemoved` 는 BodyID 만 준다) · 질의 결과 · 캐릭터 이동이 씁니다.
     */
    class JoltBodyHandleIndex
    {
    public:
        /** @brief @p bodyID 의 엔진 핸들입니다. 올리지 않은 바디면 무효 핸들입니다. */
        PhysicsBodyHandle find( const JPH::BodyID& bodyID ) const
        {
            const Entry* const pEntry = findEntry( bodyID );
            return pEntry != nullptr ? pEntry->_body : PhysicsBodyHandle{};
        }
        /** @brief @p bodyID 가 캐릭터의 속 바디인지입니다. 캐릭터 질의가 후보 바디마다 부르고 청크가 함께 읽는다 — 바디 표를 다시 찾지 않는다. */
        bool isCharacterInner( const JPH::BodyID& bodyID ) const
        {
            const Entry* const pEntry = findEntry( bodyID );
            return pEntry != nullptr && pEntry->_bCharacterInner;
        }
        /** @brief @p bodyID 의 핸들을 적습니다. 무효 핸들이면 칸을 비웁니다. */
        void set( const JPH::BodyID& bodyID, PhysicsBodyHandle body, bool bCharacterInner );

    private:
        struct Entry
        {
            JPH::uint32       _bodyIDValue{ JPH::BodyID::cInvalidBodyID };
            bool              _bCharacterInner{ false }; ///< `JoltBodyRecord::_bCharacterInner` 의 사본이다
            PhysicsBodyHandle _body{};
        };

        const Entry* findEntry( const JPH::BodyID& bodyID ) const
        {
            const JPH::uint32 index = bodyID.GetIndex();
            return index < _listEntry.size() && _listEntry[index]._bodyIDValue == bodyID.GetIndexAndSequenceNumber() ? &_listEntry[index] : nullptr;
        }

    private:
        vector<Entry> _listEntry; ///< 자리는 Jolt 바디 색인이다
    };

    class JoltJobManager;

    /** @brief 바디 핸들(`PhysicsBodyHandle::packed`) → 면 속도 표입니다(씬의 것). 스텝 사이에만 쓰이고 스텝 중에는 잡 스레드가 읽기만 합니다. */
    using JoltSurfaceVelocityMap = unordered_map<uint64, float3>;

    /** @class JoltPhysicsScene @brief Jolt 로 도는 3D 물리 씬입니다. 파일 머리말 참고. */
    class JoltPhysicsScene final : public IPhysicsScene3D
    {

    public:
        /** @brief 엔진 레이어와 Jolt 레이어 사이의 변환입니다. */
        struct LayerUtil
        {
            static constexpr JPH::uint kBroadPhaseLayerCount = 2;
            static constexpr JPH::uint kObjectLayerCount     = CollisionLayers::kLayerCount * 2;

            static JPH::ObjectLayer makeObjectLayer( uint8 layer, bool bMoving ) { return static_cast<JPH::ObjectLayer>( layer * 2u + ( bMoving ? 1u : 0u ) ); }
            static uint8            getLayer( JPH::ObjectLayer objectLayer ) { return static_cast<uint8>( objectLayer / 2u ); }
            static bool             isMoving( JPH::ObjectLayer objectLayer ) { return ( objectLayer & 1u ) != 0; }
        };

        /** @brief 엔진 레이어 행렬로 오브젝트 레이어 쌍을 거릅니다. 둘 다 움직이지 않으면 비교하지 않습니다. */
        class ObjectLayerPairFilter final : public JPH::ObjectLayerPairFilter
        {
        public:
            ObjectLayerPairFilter()
                : _layers{}
            {
            }

            bool ShouldCollide( JPH::ObjectLayer layerA, JPH::ObjectLayer layerB ) const override
            {
                if ( LayerUtil::isMoving( layerA ) == false && LayerUtil::isMoving( layerB ) == false )
                    return false;
                return _layers.shouldCollide( LayerUtil::getLayer( layerA ), LayerUtil::getLayer( layerB ) );
            }

            void                   setLayers( const CollisionLayers& layers ) { _layers = layers; }
            const CollisionLayers& getLayers() const { return _layers; }

        private:
            CollisionLayers _layers;
        };

        /** @brief 엔진 재질(마찰, 반발)을 가진 Jolt 재질입니다. 셰이프가 보관하고, 접촉이 생길 때 섞습니다. */
        class Material final : public JPH::PhysicsMaterial
        {
        public:
            Material( const hashed_string& name, float32 friction, float32 restitution )
                : _name{ name }
                , _friction{ friction }
                , _restitution{ restitution }
            {
            }

            const hashed_string& getName() const { return _name; }
            float32              getFriction() const { return _friction; }
            float32              getRestitution() const { return _restitution; }

        private:
            hashed_string _name;
            float32       _friction;
            float32       _restitution;
        };

        /**
         * @class TempAllocator
         * @brief 고정 블록에서 쌓아 받고, 넘치면 힙으로 가는 Jolt 임시 할당자입니다 — Jolt `TempAllocatorImplWithMallocFallback` 과 같은 길에 최고 사용량 · 폴백 수를 더했다.
         * @details 블록만 쓰는 `TempAllocatorImpl` 은 넘치면 `std::abort()` 라 크래시 처리기도 타지 않았다(감사 S-2).
         *          Jolt 처럼 한 번에 한 스레드만 부른다(받고 놓는 차례가 스택이다) — 카운터에 잠금이 없다.
         */
        class TempAllocator final : public JPH::TempAllocator
        {
        public:
            explicit TempAllocator( uint32 byteSize )
                : _block{ byteSize }
                , _fallback{}
                , _peakBytes{ 0 }
                , _fallbackCount{ 0 }
            {
            }

            void* Allocate( JPH::uint size ) override
            {
                if ( _block.CanAllocate( size ) )
                {
                    void* const pAddress = _block.Allocate( size );
                    _peakBytes           = _block.GetUsage() > _peakBytes ? _block.GetUsage() : _peakBytes;
                    return pAddress;
                }
                ++_fallbackCount;
                return _fallback.Allocate( size );
            }

            void Free( void* pAddress, JPH::uint size ) override
            {
                if ( pAddress == nullptr )
                    return;
                if ( _block.OwnsMemory( pAddress ) )
                    _block.Free( pAddress, size );
                else
                    _fallback.Free( pAddress, size );
            }

            /** @brief 블록 크기(바이트, `PhysicsSettings::_tempAllocatorBytes`)입니다. */
            size_t getByteSize() const { return _block.GetSize(); }
            /** @brief 지난 `consumePeakBytes` 뒤 블록의 최고 사용량(바이트)을 돌려주고 비웁니다. 폴백 몫은 들지 않는다. */
            size_t consumePeakBytes()
            {
                const size_t peakBytes = _peakBytes;
                _peakBytes             = 0;
                return peakBytes;
            }
            /** @brief 지난 `consumeFallbackCount` 뒤 힙으로 간 할당 수를 돌려주고 비웁니다. */
            uint32 consumeFallbackCount()
            {
                const uint32 count = _fallbackCount;
                _fallbackCount     = 0;
                return count;
            }

        private:
            JPH::TempAllocatorImpl   _block;
            JPH::TempAllocatorMalloc _fallback;
            size_t                   _peakBytes;
            uint32                   _fallbackCount;
        };

        /**
         * @class CharacterSnapshotCollision
         * @brief 캐릭터끼리 막기를 캐릭터마다 둔 사본(속 바디 없는 `CharacterVirtual`)으로 봅니다 — 일괄 이동이 캐릭터를 청크로 나눠 돌게 하는 자리입니다(감사 S-8).
         * @details Jolt 의 `CharacterVsCharacterCollisionSimple` 은 다른 캐릭터의 자리 · 속도를 살아 있는 객체에서 읽어 한 번에 한 캐릭터만 돌 수 있다(그쪽 주석).
         *          사본은 씬이 캐릭터의 이동을 확정할 때(`CharacterManager::commitMove`)만 옮겨, 이동 중에는 얼어 있다 — 여러 청크가 함께 읽어도 된다.
         *          일괄 이동은 모든 캐릭터가 단계 앞 사본을 보고(유니티 DOTS Character Controller 가 앞 스텝 충돌 월드를 읽는 것과 같다), 하나씩 옮기면 앞에 옮긴 캐릭터의 새 자리를 본다.
         *          셈은 Jolt 5.6.0 의 것을 그대로 옮겼다(경계 상자로 거른 뒤 좁은 단계). 두 캐릭터의 레이어가 씬의 레이어 표에서 막지 않으면 서로 통과한다
         *          (바디와 같은 표 — Jolt 의 `ObjectLayerPairFilter`, 언리얼 Pawn 채널 응답과 같다).
         *          상대는 수평 격자(`SpatialHashGrid2D`)로 먼저 거른다(Jolt 의 바디 넓은 단계 · 언리얼 Chaos 가속 구조의 자리) — 접촉 수집은 올린 차례 그대로라 결과는 모두 훑는 것과 같다.
         *          사본은 이 형식이 쥐고 옮긴다 — 격자를 지나지 않고 사본을 옮길 수 없다.
         */
        class CharacterSnapshotCollision final : public JPH::CharacterVsCharacterCollision
        {
        public:
            /** @brief @p layerFilter 는 씬의 레이어 표다(씬이 쥐고 이것보다 오래 산다 — 표를 바꾸면 다음 이동부터 본다). */
            explicit CharacterSnapshotCollision( const ObjectLayerPairFilter& layerFilter );

            /** @brief 캐릭터와 그 사본, 캐릭터의 엔진 레이어를 올립니다. */
            void add( const JPH::CharacterVirtual* pCharacter, JPH::Ref<JPH::CharacterVirtual> pMirror, uint8 layer );
            /** @brief 캐릭터를 내립니다. 남은 것의 차례는 그대로다(접촉 수집 차례가 바뀌지 않게). 칸은 비워 두었다가 절반 넘게 비면 한 번에 당긴다. */
            void remove( const JPH::CharacterVirtual* pCharacter );
            void clear();
            /** @brief 사본을 @p character 의 지금 자리 · 방향 · 속도로 옮깁니다(이동 확정). 게임 스레드, 일괄 이동 밖에서만. */
            void commitPose( const JPH::CharacterVirtual& character );
            /** @brief 사본을 @p position 으로 옮깁니다(순간이동). 게임 스레드, 일괄 이동 밖에서만. */
            void setPosition( const JPH::CharacterVirtual& character, JPH::RVec3Arg position );
            /** @brief 사본의 셰이프를 @p character 의 것으로 바꿉니다(겹침 한도 없이). 게임 스레드, 일괄 이동 밖에서만. */
            void commitShape( const JPH::CharacterVirtual& character, const JPH::BroadPhaseLayerFilter& broadPhaseFilter, const JPH::ObjectLayerFilter& objectLayerFilter,
                              const JPH::BodyFilter& bodyFilter, const JPH::ShapeFilter& shapeFilter, JPH::TempAllocator& allocator );
            /**
             * @brief 월드 상자 @p bounds 에 수평으로 걸친 다른 캐릭터 가운데 마지막 확정에 사본이 옮겨진 것이 있으면 true 입니다(레이어는 가리지 않는다). 일괄 이동 중에 청크가 함께 읽는다.
             *        서 있는 캐릭터가 걸어온 캐릭터에 밀리는지 알려면 Jolt 이동을 돌려야 한다(`CharacterManager::isResting`).
             */
            bool hasMovedNeighbor( const JPH::CharacterVirtual& character, const JPH::AABox& bounds ) const;

            void CollideCharacter( const JPH::CharacterVirtual* pCharacter, JPH::RMat44Arg centerOfMassTransform, const JPH::CollideShapeSettings& collideShapeSettings,
                                   JPH::RVec3Arg baseOffset, JPH::CollideShapeCollector& ioCollector ) const override;
            void CastCharacter( const JPH::CharacterVirtual* pCharacter, JPH::RMat44Arg centerOfMassTransform, JPH::Vec3Arg direction, const JPH::ShapeCastSettings& shapeCastSettings,
                                JPH::RVec3Arg baseOffset, JPH::CastShapeCollector& ioCollector ) const override;

        private:
            struct Entry
            {
                const JPH::CharacterVirtual*    _pCharacter{ nullptr }; ///< 살아 있는 캐릭터(자기 자신을 거르는 열쇠)
                JPH::Ref<JPH::CharacterVirtual> _pMirror{};             ///< 다른 캐릭터가 보는 사본 — 접촉의 상대 캐릭터로 넘긴다
                SlotHandle                      _gridHandle{};          ///< 격자 핸들 — 올린 차례의 번호라 핸들 순서가 곧 접촉 수집 차례다
                uint8                           _layer{ 0 };            ///< 캐릭터의 엔진 레이어(`PhysicsCharacterDesc::_layer`)
                bool                            _bMoved{ true };        ///< 마지막 확정 · 순간이동 · 크기 바꾸기가 사본을 옮겼다(갓 올린 캐릭터도 옮긴 것으로 센다) — `hasMovedNeighbor`
            };
            /** @brief 질의 하나가 힙 없이 담는 상대 수입니다(여러 셀에 걸친 상대는 셀마다 한 번씩 든다 — 몰린 무리는 수십을 넘는다). 넘치면 힙을 쓴다. */
            static constexpr size_t kInlineCandidateCount = 128;
            /** @brief 격자 셀의 크기(m)입니다. 사람 크기 캡슐(지름 0.6 ~ 1 m)이 셀 하나 ~ 넷에 든다. */
            static constexpr float32 kCellSize = 2.0f;
            /** @brief 격자 질의에 더하는 여유(m)입니다. 좁은 판정은 질의 기준점(baseOffset)에서 셈해 월드 좌표와 반올림이 다르다. */
            static constexpr float32 kQuerySlack = 0.01f;

            using CandidateList = small_vector<SlotHandle, kInlineCandidateCount>;

            /** @brief @p pCharacter 의 칸입니다. 올리지 않은 캐릭터면 nullptr 입니다(씬이 만든 캐릭터는 늘 올라 있다). */
            const Entry* findEntry( const JPH::CharacterVirtual* pCharacter ) const;
            Entry*       findEntry( const JPH::CharacterVirtual* pCharacter );
            /** @brief 격자 핸들 @p gridHandle 의 칸입니다(격자에 있는 핸들만 넘긴다). */
            const Entry& getEntry( SlotHandle gridHandle ) const;
            /** @brief 사본을 바꾼 뒤 격자의 상자를 지금 사본에 맞춥니다. */
            void refreshGrid( const Entry& entry );
            /** @brief 월드 상자 @p bounds 에 수평으로 걸친 상대의 핸들을 올린 차례로 모읍니다. */
            void collectCandidates( const JPH::AABox& bounds, CandidateList& outListCandidate ) const;

        private:
            const ObjectLayerPairFilter*                            _pLayerFilter;
            vector<Entry>                                           _listEntry; ///< 올린 차례 = 격자 핸들 순. 내린 캐릭터의 칸은 사본이 빈 채로 남아 있을 수 있다(`remove`)
            unordered_map<const JPH::CharacterVirtual*, SlotHandle> _mapHandle; ///< 캐릭터 → 격자 핸들
            SpatialHashGrid2D                                       _grid;      ///< 사본의 수평(XZ) 상자(패딩을 넓힌 것)
            uint32                                                  _nextSequence;
            uint32                                                  _emptyEntryCount; ///< `_listEntry` 의 빈 칸 수
        };

        /**
         * @class CharacterContactListener
         * @brief 캐릭터가 이동 중에 바디에 충격량을 주지 않게 합니다 — 미는 힘은 씬이 이동을 확정할 때 목록 차례로 준다(감사 S-8, 유니티 DOTS 의 지연 충격량).
         * @details Jolt 는 이동 중 닿은 동적 바디에 바로 `AddImpulse` 한다 — 청크 여럿이 같은 바디에 쓰면 더하는 차례가 청크마다 달라 결과가 흔들린다. 상태가 없어 청크가 함께 불러도 된다.
         */
        class CharacterContactListener final : public JPH::CharacterContactListener
        {
        public:
            void OnContactAdded( const JPH::CharacterVirtual* pCharacter, const JPH::CharacterContact& contact, JPH::CharacterContactSettings& ioSettings ) override;
            void OnContactPersisted( const JPH::CharacterVirtual* pCharacter, const JPH::CharacterContact& contact, JPH::CharacterContactSettings& ioSettings ) override;
        };

        /**
         * @class CharacterManager
         * @brief 한 Jolt 씬의 캐릭터(`CharacterVirtual`)들입니다 — 만들기 · 이동(하나씩 · 일괄 청크) · 확정 · 다른 캐릭터가 보는 사본을 맡습니다. 게임 스레드에서만 부릅니다.
         * @details 씬의 바디 표와 번호 색인은 읽기만 한다. 속 바디를 바디 표에 올리고 빼는 일은 씬이 한다(`createCharacterImpl` · `destroyCharacter`).
         */
        class CharacterManager
        {
        public:
            /** @brief 상태 바이트의 캐릭터 한 칸입니다. 되돌릴 때 사용자 값을 지금 id 로 옮긴다(`readSimulationCharacters`). */
            struct SavedCharacter
            {
                uint64        _userData{ 0 };
                uint32        _ordinal{ 0 };
                float3        _velocity{};
                float3        _carriedVelocity{};
                float32       _groundYawRate{ 0.0f };
                vector<uint8> _bytes{}; ///< Jolt `CharacterVirtual::SaveState`
            };
            /** @brief 되돌리기가 질 때 되돌아갈 캐릭터 하나의 값입니다(`takeCheckpoint`). */
            struct Checkpoint
            {
                PhysicsCharacterHandle  _character{};
                vector<uint8>           _bytes{}; ///< Jolt `CharacterVirtual::SaveState`
                PhysicsCharacterState3D _state{};
                float3                  _carriedVelocity{};
                float32                 _groundYawRate{ 0.0f };
            };

            /** @brief 인자는 모두 씬이 쥐고 이것보다 오래 산다. */
            CharacterManager( JPH::PhysicsSystem& system, JPH::TempAllocator& tempAllocator, const PhysicsSettings& settings, const ObjectLayerPairFilter& layerFilter,
                              const SlotHandleTable<JoltBodyRecord>& bodies, const JoltBodyHandleIndex& bodyHandles );
            ~CharacterManager() { clear(); }
            CharacterManager( const CharacterManager& )            = delete;
            CharacterManager& operator=( const CharacterManager& ) = delete;

            /** @brief 캐릭터와 그 사본을 만듭니다. 셰이프를 지을 수 없거나 속 바디 자리가 없으면 오류를 남기고 무효 핸들입니다. */
            [[nodiscard]] PhysicsCharacterHandle create( const PhysicsCharacterDesc3D& desc );
            /** @brief 캐릭터를 지웁니다. 속 바디는 Jolt 가 함께 지우므로 씬은 먼저 바디 표에서 뺀다(`findInnerBody`). */
            void destroy( PhysicsCharacterHandle character );
            /** @brief 캐릭터를 모두 지웁니다(씬이 바디를 지우기 전에 부른다). */
            void clear();
            /** @brief 속 바디의 Jolt 번호입니다. 속 바디가 없으면 무효 번호입니다. */
            JPH::BodyID findInnerBodyID( PhysicsCharacterHandle character ) const;
            /** @brief 씬이 바디 표에 올린 속 바디의 핸들입니다. 없으면 무효입니다. */
            PhysicsBodyHandle findInnerBody( PhysicsCharacterHandle character ) const;
            /** @brief 씬이 속 바디를 바디 표에 올린 뒤 그 핸들을 적습니다. */
            void setInnerBody( PhysicsCharacterHandle character, PhysicsBodyHandle innerBody );
            /** @brief 캡슐 크기의 엔진 서술자입니다(속 바디 기록 · 디버그 선). */
            static PhysicsShapeDesc3D makeShapeDesc( float32 radius, float32 halfHeight );

            /** @brief 캐릭터 하나를 옮기고 바로 확정합니다. @p bPushBodies 가 거짓이면 닿은 바디에 힘을 주지 않습니다(되감아 다시 돌리는 이동). */
            PhysicsCharacterState3D move( PhysicsCharacterHandle character, const float3& velocity, float32 deltaTime, bool bPushBodies );
            /** @brief `IPhysicsScene3D::moveCharacters` 입니다. 청크로 나눠 옮기고 목록 차례로 확정합니다. */
            void moveBatch( span<const PhysicsCharacterMove3D> listMove, float32 deltaTime );
            /** @brief 캡슐 크기를 바꿉니다(속 바디의 Jolt 셰이프까지). 낡은 핸들이거나 셰이프를 지을 수 없으면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool setSize( PhysicsCharacterHandle character, float32 radius, float32 halfHeight );
            void               setPosition( PhysicsCharacterHandle character, const float3& position );
            void               setUp( PhysicsCharacterHandle character, const float3& up );
            void               refreshContacts( PhysicsCharacterHandle character );
            /** @brief 캐릭터 · 사본 · 상태 자리를 모두 @p delta 만큼 옮깁니다(`IPhysicsScene::applyWorldOffset`). */
            void applyWorldOffset( const float3& delta );
            /** @brief 서 있는 캐릭터도 다음 이동에는 Jolt 를 돌게 합니다(레이어 표가 바뀌었다 — `isResting` 의 대조는 표를 보지 못한다). */
            void wakeResting();

            const PhysicsCharacterState3D* findState( PhysicsCharacterHandle character ) const;
            void                           drawDebug( IPhysicsDebugRenderer& renderer ) const;
            /** @brief 지난 호출 뒤 청크 임시 블록의 최고 사용량(가장 큰 블록)과 힙으로 간 할당 수(합)를 내고 비웁니다. */
            void consumeChunkUsage( size_t& outPeakBytes, uint32& outFallbackCount );
            /** @brief 캐릭터마다 핸들 차례로 @p visitor( 사용자 값, 핸들 ) 을 부릅니다. */
            template <typename TVisitor>
            void forEachCharacter( TVisitor&& visitor ) const
            {
                _records.forEachHandle( [&visitor]( SlotHandle slot, const Record& record )
                { visitor( record._desc._userData, PhysicsCharacterHandle::fromSlot( slot ) ); } );
            }

            // 시뮬레이션 상태 — 산 캐릭터의 핸들만 넘긴다. 짝짓기 열쇠(사용자 값 · 차례)는 씬이 정한다.
            /** @brief 캐릭터의 상태를 @p outSaved 에 채웁니다(열쇠 칸은 건드리지 않는다). */
            void saveState( PhysicsCharacterHandle character, SavedCharacter& outSaved ) const;
            /** @brief 캐릭터를 @p saved 의 상태로 되돌립니다. Jolt 바이트를 읽지 못하면 false 이고, 부른 쪽이 `rollBack` 한다. */
            [[nodiscard]] bool       restoreState( PhysicsCharacterHandle character, const SavedCharacter& saved );
            [[nodiscard]] Checkpoint takeCheckpoint( PhysicsCharacterHandle character ) const;
            [[nodiscard]] bool       rollBack( const Checkpoint& checkpoint );

        private:
            /**
             * @brief 서 있는 캐릭터가 Jolt 이동을 건너뛸 수 있는지 가르는 값입니다(`isResting`). 마지막으로 Jolt 로 옮긴 이동의 입력과 그 끝의 바닥을 적어 둔다.
             * @details 깃발을 지우는 약속 대신 값으로 견준다 — 순간이동 · 크기 · 위 방향 · 바닥의 자리 · 셰이프 · 레이어 가운데 하나라도 달라지면 다음 이동은 Jolt 가 돈다.
             */
            struct Rest
            {
                JPH::RefConst<JPH::Shape> _pShape{};          ///< 캐릭터 셰이프(쥐고 있어 주소가 다시 쓰이지 않는다)
                JPH::RefConst<JPH::Shape> _pGroundShape{};    ///< 디딘 정적 바디의 셰이프
                JPH::RVec3                _position{};        ///< 그 이동을 시작한 발 자리(끝 자리와 같아야 쉰다)
                JPH::RVec3                _groundPosition{};  ///< 디딘 바디의 자리
                JPH::Quat                 _groundRotation{};  ///< 디딘 바디의 회전
                JPH::Vec3                 _up{};              ///< 캐릭터의 위 방향
                JPH::Vec3                 _velocity{};        ///< 그 이동의 요청 속도
                float32                   _deltaTime{ 0.0f }; ///< 그 이동의 스텝 길이
                JPH::ObjectLayer          _groundLayer{ 0 };  ///< 디딘 바디의 레이어
                bool                      _bStill{ false };   ///< 그 이동이 같은 정적 바닥 위 제자리에서 끝났다(`commitMove`)
                bool                      _bRested{ false };  ///< 이번 이동이 Jolt 를 건너뛰었다(`runMove` 가 적고 일괄 이동이 센다 — `Physics.Character.rested`)
            };

            struct Record
            {
                JPH::Ref<JPH::CharacterVirtual> _pCharacter;
                PhysicsCharacterDesc3D          _desc{};
                PhysicsCharacterState3D         _state{};
                Rest                            _rest{};
                PhysicsBodyHandle               _innerBody{};       ///< 속 바디의 엔진 핸들이다(없으면 무효). 사용자 값은 캐릭터의 것이다.
                float3                          _movedVelocity{};   ///< 이번 이동에 Jolt 에 준 속도(요청 + 바닥) — 미는 충격량을 셈한다
                float3                          _carriedVelocity{}; ///< 이번 이동에 바닥이 실어 준 속도
                float3                          _moveStart{};       ///< 이번 이동을 시작한 발 자리 — 실제로 난 속도를 셈한다
                float32                         _groundYawRate{ 0.0f };
                uint32                          _moveSequence{ 0 }; ///< 마지막으로 든 일괄 이동의 번호(`_batchSequence`) — 같은 캐릭터를 한 일괄에 두 번 들지 않는다
            };

            /** @brief 일괄 이동의 한 칸입니다(핸들을 게임 스레드에서 푼 기록). 이동 동안 `_records` 에 넣고 빼지 않으므로 포인터가 산다. */
            struct MoveJob
            {
                Record* _pRecord{ nullptr };
                float3  _velocity{};
            };

            /** @brief 캐릭터의 기록입니다. 없는 캐릭터면 nullptr 입니다. */
            Record*       findRecord( PhysicsCharacterHandle character );
            const Record* findRecord( PhysicsCharacterHandle character ) const;
            /**
             * @brief 캐릭터 하나를 Jolt 로 옮기기만 합니다 — 청크에서 돈다. 이 캐릭터의 기록 · Jolt 객체만 쓰고, 월드 · 사본은 읽기만 한다.
             * @details 중력은 넘기지 않는다(Jolt 는 그것으로 디딘 바디를 누른다 — 바디 쓰기다). 누르기와 미는 충격량은 `commitMove` 가 준다.
             */
            void runMove( Record& record, const float3& velocity, float32 deltaTime, JPH::TempAllocator& allocator ) const;
            /**
             * @brief 이번 이동에 Jolt 를 돌리지 않아도 답이 지난 이동과 같으면 true 입니다 — 청크에서 돈다(읽기만 한다).
             * @details 조건은 모두다: 지난 이동이 같은 정적 바닥 위 제자리에서 끝났고(`Rest::_bStill`), 요청(수평 0 · 같은 속도 · 같은 스텝 길이)과 캐릭터(자리 · 위 · 셰이프)와
             *          그 바닥(자리 · 회전 · 셰이프 · 레이어)이 그대로이며, 닿을 거리 안에 깨어 있는 바디도 지난 확정에 자리를 옮긴 다른 캐릭터도 없다.
             *          잠든 바디와 정적 바디는 스스로 움직이지 않고, 옮긴 동적 · 키네마틱 바디는 깨어난다(`setBodyTransform`). 캐릭터 안에 새로 놓이거나 옮겨 온 정적 바디(디딘 바닥이 아닌 것)는
             *          캐릭터가 다음에 움직일 때 밀어낸다(언리얼 캐릭터 이동과 같은 한계).
             */
            bool isResting( const Record& record, JPH::Vec3Arg velocity, float32 deltaTime ) const;
            /** @brief 옮긴 캐릭터를 확정합니다(게임 스레드, 목록 차례): 바디에 미는 · 누르는 충격량(@p bPushBodies 일 때만), 엔진 상태, 사본 옮기기. */
            void commitMove( Record& record, float32 deltaTime, bool bPushBodies );
            /** @brief 일괄 이동의 청크 [chunkStart, chunkEnd) 를 돕니다(`EngineThreadAccess::parallelFor` 본문). 청크마다 제 임시 블록을 쓴다. */
            void runChunks( uint32 chunkStart, uint32 chunkEnd );

        private:
            JPH::PhysicsSystem&                    _system;
            JPH::TempAllocator&                    _tempAllocator; ///< 하나씩 옮길 때 씬과 나눠 쓴다(청크는 제 블록을 쓴다)
            const PhysicsSettings&                 _settings;
            const SlotHandleTable<JoltBodyRecord>& _bodies;
            const JoltBodyHandleIndex&             _bodyHandles;
            /// 캐릭터끼리 막는다(사본을 본다 — 청크가 함께 읽는다). 아래 둘은 `_records` 보다 먼저 선언해 나중에 사라진다.
            CharacterSnapshotCollision        _snapshot;
            CharacterContactListener          _contactListener;
            SlotHandleTable<Record>           _records;
            vector<unique_ptr<TempAllocator>> _listChunkAllocator; ///< 청크마다 하나(`PhysicsSettings::_characterChunkTempBytes`, 처음 쓰는 청크 수까지 늘린다)
            vector<MoveJob>                   _listMoveJob;        ///< 지금 일괄 이동의 칸(`moveBatch` 동안만 뜻이 있다 — 청크가 읽기만 한다)
            float32                           _moveDeltaTime;      ///< 지금 일괄 이동의 스텝 길이(청크가 읽는다)
            uint32                            _moveChunkCount;     ///< 지금 일괄 이동의 청크 수(청크가 읽는다)
            uint32                            _batchSequence;      ///< 일괄 이동마다 하나 오르는 번호(0 은 쓰지 않는다)
        };

        JoltPhysicsScene( const PhysicsSettings& settings, JoltJobManager* pJobSystem );
        ~JoltPhysicsScene() override;

        JoltPhysicsScene( const JoltPhysicsScene& )            = delete;
        JoltPhysicsScene& operator=( const JoltPhysicsScene& ) = delete;

        // IPhysicsScene3D
        void                                 step( float32 fixedDeltaTime ) override;
        void                                 beginPartialStep( const IPhysicsStepFilter& filter ) override;
        void                                 endPartialStep() override;
        const vector<PhysicsContactEvent3D>& getContactEvents() const override { return _listContactEvent; }
        void                                 setContactStayListener( uint64 userData, bool bListen ) override { _contactTracker.setStayListener( userData, bListen ); }
        float3                               getGravity() const override;
        void                                 setLayerCollision( const CollisionLayers& layers ) override;
        const CollisionLayers&               getLayerCollision() const override { return _objectLayerPairFilter.getLayers(); }
        void                                 drawDebug( IPhysicsDebugRenderer& renderer ) const override;

        void destroyShape( PhysicsShapeHandle shape ) override;

        void   destroyBody( PhysicsBodyHandle body ) override;
        void   destroyBodies( span<const PhysicsBodyHandle> listBody ) override;
        uint32 getBodyCount() const override;
        void   setBodyEnabled( PhysicsBodyHandle body, bool bEnabled ) override;

        const vector<PhysicsBodyHandle>& getMovedBodies() const override { return _listMovedBody; }

        bool tryGetBodyTransform( PhysicsBodyHandle body, float3& outPosition, quaternion& outRotation ) const override;
        void readBodyStates( span<const PhysicsBodyHandle> listBody, span<PhysicsBodyState3D> outListState ) const override;
        void setBodyTransform( PhysicsBodyHandle body, const float3& position, const quaternion& rotation ) override;
        void applyWorldOffset( const float3& delta ) override;
        void moveKinematic( PhysicsBodyHandle body, const float3& targetPosition, const quaternion& targetRotation, float32 deltaTime ) override;

        float3 getLinearVelocity( PhysicsBodyHandle body ) const override;
        void   setLinearVelocity( PhysicsBodyHandle body, const float3& velocity ) override;
        float3 getAngularVelocity( PhysicsBodyHandle body ) const override;
        void   setAngularVelocity( PhysicsBodyHandle body, const float3& velocity ) override;
        void   setBodySurfaceVelocity( PhysicsBodyHandle body, const float3& velocity ) override;
        void   addForce( PhysicsBodyHandle body, const float3& force ) override;
        void   addImpulse( PhysicsBodyHandle body, const float3& impulse ) override;
        void   addImpulseAtPoint( PhysicsBodyHandle body, const float3& impulse, const float3& point ) override;
        void   addTorque( PhysicsBodyHandle body, const float3& torque ) override;

        void    setBodyType( PhysicsBodyHandle body, PhysicsBodyType type ) override;
        void    setGravityFactor( PhysicsBodyHandle body, float32 factor ) override;
        float32 getBodyMass( PhysicsBodyHandle body ) const override;
        bool    isBodySleeping( PhysicsBodyHandle body ) const override;
        void    wakeBody( PhysicsBodyHandle body ) override;
        void    setPairCollisionEnabled( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide ) override;

        void    destroyJoint( PhysicsJointHandle joint ) override;
        bool    isJointValid( PhysicsJointHandle joint ) const override;
        void    setJointMotor( PhysicsJointHandle joint, const PhysicsJointMotor& motor ) override;
        float32 getJointPosition( PhysicsJointHandle joint ) const override;
        void    setPulleyLength( PhysicsJointHandle joint, float32 maxLength ) override;
        void    driveJointToRotation( PhysicsJointHandle joint, const quaternion& targetRotationA, const quaternion& targetRotationB, float32 maxTorque ) override;

        void                    destroyCharacter( PhysicsCharacterHandle character ) override;
        PhysicsCharacterState3D moveCharacter( PhysicsCharacterHandle character, const float3& velocity, float32 deltaTime, CharacterMotionPass pass ) override;
        void                    moveCharacters( span<const PhysicsCharacterMove3D> listMove, float32 deltaTime ) override;
        void                    setCharacterPosition( PhysicsCharacterHandle character, const float3& position ) override;
        void                    refreshCharacterContacts( PhysicsCharacterHandle character ) override;
        void                    setCharacterUp( PhysicsCharacterHandle character, const float3& up ) override;

        void destroyVehicle( PhysicsVehicleHandle vehicle ) override;
        bool isVehicleValid( PhysicsVehicleHandle vehicle ) const override;
        void setVehicleInput( PhysicsVehicleHandle vehicle, float32 forward, float32 right, float32 brake, float32 handBrake ) override;
        bool tryGetVehicleState( PhysicsVehicleHandle vehicle, PhysicsVehicleState& outState ) const override;

        void destroySoftBody( PhysicsSoftBodyHandle softBody ) override;
        bool isSoftBodyValid( PhysicsSoftBodyHandle softBody ) const override;
        bool tryGetSoftBodyVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const override;
        void setSoftBodyPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation ) override;
        void setSoftBodySkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll ) override;
        void setSoftBodyIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount ) override;
        void setSoftBodyGravityFactor( PhysicsSoftBodyHandle softBody, float32 factor ) override;
        void applySoftBodyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds ) override;

        [[nodiscard]] bool saveSimulationState( vector<uint8>& outBytes ) const override;
        [[nodiscard]] bool restoreSimulationState( span<const uint8> bytes, const unordered_map<uint64, uint64>& mapUserData ) override;

        bool   raycast( const float3& origin, const float3& direction, float32 maxDistance, const PhysicsQueryFilter& filter, PhysicsCastHit3D& outHit ) const override;
        bool   shapeCast( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const float3& direction, float32 maxDistance,
                          const PhysicsQueryFilter& filter, PhysicsCastHit3D& outHit ) const override;
        uint32 raycastAll( const float3& origin, const float3& direction, float32 maxDistance, const PhysicsQueryFilter& filter,
                           vector<PhysicsCastHit3D>& outListHit ) const override;
        uint32 shapeCastAll( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const float3& direction, float32 maxDistance,
                             const PhysicsQueryFilter& filter, vector<PhysicsCastHit3D>& outListHit ) const override;
        uint32 overlapShape( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const PhysicsQueryFilter& filter,
                             vector<PhysicsBodyHandle>& outListBody ) const override;

    private:
        /**
         * @class VehicleManager
         * @brief 한 Jolt 씬의 바퀴 차들입니다. 게임 스레드에서만 쓴다.
         * @details 차는 구속이면서 스텝 리스너다(바퀴 충돌과 서스펜션은 스텝 앞에서 푼다). 만들 때 둘 다 넣고 지울 때 둘 다 뺀다. 씬이 차체 바디를 검증해 넘기고,
         *          차체를 지우면 그 차도 지운다(`destroyAttachedTo`). 같은 입력과 같은 스텝이면 같은 결과가 나온다(같은 실행 안에서의 Jolt 결정성).
         *          Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않는다.
         */
        class VehicleManager
        {
        public:
            /** @param mapSurfaceVelocity 씬의 면 속도 표(컨베이어)입니다. 차의 제어기가 스텝 중에 읽습니다. */
            VehicleManager( JPH::PhysicsSystem& system, const JoltSurfaceVelocityMap& mapSurfaceVelocity )
                : _system{ system }
                , _mapSurfaceVelocity{ mapSurfaceVelocity }
            {
            }
            ~VehicleManager() { clear(); }
            VehicleManager( const VehicleManager& )            = delete;
            VehicleManager& operator=( const VehicleManager& ) = delete;

            /**
             * @brief 차를 만듭니다. 차체는 씬이 검증한 동적 바디이고, 서술은 `PhysicsWheeledVehicleDesc::validate` 를 통과한 것입니다.
             * @param testerLayer 바퀴 충돌이 쓰는 차체의 오브젝트 레이어입니다.
             * @return 서술이 틀렸거나(바퀴 · 구동 차축) 차체를 잠그지 못하면 오류를 남기고 무효 핸들입니다.
             */
            [[nodiscard]] PhysicsVehicleHandle create( PhysicsBodyHandle chassis, const JPH::BodyID& chassisBodyID, JPH::ObjectLayer testerLayer, const PhysicsWheeledVehicleDesc& desc );
            /** @brief 차를 지웁니다. @return 지운 차의 차체입니다(씬이 깨운다). 없는 차면 무효 핸들입니다. */
            PhysicsBodyHandle destroy( PhysicsVehicleHandle vehicle );
            bool              isValid( PhysicsVehicleHandle vehicle ) const;
            /** @brief 운전 입력을 넣습니다. @return 입력이 있어 깨워야 할 차체입니다(자는 바디에는 구속이 돌지 않는다). 없으면 무효 핸들입니다. */
            PhysicsBodyHandle setInput( PhysicsVehicleHandle vehicle, float32 forward, float32 right, float32 brake, float32 handBrake );
            bool              tryGetState( PhysicsVehicleHandle vehicle, PhysicsVehicleState& outState ) const;
            /** @brief 차가 하나도 없는지입니다(바디 파괴가 차 표를 훑을지 정한다). */
            bool empty() const { return _vehicles.empty(); }
            /** @brief 차체(`PhysicsBodyHandle::packed`)가 @p uniqueBody 에 든 차를 지웁니다(바디를 지우기 전에 씬이 부른다). */
            void destroyAttachedTo( const unordered_set<uint64>& uniqueBody );
            /** @brief 차체가 @p body 인 차가 있는지입니다(구속이 그 바디를 붙들고 있어 다시 지을 수 없다). */
            bool isAttachedTo( PhysicsBodyHandle body ) const
            {
                bool bAttached = false;
                _vehicles.forEachHandle( [&bAttached, body]( SlotHandle /*handle*/, const Record& record )
                { bAttached = bAttached || record._chassis == body; } );
                return bAttached;
            }
            /** @brief 차마다 @p function( 차체, 구속 ) 을 핸들 차례로 부릅니다(씬의 시뮬레이션 상태 뜨기 · 되돌리기). */
            template <typename TFunction>
            void forEachConstraint( TFunction&& function ) const
            {
                _vehicles.forEachHandle( [&function]( SlotHandle /*handle*/, const Record& record )
                { function( record._chassis, record._pConstraint.GetPtr() ); } );
            }
            /** @brief 모든 차를 시스템에서 빼고 지웁니다(씬이 바디를 지우기 전에 부른다). */
            void clear();

        private:
            /** @brief 바퀴 차 하나입니다. 구속(스텝 리스너이기도 합니다)과 바퀴 충돌 테스터, 차체를 담습니다. */
            struct Record
            {
                JPH::Ref<JPH::VehicleConstraint>      _pConstraint;
                JPH::Ref<JPH::VehicleCollisionTester> _pTester;
                PhysicsBodyHandle                     _chassis{};
                JPH::BodyID                           _chassisBodyID{};
            };

            /** @brief 구속을 시스템에서 제거합니다(구속과 스텝 리스너 모두). */
            void remove( Record& record );

        private:
            JPH::PhysicsSystem&           _system;
            const JoltSurfaceVelocityMap& _mapSurfaceVelocity;
            SlotHandleTable<Record>       _vehicles;
        };

        /**
         * @class SoftBodyManager
         * @brief 한 Jolt 씬의 소프트 바디들입니다. 게임 스레드에서만 쓴다.
         * @details 정점은 씬 스텝(`PhysicsSystem::Update`)이 강체와 함께 푼다. 고정 정점은 역질량 0 이라 구속이 움직이지 않고, `setPinnedTransform`
         *          이 위치를 직접 쓴다(Jolt 의 키네마틱 정점 방식). 몸 자리는 만든 때 그대로 둔다(`mUpdatePosition` 끔) — 정점이 질량 중심 기준이라
         *          몸이 정점을 따라 옮겨 다니면 고정 정점의 로컬 위치를 매번 다시 맞춰야 한다. 천이 멀리 가지 않는 쓰임(옷 · 깃발 · 커튼)이라 넓은 단계 상자가
         *          커지는 값은 작다. 소프트 바디는 접촉 이벤트 · 질의 결과의 바디 표에 들지 않는다(강체 이벤트를 내지 않는다).
         *          굽힘 구속은 거리형(`EBendType::Distance`, 공유 변 맞은편 두 정점 사이 거리)이다. 이면각형(`Dihedral`)은 쓰지 않는다 — 두 삼각형이 180° 로
         *          접혀 법선이 반대가 되면 각도 부호(`(n2 × n1) · e`)가 반올림 잡음으로 정해져 보정이 반복마다 뒤집히고, 바닥에 떨어져 접히는 천이
         *          수만 m 로 발산했다(Windows 에서 떨어뜨리는 자세 24 가지 중 4 가지, 리눅스 CI 는 기본 자세에서). 거리형은 접혀도 특이점이 없다.
         *          Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않는다.
         */
        class SoftBodyManager
        {
        public:
            SoftBodyManager( JPH::PhysicsSystem& system, JPH::TempAllocator& tempAllocator )
                : _system{ system }
                , _tempAllocator{ tempAllocator }
            {
            }
            ~SoftBodyManager() { clear(); }
            SoftBodyManager( const SoftBodyManager& )            = delete;
            SoftBodyManager& operator=( const SoftBodyManager& ) = delete;

            /** @brief `PhysicsSoftBodyDesc::validate` 를 통과한 서술로 소프트 바디를 만들어 시스템에 넣습니다. 바디 수 상한에 닿으면 오류를 남기고 무효 핸들입니다. */
            [[nodiscard]] PhysicsSoftBodyHandle create( const PhysicsSoftBodyDesc& desc );
            void                                destroy( PhysicsSoftBodyHandle softBody );
            bool                                isValid( PhysicsSoftBodyHandle softBody ) const;
            bool                                tryGetVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const;
            void                                setPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation );
            void                                setSkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll );
            void                                setIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount );
            void                                setGravityFactor( PhysicsSoftBodyHandle softBody, float32 factor );
            void                                applyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds );
            /** @brief 소프트 바디마다 늘어남 구속을 선으로 냅니다(씬의 `drawDebug`). */
            void drawDebug( IPhysicsDebugRenderer& renderer ) const;
            /** @brief 모든 소프트 바디를 시스템에서 빼고 지웁니다(씬이 바디를 지우기 전에 부른다). */
            void clear();
            /** @brief 천을 모두 @p delta 만큼 옮깁니다(`IPhysicsScene::applyWorldOffset`). 정점은 질량 중심 기준이라 함께 옮는다. */
            void applyWorldOffset( const JPH::Vec3& delta );
            /** @brief 모든 소프트 바디의 정점 수 합입니다(자는 것 포함 — 씬이 한 스레드로 스텝할지 고른다). */
            uint32 getVertexCount() const { return _vertexCount; }
            /** @brief 소프트 바디마다 @p visitor( 사용자 값, Jolt 번호 ) 를 부릅니다. 차례는 정해져 있지 않다(리플레이 키가 사용자 값 · 차례로 정렬한다). */
            template <typename TVisitor>
            void forEachBody( TVisitor&& visitor ) const
            {
                _softBodies.forEachHandle( [&visitor]( SlotHandle /*slot*/, const Record& record )
                { visitor( record._userData, record._bodyID ); } );
            }

        private:
            /**
             * @brief 소프트 바디 하나입니다.
             * @details Jolt 는 정점을 질량 중심 기준으로 든다. 몸 자리를 고정해(`mUpdatePosition` 끔) 질량 중심 변환이 만든 때 그대로이고, 고정 정점은
             *          그 변환의 역으로 로컬 위치를 만든다.
             */
            struct Record
            {
                JPH::BodyID    _bodyID{};
                uint64         _userData{ 0 };       ///< `PhysicsSoftBodyDesc::_userData`
                vector<uint32> _listPinnedVertex;    ///< 고정 정점 인덱스(서술자 순서)
                vector<float3> _listPinnedRestLocal; ///< 고정 정점의 서술자 로컬 위치(`_listPinnedVertex` 와 같은 순서)
                uint32         _jointCount{ 0 };     ///< 스킨 구속이 기대하는 뼈 수(`_listInverseBind` 의 수 — 0 이면 스킨 구속이 없다)
                uint32         _vertexCount{ 0 };    ///< 정점 수(`_vertexCount` 합에서 뺄 몫)
            };

            /** @brief 소프트 바디를 시스템에서 빼고 지웁니다. */
            void remove( const Record& record );

        private:
            JPH::PhysicsSystem&     _system;
            JPH::TempAllocator&     _tempAllocator;
            SlotHandleTable<Record> _softBodies;
            vector<float3>          _listWindForce;    ///< `applyWind` 가 정점마다 모으는 힘(몸 로컬 — 할당을 재사용한다)
            vector<JPH::Mat44>      _listJointScratch; ///< `setSkinningPose` 가 뼈마다 모으는 질량 중심 기준 행렬(할당을 재사용한다)
            uint32                  _vertexCount{ 0 }; ///< 모든 소프트 바디의 정점 수 합
        };

        /** @brief 오브젝트 레이어를 넓은 단계 레이어(정적 0, 움직임 1)로 바꿉니다. */
        class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface
        {
        public:
            JPH::uint            GetNumBroadPhaseLayers() const override { return LayerUtil::kBroadPhaseLayerCount; }
            JPH::BroadPhaseLayer GetBroadPhaseLayer( JPH::ObjectLayer layer ) const override
            {
                return JPH::BroadPhaseLayer{ static_cast<JPH::BroadPhaseLayer::Type>( LayerUtil::isMoving( layer ) ? 1 : 0 ) };
            }
        };

        /** @brief 움직이지 않는 바디는 정적 넓은 단계 레이어와 비교하지 않습니다. */
        class ObjectVsBroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
        {
        public:
            bool ShouldCollide( JPH::ObjectLayer layer, JPH::BroadPhaseLayer broadPhaseLayer ) const override
            {
                return LayerUtil::isMoving( layer ) || broadPhaseLayer.GetValue() != 0;
            }
        };

        /**
         * @class ContactListener
         * @brief Jolt 의 접촉 콜백을 받아 씬에 넘기는 어댑터입니다. 씬이 하나 보관하고 자기 물리 시스템에 등록합니다(`SetContactListener`).
         * @details 잡 스레드에서 호출된다. 씬의 쌍 필터는 읽기만 하고, 알림 목록은 씬이 `_reportMutex` 를 쥐고 붙인다.
         */
        class ContactListener final : public JPH::ContactListener
        {
        public:
            explicit ContactListener( JoltPhysicsScene& owner );

            JPH::ValidateResult OnContactValidate( const JPH::Body& bodyA, const JPH::Body& bodyB, JPH::RVec3Arg baseOffset,
                                                   const JPH::CollideShapeResult& collisionResult ) override;
            void                OnContactAdded( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings ) override;
            void                OnContactPersisted( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings ) override;
            void                OnContactRemoved( const JPH::SubShapeIDPair& subShapePair ) override;

        private:
            JoltPhysicsScene& _owner;
        };

        // 공통 입구(`createBody` 등)가 서술자 검증을 마친 뒤에만 부른다.
        PhysicsShapeHandle     createShapeImpl( span<const PhysicsShapeDesc3D> listShape, const hashed_string& material ) override;
        PhysicsShapeHandle     createCompoundShapeImpl( span<const PhysicsShapeHandle> listChild ) override;
        PhysicsBodyHandle      createBodyImpl( const PhysicsBodyDesc3D& desc ) override;
        void                   createBodiesImpl( span<const PhysicsBodyDesc3D> listDesc, vector<PhysicsBodyHandle>& outListBody ) override;
        bool                   setBodyShapeImpl( PhysicsBodyHandle body, span<const PhysicsShapeDesc3D> listShape, const hashed_string& material, float32 mass ) override;
        PhysicsJointHandle     createJointImpl( const PhysicsJointDesc3D& desc ) override;
        PhysicsCharacterHandle createCharacterImpl( const PhysicsCharacterDesc3D& desc ) override;
        bool                   setCharacterSizeImpl( PhysicsCharacterHandle character, float32 radius, float32 halfHeight ) override;
        PhysicsVehicleHandle   createWheeledVehicleImpl( PhysicsBodyHandle chassis, const PhysicsWheeledVehicleDesc& desc ) override;

        PhysicsSoftBodyHandle createSoftBodyImpl( const PhysicsSoftBodyDesc& desc ) override;
        using ShapeDescList = vector<PhysicsShapeDesc3D>;

        struct JointRecord
        {
            JPH::Ref<JPH::TwoBodyConstraint> _pConstraint;
            PhysicsBodyHandle                _bodyA{};
            PhysicsBodyHandle                _bodyB{};
            float3                           _anchorA{}; ///< Distance 와 짐이 하나인 도르래 로프의 현재 길이를 측정하는 A 쪽 로컬 점이다(`computeAnchorDistance`).
            float3                           _anchorB{};
            PhysicsJointType                 _type{ PhysicsJointType::Fixed };
            bool                             _bPairFilterSet{ false }; ///< 만들 때 두 바디 쌍의 충돌을 껐다. 지울 때 되돌린다.
        };

        struct ShapeRecord
        {
            JPH::RefConst<JPH::Shape>       _pShape;
            shared_ptr<const ShapeDescList> _pListShape;
        };

        /** @brief 잡 스레드가 모으는 접촉 알림 하나입니다. */
        struct ContactReport
        {
            PhysicsContactBody  _bodyA{};
            PhysicsContactBody  _bodyB{};
            float3              _point{};
            float3              _normal{};
            float32             _impulse{ 0.0f };
            JPH::uint32         _subShapeA{ 0 };
            JPH::uint32         _subShapeB{ 0 };
            PhysicsContactPhase _phase{ PhysicsContactPhase::Begin }; ///< 추가 · 유지 · 제거. 같은 쌍의 알림은 이 순서로 정렬한다
        };

        /** @brief 셰이프 서술자 여럿을 Jolt 셰이프 하나로 만듭니다(둘 이상이면 정적 컴파운드). 실패하면 오류를 남기고 nullptr 를 반환합니다. */
        JPH::RefConst<JPH::Shape> createJoltShape( span<const PhysicsShapeDesc3D> listShape, const hashed_string& defaultMaterial, bool bAllowMesh ) const;
        /** @brief 셰이프 하나를 로컬 위치와 회전 없이 만듭니다. */
        JPH::RefConst<JPH::Shape>   createSingleJoltShape( const PhysicsShapeDesc3D& shape, const PhysicsMaterialDef& material, const JPH::PhysicsMaterial* pMaterial ) const;
        const JPH::PhysicsMaterial* findJoltMaterial( const hashed_string& name ) const;
        /** @brief 바디 하나를 Jolt 에 만들기만 합니다(넣지 않는다). 실패하면 무효 핸들입니다. */
        PhysicsBodyHandle              createBodyUnadded( const PhysicsBodyDesc3D& desc );
        const JoltBodyRecord*          findBody( PhysicsBodyHandle body ) const override;
        JoltBodyRecord*                findBody( PhysicsBodyHandle body );
        const PhysicsCharacterState3D* findCharacterState( PhysicsCharacterHandle character ) const override;
        /** @brief @p body 의 Jolt 번호입니다. 없는 바디면 무효 번호입니다(질의의 무시할 바디 · 관절의 둘째 바디). */
        JPH::BodyID findBodyID( PhysicsBodyHandle body ) const;
        /** @brief @p record 가 적어 둔 두 점(A 쪽은 A 의 로컬, B 쪽은 B 의 로컬이고 B 가 없으면 월드) 사이의 지금 거리입니다. */
        float32 computeAnchorDistance( const JointRecord& record ) const;
        /** @brief 광선 닿음 하나를 엔진 결과로 옮깁니다(법선과 재질 이름은 바디를 잠그고 읽는다). */
        void makeRayHit( const JPH::RRayCast& ray, const JPH::RayCastResult& hit, float32 maxDistance, PhysicsCastHit3D& outHit ) const;
        /** @brief 셰이프 캐스트 닿음 하나를 엔진 결과로 옮깁니다. */
        void              makeShapeCastHit( const JPH::ShapeCastResult& hit, float32 maxDistance, PhysicsCastHit3D& outHit ) const;
        PhysicsBodyHandle findHandle( const JPH::BodyID& bodyID ) const;
        void              setHandle( const JPH::BodyID& bodyID, PhysicsBodyHandle body );
        /** @brief 상태를 싣는 바디인지입니다 — 켜져 있고 캐릭터의 속 바디가 아니다(속 바디는 캐릭터가 짓는다). */
        static bool isSimulationStateBody( const JoltBodyRecord& record ) { return record._bEnabled && record._bCharacterInner == false; }
        /** @brief 일부만 흐르는 걸음(`beginPartialStep` ~ `endPartialStep`)의 상태입니다 — 세운 바디 · 구속 · 접촉의 걸음 앞 값(정의는 .cpp). */
        struct PartialStep;
        /** @brief 일부만 흐르는 걸음에서 두 바디의 접촉이 갱신되는가입니다. 온전한 걸음이면 늘 참입니다. */
        bool isContactStepped( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const;
        struct SimulationBody;
        /**
         * @brief 상태를 싣는 바디를 (사용자 값, 차례) 순으로 채웁니다(비우고 채운다).
         * @details shortcut: 한 사용자 값의 바디 여럿(래그돌 · 파편)은 핸들 차례로 짝짓는다 — 다시 지을 때 같은 차례로 지어야 맞고, 다르면 바디 종류 대조가 아니라 상태가 엇갈린다. 바디마다 안정 열쇠가 생기면 그것으로 바꾼다.
         */
        void collectSimulationBodies( vector<SimulationBody>& outListBody ) const;
        struct SimulationConstraint;
        /** @brief 바퀴 차의 둘째 바디 자리입니다(차는 차체 하나에 건 구속이다). */
        static constexpr uint32 kVehicleBodyIndex = 0xFFFFFFFEu;
        /**
         * @brief 상태를 싣는 구속을 (A 자리, B 자리, 차례) 순으로 채웁니다(비우고 채운다). @p mapBodyIndex 는 핸들 → 짝 표 자리입니다.
         * @details 짝 표에 없는 바디(꺼진 바디 · 캐릭터 속 바디)에 걸린 구속은 싣지 않는다 — 뜨는 쪽과 되돌리는 쪽이 같은 규칙이라 수가 맞는다.
         */
        void collectSimulationConstraints( const unordered_map<uint64, uint32>& mapBodyIndex, vector<SimulationConstraint>& outListConstraint ) const;
        struct SimulationCharacter;
        /** @brief 캐릭터를 (사용자 값, 차례) 순으로 채웁니다(비우고 채운다). */
        void collectSimulationCharacters( vector<SimulationCharacter>& outListCharacter ) const;
        struct SimulationSoftBody;
        /** @brief 소프트 바디를 (사용자 값, 차례) 순으로 채웁니다(비우고 채운다). */
        void collectSimulationSoftBodies( vector<SimulationSoftBody>& outListSoftBody ) const;
        struct SavedSimulationSoftBody;
        struct SavedSimulationBody;
        struct SavedSimulationConstraint;
        /** @brief 시뮬레이션 상태 바이트의 값 형식입니다. 칸 배치(`serializeState`)는 Jolt 형식을 쓰는 `.cpp` 에 둔다. */
        struct SavedSimulationState;
        /**
         * @brief 소프트 바디 칸 @p inoutListSaved 의 사용자 값을 @p mapUserData 로 옮겨 다시 정렬하고, @p listSoftBody 에서 짝을 찾아 칸마다 산 자리를 @p outListLiveIndex 에 냅니다.
         *        짝 없는 칸이 있거나 칸이 산 수보다 많으면 오류를 남기고 false 입니다. 짝 없는 산 소프트 바디(뜬 뒤에 선 것)는 그대로 둡니다.
         */
        static bool readSimulationSoftBodies( const unordered_map<uint64, uint64>& mapUserData, const vector<SimulationSoftBody>& listSoftBody, vector<SavedSimulationSoftBody>& inoutListSaved,
                                              vector<uint32>& outListLiveIndex );
        /**
         * @brief @p listConstraint 의 구속마다 시스템 안 차례를 0 부터 빈틈 없이 접은 풀이 차례입니다(자리는 @p listConstraint 와 같다).
         * @details Jolt 는 섬 안의 구속을 시스템 안 차례로 푼다(`ConstraintManager::sSortConstraints`). 되돌리기가 이 차례로 구속을 다시 넣어야 첫 스텝이 같다.
         */
        vector<uint32> computeConstraintSolveOrder( const vector<SimulationConstraint>& listConstraint ) const;
        /**
         * @brief 구속 칸 @p listSaved 를 @p listConstraint 와 자리마다 견줍니다(같은 열쇠 순). 칸의 Jolt 바이트 · 풀이 차례는 되돌리기가 그대로 쓴다.
         *        수 · 열쇠가 다르거나, 풀이 차례가 범위 밖이거나 겹치면 오류를 남기고 false 입니다.
         */
        static bool readSimulationConstraints( const vector<SavedSimulationConstraint>& listSaved, const vector<SimulationConstraint>& listConstraint );
        /**
         * @brief 캐릭터 칸 @p inoutListSaved 의 사용자 값을 @p mapUserData 로 옮겨 다시 정렬하고, @p listCharacter 에서 짝을 찾아 칸마다 산 자리를 @p outListLiveIndex 에 냅니다.
         *        짝 없는 칸이 있거나 칸이 산 수보다 많으면 오류를 남기고 false 입니다. 짝 없는 산 캐릭터(뜬 뒤에 선 것)는 그대로 둡니다.
         */
        static bool readSimulationCharacters( const unordered_map<uint64, uint64>& mapUserData, const vector<SimulationCharacter>& listCharacter, vector<CharacterManager::SavedCharacter>& inoutListSaved,
                                              vector<uint32>& outListLiveIndex );
        /** @brief 관절이나 바퀴 차가 걸린 바디(`packed`)를 @p outUniqueBody 에 담습니다(다시 지으면 구속이 옛 바디를 가리킨다). 바디마다 표를 훑지 않고 한 번 훑는다. */
        void collectJointedBodies( unordered_set<uint64>& outUniqueBody ) const;
        /**
         * @brief 바디 @p body 를 같은 설정으로 Jolt 번호 @p bodyID 에 다시 짓습니다(지운 뒤 `CreateBodyWithID`). 핸들 · 사용자 값은 그대로입니다.
         * @details 상태 되돌리기만 부른다. 옛 바디는 먼저 모두 지운 뒤 하나씩 다시 지어야 번호가 서로 겹치지 않는다. 그 번호가 쓰이고 있으면 오류를 남기고 false 입니다.
         */
        bool rebuildBodyWithID( PhysicsBodyHandle body, const JPH::BodyCreationSettings& settings, const JPH::BodyID& bodyID );
        /** @brief 바디들(`PhysicsBodyHandle::packed`)에 붙은 관절과 바퀴 차를 지웁니다(바디를 지우기 전에 호출합니다). */
        void destroyJoints( const unordered_set<uint64>& uniqueBody );
        /** @brief 짐이 둘인 도르래 @p joint 의 바퀴 점(월드)을 @p offset 만큼 옮깁니다(`applyWorldOffset`). */
        void movePulleyWheels( JointRecord& joint, const JPH::Vec3& offset );
        /** @brief 바디 쌍의 접촉을 받을지 쌍 필터로 정합니다(잡 스레드, `ContactListener::OnContactValidate`). */
        JPH::ValidateResult validateContact( const JPH::Body& bodyA, const JPH::Body& bodyB ) const;
        /** @brief 접촉이 생기거나 유지될 때 재질을 섞고 알림을 붙입니다(잡 스레드, `_reportMutex`). */
        void recordContact( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings, PhysicsContactPhase phase );
        /** @brief 접촉이 끝난 알림을 붙입니다(잡 스레드, `_reportMutex`). */
        void recordContactRemoved( const JPH::SubShapeIDPair& subShapePair );
        /** @brief 알림의 결정적 순서입니다(바디 쌍, 서브 셰이프, 종류 순). */
        static bool isEarlierReport( const ContactReport& lhs, const ContactReport& rhs );
        /** @brief 스텝 동안 모은 알림을 정렬해 추적기에 넣고 이벤트를 냅니다. */
        void flushContactReports();
        /** @brief 두 바디가 모두 활성이 아닌지입니다(잠든 섬 — 정적은 늘 활성이 아니다). 없는 바디면 false 입니다. */
        bool isPairAsleep( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const;
        /** @brief 지금 깨어 있는 강체를 `_listMovedBody` 에 붙입니다(스텝 앞 · 뒤에 한 번씩). */
        void appendActiveBodies();
        /** @brief 임시 블록(씬 · 캐릭터 청크)의 최고 사용량 · 폴백 수를 카운터로 내고, 처음 넘친 스텝에 한 번 경고합니다(스텝 끝). */
        void reportTempAllocator();

    private:
        PhysicsSettings          _settings;
        BroadPhaseLayers         _broadPhaseLayers;
        ObjectVsBroadPhaseFilter _objectVsBroadPhaseFilter;
        ObjectLayerPairFilter    _objectLayerPairFilter;
        ContactListener          _contactListener; ///< `_system` 에 등록한 접촉 콜백이다(`_system` 보다 먼저 생기고 나중에 사라진다)
        TempAllocator            _tempAllocator;   ///< 스텝 · 캐릭터 · 소프트 바디가 나눠 쓴다(넘치면 힙 — `_bTempFallbackWarned`)
        JPH::PhysicsSystem       _system;
        JoltJobManager*          _pJobSystem;
        /// 작은 스텝을 호출 스레드에서 돌리는 Jolt 잡 시스템이다(`PhysicsSettings::_serialStepMaxActiveBodies`). 잡 칸은 처음 쓰는 스텝에 할당된다.
        JPH::JobSystemSingleThreaded              _serialJobSystem;
        vector<JPH::Ref<Material>>                _listJoltMaterial; ///< `_settings._listMaterial` 과 같은 순서다.
        SlotHandleTable<JoltBodyRecord>           _bodies;
        JoltBodyHandleIndex                       _bodyHandles; ///< Jolt 번호 → `_bodies` 의 핸들
        SlotHandleTable<JointRecord>              _joints;
        CharacterManager                          _characters; ///< 캐릭터(`_system` · `_tempAllocator` · 바디 표 뒤에 선언 — 먼저 사라진다)
        VehicleManager                            _vehicles;   ///< 바퀴 차(`_system` 뒤에 선언 — 먼저 사라진다)
        SoftBodyManager                           _softBodies; ///< 소프트 바디(`_system` · `_tempAllocator` 뒤에 선언)
        SlotHandleTable<ShapeRecord>              _shapes;
        PhysicsPairFilter                         _pairFilter;
        unordered_map<uint64, float3>             _mapSurfaceVelocity; ///< 바디 핸들 → 면 속도(0 이 아닌 것만). step 사이에만 쓰고 잡 스레드(`recordContact`)가 읽는다
        PhysicsContactTracker<PhysicsDimension3D> _contactTracker;
        vector<PhysicsContactEvent3D>             _listContactEvent;
        mutable mutex                             _reportMutex;
        vector<ContactReport> _listContactReport  SW_GUARDED_BY( _reportMutex ); ///< 스텝 중 잡 스레드가 붙이고 스텝 뒤 게임 스레드가 비운다
        vector<PhysicsBodyHandle>                 _listMovedBody;                ///< 마지막 스텝 앞 · 뒤에 깨어 있던 바디(`getMovedBodies`, 핸들 순)
        JPH::BodyIDVector                         _listActiveBodyID;             ///< `appendActiveBodies` 가 다시 쓰는 버퍼(할당을 재사용한다)
        unordered_set<uint64>                     _uniqueDestroyScratch;         ///< `destroyBodies` 가 지울 바디를 모으는 집합(용량을 다시 쓴다)
        vector<JPH::BodyID>                       _listRemoveIDScratch;          ///< `destroyBodies` 의 Jolt 시스템에서 뺄 번호(용량을 다시 쓴다)
        vector<JPH::BodyID>                       _listDestroyIDScratch;         ///< `destroyBodies` 의 Jolt 에서 지울 번호
        vector<PhysicsBodyHandle>                 _listDestroyedScratch;         ///< `destroyBodies` 가 실제로 지운 바디(추적기 · 쌍 필터에 알린다)
        unique_ptr<PartialStep>                   _pPartialStep;                 ///< 일부만 흐르는 걸음 중이면 그 상태, 아니면 nullptr
        uint8                                     _bTempFallbackWarned : 1;      ///< 임시 블록이 넘쳐 힙으로 간 것을 이 씬에서 이미 경고했다(씬마다 한 번)
    };
} // namespace sw
