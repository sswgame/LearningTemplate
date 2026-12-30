/**
 * @file AnimationSubsystem.h
 * @brief 애니메이션 유닛(`SkeletalMeshComponent`)을 의존 순서와 단계별로 평가하는 시스템입니다. 씬 서브시스템(`ISceneSubsystem`)라 매니저마다 하나 있고,
 *        `SceneFrameStep::Animation` 단계에서 돕니다. 얻기는 `manager.getSubsystem<AnimationSubsystem>()` 입니다 — 코어(`Object/GameObject`)는 이 타입을 모릅니다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/UnionFind.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/IAnimationFrameHook.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AnimationPlayer;
    class Component;
    class GameObjectManager;
    class SkeletalMeshComponent;
    class SkeletonBoneLOD;
    class SkeletonBoneLODMaskCache;
    class Subscription;

    /**
     * @class AnimationSubsystem
     * @brief 등록된 유닛을 의존(위 유닛 → 아래 유닛)으로 이어진 묶음(연결 성분)으로 나눠 평가합니다. 언리얼의 애니메이션 평가, 유니티의 Playable 그래프 평가에 해당합니다.
     * @details 프레임 순서는 다음과 같다. (0) 의존이 바뀌었으면 성분을 다시 만든다(위상 정렬 + union-find. 성분 안은 위 유닛이 먼저이고, 고리는 오류로 알리며 고리의 유닛과 그 아래 유닛은 성분의 뒤에 등록 순서로 놓는다 —
     *          성분 안은 직렬이라 고리 유닛이 서로의 포즈를 읽고 써도 레이스가 아니다). (1) 유닛마다 이번 프레임 할 일과 LOD(갱신 주기, 화면 밖 여부)를 정한다.
     *          (2) 시간 단계를 일하는 유닛 위로 `EngineThreadAccess::parallelFor` 한 번에 돌리고, 동기 그룹을 맞추고 군중을 정한다. (3) 포즈 단계 넷(기본 포즈 · 부착 · 후처리 · 스킨 팔레트)을
     *          성분 위로 `parallelFor` 한 번에 돌린다 — 성분 하나를 항목 하나로, 성분 안은 유닛 먼저(위 유닛이 네 단계를 모두 마친 뒤 아래 유닛)다. 전체 대기는 프레임에 두 번이다.
     *          (4) 게임 스레드에서 `finishAnimationFrame` 을 부른다. 쉬는 유닛(할 일 없음, 포즈 깨끗함)은 (1) 에서 빠지므로 비용이 없다.
     *          "상태를 가진 시스템 타입, `EngineThreadAccess::parallelFor`, 매니저 tick 의 단계 한 줄"이라는 구조를 따른다(`SceneTransformHierarchy` 와 같다).
     */
    REFLECT( DevReflect )
    class SW_API AnimationSubsystem final : public ISceneSubsystem
    {
    public:
        /**
         * @class OrderedList
         * @brief 포인터를 등록 순서대로 들고, 등록 · 해제 · 위치 찾기를 O(1) 로 받는 목록입니다(`AnimationSubsystem` 전용 — 유닛 · LOD 클라이언트).
         * @details 평가 순서(성분 안 · 성분 사이 순서) · 스킨 팔레트 순서 · LOD 예산 순서가 등록 순서라서, 해제가 남은 원소의 상대 순서를 바꾸면 안 된다. 그래서 가운데 원소의 해제는 칸을 비워 두기만 하고
         *          (O(1)), 비운 칸은 목록을 읽을 때(`getItems` · `findIndex`) 한 번에 접는다 — M 개를 연달아 해제해도 접는 비용은 O(N) 한 번이다. 마지막 칸의 해제는 바로 뺀다.
         *          읽기 함수가 const 인 채로 접으므로 저장소는 `mutable` 이다. 그래서 읽기도 쓰기다 — 게임 스레드 전용이고(`GPUSkinPaletteCollector` 도 `populateFromScene` 의 게임 스레드에서 읽는다),
         *          병렬 평가 구간에서는 등록 · 해제도 읽기도 없다. 두 스레드가 동시에 접으면 Debug 에서 단언한다(스레드 정체를 모르는 곳에서도 쓸 수 있게 겹침만 본다).
         */
        template <class T>
        class OrderedList
        {
        public:
            /** @brief 원소를 목록 끝에 더합니다. 이미 있으면 false 입니다. */
            [[nodiscard]] bool add( T* pItem )
            {
                const T*   pKey      = pItem;
                const bool bInserted = _mapIndex.emplace( pKey, static_cast<uint32>( _listItem.size() ) ).second;
                if ( bInserted )
                    _listItem.push_back( pItem );
                return bInserted;
            }
            /** @brief 원소를 뺍니다(남은 원소의 상대 순서는 그대로). 없으면 false 입니다. */
            [[nodiscard]] bool remove( const T* pItem )
            {
                const auto it = _mapIndex.find( pItem );
                if ( it == _mapIndex.end() )
                    return false;
                const size_t index = it->second;
                (void)_mapIndex.erase( pItem ); // 위에서 찾았으므로 반드시 하나를 지운다
                // 순회 중(`forEach`)에는 칸을 지우거나 접지 않고 비우기만 한다 — 순회가 칸 위치로 걷기 때문이다. 끝 칸도 예외가 아니다.
                if ( _iterationDepth == 0 && index + 1 == _listItem.size() )
                {
                    // 끝 칸은 바로 뺀다. 그 앞에 비워 둔 칸이 이어지면 같이 걷는다.
                    _listItem.pop_back();
                    while ( _listItem.empty() == false && _listItem.back() == nullptr )
                    {
                        _listItem.pop_back();
                        --_removedCount;
                    }
                    return true;
                }
                _listItem[index] = nullptr;
                ++_removedCount;
                return true;
            }
            /** @brief 등록된 원소 수입니다. */
            uint32 getCount() const { return static_cast<uint32>( _mapIndex.size() ); }
            /** @brief 등록 순서의 원소 전부입니다. 비운 칸은 먼저 접으므로 nullptr 가 없습니다. */
            const vector<T*>& getItems() const
            {
                SW_ASSERT( _iterationDepth == 0 ); // 순회(`forEach`) 안에서 목록을 접으면 순회 위치가 어긋난다
                compact();
                return _listItem;
            }
            /**
             * @brief 등록 순서대로 원소마다 `fn( index, pItem )` 을 부릅니다. `fn` 이 등록 · 해제를 불러도 안전한 순회입니다(원소 훅이 자기 자신이나 다른 원소를 해제하는 경우).
             * @details 순회 중 해제는 칸을 비우기만 하고(접지 않음) 순회는 비운 칸을 건너뛴다 — 해제된 원소는 호출되지 않는다. 순회 중 더한 원소는 이번 순회에서 부르지 않는다.
             *          `index` 는 순회 시작 때 접힌 `getItems()` 의 위치와 같다. 바깥 순회가 끝나면 비운 칸을 접는다. 순회 안에서 `getItems` · `findIndex` 를 부르면 Debug 에서 단언한다.
             */
            template <class Fn>
            void forEach( Fn&& fn )
            {
                if ( _iterationDepth == 0 )
                    compact(); // 시작 위치를 `getItems()` 와 맞춘다(바깥 순회 안에서는 접지 않는다)
                ++_iterationDepth;
                const size_t count = _listItem.size();
                for ( size_t index = 0; index < count && index < _listItem.size(); ++index )
                {
                    T* pItem = _listItem[index]; // 훅이 더해 저장소가 다시 잡혀도 매번 읽는다
                    if ( pItem != nullptr )
                        fn( static_cast<uint32>( index ), pItem );
                }
                --_iterationDepth;
                if ( _iterationDepth == 0 )
                    compact();
            }
            /** @brief 원소가 `getItems()` 의 몇 번째인지 반환합니다. 없으면 비어 있습니다. */
            [[nodiscard]] optional<uint32> findIndex( const T* pItem ) const
            {
                SW_ASSERT( _iterationDepth == 0 );
                compact();
                const auto it = _mapIndex.find( pItem );
                if ( it == _mapIndex.end() )
                    return nullopt;
                return it->second;
            }

        private:
            /** @brief 비운 칸을 접고 옮겨진 원소의 위치를 고칩니다. 비운 칸이 없으면 아무 일도 하지 않습니다. */
            void compact() const
            {
                if ( _removedCount == 0 )
                    return;
#if defined( SW_DO_CHECKS )
                SW_ASSERT( _compacting.exchange( true ) == false ); // 두 스레드가 동시에 접는다 — 이 목록은 게임 스레드 전용이다
#endif
                size_t writeIndex = 0;
                for ( size_t readIndex = 0; readIndex < _listItem.size(); ++readIndex )
                {
                    T* pItem = _listItem[readIndex];
                    if ( pItem == nullptr )
                        continue;
                    if ( writeIndex != readIndex )
                    {
                        const T* pKey         = pItem;
                        _listItem[writeIndex] = pItem;
                        _mapIndex[pKey]       = static_cast<uint32>( writeIndex );
                    }
                    ++writeIndex;
                }
                _listItem.resize( writeIndex );
                _removedCount = 0;
#if defined( SW_DO_CHECKS )
                _compacting.store( false );
#endif
            }

        private:
            mutable vector<T*>                      _listItem;            ///< 등록 순서. 해제한 칸은 nullptr 로 남을 수 있다(`compact` 가 접는다)
            mutable unordered_map<const T*, uint32> _mapIndex;            ///< 원소 → `_listItem` 안의 위치
            mutable uint32                          _removedCount{ 0 };   ///< `_listItem` 안의 비운 칸 수
            uint32                                  _iterationDepth{ 0 }; ///< `forEach` 중첩 깊이(0 보다 크면 해제는 칸만 비우고 접지 않는다)
#if defined( SW_DO_CHECKS )
            mutable atomic<bool> _compacting{ false }; ///< Debug: 접는 중인지(동시 접기 탐지)
#endif
        };

        /** @brief 등록된 애니메이션 유닛(등록 순서). */
        using MeshList = OrderedList<SkeletalMeshComponent>;

        /** @brief 그림자를 드리우는 점광 · 스포트 하나의 닿는 범위입니다(화면 밖 유닛의 그림자가 화면에 닿는지 판정). */
        struct ShadowLight
        {
            float3  _position;
            float3  _direction;             ///< 스포트 원뿔 축
            float32 _radius{ 0.0f };        ///< 빛이 닿는 거리 — 그림자도 여기까지다
            float32 _coneHalfAngle{ 0.0f }; ///< 스포트 바깥 원뿔 반각(라디안). 점광은 π 라 모든 방향이다
        };

        /**
         * @class ComponentPartition
         * @brief 의존으로 이어진 유닛 묶음(연결 성분)의 목록입니다. 성분 하나가 유닛 구간 하나이고, 구간 안은 위상 순서(위 유닛이 먼저)입니다.
         * @details 성분 사이에는 의존이 없어 서로 병렬로 돌 수 있고, 성분 안은 `DependencyEdge` 의 뜻대로 직렬로 돌면 된다. 성분은 가장 앞선 등록 순서의 유닛이 앞선 것부터 놓인다.
         *          고리에 든 유닛과 그 아래 유닛은 등록 순서로 구간의 뒤에 놓인다(순서를 강제하지 않는다 — 고리는 데이터 오류다). 채우는 일은 `AnimationSubsystem` 만 한다.
         */
        class ComponentPartition
        {
        public:
            /** @brief 성분 수입니다. */
            uint32 getComponentCount() const { return _listStart.empty() ? 0u : static_cast<uint32>( _listStart.size() - 1 ); }
            /** @brief 모든 성분의 유닛 수 합입니다. */
            uint32 getSkeletalMeshCount() const { return static_cast<uint32>( _listSkeletalMesh.size() ); }
            /** @brief 가장 큰 성분의 유닛 수입니다. 성분이 없으면 0 입니다. */
            uint32 getMaxComponentSize() const { return _maxComponentSize; }
            /** @brief @p componentIndex 성분의 첫 칸 번호입니다(`getSkeletalMeshes()` 안의 위치). */
            uint32 getComponentStart( uint32 componentIndex ) const { return _listStart[componentIndex]; }
            /** @brief @p componentIndex 성분의 끝 칸 번호입니다(마지막 칸 다음). */
            uint32 getComponentEnd( uint32 componentIndex ) const { return _listStart[componentIndex + 1]; }
            /** @brief 성분 순서로 이어 붙인 유닛 전부입니다. */
            const vector<SkeletalMeshComponent*>& getSkeletalMeshes() const { return _listSkeletalMesh; }
            /** @brief 의존 고리가 있었으면 true 입니다(`AnimationSubsystem` 이 지을 때 정한다). 고리의 유닛은 한 성분 구간의 뒤에 등록 순서로 놓여 있습니다. */
            bool hasCycle() const { return _bCycle == SW_TRUE; }

        private:
            friend class AnimationSubsystem;

            void clear()
            {
                _listSkeletalMesh.clear();
                _listStart.clear();
                _maxComponentSize = 0;
                _bCycle           = SW_FALSE;
            }
            /**
             * @brief 유닛 하나짜리 성분 가운데 그 유닛이 @p uniqueRemoval 에 든 것을 뺍니다(남은 성분의 순서와 안쪽 순서는 그대로).
             * @details 해제된 외톨이 유닛을 평가 전에 한 번에 빼는 길입니다(`AnimationSubsystem::flushSingletonRemoval`). 제자리에서 접으므로 할당이 없습니다.
             */
            void removeSingletons( const unordered_set<const SkeletalMeshComponent*>& uniqueRemoval )
            {
                const uint32 componentCount = getComponentCount();
                uint32       writeMesh      = 0;
                uint32       writeComponent = 0;
                for ( uint32 componentIndex = 0; componentIndex < componentCount; ++componentIndex )
                {
                    const uint32 start = _listStart[componentIndex];
                    const uint32 end   = _listStart[componentIndex + 1];
                    if ( end - start == 1 )
                    {
                        const SkeletalMeshComponent* pKey = _listSkeletalMesh[start];
                        if ( ContainerUtil::contains( uniqueRemoval, pKey ) )
                            continue;
                    }
                    _listStart[writeComponent++] = writeMesh; // 쓰는 자리는 읽은 자리를 앞서지 않으므로 아직 읽지 않은 칸을 덮지 않는다
                    for ( uint32 slot = start; slot < end; ++slot )
                    {
                        _listSkeletalMesh[writeMesh++] = _listSkeletalMesh[slot];
                    }
                }
                _listStart[writeComponent] = writeMesh;
                _listStart.resize( writeComponent + 1 );
                _listSkeletalMesh.resize( writeMesh );
                updateMaxComponentSize();
            }
            /** @brief `_listStart` 을 보고 가장 큰 성분의 크기를 다시 셉니다. */
            void updateMaxComponentSize()
            {
                _maxComponentSize = 0;
                for ( size_t componentIndex = 0; componentIndex + 1 < _listStart.size(); ++componentIndex )
                {
                    _maxComponentSize = MathUtil::max( _maxComponentSize, _listStart[componentIndex + 1] - _listStart[componentIndex] );
                }
            }

        private:
            vector<SkeletalMeshComponent*> _listSkeletalMesh;      ///< 성분 순서로 이어 붙인 유닛이다
            vector<uint32>                 _listStart;             ///< 성분마다 `_listSkeletalMesh` 안의 시작 칸이다(끝 하나 더, 비어 있으면 성분이 없다)
            uint32                         _maxComponentSize{ 0 }; ///< 가장 큰 성분의 유닛 수다
            uint8                          _bCycle{ SW_FALSE };    ///< 의존 고리가 있었다
        };

        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::snapshotted( 0 );
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "AnimationSubsystem", MemoryTag::Animation );

        /** @brief @p manager 의 유닛을 평가하는 시스템을 만듭니다(서비스 레지스트리가 매니저마다 부른다). 의존 핸들은 이 매니저로 해석합니다. */
        explicit AnimationSubsystem( GameObjectManager& manager );
        ~AnimationSubsystem() override;

        AnimationSubsystem( const AnimationSubsystem& )            = delete;
        AnimationSubsystem& operator=( const AnimationSubsystem& ) = delete;

        /** @brief 프레임 단계 `Animation` 에서 한 프레임을 평가합니다(`evaluate`). */
        void update( GameSeconds deltaTime ) override { evaluate( deltaTime.count() ); }
        /** @brief 씬을 비울 때 놓을 것이 없습니다 — 유닛과 LOD 클라이언트는 컴포넌트가 떨어질 때 스스로 해제합니다. 뷰와 테이블은 다음 씬에서도 씁니다. */
        void onSceneCleared() override {}
        /**
         * @brief 리플레이 키에 갱신 프레임 수 · 다음 위상 · 유닛마다 주기 위상(주인 오브젝트 id 와 그 오브젝트 안 차례)을 씁니다.
         * @details 먼 유닛은 `(갱신 프레임 + 위상) % 주기` 가 0 인 프레임에만 포즈를 만든다. 위상은 등록 차례로 받아 키 복원이 다시 세운 유닛은 기록과 다른 값을 받으므로,
         *          싣지 않으면 포즈(소켓 · 본에 붙은 것)를 만드는 프레임이 갈린다. 스프라이트 애니메이터의 위상은 그리기에만 쓰여 싣지 않는다.
         */
        [[nodiscard]] bool writeSimulationState( vector<uint8>& outBytes ) const;
        /** @brief `writeSimulationState` 의 짝입니다. 표에 없는 주인(스냅숏이 싣지 않은 오브젝트)은 건너뛰고, 짝지은 오브젝트의 유닛 수가 다르면 오류입니다. */
        [[nodiscard]] bool restoreSimulationState( span<const uint8> bytes, const SubsystemSimulationRestoreContext& context );

        /** @brief 유닛을 등록합니다(컴포넌트 등록 때 부릅니다). */
        void registerMesh( SkeletalMeshComponent* pSkeletalMesh );
        /**
         * @brief 유닛을 해제합니다. 여러 번 불러도 안전합니다.
         * @details 의존을 가지지도 받지도 않는 유닛(유닛 하나짜리 성분)은 성분을 다시 짓지 않습니다. 다음 평가가 시작될 때 해제한 유닛을 모아 성분 목록에서 한 번에 뺍니다.
         *          그 밖의 유닛은 성분을 비우고 다음 평가가 다시 짓습니다.
         */
        void unregisterMesh( SkeletalMeshComponent* pSkeletalMesh );
        /** @brief 의존이나 리더가 바뀌었음을 알립니다. 다음 평가가 성분을 다시 만듭니다. */
        void markOrderDirty() { _bOrderDirty = SW_TRUE; }

        // --- LOD (AnimationLOD.h) ---
        /** @brief LOD 판정을 받을 대상을 등록하고 그 구독을 돌려줍니다(유닛, 스프라이트 애니메이터). 구독이 사라지면 빠집니다. nullptr · 이미 등록했으면 빈 구독입니다. */
        [[nodiscard]] Subscription registerLODClient( IAnimationLODClient* pClient );
        /**
         * @brief 다음 평가가 쓸 뷰 목록입니다(주 시점과 추가 뷰). 엔진 루프가 프레임마다 넣습니다. 한 번도 넣지 않았으면 LOD 는 꺼져 있습니다
         *        (모든 클라이언트가 보이고 매 프레임 평가합니다. 테스트, 서버, 뷰가 없는 실행이 그렇습니다).
         *        넣었는데 목록이 비면(카메라를 지운 프레임 · 대기 뷰도 없음) 그 프레임은 판정하지 않고 지난 등급을 둔다(`LODViewSet::hasViewToMeasure`).
         */
        void setLODViews( const vector<LODView>& listView );
        /**
         * @brief 곧 넘어갈 시점(대기 뷰 — 컷 프리롤)을 LOD 판정에 더합니다. 유닛의 화면 크기는 뷰들과 이 뷰 중 큰 쪽이라, 그 시점에서 보일 유닛이 컷 전부터 포즈를 만든다.
         * @details 게임(카메라 관리자의 `setPendingView`)이 프레임마다 그 카메라의 뷰-투영으로 넣고, 컷이 끝나면 지운다. 뷰 목록(`setLODViews`)을 넣지 않은 실행에서는 LOD 가 꺼져 있어 쓰이지 않는다.
         */
        void setPendingLODView( const LODView& view );
        void clearPendingLODView();
        /** @brief 지난 판정에서 예산 배분 뒤의 예상 비용(마이크로초)입니다. */
        float32 getExpectedEvaluationMicroseconds() const { return _expectedEvaluationMicroseconds; }
        /** @brief 지난 평가에서 실제로 포즈를 만든 유닛 수입니다. */
        uint32 getPoseEvaluatedMeshCount() const { return _poseEvaluatedMeshCount; }
        /** @brief 지난 평가에서 포즈를 만든 유닛이 풀어 낸 본 수의 합입니다(본 LOD 가 뺀 본은 세지 않는다 — 감시 값 `Animation.EvaluatedBones`). */
        uint32 getPoseEvaluatedBoneCount() const { return _poseEvaluatedBoneCount; }

        // --- 군중 공유 (AnimationCrowd.h) ---
        /** @brief 군중(묶음, VAT 캐시, 시계)을 반환합니다. */
        AnimationCrowd&       getCrowd() { return _crowd; }
        const AnimationCrowd& getCrowd() const { return _crowd; }
        /** @brief 지난 프레임에 일한 유닛 가운데 군중 방식이 @p mode 인 유닛 수입니다(프로파일 카운터 `GT.Animation.crowd*Units` 와 같은 값, 자동화 감시 값 `Animation.Crowd*Units`). */
        uint32 getCrowdModeCount( AnimationCrowdMode mode ) const { return _arrCrowdModeCount[static_cast<uint32>( mode )]; }

        /** @brief 등록된 유닛 수입니다. */
        uint32 getSkeletalMeshCount() const { return _skeletalMeshList.getCount(); }
        /** @brief 등록된 유닛 전부입니다(등록 순서이고 평가 순서는 아닙니다). 성분은 다음 평가 때 고쳐지므로 "지금 있는 유닛"은 이 함수로 봅니다. */
        const vector<SkeletalMeshComponent*>& getSkeletalMeshes() const { return _skeletalMeshList.getItems(); }
        /** @brief 지난 평가에서 일한(쉬지 않은) 유닛만 성분별로 모은 것입니다. 일하는 유닛이 없는 성분은 빠집니다. */
        const ComponentPartition& getActiveComponents() const { return _componentActive; }
        /** @brief 평가한 프레임 수입니다. */
        uint64 getFrameIndex() const { return _frameIndex; }
        /** @brief 시간이 흐른 프레임만 센 수입니다 — 갱신 주기(`TickSchedule::isOnFrame`)의 기준이다. 일시 정지한 프레임을 세면 로딩 길이에 따라 먼 캐릭터의 갱신 시점이 갈린다. */
        uint64 getUpdateFrame() const { return _updateFrame; }
        /** @brief 갱신 주기의 위상을 등록한 순서로 하나 냅니다 — 같은 주기의 유닛이 프레임마다 고르게 나뉘고, 같은 씬이면 늘 같은 값이다(핸들 번호는 앞서 돈 씬에 달렸다). */
        uint32 takeUpdatePhase() { return _nextUpdatePhase++; }
        /** @brief 이 씬의 유닛이 함께 쓰는 본 LOD 마스크 캐시입니다. */
        SkeletonBoneLODMaskCache& getBoneLODMaskCache() { return *_pBoneLODMaskCache; }
        /** @brief 지난 프레임에 일한(쉬지 않은) 유닛 수를 반환합니다. */
        uint32 getActiveMeshCount() const { return _activeMeshCount; }
        // --- 프레임 관찰자(AnimationFrameHook.h — 개발 도구가 스스로 등록하고, 배포본에는 없다) ---
        /** @brief 이름이 @p name 인 관찰자입니다. 없으면(배포본 · 등록 없음) nullptr 입니다. */
        [[nodiscard]] IAnimationFrameHook* findFrameHook( string_view name ) const;
        /** @brief 관찰자가 평가를 대신하는 중이면 true 입니다(되감기 — 스스로 시간을 흘리는 컴포넌트가 멈춘다). */
        [[nodiscard]] bool isEvaluationReplaced() const;
        /** @brief 이 시스템이 붙은 매니저입니다. 관찰자(개발 도구)가 같은 씬의 컴포넌트(스프라이트 애니메이터)를 직접 돌 때 씁니다. */
        [[nodiscard]] GameObjectManager& getObjectManager() const { return *_pManager; }

    private:
        /**
         * @struct DependencyEdge
         * @brief 의존 간선 하나입니다. 위 유닛의 모든 단계가 끝난 뒤에야 아래 유닛이 시작합니다(리더 포즈 · 부착 대상 · 리그 대상 모두 위 유닛의 최종 포즈를 읽는다).
         * @details 번호는 `MeshList` 의 위치입니다. 이 뜻을 지키는 순서는 `ComponentPartition` 의 성분 안 순서(유닛 먼저, 한 유닛의 네 포즈 단계를 이어서)입니다.
         *          "단계마다 위 유닛이 먼저" 인 순서는 이 뜻을 지키지 못한다 — 아래 유닛의 기본 포즈 단계가 위 유닛의 부착 · 후처리 단계보다 먼저 돌아 최종이 아닌 포즈를 읽는다.
         *          리타깃 원본도 이 뜻으로 읽는다: 원본의 후처리(IK · 스프링)까지 끝난 최종 포즈를 옮긴다(언리얼 `Retarget Pose From Mesh` 도 원본 메시 컴포넌트의 평가가 끝난 포즈를 읽는다).
         */
        struct DependencyEdge
        {
            uint32 _upstream;  ///< 위 유닛 번호다
            uint32 _dependent; ///< 아래 유닛 번호다
        };

        /** @brief LOD 판정(가시성, 화면 크기, 주기, 본 LOD, 예산)을 하고 클라이언트에 알립니다. */
        void updateLOD();
        /** @brief 빛이 닿는 구가 어느 뷰에든 걸리는 그림자 점광 · 스포트를 `_listScratchShadowLight` 에 모읍니다(게임 스레드). */
        void collectShadowLights();
        /**
         * @brief 의존을 해석해 성분을 다시 만듭니다. 간선을 모아 위상 정렬(Kahn)하고, 같은 간선으로 유닛을 성분으로 묶은 뒤(union-find) 성분마다 위상 순서대로 유닛을 놓습니다.
         *        임시 버퍼(`_listScratch*`)와 성분 벡터의 용량을 재사용합니다.
         */
        void rebuildComponents();
        /** @brief `rebuildComponents` 1 단계: 의존 간선을 모아 위 유닛별 구간(CSR)으로 정렬합니다. 유닛의 "아래 유닛이 있음" 표시도 이때 갱신합니다. */
        void collectDependencyEdges( const vector<SkeletalMeshComponent*>& listSkeletalMesh );
        /** @brief `rebuildComponents` 2 단계: Kahn 위상 정렬로 `_listScratchOrder` 를 채웁니다. 고리가 있으면 순서가 유닛 수보다 짧게 남습니다. */
        void sortMeshesTopologically( uint32 skeletalMeshCount );
        /** @brief `rebuildComponents` 3 단계: 고리의 유닛과 그 아래 유닛을 오류로 알리고 등록 순서로 순서 배열 뒤에 붙입니다. */
        void appendCyclicMeshes( const vector<SkeletalMeshComponent*>& listSkeletalMesh );
        /** @brief `rebuildComponents` 4 단계: 간선으로 이어진 유닛을 성분으로 묶어(union-find) `_listScratchComponentOf` 를 채우고 성분 수를 돌려줍니다. */
        [[nodiscard]] uint32 groupMeshesIntoComponents( uint32 skeletalMeshCount );
        /** @brief `rebuildComponents` 5 단계: 성분별 구간을 세고 위상 순서대로 유닛을 `_componentAll` 의 구간에 놓습니다. */
        void placeMeshesInComponents( const vector<SkeletalMeshComponent*>& listSkeletalMesh, uint32 componentCount );
        /** @brief 해제된 외톨이 유닛(`unregisterMesh`)을 성분 목록(유닛 하나짜리 성분)에서 한 번에 뺍니다. 성분을 다시 지을 예정이면 모아 둔 것만 버립니다. */
        void flushSingletonRemoval();
        /**
         * @brief 이번 프레임에 일하는 유닛만 성분 순서로 `_componentActive` 에 모읍니다(쉬는 유닛은 빠져 단계를 돌지 않는다).
         * @details `beginAnimationFrame` 은 유닛끼리 병렬이고, 압축과 작업 준비만 직렬이다. 성분 안은 위 유닛이 먼저이므로, 게임 스레드의 순회(`prepareAnimationTasks` · 군중 ·
         *          동기 그룹 · `finishAnimationFrame` · 되감기 기록)도 이 순서를 따른다 — 아래 유닛이 위 유닛의 결과를 이어 받는다(군중 묶음 가입 등).
         */
        void collectActiveMeshes( float32 deltaSeconds );
        /**
         * @brief 포즈 단계 넷(기본 포즈 · 부착 · 후처리 · 스킨 팔레트)을 성분 위로 `parallelFor` 한 번에 돌리고(성분 안은 유닛 먼저), 단계별 시간은 워커가 단계마다 누적해 한 청크에 한 번 프로파일 카운터로 냅니다.
         */
        void runPosePhases();
        /** @brief 프레임을 마칩니다 — 군중을 닫고 되감기 기록을 남깁니다. */
        void endEvaluationFrame( float32 deltaSeconds );
        /** @brief 같은 이름의 동기 그룹끼리 위상을 맞춥니다. */
        void synchronizeGroups();
        /** @brief `synchronizeGroups` 의 배열과 맵입니다. 활성 유닛이 있는 프레임마다 쓰므로 들고 재사용한다. */
        struct GroupSyncScratch
        {
            vector<AnimationPlayer*>             _listPlayer;
            vector<float32>                      _listWeight;
            vector<hashed_string>                _listGroup;
            unordered_map<hashed_string, uint32> _mapGroupIndex;
            vector<uint32>                       _listGroupOfPlayer;
            vector<uint32>                       _listGroupStart;
            vector<AnimationPlayer*>             _listSortedPlayer;
            vector<float32>                      _listSortedWeight;
            vector<uint32>                       _listCursor;
        };
        /** @brief 군중 공유를 켠 유닛의 묶음, 사본, VAT 를 정하고 묶음을 평가합니다(시간 단계 뒤). */
        void updateCrowd();
        /** @brief LOD 클라이언트 구독이 풀렸습니다. 목록에서 뺍니다(주소로만 찾는다). */
        void releaseLODClient( IAnimationLODClient* pClient );
        /** @brief 필수 표 @p outSettings 를 @p assetPath 에서 읽습니다. 못 읽으면 단언하고 `Failed` 입니다(@p pWhat 은 로그에 찍는 표 이름). */
        template <typename TSettings>
        static AsyncLoadState loadRequiredTable( TSettings& outSettings, const string& assetPath, const utf8* pWhat );

        /** @brief 한 프레임을 평가합니다(게임 스레드, 틱 뒤). LOD 판정 다음에 단계들을 순서대로 처리합니다. */
        void evaluate( float32 deltaSeconds );

    private:
        MeshList                                    _skeletalMeshList;
        unordered_set<const SkeletalMeshComponent*> _uniqueSingletonRemoval; ///< 성분 목록에서 뺄 외톨이 유닛이다(`unregisterMesh` 이 모으고 `flushSingletonRemoval` 이 비운다)
        ComponentPartition                          _componentAll;           ///< 모든 유닛의 성분이다(평가 순서 — 외톨이 해제는 지름길로 뺀다)
        ComponentPartition                          _componentActive;        ///< 이번 프레임에 일하는 유닛의 성분별 구간이다(`collectActiveMeshes` 가 채운다). 단계를 처리하는 유닛 전부다
        vector<uint8>                               _listScratchActive;      ///< `_componentAll` 칸마다 이번 프레임에 일하는지다(`collectActiveMeshes`, 재사용)
        vector<uint8>                               _listScratchFinish;      ///< `_componentActive` 칸마다 마무리할 일이 있는지다(포즈 잡의 워커가 캡처 뒤에 적는다, 재사용)
        unique_ptr<SkeletonBoneLODMaskCache>        _pBoneLODMaskCache;      ///< 유닛이 함께 쓰는 본 LOD 마스크
        OrderedList<IAnimationLODClient>            _lodClientList;          ///< LOD 클라이언트(등록 순서 — 판정 · 예산 순서)
        PROPERTY( NoSave )
        LODViewSet                              _lodViews;                   ///< 판정에 쓰는 뷰들과 대기 뷰(`setLODViews` · `setPendingLODView`)
        vector<AnimationLODState>               _listScratchLODState;        ///< 판정 중 클라이언트별 상태다(재사용)
        vector<AnimationBudgetItem>             _listScratchBudgetItem;      ///< 예산 배분 입력(재사용)
        vector<ShadowLight>                     _listScratchShadowLight;     ///< 어느 뷰에든 닿는 그림자 점광 · 스포트(재사용)
        vector<DependencyEdge>                  _listScratchEdge;            ///< 성분을 지을 때 모은 의존 간선이다(재사용)
        vector<uint32>                          _listScratchPendingCount;    ///< 유닛마다 아직 놓이지 않은 위 유닛 수다(재사용)
        vector<uint32>                          _listScratchDependentStart;  ///< 위 유닛마다 `_listScratchDependent` 안의 아래 유닛 구간 시작이다(끝 하나 더, 재사용)
        vector<uint32>                          _listScratchDependentCursor; ///< 아래 유닛 구간을 채우는 위치다(재사용)
        vector<uint32>                          _listScratchDependent;       ///< 위 유닛별로 모은 아래 유닛 번호다(재사용)
        vector<uint32>                          _listScratchOrder;           ///< 위상 순서로 이은 유닛 번호다(Kahn 의 큐를 겸한다). 고리의 남은 유닛은 등록 순서로 뒤에 온다(재사용)
        UnionFind                               _scratchComponentSets;       ///< 간선으로 이어진 유닛의 성분이다(대표는 성분에서 가장 작은 번호, 재사용)
        vector<uint32>                          _listScratchComponentOf;     ///< 유닛마다 성분 번호다(재사용)
        vector<uint32>                          _listScratchComponentCursor; ///< 성분 구간을 채우는 칸 번호다(재사용)
        GroupSyncScratch                        _groupSyncScratch;           ///< `synchronizeGroups` 의 배열과 맵(재사용)
        AnimationLODSettings                    _lodSettings;
        AnimationCrowd                          _crowd;
        vector<unique_ptr<IAnimationFrameHook>> _listFrameHook; ///< 등록된 프레임 관찰자마다 하나(만들 때 `AnimationFrameHookRegistry::createAll`, 이름 순)
        GameObjectManager*                      _pManager;      ///< 의존 핸들을 해석할 매니저다(이 서비스를 소유한다)
        uint64                                  _frameIndex;
        uint64                                  _updateFrame;     ///< 시간이 흐른 프레임 수(`getUpdateFrame`)
        uint32                                  _nextUpdatePhase; ///< `takeUpdatePhase` 가 다음에 낼 값
        float32                                 _deltaSeconds;
        float32                                 _expectedEvaluationMicroseconds;
        uint32                                  _activeMeshCount;
        uint32                                  _poseEvaluatedMeshCount;
        uint32                                  _poseEvaluatedBoneCount; ///< 지난 평가에서 포즈를 만든 유닛이 풀어 낸 본 수의 합(본 LOD 마스크를 뺀 것)
        uint32                                  _arrCrowdModeCount[4];   ///< 지난 프레임에 일한 유닛의 군중 방식(`AnimationCrowdMode`)별 수
        uint8                                   _bOrderDirty;
        uint8                                   _bLODViewsSet;       ///< 뷰를 한 번이라도 받았다(받지 않으면 LOD 꺼짐)
        AsyncLoadState                          _lodSettingsState;   ///< 처음 쓸 때 한 번 읽는다. 못 읽었으면(`Failed`) LOD 를 판정하지 않는다(코드 기본 표로 대신하지 않는다)
        AsyncLoadState                          _crowdSettingsState; ///< 처음 쓸 때 한 번 읽는다. 못 읽었으면(`Failed`) 군중을 묶지 않는다
        uint8                                   _bLODApplied;        ///< 지난 프레임에 판정을 적용했다. 꺼질 때 한 번 되돌린다
        uint8                                   _bCrowdInUse;        ///< 이번 프레임의 일하는 유닛 중 군중을 켰거나 쓰는 것이 있다(`collectActiveMeshes`)

    private:
        /** @brief LOD 클라이언트 등록의 구독입니다(목록이 O(1) 순서 보존 목록이라 `RegistrationList::subscribe` 가 아니다). 풀리면 `releaseLODClient` 가 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        Subscription::Target<IAnimationLODClient> _lodClientSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<IAnimationLODClient>::ReleaseFunction, &AnimationSubsystem::releaseLODClient, this ) };
    };
} // namespace sw
