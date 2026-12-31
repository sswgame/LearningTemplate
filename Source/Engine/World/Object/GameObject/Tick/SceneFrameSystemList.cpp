#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/SceneFrameSystemList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 같은 파도의 워커 스레드 묶음입니다 — 구간마다 시스템의 `runOnAnyThread` 를 잡 컨텍스트(매니저 읽기 전용 + 틱 뒤 큐)로 부른다. */
        struct FrameSystemParallelJob
        {
            const GameObjectManager*                   _pManager{ nullptr };
            StructuralChangeBuffer*                    _pCommandBuffer{ nullptr };
            const SceneFrameSystemList::ParallelEntry* _pArrEntry{ nullptr };
            GameSeconds                                _deltaTime;

            void runRange( uint32 start, uint32 end ) const
            {
                // 멤버로 든 매니저로 지워도 병렬 틱처럼 기록만 되게 표지를 건다(본문이 부른 병렬 for 도 물려받는다).
                const ScopedRollback<uint8> parallelScope{ StructuralChangeBuffer::getThreadState()._parallelTickGroup, TickThreadState::kParallelFrameSystem };
                SceneJobContext             context{ *_pManager, *_pCommandBuffer, _deltaTime };
                for ( uint32 jobIndex = start; jobIndex < end; ++jobIndex )
                {
                    const ScopedFrameProfile systemScope{ _pArrEntry[jobIndex]._scopeID };
                    _pArrEntry[jobIndex]._pSystem->runOnAnyThread( context );
                }
            }
        };
    } // namespace

    void SceneFrameSystemList::ParallelPlan::rebuild( span<const SceneFrameAccess> listAccess )
    {
        // 파도 벡터는 비우되 안의 용량은 프레임 사이에 둔다(파도마다 든 목록만 비운다).
        for ( vector<uint32>& listSystem : _listWave )
        {
            listSystem.clear();
        }
        uint32 waveCount = 0;
        // 앞 시스템의 파도 번호 — 계획은 입력 순서로 한 번 훑어 만든다(앞 시스템이 이미 정해져 있다).
        vector<uint32>& listWaveOf = _listWaveOf;
        listWaveOf.clear();
        listWaveOf.reserve( listAccess.size() );
        for ( size_t systemIndex = 0; systemIndex < listAccess.size(); ++systemIndex )
        {
            uint32 wave = 0;
            for ( size_t earlierIndex = 0; earlierIndex < systemIndex; ++earlierIndex )
            {
                if ( listAccess[earlierIndex].hasConflictWith( listAccess[systemIndex] ) )
                    wave = MathUtil::max( wave, listWaveOf[earlierIndex] + 1 );
            }
            listWaveOf.push_back( wave );
            if ( _listWave.size() <= wave )
                _listWave.resize( wave + 1 );
            _listWave[wave].push_back( static_cast<uint32>( systemIndex ) );
            waveCount = MathUtil::max( waveCount, wave + 1 );
        }
        _listWave.resize( waveCount );
    }

    SceneFrameSystemList::SceneFrameSystemList()
        : _listEntry{}
        , _parallelPlan{}
        , _listAccess{}
        , _listParallelJob{}
        , _listRetired{}
        , _bRunning{ SW_FALSE }
        , _bPlanDirty{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    SceneFrameSystemList::~SceneFrameSystemList() = default;

    ISceneFrameSystem* SceneFrameSystemList::find( const hashed_string& key ) const
    {
        const Entry* const pEntry = VectorUtil::findIf( _listEntry, [&key]( const Entry& entry )
        { return entry._pSystem != nullptr && entry._key == key; } );
        return pEntry != nullptr ? pEntry->_pSystem.get() : nullptr;
    }

    bool SceneFrameSystemList::needsWholeFrameJobs() const
    {
        const Entry* const pEntry = VectorUtil::findIf( _listEntry, []( const Entry& entry )
        { return entry._pSystem != nullptr && entry._pSystem->needsWholeFrameJobs(); } );
        return pEntry != nullptr;
    }

    ISceneFrameSystem* SceneFrameSystemList::findLast() const
    {
        return _listEntry.empty() ? nullptr : _listEntry.back()._pSystem.get();
    }

    bool SceneFrameSystemList::add( const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem )
    {
        if ( pSystem == nullptr || find( key ) != nullptr )
            return false;
        // 붙인 순서가 실행 순서다 — 이미 붙은 시스템이 이번 프레임의 값을 보아야 하는 종류를 새 시스템이 쓰면, 쓰는 쪽이 읽는 쪽 뒤에 서게 되므로 붙이지 않는다.
        // 워커에서 돌 시스템은 오브젝트 · 컴포넌트를 만들거나 지울 수 없다(생성 · 파괴는 게임 스레드 전용이다) — 구조를 쓰는 시스템이 병렬 안전을 선언하면 모순이라 붙이지 않는다.
        const SceneFrameAccess newAccess = pSystem->getFrameAccess();
        if ( pSystem->findParallelSystem() != nullptr && newAccess._writes.contains( SceneDataType::Structure ) )
        {
            SW_LOG_ERROR_ID( "FrameSystem.ParallelStructure", "Frame system '%#' is rejected: it declares itself lane-safe (worker thread) but writes Structure", key.c_str() );
            return false;
        }
        const SceneFrameAccess::DataTypeSet newWrites = newAccess._writes;
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._pSystem == nullptr )
                continue;
            const optional<SceneDataType> conflictType = entry._pSystem->getFrameAccess()._reads.intersect( newWrites ).findFirstType();
            if ( conflictType.has_value() == false )
                continue;
            SW_LOG_ERROR_ID( "FrameSystem.AccessOrder", "Frame system '%#' is rejected: it writes %# but the attached system '%#' reads it and would run first (attach the writer before the reader)",
                             key.c_str(), EnumNameCache::getEnumName( *conflictType ), entry._key.c_str() );
            return false;
        }
        _listEntry.push_back( Entry{ key, std::move( pSystem ), FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.frameSystem.", key.c_str(), nullptr ) } );
        _bPlanDirty = SW_TRUE; // 도는 중에 붙였으면 이번 계획은 그대로 돌고(새 칸은 계획 밖) 다음 프레임에 든다
        return true;
    }

    void SceneFrameSystemList::remove( const hashed_string& key )
    {
        for ( auto it = _listEntry.begin(); it != _listEntry.end(); ++it )
        {
            if ( it->_pSystem == nullptr || it->_key != key )
                continue;
            // 도는 중이면 객체는 단계가 끝날 때까지 살려 두고 빈 칸만 남긴다(지금 도는 시스템일 수 있고, 지우면 뒤 칸의 자리가 당겨진다).
            if ( _bRunning == SW_TRUE )
            {
                _listRetired.push_back( std::move( it->_pSystem ) );
                it->_key = hashed_string{};
            }
            else
            {
                _listEntry.erase( it );
            }
            _bPlanDirty = SW_TRUE;
            return;
        }
    }

    void SceneFrameSystemList::clear()
    {
        _listEntry.clear();
        _listRetired.clear();
        _bPlanDirty = SW_TRUE;
    }

    void SceneFrameSystemList::run( GameObjectManager& manager, StructuralChangeBuffer& commandBuffer, GameSeconds deltaTime )
    {
        _bRunning = SW_TRUE;
        // 파도 계획 — 붙인 순서를 지키되 접근이 겹치지 않는 시스템끼리 한 파도에 묶는다(`ParallelPlan`). 뗀 칸은 빈 접근이라 아무와도 겹치지 않는다.
        // 파도는 차례로 돌고, 같은 파도의 병렬 시스템(`ISceneParallelFrameSystem`)은 `TaskSubsystem` 가 병렬로 돌린다.
        // 입력은 목록과 선언(`getFrameAccess` 는 늘 같은 답)뿐이라 목록이 바뀐 뒤에만 다시 만든다 — 매 프레임 가상 호출 n 번과 겹침 비교 n² 를 하지 않는다.
        // 도는 중에 뗀 칸은 null 이 되어 아래에서 건너뛰고, 걷을 때(`compactRetired`) 다시 만든다.
        if ( _bPlanDirty == SW_TRUE )
        {
            _bPlanDirty        = SW_FALSE;
            const size_t count = _listEntry.size();
            _listAccess.clear();
            for ( size_t systemIndex = 0; systemIndex < count; ++systemIndex )
            {
                const ISceneFrameSystem* pSystem = _listEntry[systemIndex]._pSystem.get();
                _listAccess.push_back( pSystem != nullptr ? pSystem->getFrameAccess() : SceneFrameAccess{} );
            }
            _parallelPlan.rebuild( span<const SceneFrameAccess>( _listAccess.data(), _listAccess.size() ) );
        }
        for ( const vector<uint32>& listWaveSystem : _parallelPlan._listWave )
        {
            _listParallelJob.clear();
            bool bParallelReadsTransform = false;
            for ( const uint32 systemIndex : listWaveSystem )
            {
                ISceneFrameSystem* pSystem = _listEntry[systemIndex]._pSystem.get();
                if ( pSystem == nullptr )
                    continue;
                // 워커로 보내지 않는 것은 이 스레드가 먼저 돈다 — 같은 파도의 다른 시스템과 접근이 겹치지 않으므로 순서는 결과에 영향이 없다.
                const ProfileScopeID       scopeID         = _listEntry[systemIndex]._scopeID;
                ISceneParallelFrameSystem* pParallelSystem = pSystem->findParallelSystem();
                if ( pParallelSystem != nullptr )
                {
                    _listParallelJob.push_back( ParallelEntry{ pParallelSystem, scopeID } );
                    const SceneFrameAccess& parallelAccess  = _listAccess[systemIndex];
                    const bool              bReadsTransform = parallelAccess._reads.contains( SceneDataType::Transform ) || parallelAccess._readsPrevious.contains( SceneDataType::Transform );
                    bParallelReadsTransform                 = bParallelReadsTransform || bReadsTransform;
                }
                else
                {
                    const ScopedFrameProfile systemScope{ scopeID };
                    pSystem->runMain( manager, deltaTime );
                }
            }
            if ( _listParallelJob.empty() )
                continue;
            // 병렬 시스템 하나뿐이면 나눌 일이 없다(`serialThreshold` 2). 본문은 시스템 포인터만 읽는다 — 이 목록은 파도가 끝날 때까지 바뀌지 않는다.
            // 워커는 트랜스폼 캐시를 읽기만 해야 한다 — 더티 노드를 읽으면 `SceneComponent::ensureWorldCache` 가 계층을 합성해 쓰므로, 트랜스폼을 읽는 병렬 시스템이
            // 둘 이상 같이 돌기 전에 게임 스레드가 한 번 펼쳐 둔다(이 파도의 다른 시스템은 선언상 트랜스폼을 쓰지 않는다).
            const bool bSharedTransformRead = _listParallelJob.size() >= 2 && bParallelReadsTransform;
            if ( bSharedTransformRead && manager.hasDirtySceneTransforms() )
                manager.flushSceneTransforms();
            FrameSystemParallelJob job{ &manager, &commandBuffer, _listParallelJob.data(), deltaTime };
            EngineThreadAccess::parallelFor( static_cast<uint32>( _listParallelJob.size() ), ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &FrameSystemParallelJob::runRange, &job ) );
        }
        _bRunning = SW_FALSE;
        compactRetired();
    }

    void SceneFrameSystemList::finishPendingJobs( GameObjectManager& manager )
    {
        SW_ASSERT( _bRunning == SW_FALSE );
        // `run` 처럼 도는 중에 뗀 시스템은 빈 칸으로 남기고, 도는 중에 붙은 시스템은 미룬 일이 없어 보지 않는다.
        _bRunning          = SW_TRUE;
        const size_t count = _listEntry.size();
        for ( size_t systemIndex = 0; systemIndex < count; ++systemIndex )
        {
            ISceneFrameSystem* const pSystem = _listEntry[systemIndex]._pSystem.get();
            if ( pSystem != nullptr )
                pSystem->finishPendingJobs( manager );
        }
        _bRunning = SW_FALSE;
        compactRetired();
    }

    void SceneFrameSystemList::compactRetired()
    {
        if ( _listRetired.empty() )
            return;
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._pSystem == nullptr; } );
        _listRetired.clear();
    }
} // namespace sw
