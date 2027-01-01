/**
 * @file JoltPhysicsScene.h
 * @brief `IPhysicsScene3D` 의 Jolt 구현입니다. Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않습니다(`JoltPhysicsBackend::createScene` 으로만 만듭니다).
 * @details
 *  - 레이어. 넓은 단계 레이어는 정적 · 움직임 · 캐릭터 속 바디 셋이고, 엔진 레이어 n 의 Jolt 오브젝트 레이어는 3n + 넓은 단계 번호다(`LayerUtil`).
 *    캐릭터(속 바디 · 이동 질의)는 속 바디의 넓은 단계를 훑지 않는다 — 무리에서 이웃 속 바디를 하나씩 찾아 버리는 비용이 없다.
 *    레이어끼리의 충돌은 `CollisionLayers` 행렬 하나가 정한다. 바디 쌍의 예외는 `PhysicsPairFilter` 를 접촉 검증(`JoltPhysicsScene::ContactListener::OnContactValidate`)에서 확인한다.
 *  - 재질. 셰이프마다 Jolt 재질(마찰, 반발)을 붙이고, 접촉이 생길 때 서브 셰이프의 재질로 섞는다(마찰은 기하 평균, 반발은 큰 쪽). 밀도는 셰이프에 베이크한다.
 *  - 이벤트. Jolt 의 접촉 콜백(`JoltPhysicsScene::ContactListener`)은 잡 스레드에서 온다. 잠근 목록에 모았다가 스텝 뒤 정렬해 `PhysicsContactTracker` 에 넣는다(결정적 순서).
 *    충격량은 접촉이 생길 때 `EstimateCollisionResponse` 로 어림하고, 접촉이 유지되는 동안에는 그 스텝의 어림값을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Spatial/SpatialHashGrid2D.h"

#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/Collision/PhysicsPairFilter.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Jolt/JoltSoftBodyManager.h"
#include "Engine/World/Physics/Jolt/JoltVehicleManager.h"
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

namespace sw
{
    class IPhysicsDebugRenderer;
    class JoltJobManager;
    struct MeshCollisionAsset;

    /** @brief 바디 하나의 엔진 기록입니다(`JoltPhysicsScene` 의 바디 표). */
    struct JoltBodyRecord : PhysicsBodyRecord<PhysicsDimension3D>
    {
        JPH::BodyID _bodyID{};
        /// 캐릭터의 속 바디다(`PhysicsCharacterDesc::_bInnerBody`). Jolt 가 캐릭터와 함께 만들고 지우므로 `destroyBody` · 소멸자는 지우지 않고 `destroyCharacter` 가 표에서만 뺀다.
        bool _bCharacterInner{ false };

        /** @brief 시뮬레이션 상태에 싣는 바디인지입니다 — 켜져 있고 캐릭터의 속 바디가 아니다(속 바디는 캐릭터가 짓는다). */
        bool isInSimulationState() const { return _bEnabled && _bCharacterInner == false; }
    };

    /** @class JoltPhysicsScene @brief Jolt 로 도는 3D 물리 씬입니다. 파일 머리말 참고. */
    class JoltPhysicsScene final : public IPhysicsScene3D
    {

    public:
        /** @brief 엔진 레이어와 Jolt 레이어 사이의 변환입니다. */
        struct LayerUtil
        {
            static constexpr JPH::uint kStaticBroadPhase     = 0;
            static constexpr JPH::uint kMovingBroadPhase     = 1;
            static constexpr JPH::uint kCharacterBroadPhase  = 2; ///< 캐릭터의 속 바디. 속 바디끼리는 kinematic 이라 접촉이 없고 캐릭터끼리는 사본 격자가 막는다
            static constexpr JPH::uint kBroadPhaseLayerCount = 3;

            static JPH::ObjectLayer makeObjectLayer( uint8 layer, bool bMoving ) { return pack( layer, bMoving ? kMovingBroadPhase : kStaticBroadPhase ); }
            /** @brief 캐릭터의 속 바디와 캐릭터가 하는 질의의 오브젝트 레이어입니다. */
            static JPH::ObjectLayer makeCharacterLayer( uint8 layer ) { return pack( layer, kCharacterBroadPhase ); }
            static uint8            getLayer( JPH::ObjectLayer objectLayer ) { return static_cast<uint8>( objectLayer / kBroadPhaseLayerCount ); }
            static JPH::uint        getBroadPhase( JPH::ObjectLayer objectLayer ) { return objectLayer % kBroadPhaseLayerCount; }
            static bool             isMoving( JPH::ObjectLayer objectLayer ) { return getBroadPhase( objectLayer ) != kStaticBroadPhase; }

        private:
            static JPH::ObjectLayer pack( uint8 layer, JPH::uint broadPhase ) { return static_cast<JPH::ObjectLayer>( layer * kBroadPhaseLayerCount + broadPhase ); }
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

            /** @brief @p pMaterial 을 엔진 재질로 봅니다. 이 씬이 만드는 셰이프는 모두 이 형식을 단다 — Jolt 기본 재질이거나 없으면 nullptr 입니다. */
            static const Material* find( const JPH::PhysicsMaterial* pMaterial )
            {
                const bool bNotOurs = pMaterial == nullptr || pMaterial == JPH::PhysicsMaterial::sDefault.GetPtr();
                return bNotOurs ? nullptr : static_cast<const Material*>( pMaterial );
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
         * @class BodyTable
         * @brief 씬의 바디 기록과 Jolt 바디 번호 → 엔진 핸들 색인입니다. 기록의 번호를 바꾸는 자리가 모두 여기라 둘이 어긋나지 않습니다.
         * @details 번호로 찾기는 콜백(`ContactListener::OnContactRemoved` 는 BodyID 만 준다) · 질의 결과 · 캐릭터 이동이 쓴다. 고치기는 게임 스레드가 스텝 밖에서만 하고, 스텝 · 청크 중에는 여러 스레드가 함께 읽는다.
         */
        class BodyTable
        {
        public:
            BodyTable()
                : _bodies{}
                , _listIndexEntry{}
            {
            }

            const JoltBodyRecord* find( PhysicsBodyHandle body ) const { return _bodies.find( body.getSlot() ); }
            JoltBodyRecord*       find( PhysicsBodyHandle body ) { return _bodies.find( body.getSlot() ); }
            /** @brief @p body 의 Jolt 번호입니다. 없는 바디면 무효 번호입니다(질의의 무시할 바디 · 관절의 둘째 바디). */
            JPH::BodyID findID( PhysicsBodyHandle body ) const
            {
                const JoltBodyRecord* const pRecord = find( body );
                return pRecord != nullptr ? pRecord->_bodyID : JPH::BodyID{};
            }
            /** @brief @p bodyID 의 엔진 핸들입니다. 올리지 않은 바디면 무효 핸들입니다. */
            PhysicsBodyHandle findHandle( const JPH::BodyID& bodyID ) const
            {
                const IndexEntry* const pEntry = findIndexEntry( bodyID );
                return pEntry != nullptr ? pEntry->_body : PhysicsBodyHandle{};
            }
            uint32 size() const { return _bodies.size(); }
            /** @brief 기록마다 @p visitor( 핸들, 기록 ) 을 핸들 차례로 부릅니다. */
            template <typename TVisitor>
            void forEach( TVisitor&& visitor ) const
            {
                _bodies.forEachHandle( [&visitor]( SlotHandle slot, const JoltBodyRecord& record )
                { visitor( PhysicsBodyHandle::fromSlot( slot ), record ); } );
            }

            /** @brief 기록을 올리고 그 번호(`JoltBodyRecord::_bodyID`)를 색인에 적습니다. Jolt 바디의 사용자 값(핸들)은 부른 쪽이 넣는다. */
            PhysicsBodyHandle insert( JoltBodyRecord record );
            /** @brief 기록을 꺼내고 그 번호를 색인에서 비웁니다. 없는 바디면 false 입니다. */
            [[nodiscard]] bool take( PhysicsBodyHandle body, JoltBodyRecord& outRecord );
            /** @brief 핸들은 그대로 두고 Jolt 바디를 @p bodyID 로 다시 지었습니다(`BodyRebuild`). 옛 번호는 지울 때 `releaseID` 로 비웠어야 한다. */
            void setID( PhysicsBodyHandle body, const JPH::BodyID& bodyID );
            /** @brief Jolt 에서 지운 번호를 색인에서 비웁니다(기록은 남는다 — 곧 다시 짓는다). */
            void releaseID( const JPH::BodyID& bodyID ) { writeIndexEntry( bodyID, PhysicsBodyHandle{} ); }
            void clear();

        private:
            struct IndexEntry
            {
                JPH::uint32       _bodyIDValue{ JPH::BodyID::cInvalidBodyID };
                PhysicsBodyHandle _body{};
            };

            const IndexEntry* findIndexEntry( const JPH::BodyID& bodyID ) const
            {
                const JPH::uint32 index = bodyID.GetIndex();
                return index < _listIndexEntry.size() && _listIndexEntry[index]._bodyIDValue == bodyID.GetIndexAndSequenceNumber() ? &_listIndexEntry[index] : nullptr;
            }
            /** @brief @p bodyID 의 칸을 적습니다. 무효 핸들이면 칸을 비웁니다. */
            void writeIndexEntry( const JPH::BodyID& bodyID, PhysicsBodyHandle body );

        private:
            SlotHandleTable<JoltBodyRecord> _bodies;
            vector<IndexEntry>              _listIndexEntry; ///< 자리는 Jolt 바디 색인이다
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
            /** @brief 사본이 옮겨질 때마다(올리기 · 확정 · 순간이동 · 크기) 오르는 번호입니다. 일괄 이동의 Jolt 이동 동안은 바뀌지 않는다. */
            uint64 getRevision() const { return _revision; }
            /**
             * @brief 월드 상자 @p bounds 에 수평으로 걸친 다른 캐릭터 가운데 번호 @p sinceRevision 뒤에 사본이 옮겨진 것이 있으면 true 입니다(레이어는 가리지 않는다). 일괄 이동 중에 청크가 함께 읽는다.
             *        서 있는 캐릭터가 걸어온 캐릭터에 밀리는지 알려면 Jolt 이동을 돌려야 한다(`CharacterManager::isResting`).
             */
            bool hasMovedNeighbor( const JPH::CharacterVirtual& character, const JPH::AABox& bounds, uint64 sinceRevision ) const;

            void CollideCharacter( const JPH::CharacterVirtual* pCharacter, JPH::RMat44Arg centerOfMassTransform, const JPH::CollideShapeSettings& collideShapeSettings,
                                   JPH::RVec3Arg baseOffset, JPH::CollideShapeCollector& ioCollector ) const override;
            void CastCharacter( const JPH::CharacterVirtual* pCharacter, JPH::RMat44Arg centerOfMassTransform, JPH::Vec3Arg direction, const JPH::ShapeCastSettings& shapeCastSettings,
                                JPH::RVec3Arg baseOffset, JPH::CastShapeCollector& ioCollector ) const override;

        private:
            struct Entry
            {
                const JPH::CharacterVirtual*    _pCharacter{ nullptr }; ///< 살아 있는 캐릭터(자기 자신을 거르는 열쇠)
                JPH::Ref<JPH::CharacterVirtual> _pMirror{};             ///< 다른 캐릭터가 보는 사본 — 접촉의 상대 캐릭터로 넘긴다
                SlotHandle                      _gridHandle{};          ///< 격자 핸들 — 색인이 `_listEntry` 의 자리(올린 차례)라 핸들 순서가 곧 접촉 수집 차례다
                uint8                           _layer{ 0 };            ///< 캐릭터의 엔진 레이어(`PhysicsCharacterDesc::_layer`)
                uint64                          _movedRevision{ 0 };    ///< 사본을 마지막으로 옮긴 번호(`_revision`, 올린 것도 옮긴 것이다) — `hasMovedNeighbor`
            };
            /** @brief 질의 하나가 힙 없이 담는 상대 수입니다(여러 셀에 걸친 상대는 셀마다 한 번씩 든다 — 몰린 무리는 수십을 넘는다). 넘치면 힙을 쓴다. */
            static constexpr size_t kInlineCandidateCount = 128;
            /** @brief 격자 셀의 크기(m)입니다. 사람 크기 캡슐(지름 0.6 ~ 1 m)이 셀 하나 ~ 넷에 든다. */
            static constexpr float32 kCellSize = 2.0f;
            /** @brief 격자 질의에 더하는 여유(m)입니다. 좁은 판정은 질의 기준점(baseOffset)에서 셈해 월드 좌표와 반올림이 다르다. */
            static constexpr float32 kQuerySlack = 0.01f;

            using CandidateList = small_vector<SlotHandle, kInlineCandidateCount>;

            /** @brief `_listEntry` 의 @p entryIndex 째 칸의 격자 핸들입니다. 질의마다 상대의 칸을 색인으로 바로 읽는다. */
            static SlotHandle makeGridHandle( uint32 entryIndex ) { return SlotHandle::make( entryIndex, 1 ); }
            /** @brief 빈 칸을 당기고 옮긴 칸의 핸들을 새 자리로 바꿉니다. 남은 것의 차례는 그대로입니다. */
            void compactEntries();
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
            vector<Entry>                                           _listEntry;       ///< 올린 차례. 자리가 곧 격자 핸들의 색인이다(`makeGridHandle`). 내린 캐릭터의 칸은 사본이 빈 채로 남아 있을 수 있다(`remove`)
            unordered_map<const JPH::CharacterVirtual*, SlotHandle> _mapHandle;       ///< 캐릭터 → 격자 핸들
            SpatialHashGrid2D                                       _grid;            ///< 사본의 수평(XZ) 상자(패딩을 넓힌 것)
            uint64                                                  _revision;        ///< `getRevision`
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
         * @details 씬의 바디 표는 읽기만 한다. 속 바디를 바디 표에 올리고 빼는 일은 씬이 한다(`createCharacterImpl` · `destroyCharacter`).
         */
        class CharacterManager
        {
        public:
            /** @brief 상태 바이트의 캐릭터 한 칸입니다. 되돌릴 때 사용자 값을 지금 id 로 옮긴다(`SimulationState::matchCharacters`). */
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
                              const BodyTable& bodies );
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
            /** @brief 서 있는 캐릭터도 다음 이동에는 Jolt 를 돌게 합니다(레이어 표가 바뀌었다 — `isResting` 의 대조는 캐릭터끼리 새로 막히는 것을 보지 못한다). */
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
             * @brief 서 있는 캐릭터가 Jolt 이동을 건너뛸 수 있는지 가르는 값입니다(`isResting`). 마지막으로 Jolt 로 옮긴 이동의 입력과 그 끝의 둘레를 적어 둔다.
             * @details 깃발을 지우는 약속 대신 값으로 견준다 — 순간이동 · 크기 · 위 방향, 닿을 거리 안 정적 바디(디딘 바닥 포함)의 있고 없음 · 자리 · 셰이프,
             *          다른 캐릭터의 사본 번호 가운데 하나라도 달라지면 다음 이동은 Jolt 가 돈다. 바디를 놓는 · 옮기는 길마다 알리지 않는다.
             */
            struct Rest
            {
                JPH::RefConst<JPH::Shape> _pShape{};              ///< 캐릭터 셰이프(쥐고 있어 주소가 다시 쓰이지 않는다)
                JPH::RVec3                _position{};            ///< 그 이동을 시작한 발 자리(끝 자리와 같아야 쉰다)
                JPH::Vec3                 _up{};                  ///< 캐릭터의 위 방향
                JPH::Vec3                 _velocity{};            ///< 그 이동의 요청 속도
                uint64                    _staticDigest{ 0 };     ///< 그 이동 뒤 닿을 거리 안 정적 바디의 다이제스트(`tryScanSurroundings`)
                uint64                    _snapshotRevision{ 0 }; ///< 그 이동이 본 캐릭터 사본의 번호(`CharacterSnapshotCollision::getRevision`)
                float32                   _deltaTime{ 0.0f };     ///< 그 이동의 스텝 길이
                bool                      _bStill{ false };       ///< 그 이동이 같은 정적 바닥 위 제자리에서 끝났다(`recordState`)
                bool                      _bRested{ false };      ///< 이번 이동이 Jolt 를 건너뛰었다(`sweepMove` 가 적고 일괄 이동이 센다 — `Physics.Character.rested`)
            };

            struct Record
            {
                JPH::Ref<JPH::CharacterVirtual> _pCharacter;
                PhysicsCharacterDesc3D          _desc{};
                PhysicsCharacterState3D         _state{};
                PhysicsBodyHandle               _innerBody{}; ///< 속 바디의 엔진 핸들이다(없으면 무효). 사용자 값은 캐릭터의 것이다.
                Rest                            _rest{};
                float3                          _movedVelocity{};   ///< 이번 이동에 Jolt 에 준 속도(요청 + 바닥) — 미는 충격량을 셈한다
                float3                          _carriedVelocity{}; ///< 이번 이동에 바닥이 실어 준 속도
                float3                          _moveStart{};       ///< 이번 이동을 시작한 발 자리 — 실제로 난 속도를 셈한다
                float32                         _groundYawRate{ 0.0f };
                uint32                          _moveSequence{ 0 };        ///< 마지막으로 든 일괄 이동의 번호(`_batchSequence`) — 같은 캐릭터를 한 일괄에 두 번 들지 않는다
                bool                            _bTouchesDynamic{ false }; ///< 이번 이동 끝에 동적 바디에 닿았거나 디뎠다(`recordState`) — 아니면 확정이 줄 힘이 없다
            };

            /** @brief 일괄 이동의 한 칸입니다(핸들을 게임 스레드에서 푼 기록). 이동 동안 `_records` 에 넣고 빼지 않으므로 포인터가 산다. */
            struct MoveJob
            {
                Record* _pRecord{ nullptr };
                float3  _velocity{};
                float32 _deltaTime{ 0.0f }; ///< 이 캐릭터가 이번에 갈 시간(스텝 길이 × `PhysicsCharacterMove::_stepCount`)
            };

            /** @brief 캐릭터의 기록입니다. 없는 캐릭터면 nullptr 입니다. */
            Record*       findRecord( PhysicsCharacterHandle character );
            const Record* findRecord( PhysicsCharacterHandle character ) const;
            /**
             * @brief 캐릭터 하나를 Jolt 로 옮기고 엔진 상태를 적습니다 — 청크에서 돈다. 이 캐릭터의 기록 · Jolt 객체만 쓰고, 월드 · 사본은 읽기만 한다.
             * @details 중력은 넘기지 않는다(Jolt 는 그것으로 디딘 바디를 누른다 — 바디 쓰기다). 누르기와 미는 충격량은 `commitMove` 가 준다.
             */
            void runMove( Record& record, const float3& velocity, float32 deltaTime, JPH::TempAllocator& allocator ) const;
            /** @brief `runMove` 의 Jolt 이동입니다. 쉬는 캐릭터(`isResting`)는 건너뛴다. */
            void sweepMove( Record& record, const float3& velocity, float32 deltaTime, JPH::TempAllocator& allocator ) const;
            /** @brief Jolt 캐릭터의 지금 자리 · 디딤을 엔진 상태로 적고, 다음 이동이 쉴 수 있는지(`Rest`) 적습니다. `runMove` 와 같은 자리에서 돈다. */
            void recordState( Record& record, float32 deltaTime ) const;
            /**
             * @brief 이번 이동에 Jolt 를 돌리지 않아도 답이 지난 이동과 같으면 true 입니다 — 청크에서 돈다(읽기만 한다).
             * @details 조건은 모두다: 지난 이동이 같은 정적 바닥 위 제자리에서 끝났고(`Rest::_bStill`), 요청(수평 0 · 같은 속도 · 같은 스텝 길이)과 캐릭터(자리 · 위 · 셰이프)가
             *          그대로이며, 닿을 거리 안에 깨어 있는 바디가 없고 정적 바디(디딘 바닥 · 새로 놓이거나 옮겨 온 것)가 그때 그대로이며, 그 이동 뒤에 옮겨진 다른 캐릭터가 없다.
             *          잠든 바디는 스스로 움직이지 않고, 옮긴 동적 · 키네마틱 바디는 깨어난다(`setBodyTransform`).
             */
            bool isResting( const Record& record, JPH::Vec3Arg velocity, float32 deltaTime ) const;
            /**
             * @brief 캐릭터에 닿을 거리(`kCharacterRestReach` + 계단 높이) 안을 넓은 단계로만 살핍니다(좁은 단계 스윕 없이) — 청크에서 돈다.
             * @return 깨어 있는 바디(움직이는 발판 · 굴러오는 상자 · 천)가 있으면 false. 없으면 true 이고 그 안 정적 바디의 다이제스트를 @p outStaticDigest 에 낸다.
             */
            [[nodiscard]] bool tryScanSurroundings( const Record& record, JPH::AABox& outBounds, uint64& outStaticDigest ) const;
            /** @brief 상태를 적은(`recordState`) 캐릭터를 확정합니다(게임 스레드, 목록 차례): 바디에 미는 · 누르는 충격량(@p bPushBodies 일 때만), 사본 옮기기. */
            void commitMove( const Record& record, float32 deltaTime, bool bPushBodies );
            /** @brief 일괄 이동의 청크 [chunkStart, chunkEnd) 를 돕니다(`EngineThreadAccess::parallelFor` 본문). 도는 동안 임시 블록 하나를 빌려 쓴다. */
            void runChunks( uint32 chunkStart, uint32 chunkEnd );
            /** @brief 노는 임시 블록을 하나 꺼냅니다. 없으면 새로 만듭니다 — 블록 수는 함께 돈 구간의 최고 수를 넘지 않는다(스레드 수가 아니다). */
            unique_ptr<TempAllocator> borrowChunkAllocator();

        private:
            JPH::PhysicsSystem&    _system;
            JPH::TempAllocator&    _tempAllocator; ///< 하나씩 옮길 때 씬과 나눠 쓴다(청크는 빌린 블록을 쓴다)
            const PhysicsSettings& _settings;
            const BodyTable&       _bodies;
            /// 캐릭터끼리 막는다(사본을 본다 — 청크가 함께 읽는다). 아래 둘은 `_records` 보다 먼저 선언해 나중에 사라진다.
            CharacterSnapshotCollision                           _snapshot;
            CharacterContactListener                             _contactListener;
            SlotHandleTable<Record>                              _records;
            mutex                                                _allocatorMutex;                  ///< 아래 목록의 넣고 빼기만 지킨다(빌린 블록은 빌린 구간 혼자 쓴다)
            vector<unique_ptr<TempAllocator>> _listIdleAllocator SW_GUARDED_BY( _allocatorMutex ); ///< 노는 임시 블록(`_characterChunkTempBytes`). 일괄 이동 밖에서는 모든 블록이 여기 있다
            vector<MoveJob>                                      _listMoveJob;                     ///< 지금 일괄 이동의 칸(`moveBatch` 동안만 뜻이 있다 — 청크가 읽기만 한다)
            uint32                                               _moveChunkCount;                  ///< 지금 일괄 이동의 청크 수(청크가 읽는다)
            uint32                                               _batchSequence;                   ///< 일괄 이동마다 하나 오르는 번호(0 은 쓰지 않는다)
        };

        JoltPhysicsScene( const PhysicsSettings& settings, JoltJobManager* pJobSystem );
        ~JoltPhysicsScene() override;

        JoltPhysicsScene( const JoltPhysicsScene& )            = delete;
        JoltPhysicsScene& operator=( const JoltPhysicsScene& ) = delete;

        // IPhysicsScene3D
        void                                 step( float32 fixedDeltaTime ) override;
        void                                 beginPartialStep( const IPhysicsStepFilter& filter ) override;
        void                                 endPartialStep() override;
        const vector<PhysicsContactEvent3D>& getContactEvents() const override { return _contactListener.getEvents(); }
        void                                 setContactStayListener( uint64 userData, bool bListen ) override { _contactListener.setStayListener( userData, bListen ); }
        float3                               getGravity() const override;
        void                                 setLayerCollision( const CollisionLayers& layers ) override;
        const CollisionLayers&               getLayerCollision() const override { return _objectLayerPairFilter.getLayers(); }
        void                                 drawDebug( IPhysicsDebugRenderer& renderer ) const override;

        void destroyShape( PhysicsShapeHandle shape ) override;

        void   destroyBody( PhysicsBodyHandle body ) override;
        void   destroyBodies( span<const PhysicsBodyHandle> listBody ) override;
        uint32 getBodyCount() const override;
        void   setBodyEnabled( PhysicsBodyHandle body, bool bEnabled ) override;

        [[nodiscard]] bool setBodySharedShape( PhysicsBodyHandle body, PhysicsShapeHandle shape, const hashed_string& material, float32 mass ) override;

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
        uint32 raycastAll( const float3& origin, const float3& direction, float32 maxDistance, const PhysicsQueryFilter& filter, vector<PhysicsCastHit3D>& outListHit ) const override;
        uint32 shapeCastAll( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const float3& direction, float32 maxDistance,
                             const PhysicsQueryFilter& filter, vector<PhysicsCastHit3D>& outListHit ) const override;
        uint32 overlapShape( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const PhysicsQueryFilter& filter,
                             vector<PhysicsBodyHandle>& outListBody ) const override;

    private:
        using ShapeDescList = vector<PhysicsShapeDesc3D>;

        /**
         * @class ShapeTable
         * @brief 한 Jolt 씬의 나눠 쓰는 셰이프와 재질입니다. 서술자를 Jolt 셰이프로 짓는 일도 여기서 합니다. 게임 스레드에서만 쓴다.
         */
        class ShapeTable
        {
        public:
            /** @brief 핸들로 나눠 쓰는 셰이프 하나입니다. */
            struct Record
            {
                JPH::RefConst<JPH::Shape>       _pShape;
                shared_ptr<const ShapeDescList> _pListShape;
            };

            /** @param settings 재질 표를 담은 씬의 설정입니다. 씬이 쥐고 이것보다 오래 산다. */
            explicit ShapeTable( const PhysicsSettings& settings );

            [[nodiscard]] PhysicsShapeHandle create( span<const PhysicsShapeDesc3D> listShape, const hashed_string& material );
            /** @brief 셰이프들을 하나로 묶습니다. 낡은 자식 핸들이 있으면 오류를 남기고 무효 핸들입니다. */
            [[nodiscard]] PhysicsShapeHandle createCompound( span<const PhysicsShapeHandle> listChild );
            /**
             * @brief 핸들 없이 바디 하나가 드는 셰이프를 만듭니다. 실패하면 오류를 남기고 `_pShape` 가 빕니다.
             * @details 볼록 껍질 · 삼각 메시가 든 목록은 값(서술 · 재질 · 읽은 메시)이 같은 바디가 살아 있으면 그 셰이프를 나눠 써 다시 쿡하지 않는다(언리얼 `UBodySetup` 의
             *          쿡 기하를 인스턴스가 나눠 쓰는 자리). 상자 · 구 · 캡슐만 있는 목록은 짓는 값이 찾는 값과 비슷해 바디마다 짓는다.
             */
            [[nodiscard]] Record acquireBodyShape( span<const PhysicsShapeDesc3D> listShape, const hashed_string& material, bool bAllowMesh );
            /** @brief 쓰는 바디가 없는 나눠 쓰던 셰이프를 버립니다. 바디를 지우거나 셰이프를 바꾼 뒤에 부릅니다. */
            void releaseUnusedBodyShapes();
            /** @brief 핸들을 놓습니다. 그 셰이프를 단 바디는 Jolt 의 참조가 붙들어 그대로 산다. */
            void          destroy( PhysicsShapeHandle shape ) { _shapes.erase( shape.getSlot() ); }
            const Record* find( PhysicsShapeHandle shape ) const { return _shapes.find( shape.getSlot() ); }
            /** @brief 셰이프 서술자 여럿을 Jolt 셰이프 하나로 만듭니다(둘 이상이면 정적 컴파운드). 실패하면 오류를 남기고 nullptr 를 반환합니다. */
            JPH::RefConst<JPH::Shape> createJoltShape( span<const PhysicsShapeDesc3D> listShape, const hashed_string& defaultMaterial, bool bAllowMesh ) const;

        private:
            /** @brief 살아 있는 바디가 나눠 쓰는 쿡한 셰이프 하나와 그것을 지은 값입니다. */
            struct CookedShape
            {
                Record        _record;
                hashed_string _material; ///< 셰이프가 재질을 지정하지 않았을 때의 재질
                /// 셰이프마다 읽은 충돌 에셋이다(점을 직접 적었으면 빈 값). 에셋을 다시 읽으면 주소가 달라 새로 쿡하고, 여기서 쥐고 있어 옛 주소가 다시 쓰이지 않는다.
                vector<shared_ptr<const MeshCollisionAsset>> _listMeshData;
            };

            /** @brief 셰이프 하나를 로컬 위치와 회전 없이 만듭니다. */
            static JPH::RefConst<JPH::Shape> createSingleJoltShape( const PhysicsShapeDesc3D& shape, const PhysicsMaterialDef& material, const JPH::PhysicsMaterial* pMaterial );
            const JPH::PhysicsMaterial*      findJoltMaterial( const hashed_string& name ) const;

        private:
            const PhysicsSettings&     _settings;
            vector<JPH::Ref<Material>> _listJoltMaterial; ///< `PhysicsSettings::_listMaterial` 과 같은 순서다
            SlotHandleTable<Record>    _shapes;
            vector<CookedShape>        _listCooked; ///< 값이 다른 것마다 하나. 쓰는 바디가 없으면 `releaseUnusedBodyShapes` 가 뺀다
        };

        /**
         * @class JointTable
         * @brief 한 Jolt 씬의 관절들입니다. 게임 스레드에서만 쓴다.
         * @details 씬이 바디를 검증해 Jolt 번호로 넘기고, 바디 깨우기와 쌍 필터도 씬이 한다(이 형식은 물리 시스템만 안다). 바디를 지우기 전에 그 바디의 관절을 먼저 지워야 한다(`collectAttachedTo`).
         */
        class JointTable
        {
        public:
            /** @brief 관절이 잇는 두 바디입니다. */
            struct Bodies
            {
                PhysicsBodyHandle _bodyA{};
                PhysicsBodyHandle _bodyB{};                 ///< 월드에 건 관절이면 무효다
                bool              _bPairFilterSet{ false }; ///< 만들 때 두 바디 쌍의 충돌을 껐다. 지울 때 씬이 되돌린다

                bool isAttachedTo( const unordered_set<uint64>& uniqueBody ) const
                {
                    const bool bFirst  = _bodyA.isValid() && uniqueBody.count( _bodyA.getPacked() ) != 0;
                    const bool bSecond = _bodyB.isValid() && uniqueBody.count( _bodyB.getPacked() ) != 0;
                    return bFirst || bSecond;
                }
            };
            /** @brief 바디를 다시 짓는 동안 시스템에서 뺀 관절 하나입니다(`detachFrom` → `attach`). */
            struct Detached
            {
                PhysicsJointHandle                _joint{};
                JPH::Ref<JPH::ConstraintSettings> _pSettings{};
                vector<uint8>                     _state{}; ///< Jolt `Constraint::SaveState`
            };

            explicit JointTable( JPH::PhysicsSystem& system )
                : _system{ system }
                , _joints{}
            {
            }
            ~JointTable() { clear(); }
            JointTable( const JointTable& )            = delete;
            JointTable& operator=( const JointTable& ) = delete;

            /** @brief 관절을 만들어 시스템에 넣습니다. @p bodyIDB 가 무효면 월드에 겁니다. Jolt 가 만들지 못하면 오류를 남기고 무효 핸들입니다. */
            [[nodiscard]] PhysicsJointHandle create( const PhysicsJointDesc3D& desc, const JPH::BodyID& bodyIDA, const JPH::BodyID& bodyIDB );
            /** @brief 관절을 시스템에서 빼고 지웁니다. 이었던 바디는 지우기 전에 `findBodies` 로 읽는다. */
            void destroy( PhysicsJointHandle joint );
            /** @brief 모든 관절을 시스템에서 빼고 지웁니다(씬이 바디를 지우기 전에 부른다). */
            void clear();
            bool isValid( PhysicsJointHandle joint ) const { return _joints.find( joint.getSlot() ) != nullptr; }
            /** @brief 관절이 하나도 없는지입니다(바디 파괴가 관절 표를 훑을지 정한다). */
            bool empty() const { return _joints.empty(); }
            /** @brief 관절이 잇는 바디입니다. 없는 관절이면 둘 다 무효입니다. */
            Bodies findBodies( PhysicsJointHandle joint ) const;
            /** @brief 바디(`PhysicsBodyHandle::packed`)가 @p uniqueBody 에 든 관절을 @p outListJoint 에 붙입니다. */
            void collectAttachedTo( const unordered_set<uint64>& uniqueBody, vector<PhysicsJointHandle>& outListJoint ) const;

            /** @brief 모터를 바꿉니다. @return 구속이 바뀌어 두 바디를 깨워야 하면 true 입니다(아래 둘도 같다). */
            [[nodiscard]] bool setMotor( PhysicsJointHandle joint, const PhysicsJointMotor& motor );
            [[nodiscard]] bool setPulleyLength( PhysicsJointHandle joint, float32 maxLength );
            [[nodiscard]] bool driveToRotation( PhysicsJointHandle joint, const quaternion& targetRotationA, const quaternion& targetRotationB, float32 maxTorque );
            float32            getPosition( PhysicsJointHandle joint ) const;
            /** @brief 관절의 월드 점을 @p delta 만큼 옮깁니다(`IPhysicsScene::applyWorldOffset` — 바디를 옮긴 뒤 부른다). */
            void applyWorldOffset( const float3& delta );
            /** @brief 시스템에 든 관절마다 @p function( 바디, 구속 ) 을 핸들 차례로 부릅니다. */
            template <typename TFunction>
            void forEachConstraint( TFunction&& function ) const
            {
                _joints.forEachHandle( [&function]( SlotHandle /*slot*/, const Record& record )
                {
                    if ( record._pConstraint != nullptr )
                        function( record._bodies, record._pConstraint.GetPtr() );
                } );
            }

            // 바디 다시 짓기(`BodyRebuild`) — Jolt 구속은 바디 포인터를 쥐어, 바디를 다시 지으면 구속도 새로 지어야 한다.
            /** @brief 바디가 @p uniqueBody 에 든 관절의 설정 · 상태를 @p outListDetached 에 떠 붙이고 시스템에서 뺍니다. 핸들은 그대로 산다. */
            void detachFrom( const unordered_set<uint64>& uniqueBody, vector<Detached>& outListDetached );
            /** @brief 뺀 관절을 지금 바디 번호로 다시 지어 시스템에 넣습니다. 짓지 못하면 false 이고 그 관절은 힘을 내지 않습니다. */
            [[nodiscard]] bool attach( const Detached& detached, const JPH::BodyID& bodyIDA, const JPH::BodyID& bodyIDB );
            /** @brief 관절의 구속만 시스템에서 뺍니다(다시 이은 관절을 되돌릴 때 — 뜬 것은 부른 쪽이 들고 있다). */
            void removeConstraint( PhysicsJointHandle joint );

        private:
            struct Record
            {
                JPH::Ref<JPH::TwoBodyConstraint> _pConstraint; ///< 시스템에 든 동안만 있다. 바디를 다시 짓다 되돌리지 못한 관절은 빈 채로 남는다
                Bodies                           _bodies{};
                float3                           _anchorA{}; ///< Distance 와 짐이 하나인 도르래 로프의 현재 길이를 측정하는 A 쪽 로컬 점이다(`computeAnchorDistance`).
                float3                           _anchorB{}; ///< B 쪽 로컬 점이다. B 가 없으면 월드 점이다
                PhysicsJointType                 _type{ PhysicsJointType::Fixed };
            };

            /** @brief 시스템에 구속이 든 관절의 기록입니다. 없거나 구속이 빠졌으면 nullptr 입니다. */
            Record*       findAttached( PhysicsJointHandle joint ) { return const_cast<Record*>( static_cast<const JointTable*>( this )->findAttached( joint ) ); }
            const Record* findAttached( PhysicsJointHandle joint ) const;
            /** @brief 구속을 시스템에서 빼고 비웁니다. 이미 빠졌으면 할 일이 없습니다. */
            void removeConstraint( Record& record );
            /** @brief @p record 가 적어 둔 두 점 사이의 지금 거리입니다. 바디의 자세는 구속이 쥔 바디에서 읽는다. */
            static float32 computeAnchorDistance( const Record& record );
            /** @brief 짐이 둘인 도르래의 바퀴 점(월드)을 @p offset 만큼 옮깁니다(`applyWorldOffset`). */
            void movePulleyWheels( Record& record, const JPH::Vec3& offset );

        private:
            JPH::PhysicsSystem&     _system;
            SlotHandleTable<Record> _joints;
        };

        /** @brief 오브젝트 레이어를 넓은 단계 레이어(`LayerUtil`)로 바꿉니다. */
        class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface
        {
        public:
            JPH::uint            GetNumBroadPhaseLayers() const override { return LayerUtil::kBroadPhaseLayerCount; }
            JPH::BroadPhaseLayer GetBroadPhaseLayer( JPH::ObjectLayer layer ) const override
            {
                return JPH::BroadPhaseLayer{ static_cast<JPH::BroadPhaseLayer::Type>( LayerUtil::getBroadPhase( layer ) ) };
            }
        };

        /** @brief 같은 넓은 단계끼리 비교하는 것은 움직임뿐입니다 — 정적끼리와 캐릭터 속 바디끼리는 훑지 않습니다. */
        class ObjectVsBroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
        {
        public:
            bool ShouldCollide( JPH::ObjectLayer layer, JPH::BroadPhaseLayer broadPhaseLayer ) const override
            {
                const JPH::uint broadPhase = LayerUtil::getBroadPhase( layer );
                return broadPhase == LayerUtil::kMovingBroadPhase || broadPhase != broadPhaseLayer.GetValue();
            }
        };

        /** @brief 일부만 흐르는 걸음(`beginPartialStep` ~ `endPartialStep`)의 상태입니다 — 세운 바디 · 구속 · 접촉의 걸음 앞 값(정의는 .cpp). */
        struct PartialStep;

        /**
         * @class ContactListener
         * @brief 한 Jolt 씬의 접촉입니다. 잡 스레드의 콜백을 잠근 목록에 모았다가 스텝 뒤 정렬해 추적기에 넣고 이벤트를 냅니다.
         * @details 콜백(`OnContact*`)은 잡 스레드에서 온다. 콜백이 읽는 것(레이어 표 · 바디 표 · 쌍 필터 · 면 속도 · 추적기)은 스텝 사이에만 바뀌고, 콜백이 쓰는 것은 `_reportMutex` 아래의 알림 목록뿐이다.
         *          나머지 함수는 게임 스레드가 스텝 밖에서만 부른다.
         */
        class ContactListener final : public JPH::ContactListener
        {
        public:
            using ContactTracker = PhysicsContactTracker<PhysicsDimension3D>;

            /** @brief 인자는 모두 씬이 쥐고 이것보다 오래 산다. */
            ContactListener( const ObjectLayerPairFilter& layerFilter, const BodyTable& bodies );

            JPH::ValidateResult OnContactValidate( const JPH::Body& bodyA, const JPH::Body& bodyB, JPH::RVec3Arg baseOffset,
                                                   const JPH::CollideShapeResult& collisionResult ) override;
            void                OnContactAdded( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings ) override;
            void                OnContactPersisted( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings ) override;
            void                OnContactRemoved( const JPH::SubShapeIDPair& subShapePair ) override;

            /** @brief 지난 스텝의 이벤트 · 알림을 비우고 바뀐 유지 듣기를 적용합니다(스텝 앞). */
            void beginStep();
            /** @brief 스텝 동안 모은 알림을 정렬해 추적기에 넣고 이벤트를 냅니다(스텝 뒤). @p pPartialStep 은 일부만 흐르는 걸음의 상태이고, 온전한 걸음이면 nullptr 입니다. */
            void flush( const JPH::PhysicsSystem& system, const PartialStep* pPartialStep );

            const vector<PhysicsContactEvent3D>& getEvents() const { return _listEvent; }
            void                                 setStayListener( uint64 userData, bool bListen ) { _tracker.setStayListener( userData, bListen ); }
            void                                 setPairCollisionEnabled( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide ) { _pairFilter.setPairCollisionEnabled( bodyA, bodyB, bCollide ); }
            /** @brief 바디의 면 속도(컨베이어)를 적습니다. 0 이면 지웁니다. */
            void setSurfaceVelocity( PhysicsBodyHandle body, const float3& velocity );
            /** @brief 차의 제어기도 이 표를 스텝 중에 읽는다. */
            const JoltSurfaceVelocityMap& getSurfaceVelocityMap() const { return _mapSurfaceVelocity; }
            /** @brief 지운 바디의 접촉을 끝내고 쌍 필터 · 면 속도에서도 지웁니다. */
            void removeBodies( span<const PhysicsBodyHandle> listBody );
            /** @brief 시스템에서 뺀(꺼진) 바디의 접촉을 끝냅니다 — Jolt 는 빠진 바디의 접촉을 알리지 않는다. 쌍 필터 · 면 속도는 다시 켤 때까지 남는다. */
            void endContacts( PhysicsBodyHandle body ) { _tracker.removeBodies( span<const PhysicsBodyHandle>{ &body, 1 } ); }
            /** @brief 닿은 쌍입니다(시뮬레이션 상태가 뜨고, 되돌린 사본을 `setTracker` 로 바꿔 넣는다). */
            const ContactTracker& getTracker() const { return _tracker; }
            void                  setTracker( ContactTracker tracker ) { _tracker = std::move( tracker ); }

        private:
            /** @brief 잡 스레드가 모으는 접촉 알림 하나입니다. */
            struct Report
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

            /** @brief 접촉이 생기거나 유지될 때 재질을 섞고 알림을 붙입니다(잡 스레드, `_reportMutex`). */
            void record( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings, PhysicsContactPhase phase );
            /** @brief 알림의 결정적 순서입니다(바디 쌍, 서브 셰이프, 종류 순). */
            static bool isEarlierReport( const Report& lhs, const Report& rhs );
            /** @brief 두 바디가 모두 활성이 아닌지입니다(잠든 섬 — 정적은 늘 활성이 아니다). 없는 바디면 false 입니다. */
            bool isPairAsleep( const JPH::PhysicsSystem& system, PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const;

        private:
            const ObjectLayerPairFilter&  _layerFilter;
            const BodyTable&              _bodies;
            PhysicsPairFilter             _pairFilter;
            JoltSurfaceVelocityMap        _mapSurfaceVelocity; ///< 바디 핸들 → 면 속도(0 이 아닌 것만)
            ContactTracker                _tracker;
            vector<PhysicsContactEvent3D> _listEvent;
            mutex                         _reportMutex;
            vector<Report> _listReport    SW_GUARDED_BY( _reportMutex ); ///< 스텝 중 잡 스레드가 붙이고 스텝 뒤 게임 스레드가 비운다
        };

        /** @brief 시뮬레이션 상태의 값과 짝짓기입니다 — 바이트 배치, 산 씬에서 모으기, 뜬 칸과 산 것 짝짓기. 바이트 배치가 Jolt 형식을 써 정의는 .cpp 에 있다. */
        struct SimulationState;
        /** @brief 상태를 되돌릴 때 바디의 Jolt 번호를 저장된 것으로 맞추는 일입니다. 중간에 지면 앞 상태로 되돌린다(정의는 .cpp). */
        class BodyRebuild;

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
        /** @brief 바디 하나를 Jolt 에 만들기만 합니다(넣지 않는다). 실패하면 무효 핸들입니다. */
        PhysicsBodyHandle createBodyUnadded( const PhysicsBodyDesc3D& desc );
        /** @brief 지은 셰이프 @p shape 를 바디 @p record 에 겁니다(`setBodyShape` · `setBodySharedShape` 의 공통 몸통 — 둘레 깨우기 · 질량). 재질이 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool             applyBodyShape( JoltBodyRecord& record, const ShapeTable::Record& shape, const hashed_string& material, float32 mass );
        const JoltBodyRecord*          findBody( PhysicsBodyHandle body ) const override;
        JoltBodyRecord*                findBody( PhysicsBodyHandle body );
        const PhysicsCharacterState3D* findCharacterState( PhysicsCharacterHandle character ) const override;
        /** @brief 관절이 잇는 두 바디를 깨웁니다. */
        void wakeJointBodies( const JointTable::Bodies& bodies );
        /** @brief 광선 닿음 하나를 엔진 결과로 옮깁니다(법선과 재질 이름은 바디를 잠그고 읽는다). */
        void makeRayHit( const JPH::RRayCast& ray, const JPH::RayCastResult& hit, float32 maxDistance, PhysicsCastHit3D& outHit ) const;
        /** @brief 셰이프 캐스트 닿음 하나를 엔진 결과로 옮깁니다. */
        void makeShapeCastHit( const JPH::ShapeCastResult& hit, float32 maxDistance, PhysicsCastHit3D& outHit ) const;
        /** @brief 관절이나 바퀴 차가 걸린 바디(`packed`)를 @p outUniqueBody 에 담습니다(다시 지으면 구속이 옛 바디를 가리킨다). 바디마다 표를 훑지 않고 한 번 훑는다. */
        void collectJointedBodies( unordered_set<uint64>& outUniqueBody ) const;
        /** @brief 바디들(`PhysicsBodyHandle::packed`)에 붙은 관절과 바퀴 차를 지웁니다(바디를 지우기 전에 호출합니다). */
        void destroyJoints( const unordered_set<uint64>& uniqueBody );
        /** @brief 지금 깨어 있는 강체를 `_listMovedBody` 에 붙입니다(스텝 앞 · 뒤에 한 번씩). */
        void appendActiveBodies();
        /** @brief 임시 블록(씬 · 캐릭터 청크)의 최고 사용량 · 폴백 수를 카운터로 내고, 처음 넘친 스텝에 한 번 경고합니다(스텝 끝). */
        void reportTempAllocator();

    private:
        PhysicsSettings          _settings;
        BroadPhaseLayers         _broadPhaseLayers;
        ObjectVsBroadPhaseFilter _objectVsBroadPhaseFilter;
        ObjectLayerPairFilter    _objectLayerPairFilter;
        BodyTable                _bodies;
        ContactListener          _contactListener; ///< `_system` 에 등록한 접촉 콜백이다(`_system` 보다 먼저 생기고 나중에 사라진다)
        TempAllocator            _tempAllocator;   ///< 스텝 · 캐릭터 · 소프트 바디가 나눠 쓴다(넘치면 힙 — `_bTempFallbackWarned`)
        JPH::PhysicsSystem       _system;
        JoltJobManager*          _pJobSystem;
        JPH::BodyIDVector        _listActiveBodyID; ///< `appendActiveBodies` 가 다시 쓰는 버퍼(할당을 재사용한다)
        /// 작은 스텝을 호출 스레드에서 돌리는 Jolt 잡 시스템이다(`PhysicsSettings::_serialStepMaxActiveBodies`). 잡 칸은 처음 쓰는 스텝에 할당된다.
        JPH::JobSystemSingleThreaded _serialJobSystem;
        ShapeTable                   _shapes;
        JointTable                   _joints;                  ///< 관절(`_system` 뒤에 선언 — 먼저 사라진다)
        CharacterManager             _characters;              ///< 캐릭터(`_system` · `_tempAllocator` · 바디 표 뒤에 선언 — 먼저 사라진다)
        JoltVehicleManager           _vehicles;                ///< 바퀴 차(`_system` 뒤에 선언 — 먼저 사라진다)
        JoltSoftBodyManager          _softBodies;              ///< 소프트 바디(`_system` · `_tempAllocator` 뒤에 선언)
        vector<PhysicsBodyHandle>    _listMovedBody;           ///< 마지막 스텝 앞 · 뒤에 깨어 있던 바디(`getMovedBodies`, 핸들 순)
        unordered_set<uint64>        _uniqueDestroyScratch;    ///< `destroyBodies` 가 지울 바디를 모으는 집합(용량을 다시 쓴다)
        vector<JPH::BodyID>          _listRemoveIDScratch;     ///< `destroyBodies` 의 Jolt 시스템에서 뺄 번호(용량을 다시 쓴다)
        vector<JPH::BodyID>          _listDestroyIDScratch;    ///< `destroyBodies` 의 Jolt 에서 지울 번호
        vector<PhysicsBodyHandle>    _listDestroyedScratch;    ///< `destroyBodies` 가 실제로 지운 바디(추적기 · 쌍 필터에 알린다)
        unique_ptr<PartialStep>      _pPartialStep;            ///< 일부만 흐르는 걸음 중이면 그 상태, 아니면 nullptr
        uint8                        _bTempFallbackWarned : 1; ///< 임시 블록이 넘쳐 힙으로 간 것을 이 씬에서 이미 경고했다(씬마다 한 번)
    };
} // namespace sw
